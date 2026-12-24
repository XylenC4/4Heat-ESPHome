# CMSIS-DAP (SWD only) over TCP for OpenOCD's "cmsis-dap backend tcp",
# served by the ESP32 inside the 4Heat case (started from swd_wifi.py).
#
# OpenOCD sends whole lists of SWD transfers (e.g. all core registers, or a block of
# memory) in one packet, so a debug step costs a few Wi-Fi round trips
# instead of hundreds.
#
# Framing (OpenOCD src/jtag/drivers/cmsis_dap_tcp.c): every packet starts with
# an 8-byte header: u32 "DAP\0" (0x00504144), u16 payload length, u8 type
# (1 request, 2 response), u8 reserved; the payload is one CMSIS-DAP command.
#
# The SWD bits are clocked by viper functions writing the GPIO registers
# directly (~37x faster than Pin.value()).

import socket, struct, time, sys
import micropython
from machine import Pin
import dumplib as d

PORT = 4441
PKT_SIZE = 1024
PKT_COUNT = 4
SIG = 0x00504144
IDLE_S = 120             # drop a client that stays silent this long

if 'C6' in sys.implementation._machine:
    GPIO = 0x60091000
else:                    # ESP32-S3 (pins < 32)
    GPIO = 0x60004000

# W1TS 0x08 -> [2], W1TC 0x0C -> [3], ENABLE_W1TS 0x24 -> [9],
# ENABLE_W1TC 0x28 -> [10], IN 0x3C -> [15]
_SRC = '''
@micropython.viper
def _w(val: int, n: int):
    g = ptr32(%(g)d)
    ck = %(ck)d
    io = %(io)d
    i = 0
    while i < n:
        if (val >> i) & 1:
            g[2] = io
        else:
            g[3] = io
        g[3] = ck
        g[2] = ck
        i += 1

@micropython.viper
def _r(n: int) -> int:
    g = ptr32(%(g)d)
    ck = %(ck)d
    io = %(io)d
    v = 0
    i = 0
    while i < n:
        g[3] = ck
        if g[15] & io:
            v |= 1 << i
        g[2] = ck
        i += 1
    return v

@micropython.viper
def _drive():
    g = ptr32(%(g)d)
    g[9] = %(io)d

@micropython.viper
def _float():
    g = ptr32(%(g)d)
    g[10] = %(io)d
''' % {'g': GPIO, 'ck': 1 << d.CLK, 'io': 1 << d.DIO}
_ns = {}
exec(_SRC, _ns)
_w, _r, _drive, _float = _ns['_w'], _ns['_r'], _ns['_drive'], _ns['_float']

OK, WAIT, FAULT, NOACK = 1, 2, 4, 7
PROTO_ERR, MISMATCH = 0x08, 0x10
DP_RDBUFF = 0x0E          # CMSIS-DAP request: DP, read, A=0xC


