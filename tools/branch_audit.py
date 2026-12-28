"""Branch audit: where does the Vita build take a different #if branch than
the Xbox build?

For every #if/#ifdef/#ifndef ... #elif ... #else ... #endif chain in the game
and engine sources, works out which branch the Xbox OptDebug build takes
(TARGET_XBOX) and which the Vita build takes (TARGET_VITA), using only the
TARGET_* platform macros. Conditions that also depend on other macros are
resolved when the answer is the same for every value of those macros, and
reported as "unknown" otherwise.

A chain that mentions TARGET_VITA has been decided on purpose: it is listed as
"decided". The rest, where Xbox and Vita differ, are "undecided" and need a
look. The goal for R0 is zero undecided.

Usage:  python tools/branch_audit.py [--all] [--file SUBSTR]
  default   summary + undecided chains
  --all     also list decided chains
  --file    only files whose path contains SUBSTR
  --ref ps2 compare against the PS2 build instead of the Xbox build (input, prompts)

Always also reports the input gap: undecided chains whose PS2 branch reads the
pad (INPUT_PS2_*, input_IsPressed/WasPressed/GetValue/Feedback) and which the
Vita does not take. The Xbox comparison passes such a chain as "same" when the
Xbox skips it too (e.g. a bare #ifdef TARGET_PS2), but input follows the PS2
build on the Vita, so each needs a decision. Goal: zero.
"""
import os, re, sys, itertools

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DIRS = ['Apps/GameApp', 'Support', 'xCore/Entropy', 'xCore/Auxiliary', 'xCore/Parsing', 'xCore/x_files']
EXT = ('.cpp', '.hpp', '.inl', '.h', '.c')
# Files that only one other platform builds: their branches never run on the Vita.
SKIP = re.compile(r'(?i)(/xbox/|_xbox\.|xbox_|/ps2/|_ps2\.|ps2_|_gcn\.|gcn_|/pc/|_pc\.|pc_|/d3dengine/|'
                  r'dxtlibrary|/3rdparty/|/graveyard/|/backup/|editor|/compilers/|/tools/)')

PLATFORMS = ['TARGET_XBOX', 'TARGET_PS2', 'TARGET_PC', 'TARGET_GCN', 'TARGET_VITA', 'TARGET_LINUX']

# Build configuration shared by both builds: OptDebug (x_target.hpp, CONFIG_OPTDEBUG).
CONFIG = {'CONFIG_OPTDEBUG': 1, 'TARGET_DEV': 1, 'X_ASSERT': 1, 'X_OPTIMIZED': 1, 'X_DEBUG_MSG': 1,
          'X_LOGGING': 1, 'X_DEBUG': 1, 'VALID_CONFIG': 1, 'X_MEM_DEBUG': 1,
          'CONFIG_DEBUG': 0, 'CONFIG_RETAIL': 0, 'CONFIG_QA': 0, 'CONFIG_PROFILE': 0, 'CONFIG_VIEWER': 0,
          'X_RETAIL': 0, 'X_QA': 0, 'X_EDITOR': 0, 'TARGET_DVD': 0, 'X_ASSERT_LITE': 0,
          'VENDOR_SN': 0, 'VENDOR_MW': 0, '_DEBUG': 0, 'TARGET_CLIENT': 0, 'TARGET_PS2_DEV': 0,
          'TARGET_PS2_CLIENT': 0, 'TARGET_PS2_DVD': 0, 'TARGET_GCN_DEV': 0, 'TARGET_GCN_DVD': 0,
          'USE_OWNER_STACK': 1, 'USE_VU0': 0, 'CONFIG_IS_DEMO': 0, 'ENABLE_NETFS': 0, 'ENABLE_DEBUG_MENU': 1,
          'TARGET_EDITOR': 0, 'bwatson': 0, 'bhapgood': 0, 'MACOS': 0, 'TARGET_OS_MAC': 0}
# Defined by the compiler: MSVC (Xbox) defines _WIN32, GCC for the Vita does not.
COMPILER = {'TARGET_XBOX': {'_WIN32': 1, '_MSC_VER': 1310, '__GNUC__': 0},
            'TARGET_VITA': {'_WIN32': 0, '_MSC_VER': 0, '__GNUC__': 15}}

def env(platform):
    e = {p: (1 if p == platform else 0) for p in PLATFORMS}
    e.update(CONFIG)
    e.update(COMPILER.get(platform, {}))
    return e

