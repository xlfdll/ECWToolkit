import re,sys
d=open(sys.argv[1],'rb').read(); pat=sys.argv[2] if len(sys.argv)>2 else '.'
for m in re.finditer(rb'[\x20-\x7e\t\r\n]{5,}',d):
    s=m.group().decode()
    if re.search(pat,s,re.I): print(f"A {m.start():06x} {s!r}")
for m in re.finditer(rb'(?:[\x20-\x7e]\x00){5,}',d):
    s=m.group().decode('utf-16-le')
    if re.search(pat,s,re.I): print(f"W {m.start():06x} {s!r}")