class Swd:
    def __init__(self):
        self.idle = 0
        self.wait_retry = 100
        self.match_retry = 0
        self.match_mask = 0xFFFFFFFF
        self.rst = None
        self.on = False

    def connect(self):
        Pin(d.CLK, Pin.OUT, value=1)
        Pin(d.DIO, Pin.OUT, value=1, pull=Pin.PULL_UP)
        self.rst = Pin(d.RST, Pin.IN, None)
        self.on = True

    def disconnect(self):
        for p in (d.CLK, d.DIO, d.RST):
            Pin(p, Pin.IN, None)
        self.on = False

    def seq_out(self, data, nbits):
        """Clock nbits from data (LSB first) out on SWDIO."""
        _drive()
        i = 0
        while nbits > 0:
            n = 8 if nbits > 8 else nbits
            _w(data[i], n)
            nbits -= n
            i += 1

    def seq_in(self, nbits):
        _float()
        out = bytearray((nbits + 7) // 8)
        i = 0
        while nbits > 0:
            n = 8 if nbits > 8 else nbits
            out[i] = _r(n)
            nbits -= n
            i += 1
        return out

    def xfer1(self, req, wdata=0):
        """One SWD transfer. req is a CMSIS-DAP request byte (bit0 APnDP,
        bit1 RnW, bits2-3 A[3:2]). Returns (ack, data)."""
        ap = req & 1
        rnw = (req >> 1) & 1
        a2 = (req >> 2) & 1
        a3 = (req >> 3) & 1
        hdr = 0x81 | ap << 1 | rnw << 2 | a2 << 3 | a3 << 4 | ((ap + rnw + a2 + a3) & 1) << 5
        _drive()
        _w(hdr, 8)
        _float()
        _r(1)                                  # turnaround
        ack = _r(3)
        if ack == OK:
            if rnw:
                v = _r(16) | (_r(16) << 16)
                par = _r(1)
                _r(1)                          # turnaround
                _drive()
                if par != bin(v).count('1') & 1:
                    ack = PROTO_ERR
            else:
                _r(1)                          # turnaround
                _drive()
                v = wdata
                _w(v & 0xFFFF, 16)
                _w(v >> 16, 16)
                _w(bin(v).count('1') & 1, 1)
            if self.idle:
                _w(0, self.idle)
            return ack, v
        if ack == WAIT or ack == FAULT:
            _r(1)
            _drive()
            return ack, 0
        # no or bad ack: let a possible data phase pass, then take the line
        _r(1 + 33)
        _drive()
        return ack, 0

    def xfer(self, req, wdata=0):
        for _ in range(self.wait_retry + 1):
            ack, v = self.xfer1(req, wdata)
            if ack != WAIT:
                return ack, v
        return ack, v


def _u32(b, i):
    return b[i] | b[i + 1] << 8 | b[i + 2] << 16 | b[i + 3] << 24


def cmd_transfer(swd, req, out):
    """DAP_Transfer (0x05), following the ARM reference DAP.c: AP reads are
    posted, so each one returns the previous AP read's data and the last one
    is fetched from DP RDBUFF."""
    count = req[2]
    i = 3
    done = 0
    ack = OK
    post_read = False
    check_write = False
    data = bytearray()
    while done < count:
        r = req[i]
        i += 1
        if r & 2:                                       # read
            if post_read:
                if (r & 0x11) == 0x01:                  # AP read, no match
                    ack, v = swd.xfer(r)
                else:
                    ack, v = swd.xfer(DP_RDBUFF)
                    post_read = False
                if ack != OK:
                    break
                data += struct.pack('<I', v)
            if r & 0x10:                                # value match
                mv = _u32(req, i)
                i += 4
                if r & 1:
                    ack, v = swd.xfer(r)                # post the AP read
                    if ack != OK:
                        break
                for _ in range(swd.match_retry + 1):
                    ack, v = swd.xfer(r)                # AP: previous read's data
                    if ack != OK or (v & swd.match_mask) == mv:
                        break
                if ack == OK and (v & swd.match_mask) != mv:
                    ack |= MISMATCH
                if ack != OK:
                    break
            elif r & 1:                                 # AP read
                if not post_read:
                    ack, v = swd.xfer(r)
                    if ack != OK:
                        break
                    post_read = True
            else:                                       # DP read
                ack, v = swd.xfer(r)
                if ack != OK:
                    break
                data += struct.pack('<I', v)
            check_write = False
        else:                                           # write
            if post_read:
                ack, v = swd.xfer(DP_RDBUFF)
                if ack != OK:
                    break
                data += struct.pack('<I', v)
                post_read = False
            wv = _u32(req, i)
            i += 4
            if r & 0x20:                                # match mask
                swd.match_mask = wv
            else:
                ack, v = swd.xfer(r, wv)
                if ack != OK:
                    break
                check_write = True
        done += 1
    if ack == OK:
        if post_read:
            ack, v = swd.xfer(DP_RDBUFF)
            if ack == OK:
                data += struct.pack('<I', v)
        elif check_write:
            ack, v = swd.xfer(DP_RDBUFF)
    out += bytes((0x05, done, ack))
    out += data


def cmd_transfer_block(swd, req, out):
    """DAP_TransferBlock (0x06): count transfers to one register."""
    count = req[2] | req[3] << 8
    r = req[4]
    i = 5
    done = 0
    ack = OK
    data = bytearray()
    if r & 2:                                           # reads
        if r & 1:
            ack, v = swd.xfer(r)                        # post the first AP read
            while ack == OK and done < count:
                ack, v = swd.xfer(r if done < count - 1 else DP_RDBUFF)
                if ack == OK:
                    data += struct.pack('<I', v)
                    done += 1
        else:
            while done < count:
                ack, v = swd.xfer(r)
                if ack != OK:
                    break
                data += struct.pack('<I', v)
                done += 1
    else:                                               # writes
        while done < count:
            ack, v = swd.xfer(r, _u32(req, i))
            i += 4
            if ack != OK:
                break
            done += 1
        if ack == OK:
            ack, v = swd.xfer(DP_RDBUFF)
    out += struct.pack('<BHB', 0x06, done, ack)
    out += data


def _info(req, out):
    i = req[1]
    s = {0x01: '4Heat', 0x02: '4Heat-SWD CMSIS-DAP', 0x03: '4heat-swd',
         0x04: '2.1.0'}.get(i)
    if s is not None:
        b = s.encode() + b'\0'
        out += bytes((0x00, len(b))) + b
    elif i == 0xF0:
        out += bytes((0x00, 1, 0x01))                   # SWD only
    elif i == 0xFE:
        out += bytes((0x00, 1, PKT_COUNT))
    elif i == 0xFF:
        out += bytes((0x00, 2, PKT_SIZE & 255, PKT_SIZE >> 8))
    else:
        out += bytes((0x00, 0))


def command(swd, req):
    """Run one CMSIS-DAP command, return the response payload (or None)."""
    c = req[0]
    out = bytearray()
    if c == 0x05:
        cmd_transfer(swd, req, out)
    elif c == 0x06:
        cmd_transfer_block(swd, req, out)
    elif c == 0x00:
        _info(req, out)
    elif c == 0x01:                                     # HostStatus (LEDs)
        out += b'\x01\x00'
    elif c == 0x02:                                     # Connect
        port = req[1]
        if port in (0, 1):
            swd.connect()
            out += b'\x02\x01'
        else:
            out += b'\x02\x00'
    elif c == 0x03:                                     # Disconnect
        swd.disconnect()
        out += b'\x03\x00'
    elif c == 0x04:                                     # TransferConfigure
        swd.idle = req[1]
        swd.wait_retry = req[2] | req[3] << 8
        swd.match_retry = req[4] | req[5] << 8
        out += b'\x04\x00'
    elif c == 0x07:                                     # TransferAbort
        return None
    elif c == 0x08:                                     # WriteABORT
        swd.xfer(0x00, _u32(req, 2))
        out += b'\x08\x00'
    elif c == 0x09:                                     # Delay
        time.sleep_us(req[1] | req[2] << 8)
        out += b'\x09\x00'
    elif c == 0x0A:                                     # ResetTarget
        out += b'\x0a\x00\x00'
    elif c == 0x10:                                     # SWJ_Pins
        val, sel = req[1], req[2]
        if sel & 0x01:
            Pin(d.CLK, Pin.OUT, value=val & 1)
        if sel & 0x02:
            Pin(d.DIO, Pin.OUT, value=(val >> 1) & 1, pull=Pin.PULL_UP)
        if sel & 0x80:
            if val & 0x80:
                Pin(d.RST, Pin.IN, None)                # release nRESET
            else:
                Pin(d.RST, Pin.OUT, value=0)            # assert nRESET
        wait = _u32(req, 3)
        if wait:
            time.sleep_us(min(wait, 100000))
        st = Pin(d.CLK).value() | Pin(d.DIO).value() << 1 | Pin(d.RST).value() << 7
        if swd.on:
            Pin(d.CLK, Pin.OUT)
            Pin(d.DIO, Pin.OUT, pull=Pin.PULL_UP)
        out += bytes((0x10, st))
    elif c == 0x11:                                     # SWJ_Clock
        out += b'\x11\x00'
    elif c == 0x12:                                     # SWJ_Sequence
        n = req[1] or 256
        swd.seq_out(req[2:], n)
        out += b'\x12\x00'
    elif c == 0x13:                                     # SWD_Configure
        out += b'\x13\x00'
    elif c == 0x1D:                                     # SWD_Sequence
        k = req[1]
        i = 2
        data = bytearray()
        for _ in range(k):
            info = req[i]
            i += 1
            n = info & 0x3F or 64
            if info & 0x80:
                data += swd.seq_in(n)
            else:
                nb = (n + 7) // 8
                swd.seq_out(req[i:i + nb], n)
                i += nb
        if swd.on:
            _drive()
        out += b'\x1d\x00' + data
    else:
        out += b'\xff'
    return out


def _read_exact(c, n):
    buf = bytearray(n)
    mv = memoryview(buf)
    got = 0
    while got < n:
        k = c.readinto(mv[got:])
        if not k:
            return None
        got += k
    return buf


def session(c):
    """Serve one OpenOCD connection. Returns (packets, seconds)."""
    c.settimeout(IDLE_S)
    try:
        c.setsockopt(6, 1, 1)                           # TCP_NODELAY
    except Exception:
        pass
    swd = Swd()
    n = 0
    t = time.ticks_ms()
    try:
        while True:
            try:
                hdr = _read_exact(c, 8)
            except OSError:
                break
            if not hdr:
                break
            sig, ln, typ, _ = struct.unpack('<IHBB', hdr)
            if sig != SIG or typ != 1 or ln > PKT_SIZE:
                break
            req = _read_exact(c, ln)
            if req is None:
                break
            resp = command(swd, req)
            n += 1
            if resp is not None:
                c.write(struct.pack('<IHBB', SIG, len(resp), 2, 0) + resp)
    finally:
        swd.disconnect()
    return n, time.ticks_diff(time.ticks_ms(), t) // 1000