PLATFORM_RE = re.compile(r'\b(TARGET_(XBOX|PS2|PC|GCN|VITA|LINUX)|_WIN32|_MSC_VER)\b')

TOKEN = re.compile(r'\s*(defined|\|\||&&|!=|==|>=|<=|[()!<>]|\w+|.)')

def evaluate(expr, known):
    """Tri-state value of a #if expression: 1, 0, or None (depends on unknowns)."""
    expr = re.sub(r'//.*|/\*.*?\*/', '', expr)
    toks = [t for t in TOKEN.findall(expr) if t.strip()]
    out, unknowns, i = [], [], 0
    while i < len(toks):
        t = toks[i]
        if t == 'defined':
            if i + 1 < len(toks) and toks[i + 1] == '(':
                name = toks[i + 2]; i += 4
            else:
                name = toks[i + 1]; i += 2
            if name in known:
                out.append(str(known[name]))
            else:
                v = '__u%d' % len(unknowns); unknowns.append(v); out.append(v)
            continue
        if t == '&&': out.append(' and ')
        elif t == '||': out.append(' or ')
        elif t == '!': out.append(' not ')
        elif re.match(r'^\d+[uUlL]*$', t): out.append(re.sub(r'[uUlL]+$', '', t))
        elif re.match(r'^\w+$', t):
            if t in known: out.append(str(known[t]))
            else:
                v = '__u%d' % len(unknowns); unknowns.append(v); out.append(v)
        else: out.append(t)
        i += 1
    code = ''.join(out)
    results = set()
    for combo in itertools.product((0, 1), repeat=min(len(unknowns), 8)):
        ns = dict(zip(unknowns, combo))
        for u in unknowns[8:]: ns[u] = 0
        try: results.add(bool(eval(code, {'__builtins__': {}}, ns)))
        except Exception: return None
        if len(results) > 1: return None
    return int(results.pop()) if results else None

class Chain:
    def __init__(self, path, line):
        self.path, self.line, self.conds, self.text = path, line, [], []

def chains(path):
    lines = open(path, encoding='latin-1').read().replace('\r', '').split('\n')
    stack, done, buf = [], [], ''
    for n, raw in enumerate(lines, 1):
        s = buf + raw
        if s.endswith('\\'):
            buf = s[:-1]; continue
        buf = ''
        m = re.match(r'^\s*#\s*(if|ifdef|ifndef|elif|else|endif)\b(.*)', s)
        if not m: continue
        kw, rest = m.group(1), m.group(2).strip()
        if kw in ('if', 'ifdef', 'ifndef'):
            c = Chain(path, n)
            # #ifdef/#ifndef: keep the rest of the line (a TARGET_VITA marker comment)
            name, _, tail = rest.partition(' ')
            cond = rest if kw == 'if' else (('defined(%s) ' if kw == 'ifdef' else '!defined(%s) ') % name + tail).strip()
            c.conds.append((n, cond)); stack.append(c)
        elif kw == 'elif' and stack: stack[-1].conds.append((n, rest))
        elif kw == 'else' and stack: stack[-1].conds.append((n, '1'))
        elif kw == 'endif' and stack: done.append(stack.pop())
    return done

def taken(chain, platform):
    """Index of the branch taken, -1 for none, None if it depends on other macros."""
    for i, (_, cond) in enumerate(chain.conds):
        v = evaluate(cond, env(platform))
        if v is None: return None
        if v: return i
    return -1

def build_sources():
    """.c/.cpp files of the Xbox build (vita/xbox_build_files.txt); headers are always scanned."""
    p = os.path.join(ROOT, 'vita', 'xbox_build_files.txt')
    # Lower-cased: the Xbox project spells some folders differently from the repo (Support/Ui vs Support/UI).
    return set(l.strip().lower() for l in open(p, encoding='latin-1') if l.strip() and not l.startswith('#'))

