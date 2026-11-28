"""addruse.py ADDR [ADDR...] [--gen src/gen] [--near 8]

Who uses an engine address?  Lists every recompiled instruction that reads,
writes or patches ADDR (hex), from the instruction comments of the generated
code (src/gen/<tag>/*.c: "/* 503e52: mov dword ptr [0x485070], eax */"),
grouped by function, with the kind of use:

  write   ADDR is the destination ("mov [ADDR], ...", "add [ADDR], ...")
  read    ADDR is a source operand
  imm     ADDR appears as an immediate (a pointer to it is taken)
  patched ADDR lies INSIDE an instruction (its immediate/displacement is
          rewritten at run time by self-modifying code - e.g. 506e9d inside
          "mov ebx, 0x186a0" at 506e9c)

--near N also lists accesses to ADDR-N .. ADDR+N (fields of the same table).
Run from the port folder.  Faster than grepping one address at a time; use it
to find every consumer before changing a derived value (Future Shock: the
camera rows scaled by 506e9d fed walls, objects AND lights).
"""
import argparse, glob, os, re, sys

INSN = re.compile(r'/\* ([0-9a-f]{6,8}): ([^*]*?) \*/')
FUNC = re.compile(r'^void (\w+?)_([0-9a-f]{6,8})\(void\)\s*$')
HEX = re.compile(r'0x([0-9a-f]+)')


def kind(asm, a):
    m, _, ops = asm.partition(' ')
    hits = [int(h, 16) for h in HEX.findall(ops)]
    if a not in hits:
        return None
    dst = ops.split(',')[0]
    if 'ptr [' in dst and a in [int(h, 16) for h in HEX.findall(dst)] and m not in ('cmp', 'test', 'push'):
        return 'write'
    if 'ptr [' in ops:
        for part in ops.split(','):
            if 'ptr [' in part and a in [int(h, 16) for h in HEX.findall(part)]:
                return 'read'
    return 'imm'


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('addr', nargs='+')
    ap.add_argument('--gen', default='src/gen')
    ap.add_argument('--near', type=int, default=0)
    a = ap.parse_args()
    files = sorted(glob.glob(os.path.join(a.gen, '*', '*.c')))
    if not files:
        sys.exit('no generated code in %s (run from the port folder)' % a.gen)
    insns = {}   # addr -> (asm, func)
    for f in files:
        func = None
        for line in open(f, errors='replace'):
            fm = FUNC.match(line)
            if fm:
                func = fm.group(2)
                continue
            for m in INSN.finditer(line):
                ia = int(m.group(1), 16)
                if ia not in insns:
                    insns[ia] = (m.group(2).strip(), func)
    starts = sorted(insns)
    for s in a.addr:
        target = int(s, 16)
        rng = range(target - a.near, target + a.near + 1)
        print('== %08x%s' % (target, ' (+-%d)' % a.near if a.near else ''))
        rows = []
        for ia in starts:
            asm, func = insns[ia]
            for t in rng:
                k = kind(asm, t)
                if k:
                    rows.append((func, ia, k, t, asm))
        # patched: the target lies inside an instruction (after its first byte)
        import bisect
        i = bisect.bisect_right(starts, target) - 1
        if i >= 0 and starts[i] < target and target - starts[i] < 12:
            nxt = starts[i + 1] if i + 1 < len(starts) else starts[i] + 15
            if target < nxt:
                rows.append((insns[starts[i]][1], starts[i], 'patched', target, insns[starts[i]][0]))
        if not rows:
            print('  no use found')
        last = None
        for func, ia, k, t, asm in sorted(rows, key=lambda r: (r[0] or '', r[1])):
            if func != last:
                print('  in %s:' % (func or '?'))
                last = func
            off = '' if t == target else ' [%+d]' % (t - target)
            print('    %08x  %-7s%s  %s' % (ia, k, off, asm))


if __name__ == '__main__':
    main()
