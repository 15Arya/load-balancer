import csv, matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
plt.rcParams.update({"font.family":"serif","font.size":9,"axes.spines.top":False,"axes.spines.right":False,
  "axes.edgecolor":"#888","axes.labelcolor":"#222","xtick.color":"#444","ytick.color":"#444"})
C=["#2a78d6","#eb6834","#1baf7a","#eda100"]
# Fig 1
lq=[448,557,0,0]; lc=[228,272,263,242]; tot=1005
labels=["B0 (9001)\n1 thread","B1 (9002)\n4 threads","B2 (9003)\n4 threads","B3 (9004)\n4 threads"]
fig,ax=plt.subplots(figsize=(6.2,2.4)); w=0.36; x=range(4)
b1=ax.bar([i-w/2-0.01 for i in x],[v/tot*100 for v in lq],w,color=C[0],label="least-queue (probe-cadence)")
b2=ax.bar([i+w/2+0.01 for i in x],[v/tot*100 for v in lc],w,color=C[1],label="least-conn (real-time)")
for bars,vals in ((b1,lq),(b2,lc)):
  for b,v in zip(bars,vals):
    ax.text(b.get_x()+b.get_width()/2,b.get_height()+1,f"{v/tot*100:.1f}%",ha="center",va="bottom",fontsize=7.5,color="#333")
ax.axhline(25,color="#999",lw=0.8,ls="--",label="uniform share (25%)")
ax.set_xticks(list(x)); ax.set_xticklabels(labels); ax.set_ylabel("share of requests (%)"); ax.set_ylim(0,65)
ax.yaxis.grid(True,color="#e5e5e5",lw=0.6); ax.set_axisbelow(True)
ax.legend(frameon=False,fontsize=8,loc="upper right",bbox_to_anchor=(1,1.02))
fig.tight_layout(); fig.savefig("fig_distribution.pdf"); fig.savefig("fig_distribution.png",dpi=200)
# Fig 2
def load(p):
  d={i:([],[]) for i in range(4)}; t0=None
  for r in csv.DictReader(open(p)):
    t=int(r["timestamp"]); t0=t if t0 is None else t0
    d[int(r["backend"])][0].append((t-t0)/1000); d[int(r["backend"])][1].append(int(r["queue_depth"]))
  return d
fig,axs=plt.subplots(1,2,figsize=(6.4,2.2),sharey=True)
for ax,(p,title) in zip(axs,(("health_least_queue.log","least-queue"),("health_least_conn.log","least-conn"))):
  d=load(p)
  for i in range(4):
    ax.plot(d[i][0],d[i][1],marker="o",ms=3.2,lw=1.4,color=C[i],label=f"B{i}",drawstyle="steps-post",zorder=4-i)
  ax.set_title(title,fontsize=9); ax.set_xlabel("time since LB start (s)")
  ax.yaxis.grid(True,color="#e5e5e5",lw=0.6); ax.set_axisbelow(True)
axs[0].set_ylabel("probed queue depth")
axs[1].legend(frameon=False,fontsize=7.5,ncol=4,loc="upper right")
fig.tight_layout(); fig.savefig("fig_depth.pdf"); fig.savefig("fig_depth.png",dpi=200)
