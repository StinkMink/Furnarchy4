#!/usr/bin/env python3
"""Removes DreamSeek (and, with --curses, the Curses mentions) from a staged source tree: python3 strip_optional.py <tree>."""
import re, sys, pathlib
root = pathlib.Path(sys.argv[1])
def edit(rel, fn):
    p = root / rel
    if p.exists():
        s = p.read_text(encoding="utf-8"); n = fn(s)
        p.write_text(n, encoding="utf-8")
def cmake_mod(s):
    s = re.sub(r'set\(FURN_SEEK ""\)\nif\(EXISTS[^\n]*dreamseek[^\n]*\n(?:[^\n]*\n)*?endif\(\)\n', '', s)
    return s.replace(' ${FURN_SEEK}', '')
def cmake_tests(s):
    s = re.sub(r'set\(FURN_TEST_SEEK ""\)\nif\(EXISTS[^\n]*\n[^\n]*\nendif\(\)\n', '', s)
    s = s.replace('add_executable(furn_tests ${FURN_TEST_SEEK}\n', 'add_executable(furn_tests\n')
    return re.sub(r'if\(EXISTS \$\{CMAKE_SOURCE_DIR\}/modules/dreamseek/seek_logic\.hpp\)\n[^\n]*\nendif\(\)\n', '', s)
edit('modules/CMakeLists.txt', cmake_mod)
edit('tests/CMakeLists.txt', cmake_tests)
def drop_lines(s): return ''.join(l for l in s.splitlines(True) if 'DreamSeek' not in l and '@dseek' not in l)
edit('README.md', lambda s: s.replace(' DreamSeek is optional: delete `modules/dreamseek` and the build skips it.', ''))
edit('README.md', drop_lines)
edit('data/package/README-SOURCE.md', lambda s: s.replace('screen (Curses) and DreamSeek are not', 'screen (Curses) is not'))
def proxy(s):
    s = re.sub(r'<!-- DREAMSEEK -->.*?<!-- /DREAMSEEK -->\n', '', s, flags=re.S)
    return drop_lines(s)
edit('data/package/README-PROXY.md', proxy)
