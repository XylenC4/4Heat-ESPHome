# SWD over Wi-Fi for the 4Heat module. Runs on the ESP32 wired to P2 inside
# the case (start it from main.py: `import swd_wifi; swd_wifi.main()`).
#
# After the ESP32 boots:
#   1. check the module over SWD (read-only, the module keeps running): its
#      firmware state from the debug mailbox and its Wi-Fi credentials;
#   2. if the module is on its home network, join that network as "4heat-swd";
#      if the module is in setup mode, has no credentials, cannot be read, or
#      joining fails, open an access point "4Heat-SWD" (open, 192.168.4.1);
#   3. serve a small HTTP API on port 80 for WINDOW_S seconds, kept open while
#      it is being used;
#   4. switch Wi-Fi off, release the SWD lines and idle at a low clock,
#      checking every 50 ms whether the module's nRESET went low (reset button
#      or power cycle); then restart. nRESET stays a floating input.
#
# The module never depends on this: whenever the ESP32 is not in the middle of
# a request, SWDIO, SWCLK and nRESET are inputs without pulls, the same as
# nothing being connected.
#
# Every request needs ?key=4Heat (KEY below).
#
#   GET  /status                      target IDs, firmware mailbox, time left
#   GET  /read?addr=0&len=0x40000     raw memory/flash read (default: whole flash)
#   POST /flash?addr=0x2000           write the request body to flash, verify, reset
#   POST /reset                       pulse nRESET
#   POST /off                         end the window now

import network, socket, time, machine, binascii, struct, os
from machine import Pin
import dumplib as d
import samd_flash as sf

WINDOW_S = 300           # window after boot
EXTEND_S = 120           # each request keeps the window open at least this long
HOSTNAME = '4heat-swd'
AP_SSID = '4Heat-SWD'
FLASH_SIZE = 0x40000
CFG_ADDR = 0x3E000       # cfg_t, see app/cfg.h
CFG_SIZE = 136
CFG_MAGIC = 0x34484346
MB = 0x20007C00          # debug mailbox, see app/dbg.h
KEY = '4Heat'


def log(*a):
    print('[swd]', *a)


def release():
    """Let go of all P2 lines: inputs, no pulls."""
    for p in (d.CLK, d.DIO, d.RST):
        Pin(p, Pin.IN, None)


def read_block(s, addr, n):
    """Yield the target's memory from addr (word aligned), up to 1 KiB at a time."""
    end = addr + n
    while addr < end:
        blk = min(1024 - (addr & 1023), end - addr)
        s.xfer(1, 0, 4, addr)
        s.xfer(1, 1, 0xC)
        out = bytearray(blk)
        for i in range(0, blk, 4):
            a, v = s.xfer(1, 1, 0xC) if i + 4 < blk else s.xfer(0, 1, 0xC)
            if a != 1 or v is None:
                raise OSError('SWD ack %d at 0x%x' % (a, addr + i))
            struct.pack_into('<I', out, i, v)
        yield out
        addr += blk


def read_creds():
    s = sf.attach(halt=False)
    try:
        raw = b''.join(read_block(s, CFG_ADDR, CFG_SIZE))
    finally:
        release()
    magic, ver, flags = struct.unpack_from('<IHH', raw, 0)
    crc = struct.unpack_from('<I', raw, 132)[0]
    if magic != CFG_MAGIC or ver != 1 or binascii.crc32(raw[:132]) != crc:
        log('module config blank or invalid')
        return None
    if not flags & 1:
        log('module has no Wi-Fi credentials')
        return None
    ssid = raw[8:41].split(b'\0')[0].decode()
    psk = raw[41:106].split(b'\0')[0].decode()
    return ssid, psk


# firmware states in the debug mailbox (app/main.c)
ST_SETUP, ST_CONNECTING, ST_CONNECTED = 3, 4, 5
ST_FAIL = (0xE1, 0xE2)


def module_state(wait_s=15):
    """Firmware state from the debug mailbox, or None if it cannot be read
    or our firmware is not running. Waits for a just-booted module to
    decide between setup mode and its home network."""
    t = time.ticks_ms()
    st = None
    while True:
        try:
            s = sf.attach(halt=False)
            magic = sf.mem_rd(s, MB)
            st = sf.mem_rd(s, MB + 4) if magic == 0x53414D57 else None
        except Exception as e:
            log('SWD:', e)
            st = None
        finally:
            release()
        if st in (ST_SETUP, ST_CONNECTING, ST_CONNECTED) or st in ST_FAIL:
            return st
        if time.ticks_diff(time.ticks_ms(), t) > wait_s * 1000:
            return st
        time.sleep_ms(500)


