"""Checks rebuild.c with real games: python3 rebuild_test.py REBUILD_TEST FULL_GAMES CUT_GAMES LIST.json WORK
Full and cut: folders of ID.wbfs, and ID_gx.wbfs / ID_wit.wbfs (without the update partition; _gx says which
version it was). Every cut copy has to get its full copy's hash back, and never from another version."""
import glob,json,os,re,shutil,subprocess,sys,threading
from concurrent.futures import ThreadPoolExecutor
T,FULL,CUT,LIST,W=sys.argv[1:6]
ids=[os.path.basename(p)[:6] for p in sorted(glob.glob(FULL+'/*.wbfs'))]
def run(copy,lenders,card):
    shutil.rmtree(card,ignore_errors=True); os.makedirs(card)
    r=subprocess.run([T,LIST,card,copy]+lenders,capture_output=True,text=True); left=[f for _,_,x in os.walk(card) for f in x]
    shutil.rmtree(card,ignore_errors=True); return r.returncode,[dict(re.findall(r'(\w+)=((?:US |Europe )?\S*)',l)) for l in r.stdout.splitlines()],left
with ThreadPoolExecutor(6) as ex:
    full={i:f.result()[1][0] for i,f in [(i,ex.submit(run,f'{FULL}/{i}.wbfs',[],f'{W}/f{i}')) for i in ids]}
    known=json.load(open(LIST))['MD5List']; bad=0
    for i in ids:
        f=full[i]
        if f['missing']!='0' or f['known']!='1' or int(f['listed'])!=known.get(f['hash'],0): bad+=1; print(i,'full copy WRONG',f)
    lend={}
    for i in ids: lend.setdefault(full[i]['name'],[]).append(i)
    # each cut copy, with one game of every version (another game when there is one)
    jobs={}
    for i in ids:
        ls=[next((x for x in g if x!=i),g[0]) for g in lend.values()]
        for kind in ('gx','wit'): jobs[i,kind]=(ls,ex.submit(run,f'{CUT}/{i}_{kind}.wbfs',[f'{FULL}/{x}.wbfs' for x in ls],f'{W}/{i}{kind}'))
    fixed=0
    for (i,kind),(ls,j) in jobs.items():
        rc,o,_=j.result(); c=o[0]; e=[]
        if rc or c['missing']!='1' or c['known']!=('1' if kind=='gx' else '0') or c['listed']!='0': e.append(('copy',rc,c))
        if kind=='gx' and c['name']!=full[i]['name']: e.append(('version',c))
        for n,(x,l) in enumerate(zip(ls,o[1:]),1):
            right=full[x]['name']==full[i]['name']
            if l['r']!='0' or l['save']!='0' or l['r2']!='0' or l['saved']!=str(n) or l['has']!='1' or l['hash']!=l['hash2']: e.append((x,'lend or save',l))
            if (l['hash']==full[i]['hash'])!=right or (not right and l['listed']!='0'): e.append((x,'hash',l))
            if l['fits']!=(('2' if right else '0') if kind=='gx' else '1'): e.append((x,'fits',l))
            fixed+=right and x!=i
        if len(o)!=len(ls)+1: e.append(('stopped early',o))
        bad+=bool(e)
        if e: print(i,kind,'WRONG',e[:2])
print(len(ids),'games,',len(lend),'versions,',len(jobs),'cut copies,',fixed,'fixed by another game,',bad,'wrong')
