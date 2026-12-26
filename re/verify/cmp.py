import sys,struct
a=open(sys.argv[1],'rb').read(); b=open(sys.argv[2],'rb').read()
n=min(len(a),len(b))//4; A=struct.unpack('<%di'%n,a[:n*4]); B=struct.unpack('<%di'%n,b[:n*4])
bad=[i for i in range(n) if A[i]!=B[i]]
print(f"{n} values, {len(bad)} differ", "" if not bad else f"first at block {bad[0]//512} frame {(bad[0]%512)//2} ch {bad[0]%2}: mine {A[bad[0]]} driver {B[bad[0]]}")
