#!/usr/bin/env python3
"""Turns the output of asm68.py into C: one function per 68k entry point."""
import bisect, collections, os, pickle, re, sys

g = pickle.load(open(sys.argv[1], 'rb')); out = sys.argv[2]; NFILES = 16
code, labels, img, syms = g['code'], g['labels'], g['img'], g['syms']
addr = [c[0] for c in code]; index = {a: i for i, a in enumerate(addr)}
names = {}
for k, v in labels.items():
    if '@' not in k and v in index: names.setdefault(v, k)

# Routines replaced by the platform layer (runtime/hooks.c)
NATIVE = ['ram_clear', 'int_loadhblank', 'sys_detectsystemtype', 'sys_checksum', 'vdp_writetmss', 'wyrmfindsanddune',
          'tw_saveexists', 'tw_saveload']
NATIVE = {labels[n]: n for n in NATIVE}
# Code injected in front of an instruction
INJECT = {labels['renderendframe@waitforvint']: 'tw_vsync();',
          labels['gameplay_enter']: 'tw_level_override();',
          labels['entityrenderall']: 'vdp_front_begin();', labels['entityrenderall@entitylp']: 'vdp_front_entity(A(0).l);',
          labels['pause_enter']: 'tw_pause_enter();', labels['pause_update']: 'tw_pause_update();', labels['pause_renderpasswordtext']: 'tw_pause_draw();',
          labels['levelprestreammap']: 'vdp_wide=1;vdp_box=0;tw_entered++;', labels['mainmenu_enter']: 'vdp_box=0;', labels['gamestatereset']: 'vdp_wide=0;vdp_map_loaded(1,0);',
          labels['logos_update']: 'vdp_box=1;', labels['legalscreen_update']: 'vdp_box=1;',
          labels['vdp_clearmapplanea']: 'vdp_clear_a();',
          labels['vdp_loadblockmapplanea']: 'vdp_map_loaded(0,A(1).l);', labels['vdp_loadblockmapplaneb']: 'vdp_map_loaded(1,A(1).l);',
          # Original bug: pops a register it never pushed, i.e. its own return address, and so returns to its
          # caller's caller (harmless: the caller has only an rts left). Calls push no address here, so supply it.
          labels['echoairunnodeaction@endaction']: 'A(7).l-=4;w32(A(7).l,0x%x);' % (labels['echoaipeeknodetypefront'] - 2)}

BR = {'bra','bhi','bls','bcc','bcs','bne','beq','bvc','bvs','bpl','bmi','bge','blt','bgt','ble','bhs','blo'}
ALIAS = {'hs': 'cc', 'lo': 'cs'}
def cc(op, n): c = op[n:]; return ALIAS.get(c, c)
USES = {'hi':'CZ','ls':'CZ','cc':'C','cs':'C','ne':'Z','eq':'Z','vc':'V','vs':'V','pl':'N','mi':'N',
        'ge':'NV','lt':'NV','gt':'NZV','le':'NZV','ra':'','t':'','f':''}
COND = {'hi':'!C&&!Z','ls':'C||Z','cc':'!C','cs':'C','ne':'!Z','eq':'Z','vc':'!V','vs':'V','pl':'!N',
        'mi':'N','ge':'N==V','lt':'N!=V','gt':'!Z&&N==V','le':'Z||N!=V','ra':'1','t':'1','f':'0'}
SHIFT = {'asl','asr','lsl','lsr','rol','ror','roxl','roxr'}
def isA(o): return o[0] == 'a'

def flags(i):
    """-> (used, defined) flags of instruction i"""
    a, op, sz, ops, *_ = code[i]
    if op in BR: return USES[cc(op, 1)], ''
    if op[:2] == 'db': return USES[cc(op, 2)], ''
    if op[0] == 's' and cc(op, 1) in USES and op not in ('sub',): return USES[cc(op, 1)], ''
    if op in ('move', 'add', 'sub', 'addq', 'subq', 'addi', 'subi', 'adda', 'suba', 'movea') and isA(ops[-1]): return '', ''
    if op == 'move' and ops[0][0] == 'sr': return '', ''
    if op == 'move' and ops[1][0] in ('sr', 'ccr'): return '', 'XNZVC'
    if ops and ops[-1][0] == 'sr': return '', ''
    if op in ('move','moveq','tst','clr','and','andi','or','ori','eor','eori','not','ext','swap','mulu','muls','divu','divs','cmp','cmpi','cmpa','cmpm'):
        return '', 'NZVC'
    if op in ('add','addi','addq','sub','subi','subq','neg'): return '', 'XNZVC'
    if op in ('addx','subx','negx'): return 'XZ', 'XNZVC'
    if op in ('rol','ror'): return '', 'NZVC'
    if op in SHIFT: return ('X' if op[:3] == 'rox' else ''), 'XNZVC'
    if op in ('btst','bset','bclr','bchg'): return '', 'Z'
    if op in ('jsr','bsr','rts','rte','jmp'): return '', 'XNZVC'
    return '', ''

