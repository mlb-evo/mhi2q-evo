"""Host-only SDIS admission planner and full-file source renderer.

No sockets, runtime PF operations, head-unit commands or persistence writes.
PF sources always use the four canonical deploy/wireless/firewall copies.
"""

import argparse
from dataclasses import dataclass
import hashlib
import json
from pathlib import Path
import re
import tempfile

from .identity import DEVICE_ID_PATTERN
from .network import (DYNAMIC_POOL_FIRST, DYNAMIC_POOL_LAST, DYNAMIC_LEASE_TIME, STATIC_LEASE_TIME,
                      WLAN_NETWORK, WLAN_NETMASK, MAC_MULTICAST_MASK,
                      MAC_ZERO, PF_PROFILE_NAMES, POLICY_SCHEMA_VERSION,
                      PROTOTYPE_ALLOWED_TCP_PORTS, PROTOTYPE_HOSTNAME_PREFIX,
                      PROTOTYPE_SLOT_ADDRESSES, STOCK_DHCP_INCLUDE)


ROOT = Path(__file__).resolve().parents[2]
PF_SECTION_MARKER = '### SDIS-related rules'
BLOCK_START = '# BEGIN PROJECT SDIS CONTROL ADMISSION\n'
BLOCK_END = '# END PROJECT SDIS CONTROL ADMISSION\n'
MAC_PATTERN = re.compile(r'(?:[0-9A-Fa-f]{2}:){5}[0-9A-Fa-f]{2}')


@dataclass(frozen=True)
class Binding:
    device_id: str
    mac: str
    slot: int

    @property
    def address(self):
        return PROTOTYPE_SLOT_ADDRESSES[self.slot]

    @property
    def hostname(self):
        return PROTOTYPE_HOSTNAME_PREFIX + str(self.slot)


def canonical_mac(value):
    if not isinstance(value, str) or not MAC_PATTERN.fullmatch(value):
        raise ValueError('MAC requires six explicit colon-separated hex octets')
    value = value.upper()
    if value == MAC_ZERO or int(value[:2], 16) & MAC_MULTICAST_MASK:
        raise ValueError('MAC must be a nonzero unicast address')
    return value


def load_policy(path):
    policy = json.loads(Path(path).read_text())
    if not isinstance(policy, dict) or set(policy) != {'schema_version', 'bindings'}:
        raise ValueError('Policy requires only schema_version and bindings')
    if type(policy['schema_version']) is not int or policy['schema_version'] != POLICY_SCHEMA_VERSION or not isinstance(policy['bindings'], list):
        raise ValueError('Unsupported admission policy schema')
    result = []
    seen_ids, seen_macs, seen_slots = set(), set(), set()
    for item in policy['bindings']:
        if not isinstance(item, dict) or set(item) != {'device_id', 'mac', 'slot'}:
            raise ValueError('Binding requires device_id, mac and slot')
        name, slot = item['device_id'], item['slot']
        if not isinstance(name, str) or not DEVICE_ID_PATTERN.fullmatch(name):
            raise ValueError('Invalid stable device_id')
        if type(slot) is not int or slot not in PROTOTYPE_SLOT_ADDRESSES:
            raise ValueError('Custom slot must be 1 or 2; distinct from stock SDIS slots')
        mac = canonical_mac(item['mac'])
        if name in seen_ids or mac in seen_macs or slot in seen_slots:
            raise ValueError('Duplicate device_id, MAC or slot')
        seen_ids.add(name)
        seen_macs.add(mac)
        seen_slots.add(slot)
        result.append(Binding(name, mac, slot))
    return sorted(result, key=lambda binding: binding.slot)


def without_owned_block(source):
    start, end = source.count(BLOCK_START), source.count(BLOCK_END)
    if (start, end) == (0, 0):
        return source
    if (start, end) != (1, 1):
        raise ValueError('Malformed or duplicated project admission block')
    before, rest = source.split(BLOCK_START)
    body, after = rest.split(BLOCK_END)
    if BLOCK_START in body or source.index(BLOCK_START) > source.index(BLOCK_END):
        raise ValueError('Malformed project admission block ordering')
    return before + after


def dhcp_block(bindings):
    lines = [BLOCK_START.rstrip('\n')]
    for binding in bindings:
        lines.append(f'dhcp-host={binding.mac},{binding.hostname},{binding.address}')
    return '\n'.join(lines) + '\n' + BLOCK_END


