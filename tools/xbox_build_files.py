"""List the source files the Xbox OptDebug build of A51 compiles.

Reads Apps/GameApp/A51.sln, then each VS2003 .vcproj it references, and
keeps .c/.cpp files not marked ExcludedFromBuild for the Xbox configuration.
Usage: python tools/xbox_build_files.py [CONFIG]   (default OptDebug|Xbox)
Writes one repo-relative path per line to stdout, grouped by project.
"""
import os, re, sys
import xml.etree.ElementTree as ET

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CONFIG = sys.argv[1] if len(sys.argv) > 1 else 'OptDebug|Xbox'
SLN = os.path.join(ROOT, 'Apps', 'GameApp', 'A51.sln')

def projects():
    text = open(SLN, encoding='latin-1').read()
    for name, path in re.findall(r'Project\("[^"]*"\) = "([^"]*)", "([^"]*)"', text):
        yield name, os.path.normpath(os.path.join(os.path.dirname(SLN), path.replace('\\', '/')))

def files(vcproj):
    raw = open(vcproj, 'rb').read().decode('latin-1')
    raw = re.sub(r'<\?xml[^>]*\?>', '', raw)
    tree = ET.fromstring(raw)
    base = os.path.dirname(vcproj)
    for f in tree.iter('File'):
        rel = f.get('RelativePath', '')
        if not re.search(r'\.(c|cpp)$', rel, re.I):
            continue
        excluded = any(fc.get('Name') == CONFIG and fc.get('ExcludedFromBuild', '').upper() == 'TRUE'
                       for fc in f.findall('FileConfiguration'))
        if not excluded:
            p = os.path.normpath(os.path.join(base, rel.replace('\\', '/')))
            yield os.path.relpath(p, ROOT).replace('\\', '/')

out, total = [], 0
for name, path in projects():
    if not os.path.exists(path):
        out.append('# %s: MISSING %s' % (name, os.path.relpath(path, ROOT)))
        continue
    fl = sorted(set(files(path)))
    total += len(fl)
    out.append('# %s (%d files)' % (name, len(fl)))
    out.extend(fl)
print('\n'.join(out))
print('# total %d files' % total)
