#!/usr/bin/env python3
"""SNASM68K-dialect front end for the TANGLEWOOD sources.

Produces a data image plus a resolved instruction list, which gen_c.py turns
into C. Instructions are NOT encoded: their bytes are left as zero in the
image, only their size is reserved so that label arithmetic stays sane.
"""
import os, re, sys, pickle, time

class AsmError(Exception): pass

# ---------------------------------------------------------------- expressions
TOK = re.compile(r"""\s*(?:
  (?P<hex>0[xX][0-9a-fA-F]+|\$[0-9a-fA-F]+)|
  (?P<num>[0-9]+)(?![\w@])|
  (?P<str>'(?:[^']|'')*'|"(?:[^"]|"")*")|
  (?P<sym>[A-Za-z_@][\w@]*)|
  (?P<op><<|>>|<>|<=|>=|[-+*/%&|!^~()=<>])
)""", re.X)
PREC = {}
for lvl, ops in enumerate((('=', '<>'), ('<', '>', '<=', '>='), ('+', '-'),
                           ('*', '/', '%'), ('&', '|', '!', '^'), ('<<', '>>'))):
    for o in ops: PREC[o] = lvl + 1

def parse_expr(s):
    toks = []; i = 0; s = s.rstrip()
    while i < len(s):
        if not toks or (toks[-1][0] == 'op' and toks[-1][1] != ')'):
            b = re.compile(r'\s*%([01]+)').match(s, i)
            if b: toks.append(('num', str(int(b.group(1), 2)))); i = b.end(); continue
        m = TOK.match(s, i)
        if not m or m.end() == i:
            # %1010 style binary is only legal where an operand is expected
            raise AsmError('bad expression: %r at %r' % (s, s[i:]))
        toks.append((m.lastgroup, m.group(m.lastgroup))); i = m.end()
    pos = 0
    def peek(): return toks[pos] if pos < len(toks) else (None, None)
    def unary():
        nonlocal pos
        k, v = peek(); pos += 1
        if k == 'hex': return int(v[1:], 16) if v[0] == '$' else int(v, 16)
        if k == 'num': return int(v)
        if k == 'str':
            q = v[0]; r = 0
            for c in v[1:-1].replace(q+q, q): r = r << 8 | ord(c)
            return r
        if k == 'sym': return ('sym', v.lower())
        if v == '(':
            e = binary(1)
            if peek()[1] != ')': raise AsmError('missing ) in %r' % s)
            pos += 1
            return e
        if v == '*': return ('pc',)
        if v in ('-', '+', '~', '!'): return ('u' + v, unary())
        raise AsmError('bad operand %r in %r' % (v, s))
    def binary(minp):
        nonlocal pos
        l = unary()
        while True:
            k, v = peek()
            if k != 'op' or PREC.get(v, 0) < minp: return l
            pos += 1
            l = (v, l, binary(PREC[v] + 1))
    e = binary(1)
    if pos != len(toks): raise AsmError('trailing junk in %r' % s)
    return e

def tdiv(a, b):
    q = abs(a) // abs(b)
    return q if (a < 0) == (b < 0) else -q
OPS = {'+': lambda a, b: a + b, '-': lambda a, b: a - b, '*': lambda a, b: a * b,
       '/': tdiv, '%': lambda a, b: a - b * tdiv(a, b), '&': lambda a, b: a & b,
       '|': lambda a, b: a | b, '!': lambda a, b: a | b, '^': lambda a, b: a ^ b,
       '<<': lambda a, b: a << b, '>>': lambda a, b: a >> b,
       '=': lambda a, b: -(a == b), '<>': lambda a, b: -(a != b),
       '<': lambda a, b: -(a < b), '>': lambda a, b: -(a > b),
       '<=': lambda a, b: -(a <= b), '>=': lambda a, b: -(a >= b)}

# ---------------------------------------------------------------- line helpers
def strip_comment(l):
    if ';' not in l: return l.rstrip()
    q = None
    for i, c in enumerate(l):
        if q:
            if c == q: q = None
        elif c in '\'"': q = c
        elif c == ';': return l[:i].rstrip()
    return l.rstrip()

def split_args(s):
    s = s.strip()
    if not s: return []
    if "'" not in s and '"' not in s and '(' not in s:
        return [x.strip() for x in s.split(',')]
    out = []; d = 0; q = None; st = 0
    for i, c in enumerate(s):
        if q:
            if c == q: q = None
        elif c in '\'"': q = c
        elif c == '(': d += 1
        elif c == ')': d -= 1
        elif c == ',' and d == 0: out.append(s[st:i].strip()); st = i + 1
    out.append(s[st:].strip())
    return out

