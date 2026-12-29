#!/usr/bin/env python3
"""app/www/*.html -> app/pages.h: every page of the module (and app/www/home.svg, the icon
they share, without the head), gzip-compressed with
the page head (HEAD_S from app/portal.c) in front. The firmware sends them as
they are, with Content-Encoding: gzip (every browser takes it); live values come
from text lists the page's script loads (/status.txt, /page.txt, ...). Lines that are only a
comment (/* ... */) are left out. Run by build.sh."""
import gzip, os, re

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PAGES = tuple(('PAGE_' + f[:-5].upper(), f) for f in ('status.html', 'login.html', 'update.html', 'encryption.html', 'wifi.html',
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
hdr = b'HTTP/1.0 200 OK\r\nContent-Type:text/html;charset=utf-8\r\nContent-Encoding:gzip\r\nConnection:close\r\n\r\n'
out = ['/* Made by tools/mkpages.py from app/www: do not edit. */', '#ifndef PAGES_H', '#define PAGES_H']
for name, fn in PAGES:
    lines = open(os.path.join(ROOT, 'app', 'www', fn), encoding='utf-8').read().split('\n')
    html = head + '\n'.join(l for l in lines if not re.fullmatch(r'\s*/\*.*\*/\s*', l))
    z = hdr + gzip.compress(html.encode('utf-8'), 9, mtime=0) + b'\0'   # sizeof - 1 = length
    out.append('/* %s: %d bytes, %d gzip */' % (fn, len(html.encode()), len(z) - len(hdr) - 1))
    out.append('static const char %s[%d] = {' % (name, len(z)))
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
