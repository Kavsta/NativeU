#!/usr/bin/env python3
"""Static hot-path metric for recompiled shards (pinregs 2026-12-22).
usage: pinned_walk.py <objdump .s> <shard .cpp> [--suffix _p] [--dump NAME] [--cats]
(.s = llvm-objdump -d -r --no-show-raw-insn of the shard object; --suffix _p for
--pinned-args shards; --cats adds a per-block instruction-category line.)
For every block function: the cheapest path (in A64 instructions) from its entry
to a tail call into another block (the chained edge), or to ret when the block
has no static successor. A call on the path costs 1000, so slow paths (memory
misses, patch search, faults) are only taken when nothing else reaches the exit.
The test of GuestMemory::flat_base_ (ldr xR,[xM,#0x80]; cbz xR) is forced to the
arena side, because Yoshi runs on the arena (flat_base_ == null).
Compile the shard with blocks marked noinline so a block is not merged with its
successors (guest instructions per walk = the block's own count)."""
import re, sys, json
args = [a for a in sys.argv[1:] if a != '--cats']
suffix = ''
dump = None
if '--suffix' in args:
    i = args.index('--suffix'); suffix = args[i+1]; del args[i:i+2]
prefix = '_'
if '--prefix' in args:
    i = args.index('--prefix'); prefix = args[i+1]; del args[i:i+2]
if '--dump' in args:
    i = args.index('--dump'); dump = args[i+1]; del args[i:i+2]
asm, src = args
counts = {}
for m in re.finditer(r'register_native\(0x([0-9A-F]{8}), (\d+),', open(src).read()):
    counts[prefix + 'recomp_' + m.group(1) + suffix] = int(m.group(2))
funcs = {}; cur = None
for line in open(asm):
    m = re.match(r'^[0-9a-f]+ <([^>]+)>:', line)
    if m:
        cur = m.group(1); funcs[cur] = []; continue
    m = re.match(r'^\s*([0-9a-f]+):\s+(\S+)\s*(.*)$', line)
    if m and cur is not None:
        funcs[cur].append((int(m.group(1), 16), m.group(2), m.group(3).split(';')[0].strip()))
