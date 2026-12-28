# SWD over Wi-Fi for the 4Heat module. Runs on the ESP32 wired to P2 inside
# the case (start it from main.py: `import swd_wifi; swd_wifi.main()`).
#
# After the ESP32 boots or the module is reset:
#   1. open the access point "4Heat-swd" (no password, 192.168.4.1);
#   2. serve a small HTTP API on port 80 for WINDOW_S seconds, kept open while
#      it is being used, while a device is connected to the access point and
#      while debugging (a CMSIS-DAP session, or the module's core stopped);
#      while the connection log is on (connlog.py, the default), the ESP32
#      stays awake with everything on, as long as it has power;
#   3. switch Wi-Fi off, release the SWD lines and deep sleep until the module
#      is reset by its button or power (swd_sleep.py, noticed within ~10 s).
#
# The module never depends on this: whenever the ESP32 is not in the middle of
# a request, SWDIO, SWCLK and nRESET are inputs without pulls, the same as
# nothing being connected.
#
# Every request needs ?key=<password>: 4Heat (KEY below) until it is changed on
# the page (POST /password, 8 to 32 characters, kept in key.cfg). The debugger
# port only takes a device that sent the right password in the last 10 min.
#
#   GET  /  and /log.txt              connection log of the module (connlog.py),
#   POST /logging?on=1|0              logging on or off (with logging off the window
#                                     rules above apply again)
#   POST /password                    body old=..&new=..: change it (old one needed)
#   GET  /status                      target IDs, firmware mailbox, time left
#   GET  /read?addr=0&len=0x40000     raw memory/flash read (default: whole flash)
#   POST /flash?addr=0x2000           write the request body to flash, verify, reset
#   POST /reset                       pulse nRESET
#   POST /off                         end the window now
#   GET  /regs                        core registers (halts for a moment, then
#                                     resumes; stays halted if it already was)
#   POST /halt                        stop the core (resumes by itself after
#                                     HALT_MAX_S, at /off and at window end)
#   POST /resume                      let the core run again
#   POST /put?file=swd_wifi.py        replace one of the ESP32's own .py files
#                                     (syntax-checked, old one kept as .bak)
#   POST /restart                     restart the ESP32 (to load new files)
#
# During the window, TCP port 4441 serves CMSIS-DAP for OpenOCD's
# "cmsis-dap backend tcp" (cmsis_dap.py), so OpenOCD + GDB can debug the
# module through the ESP32. It needs an OpenOCD built after 0.12.0. See
# docs/esp32-swd-bridge.md.

import network, socket, time, machine, binascii, struct, os, select
from machine import Pin
import dumplib as d
import samd_flash as sf
import cmsis_dap
import swd_sleep
import connlog

WINDOW_S = 300           # window after boot
EXTEND_S = 120           # each request keeps the window open at least this long
STATION_S = 30           # a connected device keeps it open; this long after it left
LONELY_S = 600           # a stopped core with nobody on the access point: resumed after this
AP_SSID = '4Heat-swd'
FLASH_SIZE = 0x40000
MB = 0x20007C00          # debug mailbox, see app/dbg.h
KEY = '4Heat'            # default password
KEY_FILE = 'key.cfg'
DAP_AUTH_S = 600         # debugger port: open for a device this long after its last right password
AUTH = {}                # device IP -> ticks of its last request with the right password


def get_key():
    try:
        with open(KEY_FILE) as f:
            k = f.read().strip()
        if key_ok(k):
            return k
    except OSError:
        pass
    return KEY


def key_ok(k):
    """Like the module's upload password: 8 to 32 letters, digits or symbols, no spaces."""
    return 8 <= len(k) <= 32 and all(0x21 <= ord(ch) <= 0x7E for ch in k)


def unquote(v):
    v = v.replace('+', ' ')
    out = bytearray()
    i = 0
    b = v.encode()
    while i < len(b):
        if b[i] == 0x25 and i + 2 < len(b):
            try:
                out.append(int(b[i + 1:i + 3], 16))
                i += 3
                continue
            except ValueError:
                pass
        out.append(b[i])
        i += 1
    return out.decode()


