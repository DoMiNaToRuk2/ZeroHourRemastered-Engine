# Read-only extraction of .wav/.mp3 entries from BIG archives into <out>/<archive>/<path>.
import struct, sys, os
out=sys.argv[1]
n_total=0;b_total=0
for b in sys.argv[2:]:
    with open(b,'rb') as f:
        hdr=f.read(16)
        n=struct.unpack('>I',hdr[8:12])[0]; hsize=struct.unpack('>I',hdr[12:16])[0]
        data=f.read(hsize-16); p=0; es=[]
        for i in range(n):
            off,size=struct.unpack('>II',data[p:p+8]);p+=8
            e=data.index(b'\0',p);name=data[p:e].decode('latin1');p=e+1
            es.append((name,off,size))
        for name,off,size in es:
            if not name.lower().endswith(('.wav','.mp3')): continue
            dst=os.path.join(out,os.path.basename(b),*name.split(chr(92)))
            os.makedirs(os.path.dirname(dst),exist_ok=True)
            f.seek(off); blob=f.read(size)
            with open(dst,'wb') as g: g.write(blob)
            n_total+=1;b_total+=size
print(n_total,b_total)
