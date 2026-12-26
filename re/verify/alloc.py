"""Compares the library's voice allocation with the driver's alloc_voice (0x33949).
Usage: python alloc.py sbpci.sys ./alloctest CASES"""
import sys,struct,random,subprocess,pefile
from unicorn import *
from unicorn.x86_const import *
drv,exe,N=sys.argv[1],sys.argv[2],int(sys.argv[3])
p=pefile.PE(drv); base=p.OPTIONAL_HEADER.ImageBase; size=(p.OPTIONAL_HEADER.SizeOfImage+0xfff)&~0xfff
mu=Uc(UC_ARCH_X86,UC_MODE_32); mu.mem_map(base,size)
for s in p.sections:
    d=s.get_data(); mu.mem_write(base+s.VirtualAddress,d[:s.Misc_VirtualSize] if s.Misc_VirtualSize<len(d) else d)
STACK=0x7f000000; mu.mem_map(STACK-0x100000,0x100000); RET=0x7e000000; mu.mem_map(RET,0x1000)
VOICES,STRIDE,MIX=0xa2860,0xe3,0x54190
mu.mem_write(0xa2828,struct.pack('<I',128))
r=random.Random(5); cases=[]; expect=[]
for c in range(N):
    nfree=r.choice([0,0,0,1,3])
    prios=r.choice([[0x1a90,0,-6800],[0,-6800],[-6800],[0x1a90]])
    lines=[]
    for i in range(128):
        used=1
        prio=r.choice(prios); age=r.choice([r.randint(0,40),r.randint(0,0xffff)])
        active=1 if r.random()<0.8 else 0; killing=1 if r.random()<0.15 else 0
        gain=r.choice([0x3a800000,0x3c000000,0x37800000,0x3e000000])
        lines.append([used,prio,age,active,killing,gain])
    for i in r.sample(range(128),nfree): lines[i][0]=0
    for i,(used,prio,age,active,killing,gain) in enumerate(lines):
        va=VOICES+i*STRIDE
        mu.mem_write(va+0x10,bytes([i])); mu.mem_write(va+0x16,struct.pack('<h',prio if used else -0x7f80)); mu.mem_write(va+0x1a,struct.pack('<H',age))
        flags=(1 if active else 0)|(0x80000000 if killing else 0)
        mu.mem_write(MIX+i*64,struct.pack('<I',flags)); mu.mem_write(MIX+i*64+0x18,struct.pack('<I',gain)); mu.mem_write(MIX+i*64+0x1c,struct.pack('<I',0))
    sp=STACK-0x1000; mu.mem_write(sp,struct.pack('<I',RET)); mu.reg_write(UC_X86_REG_ESP,sp); mu.emu_start(0x33949,RET)
    ret=mu.reg_read(UC_X86_REG_EAX); pick=(ret-VOICES)//STRIDE
    ramped=[i for i in range(128) if struct.unpack('<I',bytes(mu.mem_read(MIX+i*64+0x1c,4)))[0]==0x100]
    expect.append(' '.join(map(str,[pick]+ramped)))
    cases.append('\n'.join(' '.join(map(str,l)) for l in lines))
out=subprocess.run([exe],input='\n'.join(cases)+'\n',capture_output=True,text=True).stdout.split('\n')
bad=[i for i in range(N) if out[i].strip()!=expect[i]]
print(f"{N} cases, {len(bad)} differ")
for i in bad[:5]: print("  lib:",out[i],"\n  drv:",expect[i])