def join(ssid, psk):
    try:
        network.hostname(HOSTNAME)
    except Exception:
        pass
    sta = network.WLAN(network.STA_IF)
    sta.active(True)
    log('joining', ssid)
    try:
        sta.connect(ssid, psk) if psk else sta.connect(ssid)
    except OSError as e:
        log('connect error', e)
    t = time.ticks_ms()
    while not sta.isconnected() and time.ticks_diff(time.ticks_ms(), t) < 20000:
        time.sleep_ms(200)
    if sta.isconnected():
        return sta.ifconfig()[0]
    sta.active(False)
    return None


def access_point():
    ap = network.WLAN(network.AP_IF)
    ap.active(True)
    try:
        ap.config(ssid=AP_SSID, security=0)
    except Exception:
        ap.config(essid=AP_SSID, authmode=0)
    return ap.ifconfig()[0]


# ---------- HTTP ----------

def reply(c, code, body, ctype='text/plain', length=None):
    if isinstance(body, str):
        body = body.encode()
    n = len(body) if length is None else length
    reason = {200: 'OK', 400: 'Bad Request', 403: 'Forbidden', 404: 'Not Found',
              405: 'Method Not Allowed', 411: 'Length Required', 500: 'Error'}.get(code, '')
    c.write(('HTTP/1.0 %d %s\r\nContent-Type: %s\r\nContent-Length: %d\r\n'
             'Connection: close\r\n\r\n' % (code, reason, ctype, n)).encode())
    if body:
        c.write(body)


def num(q, k, default):
    v = q.get(k)
    return default if v is None else int(v, 0)


WOKE = ''


def status_text(left_s):
    lines = ['4heat-swd: window closes in %d s (started by: %s)' % (left_s, WOKE)]
    s = sf.attach(halt=False)
    try:
        a, idc = s.xfer(0, 1, 0)
        did = sf.mem_rd(s, 0x41002018)
        lines.append('target: IDCODE 0x%08x  DID 0x%08x' % (idc or 0, did or 0))
        mb = b''.join(read_block(s, MB, 0x34 + 96))
        magic, state, tick, _, _, conn, ip = struct.unpack_from('<7I', mb, 0)
        ver = struct.unpack_from('<I', mb, 0x24)[0]
        if magic == 0x53414D57:
            tick2 = sf.mem_rd(s, MB + 8)
            msg = mb[0x34:].split(b'\0')[0].decode('utf-8', 'replace')
            lines.append('firmware: running %s  state %d  fwver %d  ip %s' % (
                'yes' if tick2 != tick else 'NO', state, ver,
                '.'.join(str((ip >> (8 * i)) & 255) for i in range(4))))
            lines.append('last log: ' + msg)
        else:
            lines.append('firmware: no debug mailbox (not running or not our firmware)')
    finally:
        release()
    return '\n'.join(lines) + '\n'


def do_read(c, q):
    addr = num(q, 'addr', 0)
    n = num(q, 'len', FLASH_SIZE)
    if addr & 3 or n & 3 or n <= 0:
        return reply(c, 400, 'addr and len must be multiples of 4\n')
    s = sf.attach(halt=False)
    try:
        reply(c, 200, b'', 'application/octet-stream', n)
        for chunk in read_block(s, addr, n):
            c.write(chunk)
    finally:
        release()


def do_flash(c, q, hdrs):
    addr = num(q, 'addr', 0x2000)
    total = int(hdrs.get('content-length', '-1'))
    if total <= 0:
        return reply(c, 411, 'Content-Length required\n')
    if addr % 256 or addr + total > FLASH_SIZE:
        return reply(c, 400, 'addr must be 256-byte aligned and the image must fit in flash\n')
    log('flash %d bytes at 0x%x' % (total, addr))
    t = time.ticks_ms()
    s = sf.attach(halt=True)
    try:
        sf.nvm_setup(s)
        crc = 0
        done = 0
        dst = addr
        while done < total:
            row = c.read(min(256, total - done))
            if not row:
                raise OSError('upload ended early at %d of %d bytes' % (done, total))
            done += len(row)
            if len(row) < 256:
                row = row + b'\xff' * (256 - len(row))
            crc = binascii.crc32(row, crc)
            sf.erase_row(s, dst)
            for p in range(0, 256, 64):
                sf.write_page(s, dst + p, sf._words(row[p:p + 64]))
            dst += 256
        vcrc = 0
        for chunk in read_block(s, addr, dst - addr):
            vcrc = binascii.crc32(chunk, vcrc)
        ok = vcrc == crc
        sf.mem_wr(s, sf.DHCSR, 0xA05F0000)      # leave debug state, let it run
    finally:
        release()
    d.pulse_reset()
    release()
    secs = time.ticks_diff(time.ticks_ms(), t) // 1000
    if ok:
        reply(c, 200, 'OK: wrote %d bytes at 0x%x in %d s, verified, module reset\n' % (total, addr, secs))
    else:
        reply(c, 500, 'VERIFY FAILED at 0x%x (crc 0x%08x != 0x%08x), module reset\n' % (addr, vcrc, crc))


