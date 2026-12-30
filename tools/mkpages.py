#!/usr/bin/env python3
"""app/www/*.html -> app/pages.h: all pages of the module in one bundle, FILE_UI
(/ui.txt): the page head (HEAD_S from app/portal.c) once, then each page by name,
gzip-compressed together (about 8 KB less than one gzip per page). A page request
gets a small loader (UI_LOADER_* in app/portal.c) that fetches the bundle, which
the browser keeps, and shows the named page. app/www/home.svg is sent on its own.
Live values come from text lists the page's script loads (/status.txt, /page.txt,
...). Lines that are only a comment (/* ... */) are left out. Run by build.sh."""
import gzip, hashlib, os, re

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PAGES = tuple((f[:-5], f) for f in ('status.html', 'login.html', 'update.html', 'encryption.html', 'wifi.html',
              'setup.html', 'saved.html', 'rescan.html', 'datapoints.html', 'probe.html', 'sniff.html'))


def c_unescape(t):
    def one(m):
        e = m.group(1)
        if e[0] in 'ux':
            return chr(int(e[1:], 16))
        return {'n': '\n', 'r': '\r', 't': '\t', '\\': '\\', '"': '"', "'": "'"}[e]
    return re.sub(r'\\(u[0-9a-fA-F]{4}|x[0-9a-fA-F]{1,2}|[nrt\\"\'])', one, t)


src = open(os.path.join(ROOT, 'app', 'portal.c'), encoding='utf-8').read()
m = re.search(r'#define HEAD_S \\\n((?:\s*"(?:[^"\\]|\\.)*"\s*\\?\n)+)', src)
head = c_unescape(''.join(re.findall(r'"((?:[^"\\]|\\.)*)"', m.group(1))))
# All pages in one bundle, gzip-compressed together: the page head once, then
# name NUL page NUL name NUL page ...  The module answers a page with a small
# loader (UI_LOADER in app/portal.c) that fetches /ui.txt (cached by the browser
# for good: the name carries a hash of the content) and shows the named page.
parts = [head]
for name, fn in PAGES:
    lines = open(os.path.join(ROOT, 'app', 'www', fn), encoding='utf-8').read().split('\n')
    parts += [name, '\n'.join(l for l in lines if not re.fullmatch(r'\s*/\*.*\*/\s*', l))]
ui = '\0'.join(parts).encode('utf-8')
uh = b'HTTP/1.0 200 OK\r\nContent-Type:text/plain;charset=utf-8\r\nContent-Encoding:gzip\r\nCache-Control:max-age=31536000\r\nConnection:close\r\n\r\n'
z = uh + gzip.compress(ui, 9, mtime=0) + b'\0'   # sizeof - 1 = length
out = ['/* Made by tools/mkpages.py from app/www: do not edit. */', '#ifndef PAGES_H', '#define PAGES_H',
       '#define UI_VER "%s"   /* hash of the bundle: a new one is fetched after an update */' % hashlib.sha1(ui).hexdigest()[:8],
       '/* ui.txt: %d bytes, %d gzip */' % (len(ui), len(z) - len(uh) - 1),
       'static const char FILE_UI[%d] = {' % len(z)]
for i in range(0, len(z), 20):
    out.append('\t' + ','.join('0x%02x' % b for b in z[i:i + 20]) + ',')
out.append('};')
# files without the page head, sent gzip-compressed like the pages; the browser keeps them a day
for name, fn, ty in (('FILE_HOME_SVG', 'home.svg', 'image/svg+xml'),):
    raw = open(os.path.join(ROOT, 'app', 'www', fn), 'rb').read().strip()
    fh = ('HTTP/1.0 200 OK\r\nContent-Type:%s\r\nContent-Encoding:gzip\r\nCache-Control:max-age=86400\r\nConnection:close\r\n\r\n' % ty).encode()
    z = fh + gzip.compress(raw, 9, mtime=0) + b'\0'
    out.append('/* %s: %d bytes, %d gzip */' % (fn, len(raw), len(z) - len(fh) - 1))
    out.append('static const char %s[%d] = {' % (name, len(z)))
    for i in range(0, len(z), 20):
        out.append('\t' + ','.join('0x%02x' % b for b in z[i:i + 20]) + ',')
    out.append('};')
out.append('#endif')
open(os.path.join(ROOT, 'app', 'pages.h'), 'w').write('\n'.join(out) + '\n')