def target(o):
    return o[1] & 0xffffff if o[0] == 'abs' else None

# --- entry points
entries = {0x200} | set(NATIVE) | {labels[n] for n in ('int_vblank', 'int_hblank', 'rastereffectletterboxhint', 'rastereffectunderwaterhint')}
prev_end = None
for a, op, sz, ops, *_ in code:
    if op in ('jsr', 'bsr'):
        t = target(ops[0])
        if t is not None: entries.add(t)
    elif op in BR or op[:2] == 'db' or op == 'jmp': pass
    else:
        for o in ops:
            if o[0] in ('imm', 'abs') and o[1] in names: entries.add(o[1])
nameset = set(names)
for p in range(0x200, len(img) - 3, 2):
    if img[p] == 0:
        v = int.from_bytes(img[p:p+4], 'big')
        if v in nameset: entries.add(v)
# an instruction after a gap (data between code) starts a new block too
bad = [e for e in entries if e not in index]
if bad: sys.exit('entry points without code: ' + ' '.join(hex(b) for b in bad))
# branches that leave their routine need an entry point at the destination
while True:
    ent = sorted(entries); new = set()
    for a, op, sz, ops, *_ in code:
        if op in BR or op[:2] == 'db' or op == 'jmp':
            t = target(ops[-1])
            if t is None: continue
            if t not in index: sys.exit('branch to non-code %x from %x' % (t, a))
            o = ent[bisect.bisect_right(ent, a) - 1]
            if ent[bisect.bisect_right(ent, t) - 1] != o and t not in entries: new.add(t)
    if not new: break
    entries |= new
def owner(a): return ent[bisect.bisect_right(ent, a) - 1]
fname = {e: 'f_%06x_%s' % (e, re.sub(r'\W', '_', names.get(e, 'x'))) for e in ent}

# --- control flow + flag liveness
def pcidx_targets(i):
    b = code[i][3][0][1]; return [a for a in addr[i+1:i+140] if b <= a <= b + 256 and owner(a) == owner(addr[i])]
succ = []
for i, (a, op, sz, ops, *_) in enumerate(code):
    nx = [i + 1] if i + 1 < len(code) else []
    if op in ('rts', 'rte', 'illegal', 'stop'): s = []
    elif op == 'jmp':
        t = target(ops[0]); s = [index[t]] if t is not None else ([index[x] for x in pcidx_targets(i)] if ops[0][0] == 'pcidx' else [])
    elif op in BR:
        s = [index[target(ops[0])]] + ([] if op == 'bra' else nx)
    elif op[:2] == 'db': s = nx + [index[target(ops[1])]]
    else: s = nx
    succ.append(s)
live = [frozenset()] * len(code)     # flags live after i
uses = [flags(i) for i in range(len(code))]
livein = [frozenset()] * len(code)
changed = True
while changed:
    changed = False
    for i in range(len(code) - 1, -1, -1):
        lo = frozenset().union(*(livein[s] for s in succ[i])) if succ[i] else frozenset()
        li = (lo - frozenset(uses[i][1])) | frozenset(uses[i][0])
        live[i] = lo
        if li != livein[i]: livein[i] = li; changed = True
for e in ent:
    l = livein[index[e]] - {'X'}
    if l: print('note: flags %s live into %s' % (''.join(sorted(l)), fname[e]), file=sys.stderr)

# --- C emission
SZ = {'b': 1, 'w': 2, 'l': 4}; UT = {'b': 'u8', 'w': 'u16', 'l': 'u32'}; ST = {'b': 's8', 'w': 's16', 'l': 's32'}
BITS = {'b': 8, 'w': 16, 'l': 32}
class E:
    def __init__(s): s.l = []; s.n = 0
    def tmp(s): s.n += 1; return 't%d' % s.n
