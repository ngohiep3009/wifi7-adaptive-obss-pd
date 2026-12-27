from pathlib import Path
import hashlib
from itertools import product
import pandas as pd

root=Path(__file__).resolve().parent
version=hashlib.sha256((root.parent/'joint').read_bytes()).hexdigest()[:12]
old=root.parent/'runs'/version
new=root/version
key=['Distance','Case','Run']
metrics=['App_Mbps','Delay_ms','P95_ms','Loss_pct','Norm_Jain']
def load(path):
    return pd.read_csv(path/'full.csv').query("Method=='Joint'").set_index(key).sort_index()
before=load(old)
after=load(new)
cases=[f'S{g}-{i:02d}' for g,n in enumerate([8,5,5],1) for i in range(1,n+1)]
assert list(after.index)==list(product([35,55],cases,[1,2]))
assert after.index.equals(before.index)
assert (after.Seed==1).all()
status=after.eq(before).all(axis=1).to_frame('same_metrics')
for filename in ['control.csv','wifi7-flowmon.xml','wifi7-qos-windows.csv']:
    checks=[]
    for d,c,r in after.index:
        file=Path(f'{d}-{c}-{r}')/filename
        assert (new/file.parent/'ok').exists()
        checks.append((old/file).read_bytes()==(new/file).read_bytes())
    status[filename]=checks
print(status.sum())
status.to_csv(root/'verification.csv')
after.to_csv(root/'joint_72.csv')
after.groupby(['Distance','Case'])[metrics].mean().to_csv(root/'cases.csv')
print(after[metrics].mean())
print(after.groupby(['Distance','Run'])[metrics].mean().round(4))
print(after.groupby(['Distance'])[metrics].mean().round(4))
