#!/usr/bin/env python3
"""Bounded offline DNS/PCAP metadata decoder. Output is private, not a readiness claim."""
import ipaddress
import json
from pathlib import Path
import re
import struct
import sys


def dns(data):
    if len(data)<12 or len(data)>65535:raise ValueError('DNS length')
    def name(start):
        at=start;end=None;seen=set();labels=[];length=0
        for _ in range(128):
            if at in seen or at>=len(data):raise ValueError('DNS name loop/bounds')
            seen.add(at);size=data[at];at+=1
            if size&0xc0==0xc0:
                if at>=len(data):raise ValueError('DNS pointer')
                if end is None:end=at+1
                at=((size&63)<<8)|data[at];continue
            if size&0xc0:raise ValueError('DNS label type')
            if not size:return '.'.join(labels),end if end is not None else at
            if at+size>len(data):raise ValueError('DNS label bounds')
            length+=size+1
            if length>255:raise ValueError('DNS name length')
            labels.append(data[at:at+size].decode('utf-8','replace'));at+=size
        raise ValueError('DNS name depth')
    _,flags,qd,an,ns,ar=struct.unpack_from('>6H',data)
    if qd+an+ns+ar>512:raise ValueError('DNS record limit')
    at=12;questions=[];records=[]
    for _ in range(qd):
        label,at=name(at)
        if at+4>len(data):raise ValueError('DNS question bounds')
        kind,cl=struct.unpack_from('>HH',data,at);at+=4
        questions.append({'name':label,'type':kind,'class':cl&32767,'unicast':bool(cl&32768)})
    for section,count in [('answer',an),('authority',ns),('additional',ar)]:
        for _ in range(count):
            label,at=name(at)
            if at+10>len(data):raise ValueError('DNS record bounds')
            kind,cl,ttl,size=struct.unpack_from('>HHIH',data,at);at+=10;end=at+size
            if end>len(data):raise ValueError('DNS rdata bounds')
            r={'section':section,'name':label,'type':kind,'class':cl&32767,'ttl':ttl}
            if kind in (5,12):
                r['target'],used=name(at)
                if used!=end:raise ValueError('DNS target size')
            elif kind==33:
                if size<7:raise ValueError('DNS SRV size')
                r['priority'],r['weight'],r['port']=struct.unpack_from('>HHH',data,at)
                r['target'],used=name(at+6)
                if used!=end:raise ValueError('DNS SRV target size')
            elif kind in (1,28) and size=={1:4,28:16}[kind]:r['address']=str(ipaddress.ip_address(data[at:end]))
            elif kind==16:
                texts=[];pos=at
                while pos<end:
                    n=data[pos];pos+=1
                    if pos+n>end:raise ValueError('DNS TXT bounds')
                    texts.append(data[pos:pos+n].decode('utf-8','replace'));pos+=n
                r['txt']=texts
            else:r['bytes']=size
            records.append(r);at=end
    return {'response':bool(flags&32768),'questions':questions,'records':records,'trailing_bytes':len(data)-at}


def ethernet(packet):
    if len(packet)<14:return None
    kind=int.from_bytes(packet[12:14],'big');at=14
    if kind==0x8100:
        if len(packet)<18:return None
        kind=int.from_bytes(packet[16:18],'big');at=18
    if kind==0x806:return {'protocol':'ARP','bytes':len(packet)}
    if kind==0x800:
        if len(packet)<at+20:return None
        ihl=(packet[at]&15)*4
        if ihl<20 or len(packet)<at+ihl:return None
        if int.from_bytes(packet[at+6:at+8],'big')&0x3fff:return {'protocol':'IP-fragment'}
        proto=packet[at+9];src=str(ipaddress.ip_address(packet[at+12:at+16]));dst=str(ipaddress.ip_address(packet[at+16:at+20]));at+=ihl
    elif kind==0x86dd:
        if len(packet)<at+40:return None
        proto=packet[at+6];src=str(ipaddress.ip_address(packet[at+8:at+24]));dst=str(ipaddress.ip_address(packet[at+24:at+40]));at+=40
        for _ in range(8):
            if proto not in (0,43,60):break
            if len(packet)<at+2:return None
            nxt=packet[at];at+=(packet[at+1]+1)*8;proto=nxt
        if proto not in (6,17):return None
    else:return None
    if len(packet)<at+8:return None
    sport,dport=struct.unpack_from('>HH',packet,at);r={'source':src,'destination':dst,'source_port':sport,'destination_port':dport}
    if proto==6 and len(packet)>=at+20:
        r.update(protocol='TCP',flags=packet[at+13],syn=bool(packet[at+13]&2));return r
    if proto!=17:return None
    size=int.from_bytes(packet[at+4:at+6],'big');payload=packet[at+8:min(len(packet),at+size)]
    r.update(protocol='UDP',truncated=at+size>len(packet))
    if 5353 in (sport,dport):
        try:r['dns']=dns(payload)
        except ValueError as exc:r['dns_error']=str(exc)
    elif sport in (67,68) or dport in (67,68):r['dhcp_observed']=True
    return r


def analyze(folder):
    result={'mdns':[],'packets':[],'errors':[]}
    log=folder/'receiver.log'
    if log.exists():
        for line in log.read_text(errors='replace').splitlines():
            m=re.fullmatch(r'mdns_packet source=([^ ]+) bytes=(\d+) hex=([0-9a-f]+)',line)
            if not m:continue
            try:
                if len(m[3])>3000 or len(m[3])!=int(m[2])*2:raise ValueError('mDNS capture size')
                result['mdns'].append({'source':m[1],**dns(bytes.fromhex(m[3]))})
            except ValueError as exc:result['errors'].append(str(exc))
    path=folder/'discovery.pcap'
    if path.exists() and path.stat().st_size>2*1024*1024:
        result['errors'].append('PCAP size limit exceeded')
    elif path.exists() and path.stat().st_size:
        data=path.read_bytes();formats={b'\xd4\xc3\xb2\xa1':'<',b'\xa1\xb2\xc3\xd4':'>',b'\x4d\x3c\xb2\xa1':'<',b'\xa1\xb2\x3c\x4d':'>'}
        try:
            if len(data)<24 or data[:4] not in formats:raise ValueError('PCAP header missing/partial')
            endian=formats[data[:4]]
            if struct.unpack_from(endian+'I',data,20)[0]!=1:raise ValueError('PCAP link type unsupported')
            at=24;count=0
            while at<len(data):
                if count>=2000:raise ValueError('PCAP packet limit')
                if len(data)-at<16:raise ValueError('PCAP partial record (capture may still run)')
                sec,sub,size,original=struct.unpack_from(endian+'4I',data,at);at+=16
                if size>65535 or size>len(data)-at:raise ValueError('PCAP partial payload (capture may still run)')
                event=ethernet(data[at:at+size]);at+=size;count+=1
                if event:result['packets'].append({'time_seconds':sec,'time_fraction_raw':sub,'captured':size,'original':original,**event})
            result['pcap_records']=count;result['packet_limit_reached']=count==2000
        except (ValueError,struct.error) as exc:result['errors'].append(str(exc))
    else:result['errors'].append('PCAP absent/empty; not proof of no traffic')
    (folder/'discovery-analysis.json').write_text(json.dumps(result,indent=2,ensure_ascii=True)+'\n')
    return result
if __name__=='__main__':
    r=analyze(Path(sys.argv[1]));print('DNS datagrams:',len(r['mdns']),'packet records:',r.get('pcap_records','incomplete'),'errors:',len(r['errors']))
