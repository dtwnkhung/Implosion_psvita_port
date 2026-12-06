import re,statistics as st,collections,sys
L=open(sys.argv[1],errors='replace').read().splitlines()
P=[];R=[]
for i,l in enumerate(L):
    m=re.search(r'\[PERF\] swap=(\d+).*fps=([\d.]+) avg=([\d.]+)ms max=([\d.]+)ms drw/f=(\d+) rebased=(\d+)\(hit=(\d+),dyn=(\d+),miss=(\d+).*cpu_ms=([\d.]+) swap_ms=([\d.]+) draw_us=([\d.]+)',l)
    if m: P.append(dict(zip("swap fps avg mx drw reb hit dyn miss cpu sw drawus".split(),map(float,m.groups()))))
    m=re.search(r'\[REBASE\] swap=\d+ miss_reason=new:(\d+),evicted:(\d+),gen:(\d+),stream:(\d+),no_gpu:(\d+) top_approx=ebo:(\d+),count:(\d+),offset:(\d+),events:(\d+)',l)
    if m: R.append((tuple(map(int,m.groups())),P[-1]['drw'] if P else 0))
g=[p for p in P if p['drw']>=60]
M=st.mean
print("PERF",len(P),"gameplay",len(g))
f=sorted(p['fps'] for p in g)
print("fps mean %.1f median %.1f p10 %.1f; >=55 %.0f%% <40 %.0f%% <30 %.0f%%"%(M(f),st.median(f),f[len(f)//10],100*sum(x>=55 for x in f)/len(f),100*sum(x<40 for x in f)/len(f),100*sum(x<30 for x in f)/len(f)))
print("avg_ms %.1f cpu_ms %.1f swap_ms %.2f draw_ms %.2f drw/f %.0f"%(M(p['avg'] for p in g),M(p['cpu'] for p in g),M(p['sw'] for p in g),M(p['drawus'] for p in g)/1000,M(p['drw'] for p in g)))
for lo,hi in ((60,100),(100,130),(130,160),(160,200),(200,999)):
    b=[p for p in g if lo<=p['drw']<hi]
    if b: print("drw %d-%d n=%d fps %.1f avg %.1f cpu %.1f swap %.2f draw_ms %.2f us/draw %.0f dyn/f~%.0f"%(lo,hi,len(b),M(p['fps'] for p in b),M(p['avg'] for p in b),M(p['cpu'] for p in b),M(p['sw'] for p in b),M(p['drawus'] for p in b)/1000,M(p['drawus']/p['drw'] for p in b),M(p['dyn']/100 for p in b)))
# swap-bound share
print("windows swap_ms>2:",sum(p['sw']>2 for p in g),"swap_ms>5:",sum(p['sw']>5 for p in g))
# regression cpu on drw
xs=[p['drw'] for p in g if p['avg']<60]; ys=[p['cpu'] for p in g if p['avg']<60]
mx,my=M(xs),M(ys); b=sum((x-mx)*(y-my) for x,y in zip(xs,ys))/sum((x-mx)**2 for x in xs); print("cpu_ms ~ %.1f + %.3f*drw"%(my-b*mx,b))
rg=[r for r,d in R if d>=60]
tot=[sum(r[k] for r in rg) for k in range(5)]; s=sum(tot)
print("rebase miss reasons gameplay:",dict(zip("new evicted gen stream no_gpu".split(),tot)),"per window %.0f"%(s/len(rg)))
c=collections.Counter((r[6]) for r in rg); print("top offender counts:",c.most_common(6))
print("hit/f %.0f miss/window %.0f"%(M(p['hit'] for p in g)/100,M(p['miss'] for p in g)))
# hitches mid-gameplay
lp=[]
for l in L:
    m=re.search(r'\[LOADPROF\] 1s\((\w+)\) swap=\d+ block=([\d.]+)ms obb=([\d.]+)MB\(r=(\d+).*io=([\d.]+)ms seek=(\d+).*tex=(\d+)\(tot=([\d.]+)ms ds_cpu=([\d.]+)ms.*astc=(\d+)/(\d+)\) shd=(\d+)\(([\d.]+)ms\) drw=(\d+)',l)
    if m: lp.append(m.groups())
gl=[x for x in lp if int(x[13])>=60]
h=[x for x in gl if 100<=float(x[1])<3000]
print("gameplay loadprof",len(gl),"hitch>=100ms",len(h),"with obb io>=50ms",sum(float(x[4])>=50 for x in h),"ds_cpu>=50",sum(float(x[8])>=50 for x in h),"shader>=50",sum(float(x[12])>=50 for x in h),"none of these",sum(float(x[4])<50 and float(x[8])<50 and float(x[12])<50 for x in h))
a=sum(int(x[9]) for x in lp); t=sum(int(x[10]) for x in lp); print("astc hit/total",a,t,"ds_cpu total s %.1f obb io total s %.1f"%(sum(float(x[8]) for x in lp)/1000,sum(float(x[4]) for x in lp)/1000))
sh=[l for l in L if '[SHADER] link' in l]; print("shader links",len(sh),"MISS",sum('MISS' in l for l in sh))
