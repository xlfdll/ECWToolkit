"""Minimal PE/COFF reader + DEC Alpha AXP disassembler for NT Alpha binaries."""
import struct, sys, re

R = ['v0','t0','t1','t2','t3','t4','t5','t6','t7','s0','s1','s2','s3','s4','s5','fp',
     'a0','a1','a2','a3','a4','a5','t8','t9','t10','t11','ra','t12','at','gp','sp','zero']

MEM = {0x08:'lda',0x09:'ldah',0x0A:'ldbu',0x0B:'ldq_u',0x0C:'ldwu',0x0D:'stw',0x0E:'stb',0x0F:'stq_u',
       0x20:'ldf',0x21:'ldg',0x22:'lds',0x23:'ldt',0x24:'stf',0x25:'stg',0x26:'sts',0x27:'stt',
       0x28:'ldl',0x29:'ldq',0x2A:'ldl_l',0x2B:'ldq_l',0x2C:'stl',0x2D:'stq',0x2E:'stl_c',0x2F:'stq_c'}
BR = {0x30:'br',0x31:'fbeq',0x32:'fblt',0x33:'fble',0x34:'bsr',0x35:'fbne',0x36:'fbge',0x37:'fbgt',
      0x38:'blbc',0x39:'beq',0x3A:'blt',0x3B:'ble',0x3C:'blbs',0x3D:'bne',0x3E:'bge',0x3F:'bgt'}
OP = {0x10:{0x00:'addl',0x02:'s4addl',0x09:'subl',0x0B:'s4subl',0x0F:'cmpbge',0x12:'s8addl',0x1B:'s8subl',
            0x1D:'cmpult',0x20:'addq',0x22:'s4addq',0x29:'subq',0x2B:'s4subq',0x2D:'cmpeq',0x32:'s8addq',
            0x3B:'s8subq',0x3D:'cmpule',0x4D:'cmplt',0x6D:'cmple',0x40:'addl/v',0x60:'addq/v'},
      0x11:{0x00:'and',0x08:'bic',0x14:'cmovlbs',0x16:'cmovlbc',0x20:'bis',0x24:'cmoveq',0x26:'cmovne',
            0x28:'ornot',0x40:'xor',0x44:'cmovlt',0x46:'cmovge',0x48:'eqv',0x64:'cmovle',0x66:'cmovgt'},
      0x12:{0x02:'mskbl',0x06:'extbl',0x0B:'insbl',0x12:'mskwl',0x16:'extwl',0x1B:'inswl',0x22:'mskll',
            0x26:'extll',0x2B:'insll',0x30:'zap',0x31:'zapnot',0x32:'mskql',0x34:'srl',0x36:'extql',
            0x39:'sll',0x3B:'insql',0x3C:'sra',0x52:'mskwh',0x57:'inswh',0x5A:'extwh',0x62:'msklh',
            0x67:'inslh',0x6A:'extlh',0x72:'mskqh',0x77:'insqh',0x7A:'extqh'},
      0x13:{0x00:'mull',0x20:'mulq',0x30:'umulh',0x40:'mull/v',0x60:'mulq/v'}}

def sx(v, bits):
    return v - (1 << bits) if v & (1 << (bits - 1)) else v

def dis(w, pc):
    op = w >> 26; ra = (w >> 21) & 31; rb = (w >> 16) & 31
    if op in MEM:
        d = sx(w & 0xFFFF, 16)
        return f"{MEM[op]:7} {R[ra]}, {d:#x}({R[rb]})", ('mem', op, ra, rb, d)
    if op in BR:
        t = pc + 4 + sx(w & 0x1FFFFF, 21) * 4
        return f"{BR[op]:7} {R[ra]}, {t:#x}", ('br', op, ra, t)
    if op == 0x1A:
        f = ['jmp', 'jsr', 'ret', 'jsr_co'][(w >> 14) & 3]
        return f"{f:7} {R[ra]}, ({R[rb]})", ('jmp', f, ra, rb)
    if op in OP:
        fn = (w >> 5) & 0x7F; rc = w & 31
        name = OP[op].get(fn, f'op{op:x}.{fn:x}')
        b = f"#{(w >> 13) & 0xFF}" if w & 0x1000 else R[rb]
        return f"{name:7} {R[ra]}, {b}, {R[rc]}", ('op', name, ra, b, rc)
    if op == 0:
        return f"call_pal {w & 0x3FFFFFF:#x}", ('pal',)
    if op == 0x18:
        return f"misc    {w & 0xFFFF:#x}", ('misc',)
    return f".long   {w:#010x}", ('?',)

