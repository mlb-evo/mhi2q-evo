import struct
import sys
import tempfile
import unittest
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'scripts'))
from analyze_wireless_discovery import dns,analyze

def name(s):return b''.join(bytes([len(x)])+x.encode() for x in s.split('.'))+b'\0'
def fixture():
    q=name('_airplay._tcp.local')+struct.pack('>HH',12,1)
    q+=b'\xc0\x0c'+struct.pack('>HH',33,1)
    ptr=name('Phone._carplay-ctrl._tcp.local')
    srv=struct.pack('>HHH',0,0,7000)+name('phone.local')
    txt=b'\6pk=abc'
    rr=lambda kind,b:b'\xc0\x0c'+struct.pack('>HHIH',kind,1,120,len(b))+b
    return struct.pack('>6H',0,0x8400,2,3,0,0)+q+rr(12,ptr)+rr(33,srv)+rr(16,txt)
class DiscoveryTest(unittest.TestCase):
    def test_all_questions_records_compression(self):
        r=dns(fixture());self.assertEqual(len(r['questions']),2)
        self.assertEqual(r['questions'][1]['name'],'_airplay._tcp.local')
        self.assertEqual(r['records'][0]['target'],'Phone._carplay-ctrl._tcp.local')
        self.assertEqual(r['records'][1]['port'],7000)
        self.assertEqual(r['records'][2]['txt'],['pk=abc'])
    def test_truncation_and_pointer_loop(self):
        b=fixture()
        for i in range(len(b)):
            with self.assertRaises(ValueError):dns(b[:i])
        with self.assertRaises(ValueError):dns(struct.pack('>6H',0,0,1,0,0,0)+b'\xc0\x0c\0\x0c\0\1')
    def test_pcap_and_partial_tail(self):
        b=fixture();udp=struct.pack('>4H',5353,5353,len(b)+8,0)+b
        ip=bytes([0x45,0])+struct.pack('>H',len(udp)+20)+bytes(4)+bytes([64,17])+bytes(2)+bytes([10,0,0,2,224,0,0,251])
        packet=bytes(12)+b'\x08\0'+ip+udp
        pcap=struct.pack('<IHH4I',0xa1b2c3d4,2,4,0,0,512,1)+struct.pack('<4I',1,0,len(packet),len(packet))+packet
        with tempfile.TemporaryDirectory() as temp:
            p=Path(temp);(p/'receiver.log').write_text('mdns_packet source=10.0.0.2 bytes=%d hex=%s\n'%(len(b),b.hex()))
            (p/'discovery.pcap').write_bytes(pcap);r=analyze(p)
            self.assertEqual(r['pcap_records'],1);self.assertEqual(len(r['mdns']),1);self.assertFalse(r['errors'])
            self.assertEqual(r['packets'][0]['dns']['records'][1]['port'],7000)
            (p/'discovery.pcap').write_bytes(pcap+b'partial');self.assertTrue(analyze(p)['errors'])
if __name__=='__main__':unittest.main()
