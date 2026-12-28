# Connection log of the module, kept by the ESP32 in its own flash and shown
# without the key at http://192.168.4.1/ (only reachable on 4Heat-swd).
# While logging is on (the default, switched on that page) the ESP32 stays
# awake and its access point stays on; the debug API keeps its own window.
#
# Every 10 s (each timer wake-up, and while the window is open) it reads over
# SWD, without stopping or resetting the module: the firmware's debug mailbox
# (loop counter, Wi-Fi state, IP, link check), the reset cause and the green
# and red LEDs (green = Home Assistant connected, red = no answer from the
# controller). A line is written when one of them changed, else every 10 min.
#
# Line: time;event;module;wifi;ip;ha;red;link reboots;armed;lost pings;reset cause;
#       restart reason (WLR_* of the firmware, 0 = none);slot (1 = BOOT0, 2 = BOOT1, 0 = unknown)
#   time   ESP32 seconds, continuous over deep sleep (not over a power cut)
#   event  start (ESP32 powered up), restart (module restarted), change, hb
#   module 2 = running, 1 = loop counter stands still, 0 = no firmware seen
import json, os, time
from machine import Pin
import dumplib as d
import samd_flash as sf

FILE, OLD = 'conn.log', 'conn.old'
CFG = 'conn.cfg'         # '0' = logging off; missing = on
MAX = 32 * 1024          # then the file becomes conn.old, the previous one goes
EVERY_S = 600
MB = 0x20007C00          # debug mailbox, see app/dbg.h
MB_MAGIC = 0x53414D57
RCAUSE = 0x40000438
GREEN = 0x42002444       # TCC1 CC0, see app/led.c
RED = 0x42002048         # TCC0 CC1

S = {'key': None, 'tick': None, 'at': 0}     # kept in RTC memory over deep sleep


def enabled():
    try:
        with open(CFG) as f:
            return f.read(1) != '0'
    except OSError:
        return True


def set_enabled(on):
    with open(CFG, 'w') as f:
        f.write('1' if on else '0')


def restore(blob):
    try:
        S.update(json.loads(blob))
    except Exception:
        pass


def blob():
    return json.dumps(S).encode()


def sample():
    """[running, wifi state, ip, ha, red, link word, reset cause, tick, reason word,
    slot word], or None."""
    try:
        s = d.SWD(d.CLK, d.DIO)
        d.init(s)
        sf.apw(s, sf.CSW, 0x23000012)
        rd = lambda a: sf.mem_rd(s, a) or 0
        if rd(MB) != MB_MAGIC:
            return [0, 0, 0, 0, 0, 0, rd(RCAUSE) & 0xFF, None, 0, 0]
        return [2, rd(MB + 4), rd(MB + 0x18), int(rd(GREEN) != 0), int(rd(RED) != 0),
                rd(MB + 0x94), rd(RCAUSE) & 0xFF, rd(MB + 8), rd(MB + 0x9C), rd(MB + 0xA0)]
    except Exception:
        return None
    finally:
        for p in (d.CLK, d.DIO):
            Pin(p, Pin.IN, None)


def ip_s(v):
    return '.'.join(str((v >> (8 * i)) & 255) for i in range(4))


def write(event, v):
    run, state, ip, ha, red, link, cause = v[:7]
    why, slot = (v + [0, 0])[8:10]
    why = why & 0xFF if why >> 16 == 0x5748 else 0            # set by firmware 1.12.2 and later
    slot = (slot & 1) + 1 if slot >> 16 == 0x534C else 0
    line = '%d;%s;%d;%d;%s;%d;%d;%d;%d;%d;%d;%d;%d\n' % (
        time.time(), event, run, state, ip_s(ip), ha, red, link >> 16, (link >> 15) & 1, link & 0x7FFF, cause, why, slot)
    try:
        if os.stat(FILE)[6] > MAX:
            try:
                os.remove(OLD)
            except OSError:
                pass
            os.rename(FILE, OLD)
    except OSError:
        pass
    with open(FILE, 'a') as f:
        f.write(line)
    S['at'] = time.time()


