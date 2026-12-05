"""dsistartup.json is the factory file plus the video supervisor command."""
import json
from pathlib import Path
import sys
import tempfile
import unittest
ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
import video_servicemgr as sm


class DsistartupTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.reviewed = Path(self.temp.name) / 'dsistartup.json'
        self.factory = ROOT / sm.FACTORY
        self.value = sm.load(ROOT / sm.REVIEWED)

    def check(self, value):
        self.reviewed.write_text(json.dumps(value))
        return sm.validate(self.reviewed, self.factory)

    def test_reviewed_file_is_factory_plus_supervisor(self):
        self.assertEqual(sm.validate(ROOT / sm.REVIEWED, self.factory), ROOT / sm.REVIEWED)
        factory = sm.load(self.factory)
        self.assertEqual(self.value[sm.STARTUP_LIST][:-1], factory[sm.STARTUP_LIST])
        self.assertEqual(self.value[sm.STARTUP_LIST][-1], {
            'cmd': 'system-call',
            'commandline': '/bin/sh /mnt/app/root/hooks/carplay_video_supervisor.sh '
                           '</dev/null >>/tmp/carplay_video_supervisor.log 2>&1 &',
            'timeout': 10000, 'blocking': False})

    def test_other_edits_refused(self):
        value = json.loads(json.dumps(self.value))
        value['on_startup_download'].append({'cmd': 'sleep', 'timeout': 1})
        with self.assertRaisesRegex(ValueError, 'may only append'):
            self.check(value)
        value = json.loads(json.dumps(self.value))
        value[sm.STARTUP_LIST].insert(0, value[sm.STARTUP_LIST].pop())
        with self.assertRaisesRegex(ValueError, 'may only append'):
            self.check(value)

    def test_unknown_command_refused(self):
        value = json.loads(json.dumps(self.value))
        value[sm.STARTUP_LIST][-1] = {'cmd': 'procstart', 'app': 'carplay_video_service',
                                      'timeout': 10000, 'blocking': False}
        with self.assertRaisesRegex(ValueError, 'must run'):
            self.check(value)
        value[sm.STARTUP_LIST].pop()
        with self.assertRaises(ValueError):
            self.check(value)

    def test_factory_file_alone_refused(self):
        with self.assertRaises(ValueError):
            sm.validate(self.factory, self.factory)


if __name__ == '__main__':
    unittest.main()