class PE:
    def __init__(self, path):
        d = self.d = open(path, 'rb').read()
        pe = struct.unpack_from('<I', d, 0x3C)[0]
        assert d[pe:pe + 4] == b'PE\0\0'
        self.machine, nsec, _, self.symptr, self.nsym, optsz, _ = struct.unpack_from('<HHIIIHH', d, pe + 4)
        opt = pe + 24
        self.base = struct.unpack_from('<I', d, opt + 28)[0]
        self.dirs = [struct.unpack_from('<II', d, opt + 96 + 8 * i) for i in range(16)]
        self.secs = []
        for i in range(nsec):
            o = opt + optsz + 40 * i
            name = d[o:o + 8].rstrip(b'\0').decode()
            vsz, va, rsz, raw = struct.unpack_from('<IIII', d, o + 8)
            self.secs.append((name, va, vsz, raw, rsz))
        self.imports = {}
        self._imports()
        self.syms = {}
        self._syms()

    def off(self, rva):
        for n, va, vsz, raw, rsz in self.secs:
            if va <= rva < va + max(vsz, rsz):
                return raw + rva - va
        return None

    def u32(self, rva):
        return struct.unpack_from('<I', self.d, self.off(rva))[0]

    def cstr(self, rva, wide=False):
        o = self.off(rva)
        if o is None: return None
        if wide:
            e = o
            while self.d[e:e + 2] != b'\0\0': e += 2
            return self.d[o:e].decode('utf-16-le', 'replace')
        e = self.d.index(b'\0', o)
        return self.d[o:e].decode('latin-1')

    def _imports(self):
        rva = self.dirs[1][0]
        while rva:
            ilt, _, _, name, iat = struct.unpack_from('<IIIII', self.d, self.off(rva))
            if not name: break
            dll = self.cstr(name)
            i = 0
            src = ilt or iat
            while True:
                e = self.u32(src + 4 * i)
                if not e: break
                fn = f"ord{e & 0xFFFF}" if e & 0x80000000 else self.cstr(e + 2)
                self.imports[self.base + iat + 4 * i] = f"{dll}!{fn}"
                i += 1
            rva += 20

    def _syms(self):
        if not self.symptr: return
        strtab = self.symptr + 18 * self.nsym
        i = 0
        while i < self.nsym:
            o = self.symptr + 18 * i
            raw = self.d[o:o + 8]
            if raw[:4] == b'\0\0\0\0':
                so = strtab + struct.unpack_from('<I', raw, 4)[0]
                name = self.d[so:self.d.index(b'\0', so)].decode('latin-1')
            else:
                name = raw.rstrip(b'\0').decode('latin-1')
            val, sec, typ, cls, aux = struct.unpack_from('<IhHBB', self.d, o + 8)
            if sec > 0:
                va = self.base + val  # NT Alpha linker stores RVAs here
                self.syms.setdefault(va, name)
            i += 1 + aux
        self.byname = {v: k for k, v in self.syms.items()}

    def name(self, va):
        return self.syms.get(va) or self.imports.get(va)

    def disasm(self, start, end):
        """Disassemble [start, end) VA, tracking ldah/lda pairs to resolve addresses."""
        regs = {}
        out = []
        for pc in range(start, end, 4):
            w = self.u32(pc - self.base)
            text, info = dis(w, pc)
            note = ''
            if info[0] == 'mem':
                _, op, ra, rb, d = info
                if op == 0x09:
                    regs[ra] = ((regs.get(rb, 0) if rb != 31 else 0) + (d << 16)) & 0xFFFFFFFF
                    regs_valid = True
                elif rb in regs or rb == 31:
                    a = ((regs.get(rb, 0) if rb != 31 else 0) + d) & 0xFFFFFFFF
                    if op == 0x08:
                        regs[ra] = a
                        note = self.describe(a)
                    else:
                        note = self.describe(a)
                        if op in (0x28, 0x29):
                            v = None
                            if self.off(a - self.base) is not None and a - self.base < 0x10000000:
                                v = self.u32(a - self.base)
                            if v is not None: regs[ra] = v
                            else: regs.pop(ra, None)
                        elif op in MEM and MEM[op].startswith('ld'):
                            regs.pop(ra, None)
                else:
                    if MEM[op].startswith('ld') or op == 0x08 : regs.pop(ra, None)
            elif info[0] == 'jmp':
                if info[1] == 'jsr':
                    n = self.imports.get(self._last_load) if hasattr(self, '_last_load') else None
                    note = n or ''
            elif info[0] == 'br':
                n = self.name(info[3])
                if n: note = n
            elif info[0] == 'op':
                regs.pop(info[4], None)
            if info[0] == 'mem' and info[1] in (0x28,):
                self._last_load = ((regs.get(info[3], 0) if info[3] != 31 else 0) + info[4]) & 0xFFFFFFFF if info[3] in regs or info[3]==31 else None
            lbl = self.syms.get(pc)
            if lbl: out.append(f"\n{lbl}:")
            out.append(f"  {pc:08x}: {w:08x}  {text:34} {('; ' + note) if note else ''}")
        return '\n'.join(out)

    def describe(self, a):
        n = self.name(a)
        if n: return n
        rva = a - self.base
        o = self.off(rva) if 0 <= rva < 0x1000000 else None
        if o is None: return ''
        s = self.d[o:o + 80]
        if len(s) > 4 and s[1] == 0 and 32 <= s[0] < 127:
            t = self.cstr(rva, True)
            if t and len(t) >= 2: return 'L"' + t[:60] + '"'
        if 32 <= s[0] < 127:
            t = self.cstr(rva)
            if t and len(t) >= 3 and all(32 <= ord(c) < 127 for c in t): return '"' + t[:60] + '"'
        return f'[{a:#x}]'