def form(text):
    q = {}
    for kv in text.split('&'):
        if kv:
            k, _, v = kv.partition('=')
            q[unquote(k)] = unquote(v)
    return q


def dap_allowed(ip):
    t = AUTH.get(ip)
    return t is not None and time.ticks_diff(time.ticks_ms(), t) < DAP_AUTH_S * 1000
HALT_MAX_S = 60          # a /halt resumes by itself after this long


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


def drain(c, hdrs, limit=1 << 20):
    """Read and drop an unwanted request body, so the error reply arrives
    instead of a connection reset."""
    n = min(int(hdrs.get('content-length', '0') or 0), limit)
    while n > 0:
        b = c.read(min(1024, n))
        if not b:
            break
        n -= len(b)


def num(q, k, default):
    v = q.get(k)
    return default if v is None else int(v, 0)


WOKE = ''


def status_text(left_s):
    lines = ['4heat-swd: window closes in %d s (started by: %s)' % (left_s, WOKE) if left_s > 0 else
             '4heat-swd: stays on while logging is on (started by: %s)' % WOKE]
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
        drain(c, hdrs)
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


# ---------- core debug ----------

DHCSR = sf.DHCSR
DFSR = 0xE000ED30
ICSR = 0xE000ED04
REGS = [('r%d' % i, i) for i in range(13)] + [
    ('sp', 13), ('lr', 14), ('pc', 15), ('xpsr', 16),
    ('msp', 17), ('psp', 18), ('special', 20)]
HALTED_AT = None         # ticks_ms of our /halt, None while running


def is_halted(s):
    v = sf.mem_rd(s, DHCSR)
    return v is not None and bool((v >> 17) & 1)


def halt(s):
    for _ in range(200):
        sf.mem_wr(s, DHCSR, 0xA05F0003)     # C_DEBUGEN | C_HALT
        if is_halted(s):
            return True
    return False


def resume(s):
    # Remove breakpoints, watchpoints and vector catch that a debugger (GDB)
    # may have left behind: with debug off, a breakpoint would HardFault.
    sf.mem_wr(s, 0xE0002000, 0x2)           # FP_CTRL: KEY, breakpoint unit off
    for a in (0xE0002008, 0xE000200C, 0xE0002010, 0xE0002014):
        sf.mem_wr(s, a, 0)                  # FP_COMP0..3
    sf.mem_wr(s, 0xE0001028, 0)             # DWT_FUNCTION0
    sf.mem_wr(s, 0xE0001038, 0)             # DWT_FUNCTION1
    sf.mem_wr(s, 0xE000EDFC, 0)             # DEMCR: no vector catch
    sf.mem_wr(s, DFSR, 0x1F)                # clear the sticky halt reasons
    sf.mem_wr(s, DHCSR, 0xA05F0000)         # leave debug state, run


def reg_rd(s, n):
    sf.mem_wr(s, sf.DCRSR, n)
    for _ in range(100):
        v = sf.mem_rd(s, DHCSR)
        if v is not None and (v >> 16) & 1:  # S_REGRDY
            return sf.mem_rd(s, sf.DCRDR)
    return None


def regs_text(s, was_halted):
    vals = {name: reg_rd(s, n) for name, n in REGS}
    dfsr = sf.mem_rd(s, DFSR) or 0
    icsr = sf.mem_rd(s, ICSR) or 0
    h = lambda v: '????????' if v is None else '%08x' % v
    out = []
    for i in range(0, 12, 4):
        out.append('  '.join('%-3s %s' % (n, h(vals[n])) for n in ('r%d' % j for j in range(i, i + 4))))
    out.append('r12 %s  sp  %s  lr  %s  pc  %s' % (h(vals['r12']), h(vals['sp']), h(vals['lr']), h(vals['pc'])))
    sp = vals['special'] or 0
    xpsr = vals['xpsr'] or 0
    flags = ''.join(c if xpsr & (1 << b) else '-' for c, b in (('N', 31), ('Z', 30), ('C', 29), ('V', 28)))
    out.append('xpsr %s (%s, exception %d)  msp %s  psp %s' % (h(vals['xpsr']), flags, xpsr & 0x3F, h(vals['msp']), h(vals['psp'])))
    out.append('primask %d  control %d  icsr %08x (active %d, pending %d)' % (
        sp & 1, (sp >> 24) & 3, icsr, icsr & 0x3F, (icsr >> 12) & 0x3F))
    why = [n for n, b in (('halt request', 0), ('bkpt', 1), ('dwt', 2), ('vector catch', 3), ('external', 4)) if dfsr & (1 << b)]
    out.append('halt reason: %s' % (', '.join(why) or 'none'))
    out.append('core: ' + ('stays halted (POST /resume to run)' if was_halted else 'halted for the read, running again'))
    return '\n'.join(out) + '\n'


