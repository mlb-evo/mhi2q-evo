"""dsistartup.json starts the video supervisor from one last normal-startup command."""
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
        self.value = sm.load(ROOT / sm.REVIEWED)

    def check(self, value):
        self.reviewed.write_text(json.dumps(value))
        return sm.validate(self.reviewed)

    def copy(self):
        return json.loads(json.dumps(self.value))

    def test_reviewed_file_starts_supervisor_last(self):
        self.assertEqual(sm.validate(ROOT / sm.REVIEWED), ROOT / sm.REVIEWED)
        self.assertEqual(self.value[sm.STARTUP_LIST][-1], {
            'cmd': 'system-call',
            'commandline': '/bin/sh /mnt/app/root/hooks/carplay_video_supervisor.sh '
                           '</dev/null >>/tmp/carplay_video_supervisor.log 2>&1 &',
            'timeout': 10000, 'blocking': False})

    def test_supervisor_not_last_refused(self):
        value = self.copy()
        value[sm.STARTUP_LIST].insert(0, value[sm.STARTUP_LIST].pop())
        with self.assertRaisesRegex(ValueError, 'must run'):
            self.check(value)

    def test_retired_procstart_refused(self):
        value = self.copy()
        value[sm.STARTUP_LIST][-1] = {'cmd': 'procstart', 'app': 'carplay_video_service',
                                      'timeout': 10000, 'blocking': False}
        with self.assertRaisesRegex(ValueError, 'must run'):
            self.check(value)

    def test_second_supervisor_start_refused(self):
        value = self.copy()
        value['on_startup_download'].append(dict(value[sm.STARTUP_LIST][-1]))
        with self.assertRaisesRegex(ValueError, 'exactly once'):
            self.check(value)


if __name__ == '__main__':
    unittest.main()
