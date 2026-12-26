"""Compares the library's envelope, LFO and pitch functions with the driver's.
Usage: python core.py sbpci.sys ./coretest CASES"""
import sys,struct,random,subprocess,pefile
from unicorn import *
from unicorn.x86_const import *
drv,exe,N=sys.argv[1],sys.argv[2],int(sys.argv[3])
p=pefile.PE(drv); base=p.OPTIONAL_HEADER.ImageBase; size=(p.OPTIONAL_HEADER.SizeOfImage+0xfff)&~0xfff
mu=Uc(UC_ARCH_X86,UC_MODE_32); mu.mem_map(base,size)
for s in p.sections:
    d=s.get_data(); mu.mem_write(base+s.VirtualAddress,d[:s.Misc_VirtualSize] if s.Misc_VirtualSize<len(d) else d)
STACK=0x7f000000; mu.mem_map(STACK-0x100000,0x100000); RET=0x7e000000; mu.mem_map(RET,0x1000)
DATA=0x7d000000; mu.mem_map(DATA,0x10000); ENV,PAR,CH,LFO=DATA,DATA+0x100,DATA+0x200,DATA+0x400
def call(fn,*args):
    sp=STACK-0x1000; mu.mem_write(sp,struct.pack('<I%dI'%len(args),RET,*[a&0xffffffff for a in args]))
    mu.reg_write(UC_X86_REG_ESP,sp); mu.emu_start(fn,RET); return mu.reg_read(UC_X86_REG_EAX)
r=random.Random(11); cases=[]; expect=[]
def rnd_env():
    return [r.choice([r.randint(-5000,5000),r.randint(-2**31,2**31-1)]), r.randint(0,127*65024), r.randint(-1000,127*65024),
            r.randint(0,7), r.randint(0,65535), r.randint(-300,300)]
for i in range(N):
    kind=r.choice('EEEEELLP')
    if kind=='E':
        op=r.randint(0,4); e=rnd_env(); prm=[r.randint(0,255) if r.random()<0.3 else r.randint(0,127) for _ in range(14)]
        prm[13]=r.choice([0,1,2,r.randint(0,255)]); cc72,cc73,vel,key=r.randint(0,127),r.randint(0,127),r.randint(1,127),r.randint(0,127)
        if op==4: key=r.randint(-200,300)
        mu.mem_write(ENV,struct.pack('<iiiBHh',*e)); mu.mem_write(PAR,bytes(prm))
        ch=bytearray(0x200); ch[0x48]=cc72; ch[0x49]=cc73; mu.mem_write(CH,bytes(ch))
        mu.mem_write(0xa283c,struct.pack('<I',CH)); mu.mem_write(0xa2840,struct.pack('<h',vel)); mu.mem_write(0xa2824,struct.pack('<i',key))
        if op==0: call(0x35520,ENV,PAR)
        elif op==1: call(0x35804,ENV,PAR)
        elif op==2: call(0x35671,ENV,PAR,vel)
        elif op==3: call(0x35914,ENV,PAR,vel)
        else: call(0x356f9,ENV,key&0xffff)
        o=struct.unpack('<iiiBHh',bytes(mu.mem_read(ENV,17)))
        cases.append('E %d %s'%(op,' '.join(map(str,e+prm+[cc72,cc73,vel,key])))); expect.append(' '.join(map(str,o)))
    elif kind=='L':
        op=r.randint(0,1)
        if op==0:
            v=[r.randint(0,255) for _ in range(4)]; mu.mem_write(PAR,bytes(v)); mu.mem_write(LFO,bytes(12)); call(0x3574e,LFO,PAR)
            cases.append('L 0 %s'%' '.join(map(str,v)))
        else:
            v=[r.randint(0,65535),r.randint(0,17000),r.randint(-32768,32767),r.randint(-200,32767),r.randint(-300,3000),r.randint(0,32640),r.randint(0,127)]
            mu.mem_write(LFO,struct.pack('<HHhhhh',*v[:6])); call(0x357a7,LFO,v[6] | 0x12340000)
            cases.append('L 1 %s'%' '.join(map(str,v)))
        o=struct.unpack('<HHhhhh',bytes(mu.mem_read(LFO,12))); expect.append(' '.join(map(str,o)))
    else:
        pv=r.choice([r.randint(-0x5000,0x5000),r.randint(-70000,70000)]); f=call(0x3592f,pv)
        cases.append('P %d'%pv); expect.append(str(f))
out=subprocess.run([exe],input='\n'.join(cases)+'\n',capture_output=True,text=True).stdout.split('\n')
bad=[i for i in range(len(cases)) if out[i].strip()!=expect[i]]
print(f"{len(cases)} cases, {len(bad)} differ")
for i in bad[:8]: print(" case:",cases[i],"\n  lib:",out[i],"\n  drv:",expect[i])
