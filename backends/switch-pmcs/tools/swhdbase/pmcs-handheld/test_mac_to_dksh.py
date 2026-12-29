import unittest,sys,struct,tempfile
from pathlib import Path
import mac_to_dksh as c
sys.path.insert(0,str(Path(__file__).resolve().parents[2]/'switch'))
import shader_manifest as sm
class Tests(unittest.TestCase):
 def wrap(self,p):
  return struct.pack('<4sIQQQQ',b'WSSC',1,2,3,len(p),sm.fnv(p))+p
 def test_bad(self):
  good=self.wrap(bytes(20))
  self.assertEqual(c.read_src(good,sm.fnv)[0],(2,3))
  for b in [b'',good[:-1],good+b'x',good[:48]+b'X'+good[49:],self.wrap(b'\xff'*20),self.wrap(bytes(21))]:
   with self.assertRaises(ValueError):c.read_src(b,sm.fnv)
 def test_layout(self):
  self.assertEqual(c.gx2_regs([0]*52,[0]*41)[0xa214],0)
  with self.assertRaises(ValueError):c.gx2_regs([0]*52,[1]*40)
 def test_trunc(self):
  with tempfile.TemporaryDirectory() as d:
   p=Path(d)/'states'
   a=(True,1,2,3,b'test',{1:23},0)
   sm.write_manifest(p,[a]);self.assertEqual(list(c.read_states(p,sm)),[a])
   p.write_bytes(p.read_bytes()[:-1])
   with self.assertRaises(ValueError):list(c.read_states(p,sm))
   with self.assertRaises(ValueError):c.collect(Path(d),sm,[],True)
 def test_conflict(self):
  with tempfile.TemporaryDirectory() as d:
   def add(i):
    k=self.wrap(bytes(8)+struct.pack('<II',4,i)+bytes(8))
    (Path(d)/f'{i}.nwsrc').write_bytes(k)
   add(1);add(2)
   with self.assertRaisesRegex(ValueError,'conflicting source keys'):c.collect(Path(d),sm,[],False)
 def test_partials(self):
  with tempfile.TemporaryDirectory() as d:
   p=Path(d)/'cache'
   for b in [b'',struct.pack('<4sIQ',b'WDK1',1,2)+bytes(146)]:
    p.write_bytes(b)
    with self.assertRaises(ValueError):c.keys(p,2)
 def test_variant_dedup(self):
  with tempfile.TemporaryDirectory() as d:
   d=Path(d)
   payload=struct.pack('<I',52)+bytes(52*4)+struct.pack('<I',41)+bytes(41*4)
   for blob in (b'vertex',b'pixel',b'WWFSxxx'):
    payload+=struct.pack('<I',len(blob))+blob
   (d/'0.nwsrc').write_bytes(self.wrap(payload))
   (d/'1.nwsrc').write_bytes(self.wrap(payload))
   st,pg,metrics=c.collect(d,sm,[],True)
   self.assertEqual((len(st),len(pg),metrics['source_keys']),(2,2,1))
   self.assertEqual([x[6] for x in st],[1,0])
   p=d/'states'
   sm.write_manifest(p,[(True,1,2,3,b'',{},0)])
   with self.assertRaisesRegex(ValueError,'no matching shader states'):
    c.collect(d,sm,[p],False)
 def test_wrong_compiler_and_collision(self):
  with tempfile.TemporaryDirectory() as d:
   p=Path(d)/'cache'
   head=struct.pack('<4sIQ',b'WDK1',1,42)
   entry=bytes(141)+struct.pack('<I',5)+b'DKSH'
   p.write_bytes(head+entry+b'A')
   self.assertEqual(len(c.keys(p,42)),1)
   with self.assertRaisesRegex(ValueError,'wrong compiler'):c.keys(p,43)
   p.write_bytes(head+entry+b'A'+entry+b'B')
   with self.assertRaisesRegex(ValueError,'conflicting DKSH'):c.keys(p,42)
if __name__=='__main__':unittest.main()
