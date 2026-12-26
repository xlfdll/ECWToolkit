import sys,re,pefile,capstone
p=pefile.PE(sys.argv[1]); base=p.OPTIONAL_HEADER.ImageBase
md=capstone.Cs(capstone.CS_ARCH_X86,capstone.CS_MODE_32)
text=[s for s in p.sections if s.Name.startswith(b'.text')][0]
code=text.get_data(); tva=base+text.VirtualAddress
imps={i.address:(e.dll.decode()+'!'+(i.name.decode() if i.name else f'ord{i.ordinal}')) for e in p.DIRECTORY_ENTRY_IMPORT for i in e.imports}
def s_at(va):
    try: b=p.get_data(va-base,200)
    except Exception: return None
    m=re.match(rb'[\x20-\x7e\n\t]{4,}',b)
    return m.group().decode() if m else None
cmd=sys.argv[2]
if cmd=='xref':   # find code referencing a VA (imm or disp)
    tgt=int(sys.argv[3],16)
    for ins in md.disasm(code,tva):
        if hex(tgt) in ins.op_str: print(f"{ins.address:#x}: {ins.mnemonic} {ins.op_str}")
elif cmd=='dis':
    a=int(sys.argv[3],16); n=int(sys.argv[4])
    off=a-tva
    for ins in md.disasm(code[off:off+n*8],a):
        n-=1
        if n<0: break
        note=''
        for m in re.findall(r'0x[0-9a-f]{5,}',ins.op_str):
            v=int(m,16)
            if v in imps: note=imps[v]
            elif s_at(v): note=repr(s_at(v)[:70])
        print(f"{ins.address:#x}: {ins.mnemonic:6} {ins.op_str:40} {('; '+note) if note else ''}")
