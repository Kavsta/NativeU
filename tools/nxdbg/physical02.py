"""WiFi-EU-02 audio trial client. Requires confirmed title and read-only baseline first."""
import argparse, sys, time
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parent))
from nxlivelib import Live
from nxab import parse_w
w='NWIIU_NX_AUDIO_TRIAL'
modes=dict(A='adaptive',B='cap12',C='swap',D='budget')
def require(ok,s):
 if not ok:raise RuntimeError(s)
def session(c,requested,emit):
 def cmd(s,keys):
  a,others,_=c.cmd(s,keys+('ERR',))
  for line in c.noise:emit('transition '+line)
  c.noise.clear()
  for line in others:emit('transition '+line)
  emit(a);require(not a.startswith('ERR'),a)
  return a
 h=cmd('HELLO',('HELLO',))
 require(h.startswith('HELLO nxab 1 ')and all(k in h.split()for k in ['port=28780','win_ms=500','pre=dns_blocked=8','dns_real=0','emummc=yes','blank_prodinfo=on']),h)
 require(cmd('GET NWIIU_BENCH',('G ',))=='G NWIIU_BENCH=wifi02 boot-only','unexpected build')
 require(cmd('GET '+w,('G ',))in [f'G {w}=budget live src={k} dom=audio'for k in ('boot','live')],'expected budget start')
 if requested=='identity':return
 require(requested in ('ABBA','BAAB','ACCA','CAAC'),'invalid block')
 def win():
  until=time.monotonic()+12
  while time.monotonic()<until:
   line=c._line()
   if line.startswith('W '):return line,parse_w(line)
   emit('other '+line)
   require(not line.startswith('ERR'),line)
  raise TimeoutError('no complete window')
 def setp(key):
  pol=modes[key];prefix=f'OK SET {w} {pol} applied=audio gen='
  ans=cmd('SET '+w+' '+pol,('OK SET',))
  require(ans.startswith(prefix) and ans[len(prefix):].isdigit(),'missing owner ACK')
  require(cmd('GET '+w,('G ',))==f'G {w}={pol} live src=live dom=audio','owner readback failed')
 count=0
 for _ in range(20):
  line,z=win();emit('warm '+line)
  if z['frames']>0 and not z['settle']:
   require(z['draws_f']==7,'title unconfirmed')
   count+=z['frames']
  if count>=4:break
 require(count>=4,'insufficient clean title frames before trial')
 # Four visits of at least 2 s settling plus 5 s measured. Contaminated
 # blocks remain in the raw log. Never count a stalled half-second as free.
 try:
  for j,mode in enumerate(requested):
   setp(mode)
   for kind,n in [('settle',5),('measure',10)]:
    for _ in range(n):
     line,z=win();emit(f'{kind} {j} {mode} '+line)
     require(z['ms']>0 and z['frames']>=0,'bad time or count')
     if kind=='measure':require(not z['settle'],'invalid settling')
     if z['frames'] and z['draws_f']!=7:raise RuntimeError('workload changed, discard block')
 finally:
  setp('D')
  emit('restored budget')

if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("host", help="Console address on your local network")
    parser.add_argument("log", help="New file for the session log")
    parser.add_argument("--order", choices=("identity", "ABBA", "BAAB", "ACCA", "CAAC"),
                        default="identity", help="Selecting an order changes the live audio policy")
    args = parser.parse_args()
    with open(args.log, "x") as log:
        client = Live(args.host, timeout=15)
        try:
            session(client, args.order, lambda line: print(line, file=log, flush=True))
        finally:
            client.close()