COND = ('b.', 'cbz', 'cbnz', 'tbz', 'tbnz')
import heapq
CALL = 1000  # a call on the path is a slow path: avoid it whenever another way exists
tot = dict(a64=0, guest=0, blocks=0, calls=0, ctxld=0, ctxst=0, frame=0, incomplete=0, text=0, chained=0)
per = []
cats = {}
ctx = 'x19' if not suffix else 'x20'
for name, n in counts.items():
    ins = funcs.get(name)
    if not ins: continue
    tot['text'] += len(ins)
    index = {a: i for i, (a, _, _) in enumerate(ins)}
    # successors
    succ = [[] for _ in ins]; kind = [None] * len(ins)
    for i, (a, op, rest) in enumerate(ins):
        tm = re.search(r'0x([0-9a-f]+) <([^>+]+)', rest)
        local = tm and tm.group(2) == name and int(tm.group(1), 16) in index and int(tm.group(1), 16) != a
        if op in ('ret', 'br', 'brk'): kind[i] = 'ret' if op != 'brk' else 'dead'; continue
        if op == 'b':
            if local: succ[i].append(index[int(tm.group(1), 16)])
            else:
                # another block of this shard, or an unresolved relocation
                # (objdump shows the branch's own address): a block elsewhere
                kind[i] = 'tail' if tm and (tm.group(2).startswith(prefix + 'recomp_') or
                                            int(tm.group(1), 16) == a) else 'dead'
            continue
        if op.startswith(COND):
            reg = rest.split(',')[0].strip()
            prev = ins[i-1] if i else None
            flat = prev and prev[1] == 'ldr' and re.match(reg.replace('w','x') + r', \[x\d+, #0x80\]', prev[2])
            if flat and op == 'cbz':
                if local: succ[i].append(index[int(tm.group(1), 16)])
                continue
            if flat and op == 'cbnz':
                succ[i].append(i + 1); continue
            if local: succ[i].append(index[int(tm.group(1), 16)])
        if i + 1 < len(ins): succ[i].append(i + 1)
    def cost(i): return 1 + (CALL if ins[i][1] in ('bl', 'blr') else 0)
    dist = {0: cost(0)}; back = {}; heap = [(cost(0), 0)]
    while heap:
        d, i = heapq.heappop(heap)
        if d > dist.get(i, 1e18): continue
        for j in succ[i]:
            nd = d + cost(j)
            if nd < dist.get(j, 1e18):
                dist[j] = nd; back[j] = i; heapq.heappush(heap, (nd, j))
    tails = [i for i in dist if kind[i] == 'tail']
    rets = [i for i in dist if kind[i] == 'ret']
    goal = min(tails, key=dist.get) if tails else (min(rets, key=dist.get) if rets else None)
    if goal is None: tot['incomplete'] += 1; continue
    path = [goal]
    while path[-1] in back: path.append(back[path[-1]])
    path.reverse()
    calls = ld = st = fr = 0
    for i in path:
        a, op, rest = ins[i]
        if dump == name: print(f'{a:6x} {op} {rest}')
        if op in ('bl', 'blr'): calls += 1
        mm = re.search(r'\[' + ctx + r'(?:, #0x([0-9a-f]+))?\]', rest)
        if mm:
            off = int(mm.group(1) or '0', 16); kind_ = 'ld' if op.startswith('ld') else 'st'
            reg = 'gpr' if off < 0x80 else 'fpr' if off < 0x280 else 'cr' if off < 0x288 else 'xer' if off == 0x288 else 'lr' if off == 0x28c else 'ctr' if off == 0x290 else 'pc' if off == 0x294 else 'count/end/exec' if 0x2a8 <= off <= 0x2b8 else 'other'
            cats[kind_ + ' ' + reg] = cats.get(kind_ + ' ' + reg, 0) + 1
        elif op == 'rev' or op == 'rev16': cats['rev'] = cats.get('rev', 0) + 1
        elif op == 'lsr' and rest.endswith('#12'): cats['mem access (lsr #12)'] = cats.get('mem access (lsr #12)', 0) + 1
        elif op in ('mov', 'movk') and '#0x' in rest and re.match(r'w\d+, #0x[0-9a-f]{3,}', rest): cats['const mov/movk'] = cats.get('const mov/movk', 0) + 1
        elif op in ('csel', 'cset', 'bfxil', 'csinc', 'ccmp'): cats['csel/cset/bfxil'] = cats.get('csel/cset/bfxil', 0) + 1
        if op in ('stp', 'ldp', 'str', 'ldr', 'stur', 'ldur') and re.search(r'\[(sp|x29)[,\]]', rest): fr += 1
        elif (op in ('sub', 'add') and rest.startswith('sp, sp')) or (op in ('add', 'mov') and rest.startswith('x29, sp')): fr += 1
        if re.search(r'\[' + ctx + r'[,\]]', rest):
            if op.startswith('ld'): ld += 1
            elif op.startswith('st'): st += 1
    tot['a64'] += len(path); tot['guest'] += n; tot['blocks'] += 1; tot['calls'] += calls
    tot['ctxld'] += ld; tot['ctxst'] += st; tot['frame'] += fr; tot['chained'] += 1 if tails else 0
    per.append((name, n, len(path), bool(tails)))
if dump is None:
    b = tot['blocks']
    print(f"blocks={b} guest={tot['guest']} a64_path={tot['a64']} A64/guest={tot['a64']/tot['guest']:.2f} A64/block={tot['a64']/b:.1f} "
          f"calls/blk={tot['calls']/b:.2f} ctx_ld/blk={tot['ctxld']/b:.2f} ctx_st/blk={tot['ctxst']/b:.2f} frame/blk={tot['frame']/b:.2f} "
          f"text_insns/blk={tot['text']/b:.1f} chained={tot['chained']} incomplete={tot['incomplete']}")
    if '--cats' in sys.argv: print('CATS ' + json.dumps({k: round(v / b, 2) for k, v in sorted(cats.items(), key=lambda kv: -kv[1])}))
    json.dump(per, open(asm + '.per.json', 'w'))
