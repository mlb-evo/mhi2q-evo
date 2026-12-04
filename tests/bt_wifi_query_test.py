"""Run stock-reader transport against local fixture children only, with sanitizers."""
import os
import hashlib
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
with tempfile.TemporaryDirectory(prefix='bt-wifi-query-') as directory:
    work = Path(directory)
    (work / 'bt_wifi_fingerprint.h').write_text(
        '#define BT_WIFI_PC_BYTES 1\n#define BT_WIFI_PC_CRC32 0\n'
        '#define BT_WIFI_UAP_BYTES 1\n#define BT_WIFI_UAP_CRC32 0\n')
    source = (ROOT / 'src/hook_btstack/bt_wifi_config.c').read_text()
    (work / 'bt_wifi_read_under_test.h').write_text(source[source.index('int bt_wifi_config_read('):])
    settings = (b'SSID = Test AP\nChannel = 36\nPROTOCOL = WPA2 \nKeyMgmt = PSK\n'
                b'Protocol WPA2 : PairwiseCipher = AES CCMP\nGroupCipher = AES CCMP\n'
                b'BSS status = started\nWPA passphrase = ' +
                hashlib.pbkdf2_hmac('sha1', b'12345678', b'Test AP', 4096, 32).hex().encode() + b'\n')
    (work / 'bt_wifi_snapshot_fixture.h').write_text(
        'static const unsigned char fixture_settings[] = {' + ','.join(map(str, settings)) + '};\n' +
        'static const char fixture_psk_hex[] = "' + hashlib.pbkdf2_hmac('sha1', b'12345678', b'Test AP', 4096, 32).hex() + '";\n')
    binary = work / 'query'
    subprocess.run([os.environ.get('CC', 'cc'), '-std=c99', '-Wall', '-Wextra', '-Werror',
                    '-g', '-fsanitize=address,undefined', '-I' + str(work),
                    str(ROOT / 'tests/bt_wifi_query_test.c'),
                    str(ROOT / 'src/common/crypto/wpa_psk.c'),
                    str(ROOT / 'src/common/async_log.c'), '-pthread', '-o', str(binary)], check=True)
    subprocess.run([str(binary)], check=True, timeout=10)
print('Wi-Fi stock-reader transport: bounds, timeout/reap, no stderr/override leaks, QNX positive fcntl PASS')
