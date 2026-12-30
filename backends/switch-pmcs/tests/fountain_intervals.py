"""Report only contiguous presentations in the established scene windows."""
import sys,statistics as st,math,csv,re,pathlib
def matrix(folder):
 p=pathlib.Path(folder)
 rows=list(csv.DictReader((p/'pmcs-frames.csv').open()))
 log=(p/'yexp.log').read_text(errors='replace')
 marks={k:int(n) for n,k in re.findall(r'\[route\] swap (\d+): mark (\w+)',log)}
 samples=[(int(n),float(x)) for n,x in re.findall(r'\[yexp\] gpu frame=(\d+) .*?busy_ms=([.\d]+)',log)]
 windows=[('Map','port',170,280)] if 'blue' not in marks else [('Blue','blue',360,435),('Entry','port',230,350),('Walking','port',470,541),('Fountain','port',625,900)]
 for label,mark,start,end in windows:
  lo,hi=marks[mark]+start,marks[mark]+end
  r=[i for i in rows if lo-1<=int(i['guest_swap'])<=hi]
  if not (len(r)==end-start+2 and all(float(i['scale'])==1 and int(i['picture']) and not int(i['movie']) for i in r)): raise ValueError(label)
  if [int(i['guest_swap']) for i in r]!=list(range(lo-1,hi+1)):raise ValueError('missing swap')
  gpu=[v for n,v in samples if lo<=n<=hi]
  dt=sorted((int(y['ns'])-int(x['ns']))/1e6 for x,y in zip(r,r[1:]))
  if not dt[0]>0:raise ValueError('non-monotonic')
  yield [p.parent.name,label,len(dt),round(1000/st.mean(dt),2),round(st.median(dt),2),round(dt[math.ceil(.95*len(dt))-1],2),round(dt[math.ceil(.99*len(dt))-1],2),round(dt[-1],2),sum(v>33.3666667 for v in dt),sum(v>40 for v in dt),round(st.median(gpu),2) if gpu else None,len(gpu),st.median(int(i['draws']) for i in r)]
if __name__=='__main__':
 out=csv.writer(sys.stdout)
 out.writerow('trial scene n fps median_ms p95_ms p99_ms max_ms over_33_367 over_40 gpu_sampled_median_ms gpu_samples median_draws'.split())
 for f in sys.argv[1:]:out.writerows(matrix(f))
