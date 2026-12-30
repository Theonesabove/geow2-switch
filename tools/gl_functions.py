#!/usr/bin/env python3
"""Rewrites the GL function list in src/app/gl.h from the gl* calls in src/app/*.cpp."""
import glob, os, re

app = os.path.join(os.path.dirname(__file__), '..', 'src', 'app')
names = sorted(set(re.findall(r'\bgl[A-Z][A-Za-z0-9]+\b',
                              ''.join(open(f).read() for f in glob.glob(os.path.join(app, '*.cpp'))))))
path = os.path.join(app, 'gl.h')
s = open(path).read()
a = s.index('#define GEOW2_GL_FUNCTIONS(X) \\\n')
b = s.index('\n\n#define GEOW2_GL_DECLARE')
s = s[:a] + '#define GEOW2_GL_FUNCTIONS(X) \\\n' + ' \\\n'.join(f'  X({n})' for n in names) + s[b:]
a = s.index('#undef GEOW2_GL_DECLARE\n\n') + len('#undef GEOW2_GL_DECLARE\n\n')
b = s.index('\n\nnamespace geow2 {')
s = s[:a] + '\n'.join(f'#define {n} geow2_{n}' for n in names) + s[b:]
open(path, 'w').write(s)
print(len(names), 'GL functions')
