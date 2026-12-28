"""Apply Vita branch decisions to the source (see tools/branch_audit.py).

Decisions live in vita/branch_decisions.txt, one per line:

    <path>            <mode>   <reason>        default for every undecided chain in the file
    <path>:<line>     <mode>   <reason>        one chain, by the line of its #if

<mode> is one of
    xbox   the Vita takes the branch the Xbox build takes
    ps2    the Vita takes the branch the PS2 build takes
    none   the Vita takes no branch
    keep   the Vita keeps the branch it takes today (marks it as deliberate)

Each chain is rewritten so the choice is explicit in the code, e.g.
    #ifdef TARGET_XBOX            ->  #if defined(TARGET_XBOX) || defined(TARGET_VITA)
    #ifndef TARGET_XBOX           ->  #if !defined(TARGET_XBOX) && !defined(TARGET_VITA)
'keep' adds a "// Vita: <reason>" comment to the chain's first line instead.
Every rewritten chain mentions TARGET_VITA, so the audit counts it as decided.
Line overrides use line numbers from before this run; files are edited
bottom-up so those stay valid. Run the audit again afterwards.

Usage: python tools/branch_apply.py [--dry-run]
"""
import os, re, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import branch_audit as A

ROOT = A.ROOT
DECISIONS = os.path.join(ROOT, 'vita', 'branch_decisions.txt')

def load_decisions():
    files, lines = {}, {}
    for raw in open(DECISIONS, encoding='utf-8'):
        raw = raw.split('#', 1)[0].rstrip() if raw.lstrip().startswith('#') else raw.rstrip()
        if not raw.strip(): continue
        parts = raw.split(None, 2)
        target, mode = parts[0], parts[1]
        reason = parts[2] if len(parts) > 2 else ''
        assert mode in ('xbox', 'ps2', 'none', 'keep'), raw
        if re.search(r':\d+$', target):
            p, n = target.rsplit(':', 1); lines[(p, int(n))] = (mode, reason)
        else:
            files[target] = (mode, reason)
    return files, lines

def add_vita(cond, take):
    """Condition rewritten so the Vita takes (take=True) or skips (False) this branch."""
    c = re.sub(r'\s*(//.*|/\*.*?\*/)\s*$', '', cond).strip()
    m = re.match(r'^!?\s*defined\s*\(?\s*(\w+)\s*\)?$', c)
    simple = m is not None
    if take:
        return ('%s || defined(TARGET_VITA)' if simple else '(%s) || defined(TARGET_VITA)') % c
    return ('%s && !defined(TARGET_VITA)' if simple else '(%s) && !defined(TARGET_VITA)') % c

def rewrite(path, chain, target, mode, reason, lines):
    """Edit 'lines' (list, 1-based via index-1) so the Vita takes branch 'target'."""
    if mode == 'keep':
        i = chain.line - 1
        lines[i] = lines[i].rstrip('\n') + '   // TARGET_VITA: %s\n' % (reason or 'keeps this branch')
        return
    for k, (ln, cond) in enumerate(chain.conds):
        i = ln - 1
        indent = re.match(r'^(\s*)', lines[i]).group(1)
        if cond == '1':                     # #else: taken by default when nothing before is
            continue
        if k == target:
            new = add_vita(cond, True)
        elif target == -1 or k < target or (target >= 0 and chain.conds[target][1] == '1'):
            new = add_vita(cond, False)
        else:
            continue                        # after the taken branch: never reached
        kw = 'if' if k == 0 else 'elif'
        tail = '   // TARGET_VITA: %s' % reason if (k == 0 and reason) else ''
        lines[i] = '%s#%s %s%s\n' % (indent, kw, new, tail)

def main():
    dry = '--dry-run' in sys.argv
    files, overrides = load_decisions()
    built = A.build_sources()
    touched, count = 0, {'xbox': 0, 'ps2': 0, 'none': 0, 'keep': 0}
    targets = set(files) | set(p for p, _ in overrides)
    for rel in sorted(targets):
        path = os.path.join(ROOT, rel)
        if not os.path.exists(path):
            print('missing:', rel); continue
        raw = open(path, 'rb').read().decode('latin-1')
        crlf = '\r\n' in raw
        lines = [l + '\n' for l in raw.replace('\r\n', '\n').split('\n')]
        lines[-1] = lines[-1][:-1]
        work = []
        for c in A.chains(path):
            if not any(A.PLATFORM_RE.search(cond) for _, cond in c.conds): continue
            if any('TARGET_VITA' in cond for _, cond in c.conds): continue
            x, v, p = A.taken(c, 'TARGET_XBOX'), A.taken(c, 'TARGET_VITA'), A.taken(c, 'TARGET_PS2')
            if (rel, c.line) in overrides:
                mode, reason = overrides[(rel, c.line)]
            elif rel in files:
                mode, reason = files[rel]
                if x is None or v is None or (mode == 'ps2' and p is None): continue
                # File default: chains where the Vita differs from the Xbox build, and for
                # 'ps2' also those where it differs from the PS2 build.
                if x == v and not (mode == 'ps2' and p != v): continue
            else:
                continue
            target = {'xbox': x, 'ps2': p, 'none': -1, 'keep': v}[mode]
            if target is None:
                print('unresolvable (depends on other macros): %s:%d' % (rel, c.line)); continue
            work.append((c, target, mode, reason))
        for c, target, mode, reason in sorted(work, key=lambda w: -w[0].line):
            rewrite(rel, c, target, mode, reason, lines); count[mode] += 1
        if work:
            touched += 1
            if not dry:
                out = ''.join(lines)
                if crlf: out = out.replace('\n', '\r\n')
                open(path, 'wb').write(out.encode('latin-1'))
    print('%s %d files: %s' % ('would edit' if dry else 'edited', touched, count))

if __name__ == '__main__':
    main()
