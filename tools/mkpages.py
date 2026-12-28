#!/usr/bin/env python3
"""Branch probe-scan: app/www/*.html -> app/probe_pages.h, gzip-compressed with
the module's page head (HEAD_S from app/portal.c) in front. The firmware sends
them as they are, with Content-Encoding: gzip (all browsers take it)."""
import gzip, os, re

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
src = open(os.path.join(ROOT, 'app', 'portal.c'), encoding='utf-8').read()
m = re.search(r'#define HEAD_S \\\n((?:\s*"(?:[^"\\]|\\.)*"\s*\\?\n)+)', src)
head = ''.join(re.findall(r'"((?:[^"\\]|\\.)*)"', m.group(1)))
head = head.encode().decode('unicode_escape').encode('latin1').decode('utf-8')
hdr = b'HTTP/1.0 200 OK\r\nContent-Type:text/html;charset=utf-8\r\nContent-Encoding:gzip\r\nConnection:close\r\n\r\n'
out = ['/* Made by tools/mkpages.py from app/www: do not edit. */',
       '#ifndef PROBE_PAGES_H', '#define PROBE_PAGES_H']
for name, fn in (('PAGE_PROBE', 'probe.html'), ('PAGE_SNIFF', 'sniff.html')):
    html = head + open(os.path.join(ROOT, 'app', 'www', fn), encoding='utf-8').read()
    z = hdr + gzip.compress(html.encode('utf-8'), 9, mtime=0) + b'\0'   # sizeof - 1 = length
    out.append('/* %s: %d bytes, %d gzip */' % (fn, len(html.encode()), len(z) - len(hdr) - 1))
    out.append('static const char %s[%d] = {' % (name, len(z)))
    for i in range(0, len(z), 20):
        out.append('\t' + ','.join('0x%02x' % b for b in z[i:i + 20]) + ',')
    out.append('};')
out.append('#endif')
open(os.path.join(ROOT, 'app', 'probe_pages.h'), 'w').write('\n'.join(out) + '\n')
