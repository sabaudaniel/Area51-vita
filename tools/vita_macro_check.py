# vita_macro_check.py <dump dir> <repo root>
# Input: build/vita_macros/*.dm from vita/scripts/wsl_macro_dump.sh (gcc -E -dM per game file).
# (a) macros with different values in different files; (b) numeric macros where the
# Vita value is the PS2 branch's value and not the Xbox branch's value.
import glob, re, os, sys, collections
ROOT = sys.argv[2]
vals = collections.defaultdict(lambda: collections.defaultdict(list))
for f in glob.glob(os.path.join(sys.argv[1], '*.dm')):
    lines = open(f, encoding='latin-1').read().split('\n')
    src = re.split('(?i)area51-vita/', lines[0][5:])[-1]
    for l in lines[1:]:
        m = re.match(r'#define (\w+)(?:\(.*?\))? ?(.*)$', l)
        if m and not m.group(1).startswith('__'):
            vals[m.group(1)][m.group(2).strip()].append(src)

print('== (a) same macro, different values between files')
for name, v in sorted(vals.items()):
    if len(v) > 1:
        print('%s:' % name)
        for val, srcs in v.items():
            print('   %-30s in %d files, e.g. %s' % (val[:30], len(srcs), srcs[0]))

# source definitions per branch: track each #if chain's branch conditions
POS_X = re.compile(r'(?<!!)\s*defined\s*\(?\s*TARGET_XBOX|#\s*ifdef\s+TARGET_XBOX')
POS_P = re.compile(r'(?<!!)\s*defined\s*\(?\s*TARGET_PS2|#\s*ifdef\s+TARGET_PS2')
def kind(conds):
    # conds: list of branch conditions so far in this chain; last one is current
    cur = conds[-1].split('//')[0]
    if cur.startswith('#else') or re.match(r'#\s*else', cur):
        prev = ' '.join(c.split('//')[0] for c in conds[:-1])
        x, p = bool(POS_X.search(prev)), bool(POS_P.search(prev))
        if p and not x: return 'xbox'
        if x and not p: return 'ps2'
        return None
    x, p = bool(POS_X.search(cur)), bool(POS_P.search(cur))
    if x and not p: return 'xbox'
    if p and not x: return 'ps2'
    return None
defs = collections.defaultdict(lambda: {'xbox': set(), 'ps2': set()})
for dp, _, fs in os.walk(ROOT):
    if '/build' in dp.replace('\\', '/') or '.git' in dp: continue
    for fn in fs:
        if not fn.endswith(('.hpp', '.h', '.cpp', '.inl')): continue
        stack = []
        for l in open(os.path.join(dp, fn), encoding='latin-1'):
            t = l.strip()
            if re.match(r'#\s*if', t): stack.append([t])
            elif re.match(r'#\s*(elif|else)', t) and stack: stack[-1].append(t)
            elif re.match(r'#\s*endif', t) and stack: stack.pop()
            m = re.match(r'#\s*define\s+(\w+)\s+\(?(-?\d+)\)?\s*(?://.*)?$', t)
            if m and stack:
                k = kind(stack[-1])
                if k: defs[m.group(1)][k].add(m.group(2))

print('\n== (b) Vita value = PS2 value, differs from Xbox value')
for name, d in sorted(defs.items()):
    if not d['xbox'] or not d['ps2'] or name not in vals: continue
    for val in vals[name]:
        if val in d['ps2'] and val not in d['xbox']:
            print('%-32s Vita %s, PS2 %s, Xbox %s' % (name, val, sorted(d['ps2']), sorted(d['xbox'])))