def handle(c, key, left_s):
    """Serve one request. Returns True to end the window."""
    line = c.readline()
    if not line:
        return False
    try:
        method, target, _ = line.decode().split(' ', 2)
    except ValueError:
        reply(c, 400, 'bad request\n')
        return False
    hdrs = {}
    while True:
        h = c.readline()
        if not h or h in (b'\r\n', b'\n'):
            break
        k, _, v = h.decode().partition(':')
        hdrs[k.strip().lower()] = v.strip()
    path, _, qs = target.partition('?')
    q = {}
    for kv in qs.split('&'):
        if kv:
            k, _, v = kv.partition('=')
            q[k] = v
    if key and q.get('key') != key:
        reply(c, 403, 'missing or wrong key\n')
        return False
    log(method, path)
    if path in ('/', '/status') and method == 'GET':
        reply(c, 200, status_text(left_s))
    elif path == '/read' and method == 'GET':
        do_read(c, q)
    elif path == '/flash':
        if method != 'POST':
            return reply(c, 405, 'use POST\n')
        do_flash(c, q, hdrs)
    elif path == '/reset':
        if method != 'POST':
            return reply(c, 405, 'use POST\n')
        d.pulse_reset()
        release()
        reply(c, 200, 'module reset\n')
    elif path == '/off':
        if method != 'POST':
            return reply(c, 405, 'use POST\n')
        reply(c, 200, 'window closed, Wi-Fi off until the module is reset\n')
        return True
    else:
        reply(c, 404, 'endpoints: GET /status, GET /read, POST /flash, POST /reset, POST /off\n')
    return False


def serve(key, boot_ms):
    deadline = time.ticks_add(boot_ms, WINDOW_S * 1000)
    srv = socket.socket()
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(socket.getaddrinfo('0.0.0.0', 80)[0][-1])
    srv.listen(2)
    srv.settimeout(1)
    try:
        while time.ticks_diff(deadline, time.ticks_ms()) > 0:
            try:
                c, _ = srv.accept()
            except OSError:
                continue
            stop = False
            try:
                c.settimeout(30)
                left = time.ticks_diff(deadline, time.ticks_ms()) // 1000
                stop = handle(c, key, left)
            except Exception as e:
                log('request failed:', e)
                try:
                    reply(c, 500, 'error: %s\n' % e)
                except Exception:
                    pass
            finally:
                c.close()
                release()
            if stop:
                break
            ext = time.ticks_add(time.ticks_ms(), EXTEND_S * 1000)
            if time.ticks_diff(ext, deadline) > 0:
                deadline = ext
    finally:
        srv.close()


def sleep_until_reset():
    """Wi-Fi off, lines released, idle until the module's nRESET goes low.
    The ESP32 then restarts and opens a new window."""
    for i in (network.STA_IF, network.AP_IF):
        try:
            network.WLAN(i).active(False)
        except Exception:
            pass
    release()
    try:
        machine.freq(80000000)       # radio off and slow clock: ~10-15 mA
    except Exception:
        pass
    rst = Pin(d.RST, Pin.IN, None)
    log('Wi-Fi off, waiting for a module reset')
    # No sleep modes: deep sleep's wake-up setup drives pulls/holds on the
    # pin and can keep the module in reset, and light sleep in a loop gets
    # the C6 reset by its task watchdog. Idling leaves nRESET a plain input.
    while True:
        time.sleep_ms(50)
        if not rst.value():
            time.sleep_ms(5)
            if not rst.value():
                break
    machine.RTC().memory(b'nreset')     # tell the next boot why it restarted
    machine.reset()


def main():
    global WOKE
    release()
    boot = time.ticks_ms()
    rtc = machine.RTC()
    WOKE = 'module reset' if rtc.memory() == b'nreset' else 'ESP32 power-up/reset (cause %d)' % machine.reset_cause()
    rtc.memory(b'')
    log('started by', WOKE)
    try:
        os.remove('wifi.cache')       # left by an earlier version
    except OSError:
        pass
    ip = None
    try:
        st = module_state()
        log('module state', st)
        if st in (ST_CONNECTING, ST_CONNECTED):
            cr = None
            try:
                cr = read_creds()
            except Exception as e:
                log('reading module config failed:', e)
            finally:
                release()
            if cr:
                ip = join(*cr)
        if ip:
            log('ip', ip, 'hostname', HOSTNAME)
        else:
            ip = access_point()
            log('access point', AP_SSID, 'ip', ip)
        serve(KEY, boot)
    except Exception as e:
        log('server error:', e)
    sleep_until_reset()