def reg(o, sz='l'): return '%s(%d).%s' % ('D' if o[0] == 'd' else 'A', o[1], sz)
def const(v): return '0x%xu' % (v & 0xffffffff)
def idx(x, sz): return reg(x) if sz == 'l' else '(u32)(s16)' + reg(x, 'w')
def ea_addr(e, o, sz):
    """address expression; side effects of -(An) are emitted, (An)+ handled by caller"""
    k = o[0]; step = 2 if sz == 'b' and k in ('post', 'pre') and o[1] == 7 else SZ.get(sz, 0)
    if k == 'abs': return const(o[1])
    if k == 'ind': return 'A(%d).l' % o[1]
    if k == 'disp': return 'A(%d).l+%s' % (o[1], const(o[2]))
    if k == 'idx': return 'A(%d).l+%s+%s' % (o[1], const(((o[2] & 0xff) ^ 0x80) - 0x80), idx(o[3], o[4]))
    if k == 'pcidx': return '%s+%s' % (const(o[1]), idx(o[2], o[3]))
    t = e.tmp()
    if k == 'pre': e.l.append('A(%d).l-=%d; u32 %s=A(%d).l;' % (o[1], step, t, o[1])); return t
    if k == 'post': e.l.append('u32 %s=A(%d).l; A(%d).l+=%d;' % (t, o[1], o[1], step)); return t
    raise ValueError(o)
def region(o):
    if o[0] != 'abs': return ''
    a = o[1] & 0xffffff
    return 'ram_' if a >= 0xE00000 else 'rom_' if a < 0x400000 else 'io_'
def rd(o, sz, a): return '%sr%d(%s)' % (region(o), BITS[sz], a)
def wr(o, sz, a, v): return '%sw%d(%s,%s);' % (region(o) if region(o) != 'rom_' else '', BITS[sz], a, v)
def get(e, o, sz):
    k = o[0]
    if k in 'da': return reg(o, sz)
    if k == 'imm': return const(o[1] & ((1 << BITS[sz]) - 1))
    return rd(o, sz, ea_addr(e, o, sz))
def sx(v, sz): return v if sz == 'l' else '(u32)(%s)%s' % (ST[sz], v)

def alu(e, kind, sz, d, s, r, lv):
    """flags for r = d +/- s, all are variables of the operand type"""
    m = BITS[sz] - 1
    if 'N' in lv: e.l.append('N=%s>>%d;' % (r, m))
    if 'Z' in lv: e.l.append('Z=%s==0;' % r)
    if kind == '+':
        if 'V' in lv: e.l.append('V=((%s^%s)&(%s^%s))>>%d&1;' % (s, r, d, r, m))
        if lv & {'C', 'X'}: c = '%s<%s' % (r, s)
    else:
        if 'V' in lv: e.l.append('V=((%s^%s)&(%s^%s))>>%d&1;' % (d, s, d, r, m))
        if lv & {'C', 'X'}: c = '%s>%s' % (s, d)
    if 'C' in lv: e.l.append('C=%s;' % c)
    if 'X' in lv: e.l.append('X=%s;' % c)
def logic(e, sz, r, lv):
    if 'N' in lv: e.l.append('N=(%s)%s<0;' % (ST[sz], r))
    if 'Z' in lv: e.l.append('Z=%s==0;' % r)
    if 'V' in lv: e.l.append('V=0;')
    if 'C' in lv: e.l.append('C=0;')

FUSE = {'eq':('u','=='),'ne':('u','!='),'hi':('u','>'),'ls':('u','<='),'cc':('u','>='),'cs':('u','<'),
        'ge':('s','>='),'lt':('s','<'),'gt':('s','>'),'le':('s','<=')}
def goto(i, t):
    if owner(t) == owner(addr[i]) and t not in entries or t == owner(addr[i]): 
        need.add(t); return 'goto L%x;' % t
    return '{%s();return;}' % fname[t]

