import sys,struct,random,math
random.seed(int(sys.argv[2])); f=open(sys.argv[1],'wb')
modes=[(c,r) for c in range(4) for r in range(4)]
for blk in range(int(sys.argv[3])):
    c,r=modes[(blk//40)%16] if sys.argv[4]=='cycle' else tuple(map(int,sys.argv[4].split(',')))
    amp=random.choice([100,3000,30000,200000,2**30])
    vals=[]
    for n in range(256):
        if random.random()<0.1: vals+= [random.randint(-amp,amp), random.randint(-amp,amp)]
        else:
            t=blk*256+n; vals+=[int(amp*0.5*math.sin(t*0.03)), int(amp*0.5*math.cos(t*0.017))]
    f.write(struct.pack('<ii',c,r)+struct.pack('<512i',*vals))
