"""Compares the library's voice_compute with the driver's compute_freq_filter_vol (0x34092).
Usage: python compute.py sbpci.sys ./computetest CASES"""
import sys,struct,random,subprocess,pefile
from unicorn import *
from unicorn.x86_const import *
drv,exe,N=sys.argv[1],sys.argv[2],int(sys.argv[3])
p=pefile.PE(drv); base=p.OPTIONAL_HEADER.ImageBase; size=(p.OPTIONAL_HEADER.SizeOfImage+0xfff)&~0xfff
mu=Uc(UC_ARCH_X86,UC_MODE_32); mu.mem_map(base,size)
for s in p.sections:
    d=s.get_data(); mu.mem_write(base+s.VirtualAddress,d[:s.Misc_VirtualSize] if s.Misc_VirtualSize<len(d) else d)
STACK=0x7f000000; mu.mem_map(STACK-0x100000,0x100000); RET=0x7e000000; mu.mem_map(RET,0x1000)
DATA=0x7d000000; mu.mem_map(DATA,0x10000); V,CH,LAY,PAT=DATA,DATA+0x1000,DATA+0x2000,DATA+0x3000
r=random.Random(17); cases=[]; expect=[]
for n in range(N):
    slot=r.randint(0,127)
    pitch=r.randint(-32768,32767); gstep=r.choice([0,0,r.randint(-3000,3000)]); gtarget=r.randint(-32768,32767)
    peo=r.randint(-32768,32767); ampoff=r.randint(-0x3000000,0x3000000)+0x38d40000; envgain=r.randint(0,0x6000000)
    dirty=r.randint(0,1); e0l=r.randint(0,127*65024); e0s=r.choice([0,1,2,3,4,5,6,7]); e2l=r.randint(0,127*65024); e2s=r.choice([1,2,3,4,4,5,6])
    lfo=r.randint(-16000,16000); ld=r.choice([0,r.randint(-128,127)]); pd=r.choice([0,r.randint(-128,127)])
    lpan=r.choice([r.randint(-64,63),r.randint(-64,63),0])
    cc7,cc10,cc11=r.randint(0,127),r.randint(0,127),r.randint(0,127); bend=r.randint(-32768,32767)
    mask=r.choice([0,0xffffffff,r.randint(0,0xffffffff)])
    vb=bytearray(0xe3)
    struct.pack_into('<III',vb,0,CH,LAY,PAT); vb[0x10]=slot
    struct.pack_into('<hhxxhh',vb,0x28,pitch,peo,gtarget,gstep)
    struct.pack_into('<i',vb,0x4a,ampoff); struct.pack_into('<i',vb,0x54,envgain); vb[0x60]=dirty
    struct.pack_into('<i',vb,0x66,e0l); vb[0x6e]=e0s; struct.pack_into('<i',vb,0xa8,e2l); vb[0xb0]=e2s
    struct.pack_into('<h',vb,0xc9,lfo); vb[0xde]=0xff
    mu.mem_write(V,bytes(vb))
    cb=bytearray(0x160); cb[7]=cc7; cb[10]=cc10; cb[11]=cc11; struct.pack_into('<h',cb,0x14b,bend); struct.pack_into('<I',cb,0x157,mask)
    mu.mem_write(CH,bytes(cb)); mu.mem_write(LAY,bytes([0,0,0,lpan&0xff])+bytes(8))
    mu.mem_write(PAT,bytes([pd&0xff,ld&0xff])+bytes(74))
    sp=STACK-0x1000; mu.mem_write(sp,struct.pack('<III',RET,V,PAT)); mu.reg_write(UC_X86_REG_ESP,sp); mu.emu_start(0x34092,RET)
    o=bytes(mu.mem_read(V,0xe3)); c=bytes(mu.mem_read(CH,0x160))
    expect.append('%d %d %d %d %d %d %d %d'%(struct.unpack_from('<h',o,0x28)[0],struct.unpack_from('<h',o,0x2a)[0],struct.unpack_from('<I',o,0x32)[0],
        struct.unpack_from('<H',o,0x52)[0],struct.unpack_from('<i',o,0x54)[0],o[0x60]&1,struct.unpack_from('<i',o,0x58)[0],struct.unpack_from('<I',c,0x157)[0]))
    cases.append(' '.join(map(str,[slot,pitch,gtarget,gstep,peo,ampoff,envgain,dirty,e0l,e0s,e2l,e2s,lfo,ld,pd,lpan,cc7,cc10,cc11,bend,mask])))
out=subprocess.run([exe],input='\n'.join(cases)+'\n',capture_output=True,text=True).stdout.split('\n')
bad=[i for i in range(N) if out[i].strip()!=expect[i]]
print(f"{N} cases, {len(bad)} differ")
for i in bad[:6]: print(" case:",cases[i],"\n  lib:",out[i],"\n  drv:",expect[i])