def tick(event=None):
    """Take one sample and write a line if needed. Returns (event, sample) or
    (None, None). Never raises."""
    try:
        v = sample()
        if v is None:
            return None, None
        t = v[7]
        if v[0] and t is not None and S['tick'] is not None:
            if t == S['tick']:
                v[0] = 1                                  # loop counter stands still
            elif t < S['tick'] and event is None:
                event = 'restart'
        S['tick'] = t
        key = v[:6]
        key[5] = (v[5] >> 15, v[5] & 0x7FFF != 0)        # link: reboots/armed, any lost ping
        key = json.loads(json.dumps(key))                 # same form as after restore()
        if event is None and key != S['key']:
            event = 'change'
        if event is None and time.time() - S['at'] >= EVERY_S:
            event = 'hb'
        S['key'] = key
        if event:
            write(event, v)
        return event, v
    except Exception as e:
        print('[connlog]', e)
        return None, None


def text(pw_default=False):
    """The log, oldest first, after a line: #now;ESP32 time;logging on;default password."""
    yield '#now;%d;%d;%d\n' % (time.time(), enabled(), pw_default)
    for name in (OLD, FILE):
        try:
            with open(name) as f:
                for line in f:
                    yield line
        except OSError:
            pass


PAGE = """<!doctype html><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'>
<title>4Heat connection log</title><style>
body{font-family:system-ui,Segoe UI,Roboto,sans-serif;max-width:1050px;margin:22px auto;padding:0 16px;color:#222}
h2,h3{color:#c0392b;margin:.2em 0}h3{margin-top:1.2em}label{font-size:13px;color:#666}a{color:#c0392b}
input,button{padding:9px;margin:5px 0;box-sizing:border-box;font-size:16px;border:1px solid #ccc;border-radius:7px}
input[type=checkbox]{width:auto;margin:3px 6px 3px 0;padding:0}
button{background:#c0392b;color:#fff;border:0;font-weight:600;cursor:pointer}
.narrow{max-width:430px}.narrow input,.narrow button{width:100%}
table{width:100%;border-collapse:collapse;font-size:13px}td,th{padding:3px 6px;border-bottom:1px solid #ddd;text-align:left;vertical-align:top}
th,td:first-child{white-space:nowrap}th{background:#fff;position:sticky;top:0}.bad{background:#fbeae8}.ok{color:#287a3e}.no{color:#c0392b;font-weight:600}
#s{margin:8px 0 14px}small,#m,#pm{color:#777;font-size:13px}
</style>
<h2>4Heat module: connection log</h2><p>Recorded by the ESP32 every 10 s, a line when something changed, else every 10 min.</p>
<p id=w class=no style='display:none'>The default password <b>4Heat</b> is still set: anyone near the module can read and change it over this access point. Set your own below.</p>
<div class=narrow><label>Password (for the switch below, status, flashing and debugging)</label><input type=password id=key placeholder=password autocomplete=current-password></div>
<p><label><input type=checkbox id=k> <b>Logging</b>: the ESP32 stays awake with Wi-Fi and SWD on (off: 5 min after a module reset, then it sleeps)</label> <span id=m></span></p>
<div id=s>loading...</div><label><input type=checkbox id=h> hide unchanged (every 10 min)</label>
<div style='overflow-x:auto'><table><thead><tr><th>Time<th>Event<th>Firmware<th>Wi-Fi<th>IP<th>Home Assistant<th>Controller<th>Link-check restarts<th>Lost pings<th>Reset cause<th>Restart reason<th>Runs in</tr></thead><tbody id=t></tbody></table></div>
<h3>Change password</h3><p><small>For status, flashing and debugging (<code>?key=</code>); the debugger port opens for 10 min for a device that used it.</small></p>
<form id=pf class=narrow><input type=password name=old placeholder='current password' autocomplete=current-password>
<input type=password name=new placeholder='new: 8-32 characters' autocomplete=new-password minlength=8 maxlength=32>
<input type=password id=p2 placeholder='repeat new' autocomplete=new-password><button>Save</button><span id=pm></span></form>
<script>
var W={0:'starting',1:'starting',2:'Wi-Fi on',3:'setup hotspot',4:'connecting',5:'connected'},L,N;
var R=['','router does not answer','Wi-Fi chip refuses commands','no IP for 5 min','no connection for 5 min','upload or settings','servers do not open','nothing from Home Assistant','firmware update to BOOT0','firmware update to BOOT1','settings'];
function cause(c){return ['power on','BOD','BOD','','reset button','watchdog','firmware restart'].filter((x,i)=>x&&c&1<<i).join(', ')||'-'}
function when(t){var d=new Date(Date.now()-(N-t)*1000);return t>N?'before the last ESP32 power-up':d.toLocaleString()}
function show(){var b=document.getElementById('t'),h=document.getElementById('h').checked;b.innerHTML='';
L.slice().reverse().forEach(r=>{if(h&&r[1]=='hb')return;var x=b.insertRow(),bad=r[2]!='2'||r[3]!='5'||r[5]!='1';if(bad)x.className='bad';
[when(+r[0]),{start:'ESP32 started',restart:'module restarted',change:'change',hb:'-'}[r[1]]||r[1],
r[2]=='2'?'runs':r[2]=='1'?'<span class=no>stands still</span>':'<span class=no>not found</span>',W[r[3]]||r[3],r[4],
r[5]=='1'?'<span class=ok>connected</span>':'<span class=no>not connected</span>',r[6]=='1'?'<span class=no>no answer / error</span>':'ok',
r[7],r[9],cause(+r[10]),r[1]=='restart'&&+r[11]?(R[+r[11]]||'code '+r[11]):'-',r[12]=='1'?'BOOT0':r[12]=='2'?'BOOT1':'-'].forEach(v=>x.insertCell().innerHTML=v)})}
fetch('/log.txt').then(r=>r.text()).then(x=>{var l=x.trim().split('\\n').map(y=>y.split(';'));N=+l.shift()[1];L=l.filter(r=>r.length>10);if(x.split('\\n')[0].split(';')[3]=='1')document.getElementById('w').style.display='';document.getElementById('k').checked=x.split('\\n')[0].split(';')[2]!='0';
var p=0,ha=0,rs=0,fr=0;for(var i=0;i<L.length;i++){var r=L[i],n=i+1<L.length?+L[i+1][0]:N,dt=n-r[0];if(dt>0&&dt<3600){p+=dt;if(r[5]=='1')ha+=dt}
if(r[1]=='restart')rs++;if(r[2]=='1')fr++}
document.getElementById('s').innerHTML=L.length?('Since '+when(+L[0][0])+': Home Assistant connected <b>'+(p?Math.round(100*ha/p):0)+' %</b> of the time, module restarts <b>'+rs+'</b>, firmware stood still <b>'+fr+'</b> times.'):'No entries yet.';show()});
document.getElementById('h').onchange=show;
document.getElementById('pf').onsubmit=e=>{e.preventDefault();var f=e.target,m=document.getElementById('pm');
if(f.new.value!=document.getElementById('p2').value){m.textContent='The two new passwords differ.';return}
if(!/^[\x21-\x7e]{8,32}$/.test(f.new.value)){m.textContent='8 to 32 letters, digits or symbols, no spaces.';return}
fetch('/password',{method:'POST',body:new URLSearchParams(new FormData(f))}).then(r=>r.text()).then(t=>{m.textContent=t;if(/^Saved/.test(t)){f.reset();document.getElementById('p2').value='';document.getElementById('w').style.display='none'}})};
document.getElementById('k').onchange=e=>{var k=e.target,v=k.checked;fetch('/logging?on='+(v?1:0)+'&key='+encodeURIComponent(document.getElementById('key').value),{method:'POST'}).then(r=>{if(!r.ok)k.checked=!v;return r.text()}).then(t=>document.getElementById('m').textContent=/key/.test(t)?'Wrong or missing password.':t)};
</script>"""