def do_regs(c):
    s = sf.attach(halt=False)
    try:
        was = is_halted(s)
        if not was and not halt(s):
            return reply(c, 500, 'core did not halt\n')
        try:
            txt = regs_text(s, was)
        finally:
            if not was:
                resume(s)
    finally:
        release()
    reply(c, 200, txt)


def do_halt(c):
    global HALTED_AT
    s = sf.attach(halt=False)
    try:
        ok = halt(s)
        txt = regs_text(s, True) if ok else ''
    finally:
        release()
    if not ok:
        return reply(c, 500, 'core did not halt\n')
    HALTED_AT = time.ticks_ms()
    reply(c, 200, 'halted (resumes by itself in %d s)\n%s' % (HALT_MAX_S, txt))


def do_resume():
    """Let the core run. Safe to call when it is already running."""
    global HALTED_AT
    HALTED_AT = None
    s = sf.attach(halt=False)
    try:
        if is_halted(s):
            resume(s)
            return True
        return False
    finally:
        release()


# ---------- updating the ESP32's own files ----------

PUT_MAX = 64 * 1024


def do_put(c, q, hdrs):
    name = q.get('file', '')
    if not name.endswith('.py') or '/' in name or name.startswith('.') or len(name) > 32:
        drain(c, hdrs)
        return reply(c, 400, 'file must be a plain .py name, e.g. swd_wifi.py\n')
    total = int(hdrs.get('content-length', '-1'))
    if total <= 0 or total > PUT_MAX:
        drain(c, hdrs)
        return reply(c, 411, 'Content-Length required, at most %d bytes\n' % PUT_MAX)
    tmp = name + '.new'
    crc = 0
    done = 0
    with open(tmp, 'wb') as f:
        while done < total:
            b = c.read(min(1024, total - done))
            if not b:
                break
            f.write(b)
            crc = binascii.crc32(b, crc)
            done += len(b)
    if done != total:
        os.remove(tmp)
        return reply(c, 400, 'upload ended early at %d of %d bytes\n' % (done, total))
    try:
        with open(tmp) as f:
            compile(f.read(), name, 'exec')
    except NameError:
        pass                          # firmware built without compile()
    except Exception as e:
        os.remove(tmp)
        return reply(c, 400, 'not saved, syntax error: %s\n' % e)
    try:
        os.remove(name + '.bak')
    except OSError:
        pass
    try:
        os.rename(name, name + '.bak')
    except OSError:
        pass                          # new file
    os.rename(tmp, name)
    log('updated', name, done, 'bytes')
    reply(c, 200, 'saved %s: %d bytes, crc32 0x%08x (old one kept as %s.bak); '
                  'POST /restart to load it\n' % (name, done, crc & 0xFFFFFFFF, name))


