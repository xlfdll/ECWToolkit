import sys,struct,random,pefile
from unicorn import *
from unicorn.x86_const import *
drv, infile, outfile = sys.argv[1:4]
p=pefile.PE(drv); base=p.OPTIONAL_HEADER.ImageBase; size=(p.OPTIONAL_HEADER.SizeOfImage+0xfff)&~0xfff
mu=Uc(UC_ARCH_X86,UC_MODE_32); mu.mem_map(base,size)
for s in p.sections:
    d=s.get_data(); mu.mem_write(base+s.VirtualAddress,d[:s.Misc_VirtualSize] if s.Misc_VirtualSize<len(d) else d)
STACK=0x7f000000; mu.mem_map(STACK-0x100000,0x100000); RET=0x7e000000; mu.mem_map(RET,0x1000)
def call(fn,arg):
    sp=STACK-0x1000; mu.mem_write(sp,struct.pack('<II',RET,arg)); mu.reg_write(UC_X86_REG_ESP,sp)
    mu.emu_start(fn,RET)
call(0x329c9,0); call(0x3280d,0)
src=open(infile,'rb').read(); res=bytearray(); off=0
while off+8+2048<=len(src):
    ch,rv=struct.unpack_from('<ii',src,off); dry=src[off+8:off+8+2048]; off+=8+2048
    mu.mem_write(0x53190,dry); mu.mem_write(0x53990,dry)
    flags=(ch&3)|((rv&3)<<8); mu.mem_write(0x56190,struct.pack('<I',flags))
    if flags&3: call(0x32860,flags)
    if flags&0x300: call(0x32aa0,flags)
    res+=mu.mem_read(0x53190,2048)
open(outfile,'wb').write(res)
