"""Host policy/model checks; fixtures never use real tablet MAC addresses."""

import json
from pathlib import Path
import shutil
import tempfile
import unittest

from tools.sdis.admission import (Binding, BLOCK_START, BLOCK_END, canonical_mac, load_policy,
                                  make_plan, render_dhcp, render_pf, render_sources,
                                  without_owned_block)
from tools.sdis.network import PF_PROFILE_NAMES
from tools.sdis.stock_admission import authentication_effects

ROOT = Path(__file__).resolve().parents[1]


class AdmissionTests(unittest.TestCase):
    def policy(self, entries, **extra):
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp)/'policy.json'
            path.write_text(json.dumps({'schema_version':1,'bindings':entries,**extra}))
            return load_policy(path)

    def test_stock_new_mac_changes_dhcp_and_persistence_without_direct_pf_add(self):
        result = authentication_effects([], '02:00:00:00:00:01')
        self.assertEqual(result['handler_pf_argv'],[])
        self.assertEqual(result['dhcp_text'],'dhcp-host=02-00-00-00-00-01,SDIS1,10.173.189.100\n')
        self.assertEqual(result['persistence_fragment'],{'SDISDevices':[{'MAC':'02-00-00-00-00-01'}]})
        self.assertTrue(result['rewrite_dhcp'])
        self.assertTrue(result['persist_model'])
        self.assertFalse(result['global_pf_revocation_verified'])

    def test_stock_known_mac_uses_ordinal_slot_and_does_not_rewrite_dhcp(self):
        result = authentication_effects(['02:00:00:00:00:01','02:00:00:00:00:02'],
                                        '02:00:00:00:00:02')
        self.assertEqual(result['handler_pf_argv'],[['/armle/sbin/pfctl','-tsdis','-Tadd','10.173.189.101']])
        self.assertFalse(result['rewrite_dhcp'])
        self.assertFalse(result['persist_model'])

    def test_stock_third_mac_evicts_oldest_and_reassigns_remaining_ordinals(self):
        result = authentication_effects(['02:00:00:00:00:01','02:00:00:00:00:02'],
                                        '02:00:00:00:00:03')
        self.assertEqual(result['evicted'],'02-00-00-00-00-01')
        self.assertEqual(result['dhcp_text'], 'dhcp-host=02-00-00-00-00-02,SDIS1,10.173.189.100\n'
                                             'dhcp-host=02-00-00-00-00-03,SDIS2,10.173.189.101\n')
        self.assertEqual(result['handler_pf_argv'],[])
        self.assertFalse(result['global_pf_revocation_verified'])

    def test_literal_mac_and_reserved_addresses(self):
        bindings = self.policy([{'device_id':'tablet-b','mac':'02:00:00:aa:bb:02','slot':2},
                                {'device_id':'tablet-a','mac':'02:00:00:aa:bb:01','slot':1}])
        self.assertEqual([(b.mac,str(b.address),b.hostname) for b in bindings],
                         [('02:00:00:AA:BB:01','10.173.189.102','SDISCUSTOM1'),
                          ('02:00:00:AA:BB:02','10.173.189.103','SDISCUSTOM2')])
        for mac in ('00:00:00:00:00:00','FF:FF:FF:FF:FF:FF','01:00:00:00:00:01',
                    '02-00-00-00-00-01','02:00:00:00:00:*','02:00:00:00:00:01\n',None):
            with self.assertRaises(ValueError):
                canonical_mac(mac)

    def test_duplicate_unknown_and_missing_fields_rejected(self):
        valid = {'device_id':'tablet-a','mac':'02:00:00:00:00:01','slot':1}
        variants = [dict(valid,slot=True),dict(valid,slot=3),dict(valid,mac=None),
                    dict(valid,device_id='a\n'),dict(valid,ip='10.173.189.100')]
        for entry in variants:
            with self.assertRaises(ValueError):
                self.policy([entry])
        for changed in [dict(valid,slot=2),dict(valid,mac='02:00:00:00:00:02'),
                        dict(valid,device_id='tablet-b')]:
            with self.assertRaises(ValueError):
                self.policy([valid,changed])
        with self.assertRaises(ValueError):
            self.policy([valid],allow_subnet=True)

    def test_empty_plan_has_no_admission_and_no_network(self):
        plan = make_plan(self.policy([]))
        self.assertFalse(plan['review_ready'])
        self.assertFalse(plan['network_access'])
        self.assertFalse(plan['installed'])
        self.assertEqual(plan['allowed_tcp_ports'],[21602])
        self.assertEqual(len(plan['pf_sources']),4)
        with self.assertRaises(ValueError):
            render_sources(ROOT,[])

    def test_dhcp_full_original_preserved_and_bindings_literal(self):
        original = (ROOT/'deploy/sdis/network/dnsmasq.conf.original').read_text()
        result = render_dhcp(original,[Binding('tablet','02:00:00:00:00:01',1)])
        self.assertTrue(result.startswith(original))
        self.assertIn('dhcp-host=02:00:00:00:00:01,SDISCUSTOM1,10.173.189.102\n',result)
        self.assertIn('conf-file=/tmp/dnsmasq.sdis.conf\n',result)
        self.assertEqual(without_owned_block(result),original)
        self.assertEqual(render_dhcp(result,[]),original)
        for changed in [original.replace('10.173.189.99','10.173.189.102'),
                        original+'dhcp-host=02:00:00:00:00:02,10.173.189.102\n']:
            with self.assertRaises(ValueError):
                render_dhcp(changed,[Binding('tablet','02:00:00:00:00:01',1)])

    def test_all_canonical_pf_profiles_exact_control_only_rules_and_no_stock_changes(self):
        for name in PF_PROFILE_NAMES:
            with self.subTest(name=name):
                current = (ROOT/'deploy/wireless/firewall'/name).read_text()
                result = render_pf(current,[Binding('tablet','02:00:00:00:00:01',1)])
                block = result.split(BLOCK_START)[1].split(BLOCK_END)[0]
                self.assertIn('pass in  quick on $wlan_if proto tcp from 10.173.189.102 to ($wlan_if) port 21602 allow-opts\n',block)
                self.assertIn('pass out quick on $wlan_if proto tcp from ($wlan_if) port 21602 to 10.173.189.102 allow-opts queue(control_out, control_ack)\n',block)
                self.assertNotIn('proto udp',block)
                self.assertNotIn('21603',block)
                self.assertNotIn('10.173.189.100',block)
                self.assertEqual(without_owned_block(result),current)
                self.assertEqual(render_pf(result,[Binding('tablet','02:00:00:00:00:01',1)]),result)
                self.assertEqual(render_pf(result,[]),current)
                # No other source is admitted by the generated literal rule.
                admitted_sources = [line.split(' from ')[1].split(' to ')[0] for line in block.splitlines()
                                    if line.startswith('pass in')]
                self.assertEqual(admitted_sources,['10.173.189.102'])

    def test_full_file_renderer_uses_only_canonical_sources_and_preserves_originals(self):
        with tempfile.TemporaryDirectory() as temp:
            repo = Path(temp)
            for subdir in ('deploy/sdis/network','deploy/wireless/firewall'):
                (repo/subdir).mkdir(parents=True)
                for source in (ROOT/subdir).iterdir():
                    if source.is_file():
                        shutil.copyfile(source,repo/subdir/source.name)
            originals = {path:path.read_bytes() for path in repo.rglob('*.original')}
            result = render_sources(repo,[Binding('tablet','02:00:00:00:00:01',1)])
            self.assertEqual(len(result),5)
            self.assertEqual([r['path'] for r in result[1:]],
                             ['deploy/wireless/firewall/'+name for name in PF_PROFILE_NAMES])
            self.assertTrue(all(path.read_bytes()==data for path,data in originals.items()))
            render_sources(repo,[],allow_empty=True)
            self.assertEqual((repo/'deploy/sdis/network/dnsmasq.conf').read_bytes(),
                             (repo/'deploy/sdis/network/dnsmasq.conf.original').read_bytes())
            self.assertTrue(all(path.read_bytes()==data for path,data in originals.items()))

    def test_malformed_later_profile_never_partially_rewrites_sources(self):
        with tempfile.TemporaryDirectory() as temp:
            repo = Path(temp)
            dhcp = repo/'deploy/sdis/network'
            pf = repo/'deploy/wireless/firewall'
            dhcp.mkdir(parents=True)
            pf.mkdir(parents=True)
            for name in ('dnsmasq.conf','dnsmasq.conf.original'):
                shutil.copyfile(ROOT/'deploy/sdis/network'/name,dhcp/name)
            for name in PF_PROFILE_NAMES:
                shutil.copyfile(ROOT/'deploy/wireless/firewall'/name,pf/name)
            (pf/'pf.ppp0.conf').write_text('invalid profile')
            before = {path:path.read_bytes() for path in repo.rglob('*') if path.is_file()}
            with self.assertRaises(ValueError):
                render_sources(repo,[Binding('tablet','02:00:00:00:00:01',1)])
            self.assertTrue(all(path.read_bytes()==data for path,data in before.items()))

    def test_malformed_owned_block_rejected(self):
        for source in (BLOCK_START+'x',BLOCK_END+'x',BLOCK_START+BLOCK_START+BLOCK_END,
                       BLOCK_END+BLOCK_START):
            with self.assertRaises(ValueError):
                without_owned_block(source)


if __name__ == '__main__':
    unittest.main()
