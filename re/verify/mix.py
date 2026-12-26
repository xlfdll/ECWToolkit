"""Compares the library's mixer pass with the driver's (0x32380).
Usage: python mix.py sbpci.sys ./mixtest CASES BLOCKS [FPCW]"""
import sys,struct,random,subprocess,math,pefile
from unicorn import *
from unicorn.x86_const import *
drv,exe,N,BLOCKS=sys.argv[1],sys.argv[2],int(sys.argv[3]),int(sys.argv[4])
FPCW=int(sys.argv[5],16) if len(sys.argv)>5 else 0x27f
p=pefile.PE(drv); base=p.OPTIONAL_HEADER.ImageBase; size=(p.OPTIONAL_HEADER.SizeOfImage+0xfff)&~0xfff
mu=Uc(UC_ARCH_X86,UC_MODE_32); mu.mem_map(base,size)
for s in p.sections:
    d=s.get_data(); mu.mem_write(base+s.VirtualAddress,d[:s.Misc_VirtualSize] if s.Misc_VirtualSize<len(d) else d)
STACK=0x7f000000; mu.mem_map(STACK-0x100000,0x100000); RET=0x7e000000; mu.mem_map(RET,0x1000)
SMP=0x40000000; NF=1<<18; mu.mem_map(SMP,NF*2+0x10000)
MIX=0x54190
r=random.Random(int(sys.argv[6]) if len(sys.argv)>6 else 3)
bad_total=0
for case in range(N):
    fr=[max(-32768,min(32767,int(20000*math.sin(i*0.01*(1+case%5))+r.randint(-3000,3000)))) for i in range(NF)]
    mu.mem_write(SMP,struct.pack('<%dh'%NF,*fr)); mu.mem_write(0xa282c,struct.pack('<I',SMP))
    slots=[]
    for i in range(128):
        active=1 if r.random()<0.85 else 0; looped=r.randint(0,1); killing=1 if r.random()<0.1 else 0; bus=r.randint(0,4)
        inc=r.choice([r.randint(0x800,0x30000),r.randint(0x10000,0x80000),0x10000])
        end=r.choice([r.randint(1,40),r.randint(40,3000),r.randint(3000,60000)]); b=r.randint(0,NF-end-70000)
        pos=r.randint(0,0xffff)    # under one frame, as after every block
        if (pos>>12)>=end*16: pos=0
        ll=r.choice([r.randint(1,end*16),end*16,r.randint(1,64)]); lb=b+r.randint(0,40000)
        gain=r.choice([0x3a800000,0x3a7fffff,0x37800000,r.randint(0x37800000,0x3f7ff800),r.randint(0x3c000000,0x3f000000)])
        target=r.choice([0x37800000,r.randint(0x37800000,0x3f7ff800),gain])
        ramp=(target-gain)>>8; pending=1 if r.random()<0.5 else 0
        slots.append([active,looped,killing,bus,b,end*16,pos,inc,lb,ll,gain,ramp,pending])
    for i,(active,looped,killing,bus,b,end16,pos,inc,lb,ll,gain,ramp,pending) in enumerate(slots):
        flags=(1 if active else 0)|(2 if looped else 0)|(bus<<8)|(0x80000000 if killing else 0)
        mu.mem_write(MIX+i*64,struct.pack('<11I',flags,SMP+b*2,0,end16,inc,pos,gain&0xffffffff,0x100 if pending else 0,ramp&0xffffffff,SMP+lb*2,ll))
    mu.mem_write(0x56190,struct.pack('<I',0))
    expect=[]
    for blk in range(BLOCKS):
        mu.reg_write(UC_X86_REG_FPCW,FPCW)
        sp=STACK-0x1000; mu.mem_write(sp,struct.pack('<I',RET)); mu.reg_write(UC_X86_REG_ESP,sp); mu.emu_start(0x32380,RET)
        out=struct.unpack('<512i',bytes(mu.mem_read(0x53190,2048)))
        expect.append(' '.join(map(str,out)))
        for i in range(128):
            f,bp,_,e16,inc,pos,g=struct.unpack('<7I',bytes(mu.mem_read(MIX+i*64,28)))
            expect.append('%d %d %d %d %d'%(f&1,(bp-SMP)//2,e16,pos,struct.unpack('<i',struct.pack('<I',g))[0]))
    inp=[str(NF)]+list(map(str,fr))+[str(BLOCKS)]+[' '.join(map(str,s)) for s in slots]
    got=subprocess.run([exe],input='\n'.join(inp)+'\n',capture_output=True,text=True).stdout.split('\n')
    bad=[k for k in range(len(expect)) if got[k].strip()!=expect[k].strip()]
    bad_total+=len(bad)
    if bad:
        k=bad[0]; blk,line=divmod(k,129)
        print(f"case {case}: {len(bad)} lines differ; first block {blk} line {line}")
        if line==0:
            a=got[k].split(); e=expect[k].split(); d=[j for j in range(512) if a[j]!=e[j]]
            print(f"  {len(d)} output values differ, at {d[:12]}, first at {d[0]}: lib {a[d[0]]} drv {e[d[0]]}; max diff {max(abs(int(a[j])-int(e[j])) for j in d)}")
        else:
            print("  slot",line-1,slots[line-1],"\n  lib:",got[k],"\n  drv:",expect[k])
print(f"{N} cases x {BLOCKS} blocks: {bad_total} lines differ")
