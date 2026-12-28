"""Rewrite backslashes to forward slashes inside #include "..." paths.

GCC (VitaSDK) treats '\' in an include path literally; MSVC accepts '/'.
Only the quoted path of #include lines changes; bytes and line endings are
otherwise preserved.

Usage: python -I tools/fix_include_slashes.py <repo root>
"""
import os
import re
import sys

INCLUDE = re.compile(rb'^(\s*#\s*include\s*")([^"\r\n]*)(")', re.M)
EXTS = ('.c', '.cpp', '.h', '.hpp', '.inl')


def fix(data):
    def repl(m):
        return m.group(1) + m.group(2).replace(b'\\', b'/') + m.group(3)
    return INCLUDE.sub(repl, data)


def main(root):
    files = lines = 0
    for dirpath, dirnames, filenames in os.walk(root):
        dirnames[:] = [d for d in dirnames if d not in ('.git', 'build')]
        for name in filenames:
            if not name.lower().endswith(EXTS):
                continue
            path = os.path.join(dirpath, name)
            with open(path, 'rb') as f:
                data = f.read()
            new = fix(data)
            if new != data:
                changed = sum(1 for a, b in zip(data.split(b'\n'), new.split(b'\n')) if a != b)
                with open(path, 'wb') as f:
                    f.write(new)
                files += 1
                lines += changed
    print(f'{files} files, {lines} include lines rewritten')


if __name__ == '__main__':
    main(sys.argv[1])
