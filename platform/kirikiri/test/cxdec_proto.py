# CxDec prototype (Python), a port of GARbro ArcFormats/KiriKiri/KiriKiriCx.cs (MIT, (C) morkt)
# plus a minimal XP3 index reader. Usage: cxdec_proto.py CXDEC.TPM ARCHIVE.xp3 MEMBER [N]
# (params below: Fate/hollow ataraxia, from GARbro Formats.dat). Verified: startup.tjs decrypts.
import sys, struct, zlib
M=0xffffffff
class Prog:
    def __init__(s, seed, cb): s.seed=seed; s.cb=cb; s.code=[]; s.len=0
    def rnd(s):
        seed=s.seed; s.seed=(1103515245*seed+12345)&M
        return (s.seed ^ (seed<<16) ^ (seed>>16))&M
    def nop(s,n):
        if s.len+n>0x80: return False
        s.len+=n; return True
    def emit(s,op,n=1):
        if s.len+n>0x80: return False
        s.len+=n; s.code.append(op); return True
    def u32(s,x):
        if s.len+4>0x80: return False
        s.len+=4; s.code.append(x); return True
    def run(s,h):
        eax=ebx=ecx=edi=0; st=[]; c=s.code; i=0
        while True:
            op=c[i]; i+=1
            if isinstance(op,tuple):
                op=op[0]; imm=c[i]; i+=1
            if op=='edi': edi=h
            elif op=='pushb': st.append(ebx)
            elif op=='popb': ebx=st.pop()
            elif op=='pushc': st.append(ecx)
            elif op=='popc': ecx=st.pop()
            elif op=='ebx=eax': ebx=eax
            elif op=='eax=edi': eax=edi
            elif op=='ecx=ebx': ecx=ebx
            elif op=='ecx&=f': ecx&=15
            elif op=='ebx>>1': ebx>>=1
            elif op=='eax<<1': eax=(eax<<1)&M
            elif op=='eax>>cl': eax>>=ecx
            elif op=='eax<<cl': eax=(eax<<ecx)&M
            elif op=='eax|=ebx': eax|=ebx
            elif op=='not': eax=~eax&M
            elif op=='neg': eax=-eax&M
            elif op=='dec': eax=(eax-1)&M
            elif op=='inc': eax=(eax+1)&M
            elif op=='add': eax=(eax+ebx)&M
            elif op=='sub': eax=(eax-ebx)&M
            elif op=='imul': eax=(eax*ebx)&M
            elif op=='addi': eax=(eax+imm)&M
            elif op=='subi': eax=(eax-imm)&M
            elif op=='andbi': ebx&=imm
            elif op=='andai': eax&=imm
            elif op=='xori': eax^=imm
            elif op=='movi': eax=imm
            elif op=='ind': eax=s.cb[eax]
            elif op=='ret': assert not st; return eax
