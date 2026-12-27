import unittest
from physical02 import session,w
class Fake:
 def __init__(self):
  self.noise=[];self.g=0;self.n=0;self.v='budget';self.sets=[];self.bad=False;self.stop_at=0
  self.hello='HELLO nxab 1 port=28780 win_ms=500 core3=0 pre=dns_blocked=8 dns_real=0 emummc=yes blank_prodinfo=on'
  self.bench='wifi02'
 def _line(self):
  self.n+=1
  if self.n==self.stop_at:raise KeyboardInterrupt()
  f=0 if self.n%3==0 else 1
  return f'W seq={self.n} ms=500 frames={f} settle=0 draws_f={7*f}.0'
 def cmd(self,s,opts):
  if s=='HELLO':out=self.hello
  elif s=='GET NWIIU_BENCH':out='G NWIIU_BENCH='+self.bench+' boot-only'
  elif s=='GET '+w:out=f'G {w}={self.v} live src=live dom=audio'
  else:
   assert s.startswith('SET '+w+' ')
   self.v=s.split()[-1];self.sets.append(self.v);self.g+=1
   out='ERR rejected' if self.bad and self.g==1 else 'OK '+s+f' applied=audio gen={self.g}'
   self.noise.append('W partial interval')
  assert out.startswith(opts)
  return out,[],b''
class Safeguards(unittest.TestCase):
 def test_preflight(self):
  for flag in ['emummc=yes','dns_blocked=8','dns_real=0','blank_prodinfo=on']:
   h=Fake();h.hello=h.hello.replace(flag,'?')
   with self.assertRaises(RuntimeError):session(h,'ABBA',lambda s:None)
   self.assertFalse(h.sets)
  for field,text in [('bench','wifi01'),('v','swap')]:
   h=Fake();setattr(h,field,text)
   with self.assertRaises(RuntimeError):session(h,'ABBA',lambda s:None)
   self.assertFalse(h.sets)
 def test_restore(self):
  for order in ('ABBA','BAAB','ACCA','CAAC','identity'):
   h=Fake();out=[];session(h,order,out.append)
   if order=='identity':self.assertFalse(h.sets);continue
   self.assertEqual(len(h.sets),5);self.assertEqual(h.v,'budget')
   ex=[a for a in out if a.startswith('measure ')]
   self.assertEqual(len(ex),40);self.assertTrue(any('frames=0' in a for a in ex))
   self.assertEqual(out.count('transition W partial interval'),5)
 def test_interrupt(self):
  h=Fake();h.stop_at=9
  with self.assertRaises(KeyboardInterrupt):session(h,'ACCA',lambda s:None)
  self.assertEqual(h.v,'budget')
 def test_bad_ack(self):
  h=Fake();h.bad=True
  with self.assertRaises(RuntimeError):session(h,'BAAB',lambda s:None)
  self.assertEqual(h.sets,['cap12','budget'])

 def test_changed_scene(self):
  h=Fake()
  original=h._line
  h._line=lambda:original().replace('draws_f=7.0','draws_f=8.0') if h.g else original()
  with self.assertRaisesRegex(RuntimeError,'workload changed'):session(h,'ABBA',lambda s:None)
  self.assertEqual(h.sets,['adaptive','budget'])
