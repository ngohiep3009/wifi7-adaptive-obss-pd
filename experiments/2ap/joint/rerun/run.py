import csv,sys,subprocess,hashlib
from pathlib import Path
from concurrent.futures import ThreadPoolExecutor
root=Path.home()/'wifi7-research'
sys.path.insert(0,str(root))
import wifi7_report32 as old
exe=Path('joint').resolve()
old.bins=[None,exe]
out=Path('rerun')/old.sha(exe)[:12]
data=list(csv.DictReader((Path('../v2/runs/0f037ea1bb84/full.csv')).open()))
pilot=[(55,'S2-01'),(35,'S1-06'),(55,'S1-06'),(35,'S2-01')]
cases=pilot if sys.argv[1]=='pilot' else pilot+[(d,c) for d in (55,35) for c in reversed(old.CASES) if (d,c) not in pilot]
def run(key):
    n,d,c,m=key
    folder=out/f'{d}-{c}-{n}'
    folder.mkdir(parents=True,exist_ok=True)
    cmd=old.command(key)
    assert Path(cmd[0])==exe
    stamp=folder/'ok'
    if not stamp.exists():
        with (folder/'run.log').open('w') as log:
            subprocess.run(cmd,cwd=folder,stdout=log,stderr=subprocess.STDOUT,check=True)
    row=old.parse(folder,key)
    prev=[r for r in data if (int(r['Run']),int(r['Distance']),r['Case'])==key[:3]]
    assert len(prev)==5 and all(x['TX_ports']==row['TX_ports'] for x in prev)
    row['Method']='Joint'
    stamp.touch()
    print(folder.name,row['P95_ms'],row['Resets'],flush=True)
    return prev+[row]
with ThreadPoolExecutor(10) as pool:
    results=list(pool.map(run,[(n,d,c,'R3') for d,c in cases for n in [1,2]]))
with (out/(sys.argv[1]+'.csv')).open('w') as f:
    w=csv.DictWriter(f,data[0].keys())
    w.writeheader()
    for rows in results:
        w.writerows(rows)
