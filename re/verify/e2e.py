"""End-to-end comparison: the same MIDI events through the library and through the
driver's own synth (bank loaded in place, MIDI dispatcher 0x3220A, block renderer 0x31F4C),
run in the Unicorn emulator. The integer output before clipping is compared.
Set E2E_FX="CHORUS REVERB" (0-3 each) to switch the effects on.
Usage: python e2e.py sbpci.sys ./e2etest BANK.ECW SEED BLOCKS [EVENTS_PER_BLOCK]"""
import sys,struct,random,subprocess,pefile
from unicorn import *
from unicorn.x86_const import *
drv,exe,bankpath,seed,BLOCKS=sys.argv[1],sys.argv[2],sys.argv[3],int(sys.argv[4]),int(sys.argv[5])
RATE=float(sys.argv[6]) if len(sys.argv)>6 else 1.5
p=pefile.PE(drv); base=p.OPTIONAL_HEADER.ImageBase; size=(p.OPTIONAL_HEADER.SizeOfImage+0xfff)&~0xfff
mu=Uc(UC_ARCH_X86,UC_MODE_32); mu.mem_map(base,size)
for s in p.sections:
    d=s.get_data(); mu.mem_write(base+s.VirtualAddress,d[:s.Misc_VirtualSize] if s.Misc_VirtualSize<len(d) else d)
STACK=0x7f000000; mu.mem_map(STACK-0x100000,0x100000); RET=0x7e000000; mu.mem_map(RET,0x1000)
bank=open(bankpath,'rb').read(); BANK=0x40000000
# zeroed memory after the bank: at extreme pitch the driver's end check overflows and a
# voice runs past the end of the sample data (the library reads zeros there)
mu.mem_map(BANK,0x20000000); mu.mem_write(BANK,bank)
DEV=0x7d000000; mu.mem_map(DEV,0x1000)
def _bad(uc,access,addr,size,value,ud):
    esi=uc.reg_read(UC_X86_REG_ESI); print(f"driver read unmapped memory at {addr:#x} (eip {uc.reg_read(UC_X86_REG_EIP):#x})", "slot", (esi-0x54190)//64, [hex(x) for x in struct.unpack("<11I",bytes(uc.mem_read(esi,44)))]); return False
mu.hook_add(UC_HOOK_MEM_READ_UNMAPPED|UC_HOOK_MEM_WRITE_UNMAPPED,_bad)
def call(fn,*args):
    sp=STACK-0x1000; mu.mem_write(sp,struct.pack('<I%dI'%len(args),RET,*args))
    mu.reg_write(UC_X86_REG_ESP,sp); mu.reg_write(UC_X86_REG_FPCW,0x27f); mu.emu_start(fn,RET)
# the loader's tail: synth init and table pointers (0x3153F-0x3162A)
mu.reg_write(UC_X86_REG_ESI,BANK); mu.reg_write(UC_X86_REG_EDI,DEV); mu.reg_write(UC_X86_REG_ESP,STACK-0x2000)
mu.emu_start(0x3153f,0x3162a)
import os
CHORUS,REVERB=(int(x) for x in os.environ.get('E2E_FX','0 0').split())
mu.mem_write(0x56190,struct.pack('<I',CHORUS|(REVERB<<8)))
r=random.Random(seed); events=[]
held=[set() for _ in range(16)]
for blk in range(BLOCKS):
    n=0
    while r.random()<RATE/(1+n): n+=1
    for _ in range(n):
        ch=r.choice([0,1,2,3,9,9,4,5,6,15]); k=r.random()
        if k<0.45:
            key=r.randint(28,96); events.append((blk,0x90|ch,key,r.randint(1,127))); held[ch].add(key)
        elif k<0.75 and held[ch]:
            key=r.choice(sorted(held[ch])); held[ch].discard(key); events.append((blk,0x80|ch,key,r.randint(0,127)))
        elif k<0.80: events.append((blk,0xE0|ch,r.randint(0,127),r.randint(0,127)))
        elif k<0.84: events.append((blk,0xC0|ch,r.randint(0,127),0))
        elif k<0.86: events.append((blk,0xD0|ch,r.randint(0,127),0))
        elif k<0.88: events.append((blk,0xA0|ch,r.randint(0,127),r.randint(0,127)))
        else:
            cc=r.choice([1,7,10,11,64,64,66,67,72,73,0,32,101,100,6,121,123,120,98,99,91,93,126])
            v=r.randint(0,127)
            if cc in (0,32): v=r.choice([0,0,8,16,100,v])
            if cc in (101,100): v=r.choice([0,0,1,127])
            if cc in (120,123,121,126): v=0
            events.append((blk,0xB0|ch,cc,v))
import os
if os.environ.get('E2E_DUMP'): open(os.environ['E2E_DUMP'],'w').write(repr(events))
expect=[]; ei=0; peak=0
for blk in range(BLOCKS):
    try:
        while ei<len(events) and events[ei][0]<=blk:
            _,st,d1,d2=events[ei]; call(0x3220a,st|(d1<<8)|(d2<<16)); ei+=1
        call(0x31f4c,0)
    except UcError as e:
        print(f"the emulated driver failed at block {blk} after event {events[ei-1] if ei else None}: {e}"); sys.exit(3)
    expect.append(' '.join(map(str,struct.unpack('<512i',bytes(mu.mem_read(0x53190,2048))))))
    flags=bytes(mu.mem_read(0x54190,64*128)); peak=max(peak,sum(flags[64*i]&1 for i in range(128)))
inp='\n'.join('%d %d %d %d'%e for e in events)+'\nEND %d\n'%BLOCKS
got=subprocess.run([exe,bankpath,str(CHORUS),str(REVERB)],input=inp,capture_output=True,text=True).stdout.split('\n')
bad=[b for b in range(BLOCKS) if b>=len(got) or got[b].split()!=expect[b].split()]
nz=sum(1 for b in range(BLOCKS) if any(x!='0' for x in expect[b].split()))
print(f"{len(events)} events, {BLOCKS} blocks ({nz} with sound, up to {peak} voices sounding): {len(bad)} blocks differ")
if bad:
    b=bad[0]; a=got[b].split() if b<len(got) else []; e=expect[b].split()
    d=[j for j in range(512) if j>=len(a) or a[j]!=e[j]]
    print(f"  first at block {b}: {len(d)} values, first index {d[0]}: lib {a[d[0]] if d[0]<len(a) else '-'} drv {e[d[0]]}")
    print("  events up to then:",[x for x in events if x[0]<=b][-8:])
