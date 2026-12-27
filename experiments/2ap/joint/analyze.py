import hashlib
import sys
from pathlib import Path
import pandas as pd

stage=sys.argv[1]
root=Path('runs')/hashlib.sha256(Path('joint').read_bytes()).hexdigest()[:12]
data=pd.read_csv(root/(stage+'.csv'))
keys=['Distance','Case','Run']
metrics=['App_Mbps','Delay_ms','P95_ms','Loss_pct','Norm_Jain']
assert data.groupby(keys).TX_ports.nunique().eq(1).all()
assert len(data)==(48 if stage=='pilot' else 432)
assert not data.duplicated(keys+['Method']).any()
means=data.groupby(['Distance','Case','Method'])[metrics].mean()
means.to_csv(stage+'_means.csv')
print(data.groupby('Method')[metrics].mean().round(3))
joint=means.xs('Joint',level='Method')
v2=means.xs('V2',level='Method')
delta=joint-v2
print('Joint minus V2')
print(delta.round(3).to_string())
print('P95', (delta.P95_ms < -1).sum(),(delta.P95_ms.abs()<=1).sum(),(delta.P95_ms>1).sum())
out=pd.concat([joint.add_prefix('Joint_'),v2.add_prefix('V2_'),delta.add_prefix('change_')],axis=1)
out.to_csv(stage+'_comparison.csv')
power=pd.read_csv('../power/all.csv')
fixed=power[(power.PD1==-82)&(power.PD2==-82)&(power.AP1==20)&(power.AP2==20)]
assert len(fixed)==8
fixed=fixed.assign(Method='Fixed20')
tuned=data.merge(fixed[keys+['TX_ports']],on=keys+['TX_ports'])
assert len(tuned)==48
print('Calibration cases')
print(pd.concat([tuned,fixed]).groupby(['Distance','Case','Method'])[metrics].mean().round(3).to_string())
if stage=='full':
    extra=data.merge(fixed[keys],on=keys,how='left',indicator=True).query("_merge=='left_only'")
    print('Other 32')
    print(extra.groupby('Method')[metrics].mean().round(3))
    print('By distance')
    print(data.groupby(['Distance','Method'])[metrics].mean().round(3))
    print('By run')
    print(data.groupby(['Run','Method'])[metrics].mean().round(3))
    logs=[]
    for d,c,n in data.query("Method=='Joint'")[keys].values:
        trace=pd.read_csv(root/f'{d}-{c}-{n}'/'control.csv')
        assert trace.time.is_monotonic_increasing and not trace.empty
        logs.append(trace.assign(Distance=d,Case=c,Run=n))
    actions=pd.concat(logs)
    print(actions.groupby(['Distance','mode']).size())
    actions.to_csv('trace.csv',index=False)
