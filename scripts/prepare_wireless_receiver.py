#!/usr/bin/env python3
"""Prepare private diagnostic inputs from saved MMI data; no head-unit access."""
import argparse
import hashlib
import ipaddress
import json
import os
from pathlib import Path
import plistlib
import re
import struct
import sys

ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT))
from tools.wireless.control import parameters,read_string,decode,tlv,frame
from tools.wireless.identity import capability_profile

# Historical saved captures can use implicit main type0.
INFO_DISPLAY_LEGACY_MAIN = 0


def receiver_stream_type(name):
    header = (ROOT / 'src/common/airplay/stream.h').read_text()
    return int(re.search(r'\b' + re.escape(name) + r'\s*=\s*(\d+)\b', header)[1])


RX_STREAM_MAIN_AUDIO = receiver_stream_type('RX_STREAM_MAIN_AUDIO')
RX_STREAM_ALT_AUDIO = receiver_stream_type('RX_STREAM_ALT_AUDIO')
RX_STREAM_SCREEN_MAIN = receiver_stream_type('RX_STREAM_SCREEN_MAIN')
RX_STREAM_SCREEN_CLUSTER = receiver_stream_type('RX_STREAM_SCREEN_CLUSTER')
INFO_DISPLAY_MAIN = RX_STREAM_SCREEN_MAIN


def info_bt_addresses(info):
    addresses=info.get('bluetoothIDs')
    if not isinstance(addresses,list) or not 1<=len(addresses)<=8:
        raise ValueError('Expected bounded /info Bluetooth address list')
    if any(not isinstance(x,str) or not re.fullmatch(r'(?:[0-9A-Fa-f]{2}:){5}[0-9A-Fa-f]{2}',x) for x in addresses):
        raise ValueError('Invalid /info Bluetooth address')
    return b''.join(bytes.fromhex(x.replace(':','')) for x in addresses)


def stock_info(path):
    """Bounded Ethernet PCAP TCP reassembly; choose a complete captured /info body.
    Saved USB capture only. Not a live sniffer, retransmissions cannot override bytes.
    """
    raw=path.read_bytes()
    if len(raw)>32*1024*1024 or len(raw)<24 or raw[:4] not in (b'\xd4\xc3\xb2\xa1',b'\xa1\xb2\xc3\xd4'):
        raise ValueError('Unsupported saved PCAP')
    endian='<' if raw[:4]==b'\xd4\xc3\xb2\xa1' else '>'
    if struct.unpack_from(endian+'I',raw,20)[0]!=1:raise ValueError('Expected Ethernet PCAP')
    streams={};at=24
    while at<len(raw):
        if len(raw)-at<16:raise ValueError('Truncated PCAP record')
        size=struct.unpack_from(endian+'I',raw,at+8)[0];at+=16
        if size>len(raw)-at:raise ValueError('Truncated PCAP packet')
        p=raw[at:at+size];at+=size
        if len(p)<14:continue
        eth=int.from_bytes(p[12:14],'big');off=14
        if eth==0x800:
            if len(p)<34:continue
            length=int.from_bytes(p[16:18],'big');ihl=(p[14]&15)*4
            if ihl<20 or len(p)<14+length or int.from_bytes(p[20:22],'big')&0x3fff:continue
            proto=p[23];src=p[26:30];dst=p[30:34];p=p[:14+length];off+=ihl
        elif eth==0x86dd:
            if len(p)<54:continue
            length=int.from_bytes(p[18:20],'big');proto=p[20];src=p[22:38];dst=p[38:54]
            if len(p)<54+length:continue
            p=p[:54+length];off=54
            for _ in range(8):
                if proto not in (0,43,60):break
                if off+2>len(p):break
                nxt=p[off];off+=(p[off+1]+1)*8;proto=nxt
        else:continue
        if proto!=6 or off+20>len(p):continue
        sport,dport,seq=struct.unpack_from('>HHI',p,off);header=(p[off+12]>>4)*4
        if header<20 or off+header>len(p) or sport!=5000:continue
        payload=p[off+header:]
        if payload:streams.setdefault((src,dst,sport,dport),[]).append((seq,payload))
    candidates=[]
    for parts in streams.values():
        parts.sort();start=None;buf=bytearray();chunks=[]
        for seq,p in parts:
            if start is None:start=seq
            if seq>start+len(buf):chunks.append(bytes(buf));buf=bytearray();start=seq
            overlap=max(0,start+len(buf)-seq)
            if overlap and buf[seq-start:seq-start+min(overlap,len(p))]!=p[:overlap]:raise ValueError('Conflicting TCP overlap')
            if overlap<len(p):buf.extend(p[overlap:])
        chunks.append(bytes(buf))
        for b in chunks:
            pos=0
            while True:
                pos=b.find(b'bplist00',pos)
                if pos<0:break
                # Require an immediately preceding HTTP response header with explicit length.
                h=b.rfind(b'RTSP/1.0 200',0,pos)
                if h<0:h=b.rfind(b'HTTP/1.1 200',0,pos)
                end=b.find(b'\r\n\r\n',h) if h>=0 else -1
                if end+4==pos:
                    import re
                    m=re.search(rb'Content-Length:\s*(\d+)',b[h:end],re.I)
                    if m:
                        n=int(m[1])
                        if n<=65536 and pos+n<=len(b):
                            try:value=plistlib.loads(b[pos:pos+n])
                            except (ValueError,plistlib.InvalidFileException):value=None
                            if isinstance(value,dict) and {'deviceID','displays','sourceVersion','audioFormats'}<=value.keys():candidates.append(value)
                pos+=8
    if not candidates:raise ValueError('No complete saved MMI /info response')
    first=plistlib.dumps(candidates[0],fmt=plistlib.FMT_BINARY)
    if any(plistlib.dumps(x,fmt=plistlib.FMT_BINARY)!=first for x in candidates):raise ValueError('Conflicting /info snapshots')
    return candidates[0]