class Cx:
    def __init__(s, cb, mask, off, pro, odd, even):
        s.cb=cb; s.mask=mask; s.off=off; s.pro=pro; s.odd=odd; s.even=even; s.progs={}
    def gen(s,seed):
        for stage in range(5,0,-1):
            p=Prog(seed,s.cb)
            if p.nop(5) and p.emit('edi',4) and s.body(p,stage) and p.nop(5) and p.emit('ret'): return p
            # note: GARbro's Clear() keeps the advanced seed
            seed=p.seed
        raise Exception('too big')
    def body(s,p,st):
        if st==1: return s.prolog(p)
        if not p.emit('pushb'): return False
        if p.rnd()&1:
            if not s.body(p,st-1): return False
        elif not s.body2(p,st-1): return False
        if not p.emit('ebx=eax',2): return False
        if p.rnd()&1:
            if not s.body(p,st-1): return False
        elif not s.body2(p,st-1): return False
        return s.oddb(p) and p.emit('popb')
    def body2(s,p,st):
        if st==1: return s.prolog(p)
        rc = s.body(p,st-1) if p.rnd()&1 else s.body2(p,st-1)
        return rc and s.evenb(p)
    def prolog(s,p):
        k=s.pro[p.rnd()%3]
        if k==2: return p.nop(5) and p.emit(('movi',),2) and p.u32(p.rnd()&0x3ff) and p.emit('ind',0)
        if k==1: return p.emit('eax=edi',2)
        return p.emit(('movi',)) and p.u32(p.rnd())
    def evenb(s,p):
        k=s.even[p.rnd()&7]
        if k==0: return p.emit('not',2)
        if k==1: return p.emit('dec')
        if k==2: return p.emit('neg',2)
        if k==3: return p.emit('inc')
        if k==4: return p.nop(5) and p.emit(('andai',)) and p.u32(0x3ff) and p.emit('ind',3)
        if k==5: return (p.emit('pushb') and p.emit('ebx=eax',2) and p.emit(('andbi',),2) and p.u32(0xaaaaaaaa)
                 and p.emit(('andai',)) and p.u32(0x55555555) and p.emit('ebx>>1',2) and p.emit('eax<<1',2)
                 and p.emit('eax|=ebx',2) and p.emit('popb'))
        if k==6: return p.emit(('xori',)) and p.u32(p.rnd())
        if k==7:
            rc = p.emit(('addi',)) if p.rnd()&1 else p.emit(('subi',))
            return rc and p.u32(p.rnd())
    def oddb(s,p):
        k=s.odd[p.rnd()%6]
        if k==0: return p.emit('pushc') and p.emit('ecx=ebx',2) and p.emit('ecx&=f',3) and p.emit('eax>>cl',2) and p.emit('popc')
        if k==1: return p.emit('pushc') and p.emit('ecx=ebx',2) and p.emit('ecx&=f',3) and p.emit('eax<<cl',2) and p.emit('popc')
        if k==2: return p.emit('add',2)
        if k==3: return p.emit('neg',2) and p.emit('add',2)
        if k==4: return p.emit('imul',3)
        if k==5: return p.emit('sub',2)
    def xcode(s,h):
        seed=h&0x7f
        if seed not in s.progs: s.progs[seed]=s.gen(seed)
        h>>=7
        return s.progs[seed].run(h), s.progs[seed].run(~h&M)
    def decode(s,key,off,buf):
        r1,r2=s.xcode(key)
        k1=r2>>16; k2=r2&0xffff; k3=r1&0xff
        if k1==k2: k2+=1
        if k3==0: k3=1
        n=len(buf)
        if off<=k2<off+n: buf[k2-off]^=(r1>>16)&0xff
        if off<=k1<off+n: buf[k1-off]^=(r1>>8)&0xff
        for i in range(n): buf[i]^=k3
    def decrypt(s,h,off,buf):
        base=(h&s.mask)+s.off
        if off<base:
            n=min(base-off,len(buf)); a=buf[:n]; s.decode(h,off,a); buf[:n]=a
            rest=buf[n:]; off+=n
        else: n=0; rest=buf
        if rest:
            s.decode(((h>>16)^h)&M,off,rest); buf[n:]=rest
        return buf

def index(f):
    f.seek(0); hdr=f.read(11); assert hdr==b'XP3\r\n \n\x1a\x8b\x67\x01', hdr
    off,=struct.unpack('<Q',f.read(8))
    while True:
        f.seek(off); t=f.read(1)[0]
        if t==0x80: f.read(8); off,=struct.unpack('<Q',f.read(8)); continue
        if t==1:
            n,=struct.unpack('<Q',f.read(8)); n2,=struct.unpack('<Q',f.read(8)); data=zlib.decompress(f.read(n))
        else:
            n,=struct.unpack('<Q',f.read(8)); data=f.read(n)
        break
    ents=[]; p=0
    while p<len(data):
        tag=data[p:p+4]; sz,=struct.unpack('<Q',data[p+4:p+12]); body=data[p+12:p+12+sz]; p+=12+sz
        if tag!=b'File': continue
        e={'segs':[]}; q=0
        while q<len(body):
            t2=body[q:q+4]; s2,=struct.unpack('<Q',body[q+4:q+12]); b=body[q+12:q+12+s2]; q+=12+s2
            if t2==b'info':
                fl,orig,arc,nl=struct.unpack('<IQQH',b[:22]); e['name']=b[22:22+nl*2].decode('utf-16le'); e['flags']=fl; e['size']=orig
            elif t2==b'segm':
                for k in range(0,len(b),28): e['segs'].append(struct.unpack('<IQQQ',b[k:k+28]))
            elif t2==b'adlr': e['hash'],=struct.unpack('<I',b[:4])
        ents.append(e)
    return ents

def read(f,e):
    out=b''
    for fl,start,orig,arc in e['segs']:
        f.seek(start); d=f.read(arc)
        if fl&7: d=zlib.decompress(d)
        out+=d
    return bytearray(out)

if __name__=='__main__':
    tpm=open(sys.argv[1],'rb').read()
    i=tpm.find(b' Encryption control block')
    cb=list(struct.unpack('<1024I',tpm[i:i+4096]))
    cx=Cx(cb,0x143,0x787,[0,1,2],[0,1,2,3,4,5],[0,1,2,3,4,5,6,7])
    f=open(sys.argv[2],'rb'); ents=index(f)
    print(len(ents),'entries')
    for e in ents[:int(sys.argv[4]) if len(sys.argv)>4 else 10]: print(e['name'],e['size'],e['flags'],hex(e.get('hash',0)))
    for e in ents:
        if e['name']==sys.argv[3]:
            d=read(f,e); cx.decrypt(e['hash'],0,d); sys.stdout.buffer.write(bytes(d[:600])); print()