LINE = re.compile(r"""^(?:([^\s:=]+):?|\s+([^\s:'"(,]+):(?=\s|$))?\s*(?:(=)|([^\s=]+))?\s*(.*)$""", re.S)
def split_line(l):
    """-> (label, op, operands)"""
    m = LINE.match(l)
    lab = m.group(1) or m.group(2)
    op = m.group(3) or m.group(4)
    return lab, (op.lower() if op else None), m.group(5).strip()

BCC = 'bra bsr bhi bls bcc bcs bne beq bvc bvs bpl bmi bge blt bgt ble bhs blo'.split()
DBCC = ['db' + c for c in 'ra hs lo t f hi ls cc cs ne eq vc vs pl mi ge lt gt le'.split()]
SCC = ['s' + c for c in 't f hs lo hi ls cc cs ne eq vc vs pl mi ge lt gt le'.split()]
INSN = set('''move movea moveq movem movep lea pea clr tst add adda addi addq addx sub suba subi
 subq subx cmp cmpa cmpi cmpm and andi or ori eor eori not neg negx ext swap exg mulu muls divu divs
 asl asr lsl lsr rol ror roxl roxr btst bset bclr bchg jsr jmp rts rte rtr nop illegal stop trap
 abcd sbcd nbcd tas link unlk reset chk trapv'''.split()) | set(BCC) | set(DBCC) | set(SCC)

REG = {}
for i in range(8): REG['d%d' % i] = ('d', i); REG['a%d' % i] = ('a', i)
REG['sp'] = ('a', 7); REG['sr'] = ('sr',); REG['ccr'] = ('ccr',); REG['usp'] = ('usp',)
R_IND = re.compile(r'^\(\s*(a[0-7]|sp)\s*\)(\+?)$', re.I)
R_PRE = re.compile(r'^-\(\s*(a[0-7]|sp)\s*\)$', re.I)
R_IDX = re.compile(r'^(.*)\(\s*(a[0-7]|sp|pc)\s*(?:,\s*([ad][0-7]|sp)(?:\.([wl]))?\s*)?\)$', re.I | re.S)
R_LIST = re.compile(r'^[ad][0-7](?:-[ad]?[0-7])?(?:/[ad][0-7](?:-[ad]?[0-7])?)*$', re.I)

def reglist(s):
    m = 0
    for part in s.lower().split('/'):
        if '-' in part:
            a, b = part.split('-')
            if len(b) == 1: b = a[0] + b
        else: a = b = part
        f = lambda r: int(r[1]) + (8 if r[0] == 'a' else 0)
        for i in range(f(a), f(b) + 1): m |= 1 << i
    return m