def diagnostic_audio_info(info):
    # Keep only witnessed capability categories and latency values. Zero input
    # support means no microphone; no fabricated hardware latency is supplied.
    header = (ROOT / 'src/common/wireless_audio/wireless_audio_codec.h').read_text()
    import re
    supported = 0
    for name in ('PCM_S16_16000_MONO', 'PCM_S16_48000_STEREO'):
        supported |= int(re.search(r'#define WAC_FORMAT_' + name + r' (0x[0-9a-fA-F]+)u', header)[1], 16)
    formats = []
    for original in info.get('audioFormats', []):
        if original.get('type') not in (RX_STREAM_MAIN_AUDIO, RX_STREAM_ALT_AUDIO):
            continue
        output = original.get('audioOutputFormats', 0) & supported
        if output:
            item = dict(original)
            item['audioOutputFormats'] = output
            item.pop('audioInputFormats', None)
            formats.append(item)
    info['audioFormats'] = formats
    pairs = {(x['type'], x.get('audioType')) for x in formats}
    latencies = []
    for original in info.get('audioLatencies', []):
        if (original.get('type'), original.get('audioType')) in pairs:
            item = dict(original)
            item.pop('inputLatencyMicros', None)
            latencies.append(item)
    info['audioLatencies'] = latencies
    return info


def cluster_view_areas(info):
    """Use the wired profiles, in the fixed 1x wireless cluster geometry."""
    geometry = (ROOT / 'src/common/carplay_geometry.h').read_text()
    def constant(name):
        return int(re.search(r'#define ' + name + r' (\d+)', geometry)[1])
    for display in info.get('displays', []):
        if display.get('type') != RX_STREAM_SCREEN_CLUSTER:
            continue
        if (display.get('widthPixels'), display.get('heightPixels')) != (1440, 455):
            raise ValueError('Wireless view areas require the 1x cluster display')
        display['viewAreas'] = [
            {'originXPixels': 0, 'originYPixels': 0,
             'widthPixels': display['widthPixels'], 'heightPixels': constant('CP_VIEW_H'),
             'safeArea': {key: constant('CP_' + profile + '_SAFE_' + axis)
                          for key, axis in [('originXPixels', 'X'), ('originYPixels', 'Y'),
                                            ('widthPixels', 'W'), ('heightPixels', 'H')]}}
            for profile in ('FULL', 'SMALL', 'CLASSIC')]
        display['initialViewArea'] = 0
        display['adjacentViewAreas'] = []
    return info