def emit(i, fused):
    a, op, sz, ops, f, n = code[i]; e = E(); lv = live[i]; L = e.l
    if op in BR:
        c = cc(op, 1); g_ = goto(i, target(ops[0]))
        return [g_ if c == 'ra' else 'if(%s) %s' % (fused or COND[c], g_)]
    if op[:2] == 'db':
        c = cc(op, 2) if op != 'dbra' else 'f'; t = target(ops[1])
        if t == a:      # "dbf dn,*" busy-wait
            return ['%s=0xffff;' % reg(ops[0], 'w')]
        body = 'if(%s--) %s' % (reg(ops[0], 'w'), goto(i, t))
        return [body if c == 'f' else 'if(!(%s)) {%s}' % (COND[c], body)]
    if op in ('nop',): return []
    if op in ('illegal', 'stop'): return ['tw_fatal("%s:%d");return;' % (f, n)]
    if op == 'rts': return ['A(7).l+=4;return;']
    if op == 'rte': return ['A(7).l+=6;return;']
    if op in ('jsr', 'bsr'):
        t = target(ops[0])
        if t is not None: return ['A(7).l-=4;%s();' % fname[t]]
        ad = ea_addr(e, ops[0], 'l'); return L + ['A(7).l-=4;tw_call(%s);' % ad]
    if op == 'jmp':
        t = target(ops[0])
        if t is not None: return [goto(i, t)]
        if ops[0][0] == 'pcidx':
            s = 'switch(%s){' % ea_addr(e, ops[0], 'l')
            for x in pcidx_targets(i): s += 'case 0x%x:%s' % (x, goto(i, x))
            return [s + 'default:tw_fatal("%s:%d");return;}' % (f, n)]
        return ['tw_call(%s);return;' % ea_addr(e, ops[0], 'l')]
    if op == 'lea': return ['%s=%s;' % (reg(ops[1]), ea_addr(e, ops[0], 'l'))]
    if op == 'pea': ad = ea_addr(e, ops[0], 'l'); return ['{u32 t0=%s;A(7).l-=4;w32(A(7).l,t0);}' % ad]
    if op == 'movem':
        sz = sz or 'w'; b = SZ[sz]
        if ops[0][0] == 'regs' or (ops[0][0] in 'da' and len(ops[0]) == 2 and ops[1][0] not in 'da'):
            r = ops[0]; m = r[1] if r[0] == 'regs' else 1 << (r[1] + 8 * (r[0] == 'a')); o = ops[1]
            rs = [('d' if j < 8 else 'a', j & 7) for j in range(16) if m >> j & 1]
            if o[0] == 'pre':
                L.append('u32 p=A(%d).l-%d;' % (o[1], b * len(rs)))
            else: L.append('u32 p=%s;' % ea_addr(e, o, sz))
            for j, x in enumerate(rs): L.append('w%d(p+%d,%s);' % (BITS[sz], j * b, reg(x, sz)))
            if o[0] == 'pre': L.append('A(%d).l=p;' % o[1])
        else:
            o, r = ops; m = r[1] if r[0] == 'regs' else 1 << (r[1] + 8 * (r[0] == 'a'))
            rs = [('d' if j < 8 else 'a', j & 7) for j in range(16) if m >> j & 1]
            L.append('u32 p=%s;' % ('A(%d).l' % o[1] if o[0] == 'post' else ea_addr(e, o, sz)))
            for j, x in enumerate(rs): L.append('%s=%s;' % (reg(x), sx('r%d(p+%d)' % (BITS[sz], j * b), sz)))
            if o[0] == 'post': L.append('A(%d).l=p+%d;' % (o[1], b * len(rs)))
        return L
    if op == 'movep':
        assert ops[0][0] == 'd'; ad = ea_addr(e, ops[1], sz); L.append('u32 p=%s;' % ad); k = SZ[sz]
        for j in range(k): L.append('w8(p+%d,%s>>%d);' % (2 * j, reg(ops[0]), 8 * (k - 1 - j)))
        return L
    if op == 'swap': 
        r = reg(ops[0]); L.append('%s=%s>>16|%s<<16;' % (r, r, r)); logic(e, 'l', r, lv); return L
    if op == 'exg': return ['u32 t=%s;%s=%s;%s=t;' % (reg(ops[0]), reg(ops[0]), reg(ops[1]), reg(ops[1]))]
    if op == 'ext':
        r = reg(ops[0], sz); L.append('%s=(%s)%s;' % (r, ST['b' if sz == 'w' else 'w'], reg(ops[0], 'b' if sz == 'w' else 'w')))
        logic(e, sz, r, lv); return L
    if op == 'moveq':
        v = ((ops[0][1] & 0xff) ^ 0x80) - 0x80; r = reg(ops[1]); L.append('%s=%s;' % (r, const(v))); logic(e, 'l', r, lv); return L
    if op[0] == 's' and op not in ('sub', 'subi', 'subq', 'subx', 'suba', 'swap', 'stop') and cc(op, 1) in COND:
        v = '(%s)?0xff:0' % COND[cc(op, 1)]; o = ops[0]
        return ['%s=%s;' % (reg(o, 'b'), v)] if o[0] == 'd' else L + [wr(o, 'b', ea_addr(e, o, 'b'), v)]
    if op in ('mulu', 'muls', 'divu', 'divs'):
        s = get(e, ops[0], 'w'); r = reg(ops[1])
        if op == 'mulu': L.append('%s=(u32)%s*(u32)%s;' % (r, reg(ops[1], 'w'), s))
        elif op == 'muls': L.append('%s=(s32)(s16)%s*(s32)(s16)%s;' % (r, reg(ops[1], 'w'), s))
        else:
            if lv & {'V', 'C'}: raise ValueError('div V/C flag use %s:%d' % (f, n))
            L.append('%s=tw_%s(%s,%s);' % (r, op, r, s)); logic(e, 'w', reg(ops[1], 'w'), lv & {'N', 'Z'}); return L
        logic(e, 'l', r, lv); return L
    if op in ('btst', 'bset', 'bclr', 'bchg'):
        o = ops[1]; bz = 'l' if o[0] == 'd' else 'b'; m = 31 if bz == 'l' else 7
        b = const(1 << (ops[0][1] & m)) if ops[0][0] == 'imm' else '(1u<<(%s&%d))' % (reg(ops[0]), m)
        if o[0] in ('d', 'imm'): v = get(e, o, bz)
        else: ad = ea_addr(e, o, bz); L.append('u32 p=%s;' % ad); L.append('u8 v=%s;' % rd(o, bz, 'p')); v = 'v'
        L.append('u32 b=%s;' % b)
        if 'Z' in lv: L.append('Z=!(%s&b);' % v)
        if op != 'btst':
            r = {'bset': '%s|b', 'bclr': '%s&~b', 'bchg': '%s^b'}[op] % v
            L.append('%s=%s;' % (v, r) if o[0] == 'd' else wr(o, bz, 'p', r))
        return L
    if op in SHIFT:
        sz = sz or 'w'
        if len(ops) == 1: ops = (('imm', 1), ops[0])
        r = reg(ops[1], sz); c = str(ops[0][1]) if ops[0][0] == 'imm' else '(%s&63)' % reg(ops[0]); B = BITS[sz]
        assert ops[1][0] == 'd' and op[:3] != 'rox'
        if lv & {'V'} or (lv & {'C', 'X'} and op in ('rol', 'ror')): raise ValueError('shift flag use %s:%d' % (f, n))
        L.append('u32 c=%s;' % c)
        if lv & {'C', 'X'}:
            assert ops[0][0] == 'imm'
            s = {'asl': '(%s>>(%d-c))&1', 'lsl': '(%s>>(%d-c))&1'}.get(op)
            s = s % (r, B) if s else '(%s>>(c-1))&1' % r
            for x in 'CX':
                if x in lv: L.append('%s=%s;' % (x, s))
        if op in ('asl', 'lsl'): v = '(u32)((u64)%s<<c)' % r if ops[0][0] != 'imm' else '(u32)%s<<c' % r
        elif op == 'lsr': v = '(u32)((u64)%s>>c)' % r if ops[0][0] != 'imm' else '(u32)%s>>c' % r
        elif op == 'asr': v = '(s32)(%s)%s>>(c>31?31:c)' % (ST[sz], r)
        else:
            L.append('c%s;' % ('&=%d' % (B - 1) if op == 'rol' else '=(%d-c)&%d' % (B, B - 1)))
            v = '(u32)%s<<c|(u32)((u64)%s>>(%d-c))' % (r, r, B)
        L.append('%s=%s;' % (r, v)); logic(e, sz, r, lv - {'C', 'X'}); return L
    if op == 'move' and ops[0][0] == 'sr': 
        o = ops[1]; return ['%s=0x2000;' % reg(o, 'w')] if o[0] == 'd' else L + [wr(o, 'w', ea_addr(e, o, 'w'), '0x2000')]
    if ops and ops[-1][0] in ('sr', 'ccr'):
        if ops[0][0] == 'post': return ['A(%d).l+=2;' % ops[0][1]]
        return []
    if op == 'abcd': return ['tw_fatal("abcd");']
    if op in ('addx', 'subx'):
        s, r = reg(ops[0]), reg(ops[1]); assert sz == 'l' and ops[0][0] == 'd'
        L.append('u32 s=%s,d=%s;u64 q=(u64)d%s(u64)s%sX;u32 r=(u32)q;%s=r;' % (s, r, *(('+', '+') if op == 'addx' else ('-', '-')), r))
        if 'X' in lv or 'C' in lv: L.append('X=C=(q>>32)&1;')
        if 'Z' in lv: L.append('if(r)Z=0;')
        if 'N' in lv: L.append('N=r>>31;')
        if 'V' in lv: L.append('V=((%s)&(d^r))>>31;' % ('s^r' if op == 'addx' else 'd^s'))
        return L

    sz = sz or ('w')
    T = UT[sz]
    if op in ('move', 'movea'):
        v = get(e, ops[0], sz); o = ops[1]
        if isA(o): return L + ['%s=%s;' % (reg(o), sx(v, sz))]
        if o[0] == 'd':
            L.append('%s=%s;' % (reg(o, sz), v)); logic(e, sz, reg(o, sz), lv); return L
        if lv or ops[0][0] not in ('imm', 'd'): L.append('%s v=%s;' % (T, v)); v = 'v'
        elif ops[0][0] == 'd' and o[0] in ('pre', 'post'): pass
        if ops[0][0] == 'a' : pass
        L.append(wr(o, sz, ea_addr(e, o, sz), v)); logic(e, sz, 'v', lv); return L
    if op == 'tst': L.append('%s v=%s;' % (T, get(e, ops[0], sz))); logic(e, sz, 'v', lv); return L
    if op == 'clr':
        o = ops[0]; L.append('%s=0;' % reg(o, sz) if o[0] == 'd' else wr(o, sz, ea_addr(e, o, sz), '0'))
        for x, y in zip('NZVC', '0100'):
            if x in lv: L.append('%s=%s;' % (x, y))
        return L
    if op in ('cmp', 'cmpi', 'cmpa', 'cmpm'):
        s = get(e, ops[0], sz)
        if isA(ops[1]) or op == 'cmpa': s = sx(s, sz); d = reg(ops[1]); sz = 'l'; T = 'u32'
        else: L.append('%s s=%s;' % (T, s)); s = 's'; d = get(e, ops[1], sz)
        if s != 's': L.append('%s s=%s;' % (T, s))
        L.append('%s d=%s;' % (T, d))
        if fused is True: return L          # caller appends the branch
        L.append('%s r=d-s;(void)r;' % T); alu(e, '-', sz, 'd', 's', 'r', lv); return L
    if op in ('add','addi','addq','adda','sub','subi','subq','suba','and','andi','or','ori','eor','eori'):
        k = {'ad': '+', 'su': '-', 'an': '&', 'or': '|', 'eo': '^'}[op[:2]]; o = ops[1]
        if isA(o): 
            s = get(e, ops[0], 'l' if op[-1] == 'q' else sz); return L + ['%s%s=%s;' % (reg(o), k, s if op[-1] == 'q' else sx(s, sz))]
        s = get(e, ops[0], sz)
        if o[0] == 'd' and not lv: return L + ['%s%s=%s;' % (reg(o, sz), k, s)]
        L.append('%s s=%s;' % (T, s))
        if o[0] == 'd': d = reg(o, sz)
        else: L.append('u32 p=%s;' % ea_addr(e, o, sz)); d = rd(o, sz, 'p')
        L.append('%s d=%s,r=d%ss;' % (T, d, k)); L.append('%s=r;' % reg(o, sz) if o[0] == 'd' else wr(o, sz, 'p', 'r'))
        if k in '+-': alu(e, k, sz, 'd', 's', 'r', lv)
        else: logic(e, sz, 'r', lv)
        return L
    if op in ('neg', 'not'):
        o = ops[0]
        if o[0] == 'd': d = reg(o, sz)
        else: L.append('u32 p=%s;' % ea_addr(e, o, sz)); d = rd(o, sz, 'p')
        L.append('%s s=%s,d=0,r=%s;(void)d;' % (T, d, 'd-s' if op == 'neg' else '~s')); L.append('%s=r;' % reg(o, sz) if o[0] == 'd' else wr(o, sz, 'p', 'r'))
        if op == 'neg': alu(e, '-', sz, 'd', 's', 'r', lv)
        else: logic(e, sz, 'r', lv)
        return L
    raise ValueError('unhandled %s.%s %s at %s:%d' % (op, sz, ops, f, n))