class Asm:
    def __init__(self, root, main, defines):
        self.root = root; self.main = main; self.defines = defines
        self.fidx = {}
        for d, _, fs in os.walk(root):
            for f in fs:
                p = os.path.join(d, f)
                self.fidx[os.path.normpath(os.path.relpath(p, root)).lower()] = p
        self.files = {}; self.bins = {}; self.ecache = {}; self.syms = {}
        self.passno = 0; self.over = {}; self.scoped = {}; self.used = set(); self.patches = {}

    def find(self, name):
        n = name.strip().strip('\'"').replace('\\', '/')
        k = os.path.normpath('TANGLEWD/' + n).lower()
        if k not in self.fidx: raise AsmError('file not found: ' + name)
        return self.fidx[k]
    def load(self, name):
        p = self.find(name)
        if p not in self.files:
            t = open(p, encoding='latin-1', newline='').read().replace('\r\n', '\n').replace('\r', '\n').replace('\x1a', '')
            rel = os.path.relpath(p, self.root); out = []; src = list(enumerate(t.split('\n'), 1))
            for how, line, new in self.patches.pop(rel.replace('\\', '/').lower(), []):
                at = [i for i, (_, l) in enumerate(src) if ' '.join(l.split()) == line]
                if len(at) != 1: sys.exit('patch for %s matches %d lines: %s' % (rel, len(at), line))
                i = at[0]; n = src[i][0]; new = [(n, l) for l in new]
                src[i:i + 1] = new if how == 'replace' else new + [src[i]] if how == 'before' else [src[i]] + new
            for n, l in src:
                if l.startswith('*'): continue
                l = strip_comment(l)
                if l.strip(): out.append((rel, n, l, None if '\\' in l else split_line(l)))
            self.files[p] = out
        return self.files[p]

    # -- symbols
    def key(self, n): return self.scope + n if n[0] == '@' else n
    def ev(self, e):
        if type(e) is int: return e
        o = e[0]
        if o == 'sym':
            n = e[1]
            if n == '__rs': return self.rs
            if n in self.scoped:
                f = self.where[0].replace('\\', '/').lower()
                for p, x in reversed(self.scoped[n]):
                    if f.startswith(p): return x
            k = self.key(n)
            v = self.cur.get(k)
            if v is None:
                v = self.syms.get(k)
                if v is None:
                    self.undef.add(k); return 0
            return v
        if o == 'pc': return self.stmt_pc
        if o[0] == 'u' and len(o) == 2:
            v = self.ev(e[1])
            return {'-': lambda: -v, '+': lambda: v, '~': lambda: ~v, '!': lambda: -(v == 0)}[o[1]]()
        a = self.ev(e[1]); b = self.ev(e[2])
        if o in '/%' and b == 0:
            if self.undef: return 0
            raise AsmError('division by zero')
        return OPS[o](a, b)
    def expr(self, s):
        e = self.ecache.get(s)
        if e is None: e = self.ecache[s] = parse_expr(s)
        return self.ev(e)
    def define(self, n, v, redef=False):
        k = self.key(n.lower())
        if not redef and k in self.cur and self.cur[k] != v:
            raise AsmError('symbol redefined: ' + k)
        self.cur[k] = v
    def label(self, n):
        n = n.lower()
        if n[0] != '@': self.scope = n
        k = self.key(n)
        if k in self.cur: raise AsmError('duplicate label ' + k)
        self.cur[k] = len(self.img); self.labels[k] = len(self.img)

    # -- effective addresses
    def ea(self, s, op=None):
        s = s.strip(); l = s.lower()
        r = REG.get(l)
        if r: return r
        if not s: raise AsmError('empty operand')
        if s[0] == '#': return ('imm', self.expr(s[1:]))
        m = R_IND.match(s)
        if m: return ('post' if m.group(2) else 'ind', REG[m.group(1).lower()][1])
        m = R_PRE.match(s)
        if m: return ('pre', REG[m.group(1).lower()][1])
        m = R_IDX.match(s)
        if m:
            d = self.expr(m.group(1)) if m.group(1).strip() else 0
            b = m.group(2).lower()
            if m.group(3):
                x = REG[m.group(3).lower()]; sz = (m.group(4) or 'w').lower()
                if b == 'pc': return ('pcidx', d, x, sz)
                return ('idx', REG[b][1], d, x, sz)
            if b == 'pc': return ('abs', d)
            return ('disp', REG[b][1], d)
        if op == 'movem' and R_LIST.match(s): return ('regs', reglist(s))
        if l.endswith('.w') or l.endswith('.l'):
            w = l[-1]; v = self.expr(s[:-2])
            if w == 'w': v = ((v & 0xffff) ^ 0x8000) - 0x8000
            return ('abs', v & 0xffffffff)
        return ('abs', self.expr(s))

    XLEN = {'d': 0, 'a': 0, 'ind': 0, 'post': 0, 'pre': 0, 'disp': 2, 'idx': 2, 'pcidx': 2,
            'abs': 4, 'sr': 0, 'ccr': 0, 'usp': 0, 'regs': 2}
    def insn(self, op, args):
        base, _, sz = op.partition('.')
        if len(self.img) & 1: raise AsmError('code at odd address')
        if base in DBCC or (base in BCC): 
            n = 2 if sz in ('s', 'b') and base in BCC else 4
            ops = [self.ea(a) for a in split_args(args)]
        else:
            ops = [self.ea(a, base) for a in split_args(args)]
            n = 2
            quick = base in ('moveq', 'addq', 'subq', 'trap') or base in ('asl asr lsl lsr rol ror roxl roxr'.split())
            for o in ops:
                if o[0] == 'imm': n += 0 if quick else (4 if sz == 'l' else 2)
                else: n += self.XLEN[o[0]]
        self.code.append((len(self.img), base, sz, tuple(ops), self.where[0], self.where[1]))
        self.img.extend(bytes(n))

    # -- data
    def dc(self, sz, args):
        n = {'b': 1, 'w': 2, 'l': 4}[sz]; img = self.img
        for a in split_args(args):
            if a[:1] in ('"', "'") and a[-1:] == a[:1] and len(a) > 2 + (n > 1) * 0 and (n == 1):
                img.extend(a[1:-1].replace(a[0]*2, a[0]).encode('latin-1')); continue
            v = self.expr(a)
            img.extend((v & ((1 << 8*n) - 1)).to_bytes(n, 'big'))

    SUBST = re.compile(r'\\(@|#\w+|\$\w+|\w+)(\\(?!@))?')
    def subst(self, l, args, uid):
        def f(m):
            t = m.group(1)
            if t == '@': return ('_%d' % uid if uid is not None else m.group(0)) + (m.group(2) or '' if False else '')
            if t[0] == '#': 
                k = t[1:].lower()
                if k in ('_day', '_month', '_year'): return {'_day': '01', '_month': '01', '_year': '2026'}[k]
                return str(self.expr(t[1:]))
            if t[0] == '$': return '%x' % self.expr(t[1:])
            if args is not None and t.lower() in args: return args[t.lower()]
            return m.group(0)
        return self.SUBST.sub(f, l)

    IFS = {'if', 'ifd', 'ifnd', 'ifeq', 'ifne', 'ifc', 'ifnc'}
    def run(self, lines, args=None, uid=None):
        i = 0; N = len(lines)
        conds = []      # [active, taken, parent_active]
        active = True
        while i < N:
            f, n, raw, pre = lines[i]; i += 1
            if pre is None:
                if not active:
                    pre = split_line(raw)
                else:
                    self.where = (f, n)
                    raw = self.subst(raw, args, uid); pre = split_line(raw)
            lab, op, rest = pre
            if op in self.IFS:
                conds.append([active, False])
                if active:
                    self.where = (f, n); self.stmt_pc = len(self.img)
                    if op == 'ifd': c = self.key(rest.lower()) in self.cur
                    elif op == 'ifnd': c = self.key(rest.lower()) not in self.cur
                    else: c = self.expr(rest) != 0
                    conds[-1][1] = active = c
                continue
            if op == 'else' or op == 'elseif':
                par, taken = conds[-1]
                if par:
                    self.where = (f, n)
                    if not taken: rest = self.subst(rest, args, uid)
                    active = (not taken) and (op == 'else' or not rest or self.expr(rest) != 0)
                    if active: conds[-1][1] = True
                continue
            if op in ('endif', 'endc'):
                active = conds.pop()[0]; continue
            if op == 'macro':
                body = []; name = lab.lower()
                while True:
                    if i >= N: raise AsmError('unterminated macro')
                    x = lines[i]; i += 1
                    if split_line(x[2])[1] == 'endm': break
                    body.append(x)
                if active: self.macros[name] = ([a.lower() for a in split_args(rest)], body)
                continue
            if op == 'rept':
                body = []; d = 1
                while True:
                    x = lines[i]; i += 1
                    o = split_line(x[2])[1]
                    if o == 'rept': d += 1
                    elif o == 'endr':
                        d -= 1
                        if d == 0: break
                    body.append(x)
                if active:
                    for _ in range(self.expr(rest)): self.run(body, args, uid)
                continue
            if not active: continue
            self.where = (f, n); self.stmt_pc = len(self.img)
            if op is None:
                if lab: self.label(lab)
                continue
            if op == 'equ':
                if lab.lower() in self.over: rest = self.over[lab.lower()]; self.used.add(lab.lower())
                self.define(lab, self.expr(rest)); continue
            if op in ('=', 'set'): self.define(lab, self.expr(rest), True); continue
            if op[:3] == 'rs.':
                sz = {'b': 1, 'w': 2, 'l': 4}[op[3]]
                if sz > 1 and self.rs & 1: self.rs += 1
                if lab: self.define(lab, self.rs)
                self.rs += sz * self.expr(rest); continue
            if op == 'rsset': self.rs = self.expr(rest); continue
            if op == 'rsreset': self.rs = 0; continue
            mac = self.macros.get(op)
            if mac is None and op[:3] in ('dc.',) and op[3] in 'wl' and len(self.img) & 1:
                # SNASM "automatic even"; labels directly in front move with the data
                odd = len(self.img); self.img.append(0); self.stmt_pc = odd + 1
                for k in reversed(list(self.labels)):
                    if self.labels[k] != odd: break
                    self.labels[k] = self.cur[k] = odd + 1
                self.warn('auto-even before dc.' + op[3])
            if lab: self.label(lab)
            if mac is not None:
                names, body = mac; vals = split_args(rest)
                if names and len(vals) > len(names) and any(vals[len(names):]):
                    self.warn('%s: %d args for %d params' % (op, len(vals), len(names)))
                a = {k: (vals[j] if j < len(vals) else '') for j, k in enumerate(names)}
                for j in range(9): a.setdefault(str(j + 1), vals[j] if j < len(vals) else '')
                self.uid += 1
                if op not in self.bare:
                    pat = re.compile(r'(?<![\\\w@])(%s)(?![\w@])' % '|'.join(names)) if names else None
                    self.bare[op] = pat if pat and any(b in ('x', 'y', 'addr') for b in names) else None
                if self.bare[op]:   # SNASM also accepts parameters without the backslash
                    pat = self.bare[op]
                    body = [(f0, n0, pat.sub(lambda m: a[m.group(1)], l0), None) for f0, n0, l0, _ in body]
                self.run(body, a, self.uid)
                continue
            base = op.partition('.')[0]
            if base in INSN: self.insn(op, rest)
            elif base == 'dc': self.dc(op[3], rest)
            elif base == 'dcb':
                c, v = split_args(rest); sz = {'b': 1, 'w': 2, 'l': 4}[op[4]]
                c = self.expr(c)
                if c > 0: self.img.extend((self.expr(v) & ((1 << 8*sz)-1)).to_bytes(sz, 'big') * c)
            elif base == 'ds':
                self.img.extend(bytes({'b': 1, 'w': 2, 'l': 4}[op[3]] * self.expr(rest)))
            elif op == 'even':
                if len(self.img) & 1: self.img.append(0)
            elif op == 'include': self.run(self.load(rest))
            elif op == 'incbin':
                p = self.find(rest)
                if p not in self.bins: self.bins[p] = open(p, 'rb').read()
                self.img.extend(self.bins[p])
            elif op == 'inform':
                a = split_args(rest)
                if self.expr(a[0]) >= 2 and not self.undef and self.passno > 2:
                    raise AsmError('inform: ' + rest)
            elif op in ('opt', 'end'): pass
            else: raise AsmError('unknown op %r' % op)
        if conds: raise AsmError('unterminated IF in ' + str(lines[0][:2]))

    def warn(self, m): self.warnings.add('%s:%d: %s' % (self.where + (m,)))
    def read_patches(self, path):
        cur = None
        for l in open(path).read().split('\n'):
            if l.startswith('#'): continue
            if l.startswith('@'):
                how, _, arg = l[1:].partition(' ')
                if how == 'file': cur = self.patches.setdefault(arg.strip().lower(), []); body = None
                elif how in ('before', 'after', 'replace'): body = []; cur.append((how, ' '.join(arg.split()), body))
                else: sys.exit('bad patch directive: ' + l)
            elif l.strip(): body.append(l)
    def overrides(self, path):
        for l in open(path):
            l = l.split('#')[0].strip()
            if not l: continue
            n, _, v = (x.strip() for x in l.partition('=')); n, _, p = (x.strip().lower() for x in n.partition('@'))
            if p: self.scoped.setdefault(n, []).append((p, int(v, 0)))
            else: self.over[n] = v
    def assemble(self, maxpass=8):
        lines = self.load(self.main)
        while True:
            self.passno += 1; t = time.time()
            self.cur = dict(self.defines); self.labels = {}; self.macros = {}
            self.img = bytearray(); self.code = []; self.undef = set(); self.warnings = set()
            self.rs = 0; self.uid = 0; self.bare = {}; self.scope = ''; self.where = ('?', 0); self.stmt_pc = 0
            try: self.run(lines)
            except Exception as e:
                sys.exit('%s:%d: %s: %s (pass %d)' % (self.where + (type(e).__name__, e, self.passno)))
            same = self.cur == self.syms
            print('pass %d: image %d bytes, %d instructions, %d undefined, %.1fs' % (
                self.passno, len(self.img), len(self.code), len(self.undef), time.time() - t), file=sys.stderr)
            self.syms = self.cur
            if same: break
            if self.passno >= maxpass: sys.exit('did not converge')
        if set(self.over) - self.used: sys.exit('overrides never applied: %s' % sorted(set(self.over) - self.used))
        for w in sorted(self.warnings): print('warning:', w, file=sys.stderr)
        if self.undef:
            print('UNDEFINED:', sorted(self.undef)[:40], file=sys.stderr); sys.exit(1)

if __name__ == '__main__':
    root, out = sys.argv[1:3]
    defs = {'release': 1}
    wide = [d[1:] for d in sys.argv[3:] if d[0] == '@']
    for d in sys.argv[3:]:
        if d[0] == '@': continue
        k, _, v = d.partition('='); defs[k.lower()] = int(v or 1)
    a = Asm(root, 'tanglewd.asm', defs)
    for w in wide: (a.read_patches if 'patch' in w else a.overrides)(w)
    a.assemble()
    if a.patches: sys.exit('patched files never used: %s' % sorted(a.patches))
    pickle.dump({'img': bytes(a.img), 'code': a.code, 'labels': a.labels, 'syms': a.syms}, open(out, 'wb'))
