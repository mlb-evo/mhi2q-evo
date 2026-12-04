"""Host CLI/file privacy checks with synthetic sources; not the firmware ABI."""
from pathlib import Path
import os
import stat
import subprocess
import tempfile
import unittest
import uuid

ROOT = Path(__file__).resolve().parents[1]

class ProviderTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory(prefix='wcp-id-test.', dir='/tmp')
        cls.directory = Path(cls.tmp.name)
        fixture = cls.directory / 'fixture.c'
        fixture.write_text('''#include <string.h>
#include "iap2_identity.h"
int p5092_identity_load(struct iap2_identity_values *v) {
    memset(v,0,sizeof(*v));
    strcpy(v->name,"Synthetic AP"); strcpy(v->manufacturer,"Synthetic maker");
    strcpy(v->firmware,"Synthetic version");
    strcpy(v->serial,"900150983cd24fb0d6963f7d28e17f72"); return 1;
}
''')
        cls.helper = cls.directory / 'identity_provider'
        subprocess.run([os.environ.get('CC', 'cc'), '-std=c99', '-Wall', '-Wextra', '-Werror',
            '-I' + str(ROOT / 'src/common/iap2'), str(fixture),
            str(ROOT / 'src/identity_provider/identity_provider.c'),
            str(ROOT / 'src/common/iap2/iap2_identity.c'), '-o', str(cls.helper)], check=True)

    @classmethod
    def tearDownClass(cls): cls.tmp.cleanup()

    def test_private_exclusive_output(self):
        output = Path('/tmp/wcp-id-cli-' + uuid.uuid4().hex)
        try:
            result = subprocess.run([self.helper, '--name-from-config', output], capture_output=True)
            self.assertEqual(result.returncode, 0)
            self.assertEqual(result.stdout, b'')
            self.assertNotIn(b'Synthetic', result.stderr)
            self.assertNotIn(b'900150', result.stderr)
            self.assertEqual(stat.S_IMODE(output.stat().st_mode), 0o600)
            before = output.read_bytes()
            self.assertTrue(before.startswith(b'@@'))
            result = subprocess.run([self.helper, '--name-from-config', output], capture_output=True)
            self.assertEqual(result.returncode, 1)
            self.assertEqual(output.read_bytes(), before)
        finally: output.unlink(missing_ok=True)

    def test_explicit_name_policy_and_tmp_path(self):
        for args in [[], ['--stock-brand', '/tmp/unused'],
                     ['--name-from-config', '/mnt/app/unused'],
                     ['--name-from-config', '/tmp/../mnt/app/unused']]:
            result = subprocess.run([self.helper] + args, capture_output=True)
            self.assertEqual(result.returncode, 2)
            self.assertEqual(result.stdout, b'')

if __name__ == '__main__': unittest.main()
