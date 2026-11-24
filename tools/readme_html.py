#!/usr/bin/env python3
"""Turns README-PROXY.md into one self-contained, nicely formatted README-PROXY.html.
   usage: readme_html.py <in.md> <out.html> <with_curses 0|1> <with_dreamseek 0|1>"""
import re, sys, html
import markdown

CSS = """
:root{--bg:#fbf9fb;--fg:#25141c;--dim:#6b5762;--line:#e0d6dd;--code:#f1ebf0;--acc:#b0171f;color-scheme:light dark}
@media (prefers-color-scheme:dark){:root{--bg:#150b10;--fg:#f3e8ec;--dim:#b99ba6;--line:#43232f;--code:#26141d;--acc:#ff6b7c}}
*{box-sizing:border-box}
body{margin:0;background:var(--bg);color:var(--fg);font:16px/1.65 system-ui,-apple-system,"Segoe UI",Roboto,sans-serif}
main{max-width:56rem;margin:0 auto;padding:32px 20px 80px}
h1{font-size:2rem;line-height:1.2;margin:.2em 0 .6em}
h2{font-size:1.5rem;margin:2.2em 0 .6em;padding-bottom:.25em;border-bottom:2px solid var(--line)}
h3{font-size:1.2rem;margin:1.8em 0 .5em}
h2,h3{scroll-margin-top:12px}
a{color:var(--acc)}
p,li{max-width:70ch}
code{font:.88em ui-monospace,Consolas,"Cascadia Mono",monospace;background:var(--code);border:1px solid var(--line);border-radius:5px;padding:.05em .35em}
pre{background:var(--code);border:1px solid var(--line);border-radius:10px;padding:12px 14px;overflow:auto}
pre code{background:none;border:0;padding:0}
table{border-collapse:collapse;width:100%;margin:1em 0;font-size:.95rem;display:block;overflow-x:auto}
th,td{border:1px solid var(--line);padding:7px 10px;text-align:left;vertical-align:top}
th{background:var(--code)}
td:first-child code{white-space:nowrap}
tr:nth-child(even) td{background:color-mix(in srgb,var(--code) 45%,transparent)}
blockquote{margin:1em 0;padding:.6em 1em;border-left:4px solid var(--acc);background:var(--code);border-radius:0 10px 10px 0}
blockquote p{margin:.3em 0}
hr{border:0;border-top:1px solid var(--line);margin:2.4em 0}
.toc{background:var(--code);border:1px solid var(--line);border-radius:12px;padding:6px 18px}
"""

def strip(t, curses, dseek):
    if not curses:
        t = re.sub(r'<!-- CURSES -->.*?<!-- /CURSES -->', '', t, flags=re.S)
        t = '\n'.join(l for l in t.split('\n') if '@curses' not in l and 'curses.exe' not in l).replace(', Curses)', ')')
    if not dseek:
        t = re.sub(r'<!-- DREAMSEEK -->.*?<!-- /DREAMSEEK -->', '', t, flags=re.S)
        t = '\n'.join(l for l in t.split('\n') if 'DreamSeek' not in l and '@dseek' not in l)
    return re.sub(r'<!-- /?(CURSES|DREAMSEEK) -->\n?', '', t)

def convert(text):
    md = markdown.Markdown(extensions=['tables', 'fenced_code', 'toc', 'sane_lists'], extension_configs={'toc': {'permalink': False}})
    body = md.convert(text)
    m = re.search(r'<h1[^>]*>(.*?)</h1>', body, re.S)
    title = html.unescape(re.sub(r'<[^>]+>', '', m.group(1))) if m else 'Furnarchy 4'
    return ('<!doctype html><html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">'
            '<title>%s</title><style>%s</style></head><body><main>%s</main></body></html>\n' % (html.escape(title), CSS, body))

if __name__ == '__main__':
    src, out, c, d = sys.argv[1], sys.argv[2], sys.argv[3] == '1', sys.argv[4] == '1'
    open(out, 'w', encoding='utf8').write(convert(strip(open(src, encoding='utf8').read(), c, d)))