def handle(c, key, left_s, ip=None):
    """Serve one request. Returns True to end the window."""
    global HALTED_AT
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
    c.settimeout(30)                    # the request is there: bodies (uploads) may take longer
    path, _, qs = target.partition('?')
    if method == 'POST' and path == '/password':
        n = int(hdrs.get('content-length', '0') or 0)
        if n > 512:
            drain(c, hdrs)
            return reply(c, 413, 'too long\n')
        f = form(c.read(n).decode() if n else '')
        if f.get('old') != get_key():
            log('password change refused: wrong current password')
            return reply(c, 403, 'Refused: the current password is wrong.')
        new = f.get('new', '')
        if not key_ok(new):
            return reply(c, 400, 'Refused: 8 to 32 letters, digits or symbols, no spaces.')
        with open(KEY_FILE, 'w') as fh:
            fh.write(new)
        AUTH.clear()
        log('password changed')
        return reply(c, 200, 'Saved. Use the new password from now on.')
    if method == 'GET' and path in ('/', '/log.txt'):
        if path == '/':
            return reply(c, 200, connlog.PAGE, 'text/html')
        parts = [p.encode() for p in connlog.text(get_key() == KEY)]       # line by line: no big buffer
        reply(c, 200, b'', 'text/plain', sum(len(p) for p in parts))
        for p in parts:
            c.write(p)
        return False
    q = form(qs)
    key = get_key()
    if q.get('key') == key and ip:
        AUTH[ip] = time.ticks_ms()
    if q.get('key') != key:
        drain(c, hdrs)
        reply(c, 403, 'missing or wrong key\n')
        return False
    log(method, path)
    if method == 'POST' and path == '/logging':
        drain(c, hdrs)
        on = q.get('on') != '0'
        connlog.set_enabled(on)
        log('logging', 'on' if on else 'off')
        return reply(c, 200, 'Logging on: the ESP32 stays awake, everything on.' if on else
                     'Logging off: the ESP32 sleeps when its 5-minute window is over, until the module is reset.')
    if path == '/status' and method == 'GET':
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
        do_resume()                    # a pin reset may not clear a debug halt
        d.pulse_reset()
        release()
        reply(c, 200, 'module reset\n')
    elif path == '/off':
        if method != 'POST':
            return reply(c, 405, 'use POST\n')
        do_resume()
        if connlog.enabled():
            reply(c, 200, 'core resumed; logging is on, so everything stays on (switch logging off to close)\n')
            return False
        reply(c, 200, 'window closed, Wi-Fi off until the module is reset\n')
        return True
    elif path in ('/put', '/restart'):
        if method != 'POST':
            return reply(c, 405, 'use POST\n')
        if path == '/put':
            do_put(c, q, hdrs)
        else:
            reply(c, 200, 'restarting the ESP32, back in a few seconds\n')
            return 'restart'
    elif path == '/regs' and method == 'GET':
        do_regs(c)
    elif path in ('/halt', '/resume'):
        if method != 'POST':
            return reply(c, 405, 'use POST\n')
        if path == '/halt':
            do_halt(c)
        else:
            reply(c, 200, 'core running\n' if do_resume() else 'core was not halted\n')
    else:
        reply(c, 404, 'endpoints: GET /status, GET /read, GET /regs, POST /flash, '
                      'POST /halt, POST /resume, POST /reset, POST /off, '
                      'POST /put?file=, POST /restart\n')
    return False


def listener(port):
    l = socket.socket()
    l.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    l.bind(socket.getaddrinfo('0.0.0.0', port)[0][-1])
    l.listen(2)
    return l


def stations():
    """Devices connected to the access point; None if this build can't tell."""
    try:
        return len(network.WLAN(network.AP_IF).status('stations'))
    except Exception:
        return None


def core_halted():
    """Is the module's core stopped (debugger, breakpoint or /halt)? None if unknown.
    Reads one register over SWD; never touches nRESET."""
    try:
        s = d.SWD(d.CLK, d.DIO)
        d.init(s)
        sf.apw(s, sf.CSW, 0x23000012)
        v = sf.mem_rd(s, sf.DHCSR)
        return None if v is None else bool((v >> 17) & 1)
    except Exception:
        return None
    finally:
        for p in (d.CLK, d.DIO):
            Pin(p, Pin.IN, None)


def later(deadline, secs):
    t = time.ticks_add(time.ticks_ms(), secs * 1000)
    return t if time.ticks_diff(t, deadline) > 0 else deadline