os.makedirs(out, exist_ok=True)
files = [open('%s/game_%02d.c' % (out, i), 'w') for i in range(NFILES)]
for fl in files: fl.write('#include "tw68k.h"\n#include "game_funcs.h"\n')
hdr = open(out + '/game_funcs.h', 'w')
for x in ent: hdr.write('void %s(void);\n' % fname[x])
import zlib
hdr.write('#define TW_BUILD_ID 0x%08xu\n' % (zlib.crc32(img) ^ zlib.crc32(repr(sorted(k for k in syms.items() if 0xff0000 <= k[1] <= 0xffffff)).encode())))
for k in ('int_vblank', 'cpu_entrypoint', 'spr_addsubsprite', 'snd_playsfx'): hdr.write('#define fn_%s %s\n' % (k, fname[labels[k]]))
wanted = [l.strip() for l in open(sys.argv[3])] if len(sys.argv) > 3 else []
for w in wanted:
    if w: hdr.write('#define SYM_%s 0x%xu\n' % (w, (labels.get(w.lower(), syms.get(w.lower()))) & 0xffffffff))
hdr.close()
starts = [index[x] for x in ent] + [len(code)]
total = 0
for k, x in enumerate(ent):
    fl = files[k * NFILES // len(ent)]
    if x in NATIVE:
        fl.write('void hook_%s(void);\nvoid %s(void){hook_%s();A(7).l+=4;}\n' % (NATIVE[x], fname[x], NATIVE[x])); continue
    need = set(); body = []; i = starts[k]; end = starts[k + 1]
    while i < end:
        a = addr[i]; pre = INJECT.get(a, ''); fused = None
        nxt = code[i + 1] if i + 1 < end else None
        if code[i][1] in ('cmp', 'cmpi', 'cmpa') and nxt and nxt[1] in BR and cc(nxt[1], 1) in FUSE \
           and not live[i + 1] and not any(nxt[0] == target(c[3][-1]) for c in code[max(0, i - 400):i + 400] if c[3] and (c[1] in BR or c[1][:2] == 'db')):
            l = emit(i, True); s = code[i][2] or 'w'
            if isA(code[i][3][1]): s = 'l'
            kind, o = FUSE[cc(nxt[1], 1)]
            t = (UT if kind == 'u' else ST)[s]
            l.append(emit(i + 1, '(%s)d%s(%s)s' % (t, o, t))[0])
            body.append((a, pre, l, code[i])); i += 2; continue
        body.append((a, pre, emit(i, None), code[i])); i += 1
    last = code[end - 1]
    tail = ''
    if last[1] not in ('bra', 'rts', 'rte', 'jmp', 'illegal', 'stop'):
        tail = '%s();' % fname[ent[k + 1]] if k + 1 < len(ent) else 'tw_fatal("end of code");'
    fl.write('\n/* %s:%d */\nvoid %s(void){u32 N=0,Z=0,V=0,C=0;(void)N;(void)Z;(void)V;(void)C;\n' % (code[starts[k]][4], code[starts[k]][5], fname[x]))
    for a, pre, l, c in body:
        s = ''.join(l); lab = 'L%x:;' % a if a in need else ''
        if s or lab or pre: fl.write('%s%s%s\n' % (lab, pre, '{%s}' % s if ' ' in s and len(l) > 1 else s))
        total += 1
    fl.write(tail + '}\n')
t = files[-1]
t.write('\nconst tw_entry tw_entries[]={\n' + ''.join('{0x%x,%s},\n' % (x, fname[x]) for x in ent) + '};\nconst int tw_num_entries=%d;\n' % len(ent))
for fl in files: fl.close()
end = len(img)
while end > 0 and img[end - 1] == 0xff: end -= 1
open(out + '/rom.bin', 'wb').write(img)
print('%d functions, %d instructions, data end 0x%x' % (len(ent), len(code), end))