def main():
    built = build_sources()
    # Reference build to compare against: Xbox (default) or PS2 (input/prompt files).
    ref = 'TARGET_PS2' if ('--ref' in sys.argv and sys.argv[sys.argv.index('--ref') + 1] == 'ps2') else 'TARGET_XBOX'
    show_all = '--all' in sys.argv
    filt = sys.argv[sys.argv.index('--file') + 1] if '--file' in sys.argv else None
    stats = {'same': 0, 'decided': 0, 'undecided': 0, 'unknown': 0}
    undecided, decided = [], []
    for d in DIRS:
        for dp, _, fs in os.walk(os.path.join(ROOT, d)):
            for f in fs:
                if not f.lower().endswith(EXT): continue
                p = os.path.join(dp, f)
                rel = os.path.relpath(p, ROOT).replace('\\', '/')
                if SKIP.search('/' + rel.lower()) or (filt and filt.lower() not in rel.lower()): continue
                if rel.lower().endswith(('.c', '.cpp')) and rel.lower() not in built: continue
                for c in chains(p):
                    if not any(PLATFORM_RE.search(cond) for _, cond in c.conds): continue
                    x, v = taken(c, ref), taken(c, 'TARGET_VITA')
                    mentions_vita = any('TARGET_VITA' in cond for _, cond in c.conds)
                    if x is None or v is None: stats['unknown'] += 1; continue
                    if mentions_vita: stats['decided'] += 1; decided.append((rel, c, x, v)); continue
                    if x == v: stats['same'] += 1; continue
                    stats['undecided'] += 1; undecided.append((rel, c, x, v))
    def br(c, i): return 'none' if i < 0 else ('#else' if c.conds[i][1] == '1' else c.conds[i][1][:60])
    print('chains on platform macros: same %(same)d, decided %(decided)d, undecided %(undecided)d, '
          'unknown %(unknown)d' % stats)
    by_file = {}
    for rel, c, x, v in undecided: by_file.setdefault(rel, []).append((c, x, v))
    print('undecided by file (%d files):' % len(by_file))
    for rel in sorted(by_file, key=lambda r: -len(by_file[r])):
        print('  %4d  %s' % (len(by_file[rel]), rel))
    show = '--show' in sys.argv
    if filt or show_all:
        for rel, c, x, v in undecided:
            print('UNDECIDED %s:%d  %s: %s | vita: %s' % (rel, c.line, ref[7:].lower(), br(c, x), br(c, v)))
            if show:
                # Body of the Xbox branch (or of the Vita's when Xbox takes none), first lines.
                k = x if x >= 0 else v
                src = open(os.path.join(ROOT, rel), encoding='latin-1').read().replace('\r', '').split('\n')
                start = c.conds[k][0]
                end = c.conds[k + 1][0] - 1 if k + 1 < len(c.conds) else start + 8
                for ln in range(start, min(end, start + 8, len(src))):
                    print('        %5d| %s' % (ln + 1, src[ln][:110]))
    if show_all:
        for rel, c, x, v in decided:
            print('decided   %s:%d  vita: %s' % (rel, c.line, br(c, v)))

INPUT_RE = re.compile(r'INPUT_PS2_|input_(IsPressed|WasPressed|GetValue|Feedback)')

def branch_body(src, chain, k):
    """Source lines of branch k of a chain (up to the next #elif/#else, or the matching #endif)."""
    start = chain.conds[k][0]
    if k + 1 < len(chain.conds):
        return src[start:chain.conds[k + 1][0] - 1]
    depth, end = 0, start
    while end < len(src):
        t = src[end].strip()
        if re.match(r'#\s*if', t): depth += 1
        elif re.match(r'#\s*endif', t):
            if depth == 0: break
            depth -= 1
        end += 1
    return src[start:end]

def input_gap():
    built, gaps = build_sources(), []
    for d in DIRS:
        for dp, _, fs in os.walk(os.path.join(ROOT, d)):
            for f in fs:
                if not f.lower().endswith(EXT): continue
                p = os.path.join(dp, f)
                rel = os.path.relpath(p, ROOT).replace('\\', '/')
                if SKIP.search('/' + rel.lower()): continue
                if rel.lower().endswith(('.c', '.cpp')) and rel.lower() not in built: continue
                src = None
                for c in chains(p):
                    if not any(PLATFORM_RE.search(cond) for _, cond in c.conds): continue
                    if any('TARGET_VITA' in cond for _, cond in c.conds): continue
                    ps, v = taken(c, 'TARGET_PS2'), taken(c, 'TARGET_VITA')
                    if ps is None or v is None or ps < 0 or ps == v: continue
                    if src is None: src = open(p, encoding='latin-1').read().replace('\r', '').split('\n')
                    if INPUT_RE.search('\n'.join(branch_body(src, c, ps))):
                        gaps.append('INPUT GAP %s:%d  ps2: %s | vita: %s' % (rel, c.line, c.conds[ps][1][:50],
                                    'none' if v < 0 else c.conds[v][1][:50]))
    print('input gap (PS2 branch reads the pad, the Vita skips it, undecided): %d' % len(gaps))
    for g in gaps: print(g)

if __name__ == '__main__':
    main()
    input_gap()
