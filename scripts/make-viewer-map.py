"""Builds tools/log-viewer-map.js: every street around San Francisco Bay and the main roads of California.

Usage: pip install pyarrow shapely numpy && python3 scripts/make-viewer-map.py [cache folder]
Reads Overture Maps (OpenStreetMap roads) straight from its public bucket. Takes about two minutes.
To cover another area in full, change D below: south, west, north, east.
"""
import os,sys,json,time,pyarrow.fs as fs,pyarrow.parquet as pq,pyarrow as pa,pyarrow.compute as pc
from concurrent.futures import ThreadPoolExecutor
s3=fs.S3FileSystem(anonymous=True,region='us-west-2',proxy_options=os.environ.get('HTTPS_PROXY') or os.environ.get('https_proxy'))
rel='overturemaps-us-west-2/release/2026-12-16.0/'
D=(37.05,-122.62,38.02,-121.7); C=(32.4,-124.5,42.1,-114.0)
def run(path,box,cols,filt,out):
    S,W,N,E=box; F=[f.path for f in s3.get_file_info(fs.FileSelector(rel+path)) if f.path.endswith('.parquet')]; jobs=[]
    def scan(f):
        pf=pq.ParquetFile(s3.open_input_file(f)); m=pf.metadata; idx={m.row_group(0).column(i).path_in_schema:i for i in range(m.num_columns)}; h=[]
        for g in range(m.num_row_groups):
            r=m.row_group(g); s=lambda k:r.column(idx['bbox.'+k]).statistics
            if s('xmin').min<=E and s('xmax').max>=W and s('ymin').min<=N and s('ymax').max>=S: h.append(g)
        return [(f,h[i:i+8]) for i in range(0,len(h),8)]
    with ThreadPoolExecutor(16) as x: jobs=[j for r in x.map(scan,F) for j in r]
    print(path,len(jobs),'jobs',flush=True)
    def read(j):
        t=pq.ParquetFile(s3.open_input_file(j[0])).read_row_groups(j[1],columns=cols+['geometry','bbox'])
        b=t['bbox'].combine_chunks(); g=lambda k:pc.struct_field(b,k)
        t=t.filter(pc.and_(pc.and_(pc.less_equal(g('xmin'),E),pc.greater_equal(g('xmax'),W)),pc.and_(pc.less_equal(g('ymin'),N),pc.greater_equal(g('ymax'),S))))
        return filt(t)
    with ThreadPoolExecutor(6) as x: T=pa.concat_tables(x.map(read,jobs),promote_options='permissive')
    pq.write_table(T,out); print(out,T.num_rows,os.path.getsize(out)//1000,'KB',flush=True)
big=pa.array(['motorway','trunk','primary']); every=pa.array(['motorway','trunk','primary','secondary','tertiary','residential','unclassified','living_street'])
def roads(t):
    b=t['bbox'].combine_chunks(); g=lambda k:pc.struct_field(b,k)
    near=pc.and_(pc.and_(pc.less_equal(g('xmin'),D[3]),pc.greater_equal(g('xmax'),D[1])),pc.and_(pc.less_equal(g('ymin'),D[2]),pc.greater_equal(g('ymax'),D[0])))
    k=t['class']; return t.filter(pc.and_(pc.equal(t['subtype'],'road'),pc.or_(pc.is_in(k,big),pc.and_(near,pc.is_in(k,every)))))
cache=sys.argv[1] if len(sys.argv)>1 else '/tmp'
t=time.time()
run('theme=transportation/type=segment/',C,['class','subtype','names','routes'],roads,cache+'/roads.parquet'); print(time.time()-t)

run('theme=base/type=water/',C,['class','subtype','names'],lambda t:t.filter(pc.is_in(t['subtype'],pa.array(['ocean','lake','reservoir','physical','water']))),cache+'/water.parquet'); print(time.time()-t)
run('theme=divisions/type=division/',C,['class','subtype','names','population'],lambda t:t.filter(pc.is_in(t['subtype'],pa.array(['locality','neighborhood']))),cache+'/places.parquet'); print(time.time()-t)

# ── pack into a small script the page can load
import pyarrow.parquet as pq,shapely,base64,math,sys,collections,time,json
from shapely import from_wkb
from shapely.ops import linemerge
import numpy as np
near=shapely.box(D[1],D[0],D[3],D[2])
t0=time.time()
def vi(o,v):
    v=(v<<1)^(v>>63) if v<0 else v<<1
    while v>127: o.append(v&127|128); v>>=7
    o.append(v)
def pts(o,co,q,st):
    a=np.rint(np.asarray(co)*q).astype(int); keep=[0]+[i for i in range(1,len(a)) if (a[i]!=a[i-1]).any()]; a=a[keep]
    vi(o,len(a))
    for x,y in a.tolist(): vi(o,x-st[0]); vi(o,y-st[1]); st[0]=x; st[1]=y
R=pq.read_table(cache+'/roads.parquet'); G=from_wkb(R['geometry'].to_pylist())
def ref(rt):
    for r in rt or []:
        n=(r.get('network') or ''); f=r.get('ref')
        if f and n.startswith('US:'): return ('I-' if n=='US:I' else 'US ' if n=='US:US' else 'CA ' if n=='US:CA' else '')+f if n in('US:I','US:US','US:CA') else None
K={'motorway':0,'trunk':1,'primary':2,'secondary':3,'tertiary':4}
grp=collections.defaultdict(list); inn=shapely.intersects(G,near)
for g,c,nm,rt,i in zip(G,R['class'].to_pylist(),R['names'].to_pylist(),R['routes'].to_pylist(),inn):
    k=K.get(c,5); n=(ref(rt) if k<3 else None) or (nm or {}).get('primary') or ''
    if i: grp[(0,k,n)].append(g)
    if k<2 or (k==2 and n[:3] in('US ','CA ','I-')): grp[(1,k,n if n[:3] in('US ','CA ') or n[:2]=='I-' else '')].append(g)
names=['']; ni={'':0}; out=[[],[]]
for (tier,k,n),gs in grp.items():
    m=linemerge(shapely.MultiLineString([l for g in gs for l in (g.geoms if hasattr(g,'geoms') else [g])])) if len(gs)>1 else gs[0]
    if tier==0: m=shapely.intersection(m,near)
    m=shapely.simplify(m,[3e-5 if k<5 else 5e-5,8e-4][tier])
    for l in shapely.get_parts(m):
        if l.geom_type!='LineString' or (tier and l.length<.004): continue
        out[tier].append((k,n,l))
print('lines',[len(o) for o in out],time.time()-t0)
W=pq.read_table(cache+'/water.parquet'); wg=shapely.make_valid(from_wkb(W['geometry'].to_pylist())); ok=np.isin(shapely.get_type_id(wg),[3,6]); wg=wg[ok]; wt=np.array(W['subtype'].to_pylist())[ok]; ar=shapely.area(wg)*111*88
ocean=shapely.union_all(shapely.intersection(wg[wt=='ocean'],shapely.box(-124.6,32.4,-114,42.1)))
sel=(wt!='ocean')&(wt!='physical')
w0=shapely.union_all(np.append(shapely.intersection(wg[sel&(ar>.03)&shapely.intersects(wg,near)],near),shapely.intersection(ocean,near)))
w1=shapely.union_all(np.append(wg[sel&(ar>8)],ocean))
water=[shapely.simplify(w0,8e-5),shapely.simplify(w1,3e-3)]
P=pq.read_table(cache+'/places.parquet'); pl=[]
for g,c,s,n,p in zip(from_wkb(P['geometry'].to_pylist()),P['class'].to_pylist(),P['subtype'].to_pylist(),P['names'].to_pylist(),P['population'].to_pylist()):
    nm=(n or {}).get('primary'); isn=near.contains(g)
    if not nm: continue
    r=0 if (p or 0)>250000 else 1 if (p or 0)>60000 or c=='city' else 2 if c=='town' else 3
    if isn or r<=1: pl.append([nm,round(g.x,4),round(g.y,4),r if s=='locality' else 4])
def b(q): return base64.b64encode(bytes(q)).decode()
res={'box':[D[1],D[0],D[3],D[2]],'places':pl,'tiers':[]}
for tier,q in ((0,1e5),(1,1e4)):
    o=bytearray(); st=[0,0]
    for k,n,l in sorted(out[tier],key=lambda x:(x[0],round(x[2].coords[0][1]*20),x[2].coords[0][0])):
        if n not in ni: ni[n]=len(names); names.append(n)
        vi(o,k); vi(o,ni[n]); pts(o,l.coords,q,st)
    wo=bytearray(); st=[0,0]
    for p in shapely.get_parts(water[tier]):
        if p.geom_type!='Polygon' or p.is_empty: continue
        rs=[p.exterior]+[r for r in p.interiors if shapely.Polygon(r).area>(2e-6 if tier==0 else 1e-4)]
        vi(wo,len(rs)); [pts(wo,r.coords,q,st) for r in rs]
    print('tier',tier,len(o)//1000,'KB roads',len(wo)//1000,'KB water')
    res['tiers'].append({'q':q,'roads':b(o),'water':b(wo)})
res['names']=names
s=('// Street map for tools/log-viewer.html, so it works offline: all streets around San Francisco Bay and the\n// main roads of California. Made by scripts/make-viewer-map.py from Overture Maps 2026-12-16.0.\n'
   '// (c) OpenStreetMap contributors, Overture Maps Foundation. Licence: ODbL, https://opendatacommons.org/licenses/odbl/\nwindow.BASEMAP = '+json.dumps(res,separators=(',',':'),ensure_ascii=False)+';\n')
open(os.path.join(os.path.dirname(os.path.abspath(__file__)),'../tools/log-viewer-map.js'),'w',encoding='utf-8').write(s); print(len(s)//1000,'KB total',len(names),'names',len(pl),'places',time.time()-t0)
