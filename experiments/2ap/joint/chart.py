import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt
import pandas as pd

data=pd.read_csv('full_comparison.csv')
fig, axes=plt.subplots(1,2,figsize=(12,9),sharey=True,sharex=True)
for ax,(d,table) in zip(axes,data.groupby('Distance')):
    ax.set_title(f'Khoảng cách {d} m',weight='bold',loc='left',fontsize=14)
    for y,row in enumerate(table.itertuples()):
        a,b=row.V2_P95_ms,row.Joint_P95_ms
        color='#a3b2bb' if abs(a-b)<=1 else '#00836b' if b<a else '#c54e28'
        ax.plot([a,b],[y,y],lw=2,color=color,zorder=2)
        ax.scatter(a,y,s=55,facecolor='white',edgecolor='#374a62',zorder=3)
        ax.scatter(b,y,s=24,color=color,zorder=4)
    ax.set_yticks(range(len(table)),table.Case)
    ax.tick_params(axis='y',labelleft=True,length=0)
    ax.set_xlim(-25,max(data.V2_P95_ms.max(),data.Joint_P95_ms.max())*1.04)
    ax.set_ylim(len(table)-.25,-.75)
    ax.set_xlabel('P95 (ms)')
    ax.grid(axis='x',color='#ddd',lw=.6)
    for y in [7.5,12.5]:
        ax.axhline(y,lw=.9,color='#aabcc5')
    ax.spines[:].set_visible(False)
fig.suptitle('P95 theo từng cấu hình tải trên mô hình hai AP',fontsize=18,weight='bold',y=.978)
fig.text(.5,.925,'Vòng tròn rỗng: RSSI-QoS V2     •     Chấm đặc: điều khiển công suất và OBSS/PD',ha='center',fontsize=12)
fig.text(.5,.025,'Trung bình RngRun 1 và 2. Xanh: giảm hơn 1 ms. Cam: tăng hơn 1 ms. Xám: chênh lệch trong ±1 ms.',ha='center')
fig.tight_layout(rect=(.01,.055,.99,.904))
fig.savefig('P95.png',dpi=170)