if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf-8")
    p = PE(sys.argv[1])
    cmd = sys.argv[2]
    if cmd == 'info':
        print(f"machine {p.machine:#x} base {p.base:#x} nsym {p.nsym}")
        for s in p.secs: print(s)
        for k, v in sorted(p.imports.items()): print(f"{k:#x} {v}")
    elif cmd == 'syms':
        pat = sys.argv[3] if len(sys.argv) > 3 else '.'
        for k, v in sorted(p.syms.items()):
            if re.search(pat, v): print(f"{k:#x} {v}")
    elif cmd == 'func':
        va = p.byname[sys.argv[3]] if not sys.argv[3].startswith('0x') else int(sys.argv[3], 16)
        nxt = min([k for k in p.syms if k > va and p.syms[k][:1] not in '$.' ] + [va + 0x800])
        print(p.disasm(va, nxt))
    elif cmd == 'range':
        print(p.disasm(int(sys.argv[3], 16), int(sys.argv[4], 16)))
    elif cmd == 'xref':
        tgt = int(sys.argv[3], 16)
        for n, va, vsz, raw, rsz in p.secs:
            if n != '.text': continue
            hi = None
            for pc in range(p.base + va, p.base + va + vsz, 4):
                w = p.u32(pc - p.base); op = w >> 26
                if op in (0x08, 0x28, 0x29, 0x09):
                    ra=(w>>21)&31; rb=(w>>16)&31; d=sx(w&0xFFFF,16)
                    for back in range(1, 12):
                        w2 = p.u32(pc - p.base - 4*back)
                        if w2 >> 26 == 0x09 and (w2 >> 21) & 31 == rb and (w2>>16)&31 == 31:
                            a = ((sx(w2 & 0xFFFF,16) << 16) + d) & 0xFFFFFFFF
                            if a == tgt:
                                f = max([k for k in p.syms if k <= pc and p.syms[k][:1] not in '$.'], default=0)
                                print(f"{pc:#x} in {p.syms.get(f)}")
                            break
