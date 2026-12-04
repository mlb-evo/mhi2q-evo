"""Local full-bundle/config/readback checks. Never contact mmi."""
import json
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parent.parent


def config(path):
    return json.loads('\n'.join(line for line in path.read_text().splitlines()
                                if not line.lstrip().startswith('#')))


class BundleTest(unittest.TestCase):
    def test_stock_config_and_no_override(self):
        stock = config(ROOT / 'deploy/wireless/handoff/framework.json.original')
        agent, = [item for item in stock['procs'] if item['name'] == 'dio_manager']
        self.assertEqual(agent['id'], 351)
        self.assertEqual(agent['transport']['comm']['mmx']['resman']['path'], 'dio_manager')
        deploy = ROOT / 'deploy/wireless/dsicarplay'
        self.assertFalse((deploy / 'framework.json').exists())
        native = (ROOT / 'src/carplay_manager/dsicarplay/dsicarplay_native.c').read_text()
        self.assertIn('strcmp(d->framework, DSICARPLAY_STOCK_FRAMEWORK)', native)
        self.assertIn('lstat(WD_DIO_ENDPOINT, &endpoint)', native)
        self.assertIn('stock_agent_endpoint_exists', native)

    def test_unified_manager_starts_active_native_provider(self):
        runtime = (ROOT / 'src/carplay_manager/unified_runtime.c').read_text()
        self.assertIn('cm_shared_services_start(m, 1, &r.services)', runtime)
        services = (ROOT / 'src/carplay_manager/shared_services.c').read_text()
        self.assertIn('dsicarplay_start_extended(DSICARPLAY_STOCK_FRAMEWORK, active, &extension)',
                      services)
        script = (ROOT / 'scripts/build_wireless_bundle.sh').read_text()
        self.assertIn("manifest['dsicarplay']='p5092-native-active-v1'", script)
        self.assertFalse((ROOT / 'scripts/package_wireless_dsi_probe.py').exists())
        self.assertFalse((ROOT / 'scripts/verify_wireless_dsi_probe.py').exists())

    def test_old_input_path_removed(self):
        for name in ('java_patch/com/luka/carplay/core/WirelessKnobBridge.java',
                     'java_patch/com/luka/carplay/core/WirelessKnobTransport.java',
                     'src/carplay_manager/wlan/wireless_input.c',
                     'src/carplay_manager/wlan/wireless_input.h'):
            self.assertFalse((ROOT / name).exists())
        receiver = (ROOT / 'src/carplay_manager/wlan/receiver.c').read_text()
        self.assertNotIn('wireless_input_', receiver)


if __name__ == '__main__':
    unittest.main()
