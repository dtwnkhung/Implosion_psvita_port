import gzip,struct,sys
raw=gzip.open(sys.argv[1]).read()
u32=lambda d,o: struct.unpack_from('<I',d,o)[0]
u16=lambda d,o: struct.unpack_from('<H',d,o)[0]
cs=lambda d,o: d[o:d.index(b'\0',o)].decode('latin1')
phoff=u32(raw,0x1c); phn=u16(raw,0x2c); pes=u16(raw,0x2a)
loads=[];notes={}
for i in range(phn):
    t,off,va,pa,fsz,msz=struct.unpack_from('<6I',raw,phoff+i*pes)
    if t==4:
        p=off
        while p<off+fsz:
            nsz,dsz,typ=struct.unpack_from('<3I',raw,p); p+=12
            name=raw[p:p+nsz].split(b'\0')[0].decode('latin1'); p+=(nsz+3)&~3
            notes.setdefault(name,raw[p:p+dsz]); p+=(dsz+3)&~3
    elif t==1: loads.append((va,off,fsz,msz))
mods=[]
d=notes['MODULE_INFO']; n=u32(d,4); o=8
for i in range(n):
    m=d[o:]; name=cs(m,0x24); ns=u32(m,0x4c); so=0x50; segs=[]
    for s in range(ns):
        segs.append((u32(m,so+8),u32(m,so+12))); so+=0x14
    mods.append((name,segs)); o+=so+0x10
th={}
d=notes['THREAD_INFO']; n=u32(d,4); o=8
for i in range(n):
    sz=u32(d,o); t=d[o:o+sz]; uid=u32(t,4)
    th[uid]=dict(name=cs(t,8),stop=u32(t,0x74),status=u16(t,0x30),pc=u32(t,0x9c)); o+=sz
d=notes['THREAD_REG_INFO']; n=u32(d,4); o=8
for i in range(n):
    sz=u32(d,o); t=d[o:o+sz]; uid=u32(t,4)
    if uid in th: th[uid]['r']=[u32(t,8+4*k) for k in range(16)]
    o+=sz
SO=[('libmain',0x8fa10000,28*1024),('libunity',0x90910000,14388*1024),('libil2cpp',0x93310000,28256*1024)]
for a in sys.argv[2:]:
    nm,b,sz=a.split(':'); SO=[x for x in SO if x[0]!=nm]+[(nm,int(b,16),int(sz)*1024)]
def where(a):
    for nm,b,sz in SO:
        if b<=a<b+sz: return "%s+0x%x"%(nm,a-b)
    for name,segs in mods:
        for k,(s,sz) in enumerate(segs):
            if s<=a<s+sz: return "%s@%d+0x%x"%(name,k+1,a-s)
    return None
def mem(a,l):
    for va,off,fsz,msz in loads:
        if va<=a<va+fsz: return raw[off+a-va:off+min(a-va+l,fsz)]
    return b''
print("modules:",[(n,[hex(s) for s,_ in segs][:2]) for n,segs in mods if 'eboot' in n or 'impl' in n.lower()])
crashed=[u for u,t in th.items() if t['stop']!=0]
print("threads",len(th),"crashed",len(crashed))
for u in crashed:
    t=th[u]; r=t.get('r',[0]*16)
    print("== tid 0x%x name=%s stop=0x%x pc=0x%x %s"%(u,t['name'],t['stop'],r[15],where(r[15])))
    for k in range(16): print(" r%d=0x%08x %s"%(k,r[k],where(r[k]) or ''))
    st=mem(r[13],4096*3)
    print(" stack code refs:")
    c=0
    for k in range(0,len(st)-3,4):
        v=u32(st,k); w=where(v)
        if w and v>0x80000000 and (w.startswith('lib') or '@1' in w):
            print("  sp+0x%x: 0x%08x %s"%(k,v,w)); c+=1
        if c>45: break
if '-all' in []: pass
print("\nthread list:")
for u,t in th.items():
    r=t.get('r',[0]*16)
    print(" 0x%x %-28s status=%d stop=0x%x pc=%s lr=%s"%(u,t['name'][:28],t['status'],t['stop'],where(r[15]),where(r[14])))