def serve(key, boot_ms):
    global HALTED_AT
    deadline = time.ticks_add(boot_ms, WINDOW_S * 1000)
    seen = 0
    logged = checked = lonely = time.ticks_ms()
    halted = False
    srv = listener(80)
    dap = listener(cmsis_dap.PORT)
    poll = select.poll()
    poll.register(srv, select.POLLIN)
    poll.register(dap, select.POLLIN)
    was_api = True
    try:
        while True:
            on = connlog.enabled()
            api = on or time.ticks_diff(deadline, time.ticks_ms()) > 0
            if api != was_api:
                log('window open' if api else 'window closed')
                was_api = api
            if not api:
                break
            if HALTED_AT is not None and time.ticks_diff(time.ticks_ms(), HALTED_AT) > HALT_MAX_S * 1000:
                log('halted for %d s, resuming the core' % HALT_MAX_S)
                try:
                    do_resume()
                except Exception as e:
                    log('resume failed:', e)
            if time.ticks_diff(time.ticks_ms(), logged) >= 10000:
                logged = time.ticks_ms()
                if connlog.enabled():
                    connlog.tick()
            n = stations()
            if n and api:
                deadline = later(deadline, STATION_S)
            if time.ticks_diff(time.ticks_ms(), checked) >= 2000:
                # Debugging is active while the core is stopped: keep the window open.
                # Nobody on the access point for LONELY_S: nobody can be debugging, resume.
                checked = time.ticks_ms()
                h = core_halted()
                if h is not None and h != halted:
                    log('module core stopped: window stays open' if h else 'module core runs again')
                    halted = h
                if not halted or n:
                    lonely = checked
                if halted and time.ticks_diff(checked, lonely) >= LONELY_S * 1000:
                    log('core stopped with nobody connected for %d s: resuming' % LONELY_S)
                    try:
                        do_resume()
                    except Exception as e:
                        log('resume failed:', e)
                    halted = False
                    lonely = checked
                if halted and api:
                    deadline = later(deadline, STATION_S)
            if n is not None and n != seen:
                log('devices on the access point: %d' % n)
                seen = n
            ready = poll.poll(1000)
            if not ready:
                continue
            sock = ready[0][0]
            try:
                c, addr = sock.accept()
            except OSError:
                continue
            stop = False
            if sock is dap and not dap_allowed(addr[0]):
                log('debugger from', addr[0], 'refused: send the password over HTTP first')
                c.close()
                continue
            if sock is dap:
                # The window cannot end during the session (it runs here, the
                # countdown waits); afterwards it stays open at least EXTEND_S.
                log('CMSIS-DAP client connected')
                try:
                    n, secs = cmsis_dap.session(c)
                    log('CMSIS-DAP client gone: %d packets in %d s' % (n, secs))
                except Exception as e:
                    log('CMSIS-DAP failed:', e)
                finally:
                    c.close()
                    release()
            else:
                try:
                    # A browser opens spare connections it may never use: give the
                    # request line and headers 3 s, or the server would wait 30 s
                    # on an idle one while the page's next request waits behind it.
                    c.settimeout(3)
                    left = time.ticks_diff(deadline, time.ticks_ms()) // 1000
                    stop = handle(c, key, left, addr[0])
                except OSError as e:
                    log('connection dropped:', e)   # idle spare connection or client gone
                except Exception as e:
                    log('request failed:', e)
                    try:
                        reply(c, 500, 'error: %s\n' % e)
                    except Exception:
                        pass
                finally:
                    c.close()
                    release()
            if stop == 'restart':
                srv.close()
                dap.close()
                do_resume()
                time.sleep_ms(200)
                machine.reset()
            if stop:
                deadline = time.ticks_ms()      # /off: window closed now
                continue
            if api:
                deadline = later(deadline, EXTEND_S)
    finally:
        srv.close()
        dap.close()
        try:
            do_resume()                 # never leave the module stopped
        except Exception as e:
            log('resume failed:', e)


def sleep_until_reset():
    """Wi-Fi off, lines released, deep sleep until the module is reset."""
    for i in (network.STA_IF, network.AP_IF):
        try:
            network.WLAN(i).active(False)
        except Exception:
            pass
    release()
    log('Wi-Fi off, deep sleep until a module reset')
    time.sleep_ms(100)
    swd_sleep.sleep()


def main(woke=False):
    global WOKE
    release()
    boot = time.ticks_ms()
    WOKE = 'module reset' if woke else 'ESP32 power-up/reset (cause %d)' % machine.reset_cause()
    machine.RTC().memory(b'')
    if not woke and connlog.enabled():
        connlog.tick('start')
    log('started by', WOKE)
    try:
        log('access point', AP_SSID, 'ip', access_point())
        serve(KEY, boot)
    except Exception as e:
        log('server error:', e)
    sleep_until_reset()