def video_info_profile(info, main_only=False):
    if main_only:
        # Saved captures may omit type or use the legacy main type.
        info['displays'] = [d for d in info.get('displays', [])
                            if d.get('type', INFO_DISPLAY_LEGACY_MAIN) in (INFO_DISPLAY_LEGACY_MAIN, INFO_DISPLAY_MAIN)]
        return info
    return cluster_view_areas(info)


def prepare(pcap,bind,output):
    ip=ipaddress.IPv4Address(bind)
    if ip.is_unspecified or ip.is_loopback or ip.is_multicast or ip.is_reserved:raise ValueError('Expected AP unicast IPv4')
    captured=stock_info(pcap)
    device=captured['deviceID']
    from wireless_info_profile import profile, review_json
    bluetooth=info_bt_addresses(captured)
    if len(bluetooth) != 6:
        raise ValueError('C profile requires one witnessed Bluetooth identity')
    bluetooth_text=':'.join('%02X' % x for x in bluetooth)
    info=profile(device, bluetooth_text, True)
    if not isinstance(device,str) or len(device)!=17:raise ValueError('Expected stock MAC-format deviceID')
    # Preserve saved display/HID payload; narrow audio to diagnostic output LPCM.
    identity=capability_profile()
    output.mkdir(parents=True,exist_ok=True);output.chmod(0o700)
    arrays={'bw_device_id':device.encode(),
            'bw_source_version':info['sourceVersion'].encode(),'bw_identity_profile':identity,
            'bw_info_bt_addresses':info_bt_addresses(info)}
    header='/* Private generated diagnostic configuration; never commit. */\n'
    for name,data in arrays.items():header+='static const unsigned char '+name+'[] = {'+','.join(str(x) for x in data)+'};\n'
    (output/'bt_wireless_config.h').write_text(header);(output/'bt_wireless_config.h').chmod(0o600)
    # Remove obsolete generated key material when reusing the build directory.
    (output/'identity.bin').unlink(missing_ok=True)
    (output/'info.bin').unlink(missing_ok=True)
    (output/'info-profile.json').write_text(json.dumps(review_json(info),indent=2)+'\n')
    (output/'info-profile.json').chmod(0o600)
    (output/'config-manifest.json').write_text(json.dumps({'legacy_bind_ip':str(ip),'bind_ip_source':'live_uap0',
        'wifi_credentials_source':'live_persistence_uap0_psk_verified','identity_source':'independent_provider',
        'identity_name_source':'config_displayName','pairing_identity_source':'manager_persistent_store',
        'config_sha256':hashlib.sha256(header.encode()).hexdigest(),'source_pcap_sha256':hashlib.sha256(pcap.read_bytes()).hexdigest(),
        'gaps':['WCP-ID-01 independent libutil provider; on-unit validation pending','WCP-INFO-01 C-built P5092 profile; on-unit validation pending',
                'WCP-WIFI-01 live persistence password with driver PSK verification; on-unit validation pending',
                'stock media/SI adapter absent']},indent=2)+'\n')
    print('Private combined-test configuration prepared; credentials not printed.')


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--pcap',type=Path,default=ROOT/'local_logs/wireless-visit.wdilbsy6/D-usb-carplay0.pcap')
    p.add_argument('--identity-log',type=Path,help='Deprecated, ignored; source strings are read on the HU')
    p.add_argument('--bind-ip',default='10.173.189.1',help='Legacy metadata only; combined runtime selects current uap0 IPv4')
    p.add_argument('--output',type=Path,default=ROOT/'build/wireless-receiver')
    a=p.parse_args();prepare(a.pcap,a.bind_ip,a.output)
if __name__=='__main__':
    os.umask(0o077);main()