def render_dhcp(original, bindings):
    source = without_owned_block(original)
    active = [line.strip() for line in source.splitlines()
              if line.strip() and not line.lstrip().startswith('#')]
    required = {f'dhcp-range={DYNAMIC_POOL_FIRST},{DYNAMIC_POOL_LAST},{WLAN_NETMASK},{DYNAMIC_LEASE_TIME}',
                f'dhcp-range={WLAN_NETWORK.network_address},static,{STATIC_LEASE_TIME}', f'conf-file={STOCK_DHCP_INCLUDE}'}
    if not required <= set(active):
        raise ValueError('DHCP baseline differs from reviewed P5092 pool/include')
    # Reject overlap with pre-existing explicit reservations in the complete source.
    for line in active:
        if not line.startswith('dhcp-host='):
            continue
        fields = line.partition('=')[2].split(',')
        for binding in bindings:
            if (binding.mac.lower() in [field.lower() for field in fields] or
                    str(binding.address) in fields or binding.hostname in fields):
                raise ValueError('Custom binding conflicts with existing DHCP reservation')
    if not bindings:
        return source
    return source + ('' if source.endswith('\n') else '\n') + dhcp_block(bindings)


def render_pf(current, bindings):
    source = without_owned_block(current)
    if source.count(PF_SECTION_MARKER) != 1 or source.count('wlan_if    = "uap0"') != 1:
        raise ValueError('PF source differs from canonical P5092 profile')
    if not bindings:
        return source
    lines = [BLOCK_START.rstrip('\n'), '# Exact custom IPs; stock <sdis> membership is unchanged.']
    for binding in bindings:
        for port in PROTOTYPE_ALLOWED_TCP_PORTS:
            lines.append(f'pass in  quick on $wlan_if proto tcp from {binding.address} to ($wlan_if) port {port} allow-opts')
            lines.append(f'pass out quick on $wlan_if proto tcp from ($wlan_if) port {port} to {binding.address} allow-opts queue(control_out, control_ack)')
    block = '\n'.join(lines) + '\n' + BLOCK_END
    return source.replace(PF_SECTION_MARKER, block + PF_SECTION_MARKER, 1)


def make_plan(bindings):
    return {'schema_version':POLICY_SCHEMA_VERSION, 'network_access':False, 'installed':False,
            'review_ready':bool(bindings), 'missing':['stable Wi-Fi MAC bindings'] if not bindings else [],
            'bindings':[{'device_id':b.device_id, 'mac':b.mac, 'custom_slot':b.slot,
                         'address':str(b.address), 'hostname':b.hostname} for b in bindings],
            'allowed_tcp_ports':list(PROTOTYPE_ALLOWED_TCP_PORTS),
            'stock_sdis_changed':False,
            'dhcp_source':'deploy/sdis/network/dnsmasq.conf',
            'dhcp_destination':'/etc/dnsmasq.conf',
            'pf_sources':['deploy/wireless/firewall/'+name for name in PF_PROFILE_NAMES],
            'unit_validation_required':True}


def render_sources(repo, bindings, allow_empty=False):
    if not bindings and not allow_empty:
        raise ValueError('No real MAC bindings: sources are not rendered')
    repo = Path(repo)
    dhcp = repo/'deploy/sdis/network/dnsmasq.conf'
    original = dhcp.with_name('dnsmasq.conf.original')
    paths = [dhcp, *[repo/'deploy/wireless/firewall'/name for name in PF_PROFILE_NAMES]]
    if any(path.is_symlink() for path in [original, *paths]):
        raise ValueError('Review source cannot be a symlink')
    captured = {path:path.read_bytes() for path in paths}
    outputs = {dhcp:render_dhcp(original.read_text(), bindings).encode()}
    for path in paths[1:]:
        outputs[path] = render_pf(captured[path].decode(), bindings).encode()
    if any(path.read_bytes() != captured[path] for path in paths):
        raise RuntimeError('Canonical review source changed while rendering')
    # All validation precedes writes. Only complete local source files are replaced.
    for path, data in outputs.items():
        with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as temporary:
            temporary.write(data)
            staged = Path(temporary.name)
        try:
            staged.chmod(path.stat().st_mode & 0o777)
            staged.replace(path)
        finally:
            staged.unlink(missing_ok=True)
    return [{'path':str(path.relative_to(repo)), 'sha256':hashlib.sha256(data).hexdigest()}
            for path, data in outputs.items()]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('mode', choices=('plan', 'render', 'clear'))
    parser.add_argument('--policy', default=str(ROOT/'deploy/sdis/network/policy.json'))
    args = parser.parse_args()
    try:
        bindings = load_policy(args.policy)
        report = make_plan(bindings)
        if args.mode == 'clear':
            report = make_plan([])
            report['rendered_files'] = render_sources(ROOT, [], allow_empty=True)
        elif args.mode == 'render':
            report['rendered_files'] = render_sources(ROOT, bindings)
    except (OSError, ValueError, RuntimeError) as error:
        parser.error(str(error))
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
