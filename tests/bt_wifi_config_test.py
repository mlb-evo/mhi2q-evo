"""Independent WPA2 vectors and bounded live-WLAN snapshot parser checks."""
import ctypes as C
import hashlib
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class Snapshot(C.Structure):
    _fields_ = [('ssid', C.c_ubyte * 33), ('password', C.c_ubyte * 64),
                ('ssid_size', C.c_size_t), ('password_size', C.c_size_t), ('channel', C.c_uint)]


class Diagnostic(C.Structure):
    _fields_ = [('reason', C.c_char_p), ('field', C.c_char_p)]


class WifiTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.work = tempfile.TemporaryDirectory(prefix='bt-wifi-')
        directory = Path(cls.work.name)
        (directory / 'bt_wifi_fingerprint.h').write_text(
            '#define BT_WIFI_PC_BYTES 1\n#define BT_WIFI_PC_CRC32 0\n'
            '#define BT_WIFI_UAP_BYTES 1\n#define BT_WIFI_UAP_CRC32 0\n')
        binary = directory / 'wifi.so'
        subprocess.run([os.environ.get('CC', 'cc'), '-std=c99', '-Wall', '-Wextra', '-Werror',
                        '-shared', '-fPIC', '-I' + str(directory),
                        str(ROOT / 'src/hook_btstack/bt_wifi_config.c'),
                        str(ROOT / 'src/common/crypto/wpa_psk.c'),
                        str(ROOT / 'src/common/iap2/iap2_identity.c'),
                        str(ROOT / 'src/common/async_log.c'), '-pthread', '-o', str(binary)], check=True)
        cls.lib = C.CDLL(str(binary))
        cls.lib.cp_wpa_psk.argtypes = [C.c_void_p, C.c_size_t, C.c_void_p, C.c_size_t, C.c_void_p]
        cls.lib.bt_wifi_config_parse.argtypes = [C.c_void_p, C.c_size_t, C.c_void_p, C.c_size_t, C.POINTER(Snapshot), C.POINTER(Diagnostic)]
        cls.lib.iap2_identity_wireless_component.argtypes = [C.c_void_p, C.c_size_t, C.c_void_p, C.c_size_t]
        cls.lib.iap2_identity_wireless_component.restype = C.c_size_t

    @classmethod
    def tearDownClass(cls):
        cls.work.cleanup()

    def settings(self, ssid=b'Test AP', password=b'12345678', channel=b'36'):
        psk = hashlib.pbkdf2_hmac('sha1', password, ssid, 4096, 32).hex().encode()
        return (b'AP settings:\nSSID = ' + ssid + b'\nChannel = ' + channel +
                b'\nPROTOCOL = WPA2 \nKeyMgmt = PSK\n'
                b'Protocol WPA2 : PairwiseCipher = AES CCMP\nGroupCipher = AES CCMP\n'
                b'WPA passphrase = ' + psk + b'\nBSS status = started\n')

    def parse(self, password, settings, valid=True):
        result = Snapshot()
        C.memset(C.byref(result), 0xff, C.sizeof(result))
        diagnostic = Diagnostic()
        status = self.lib.bt_wifi_config_parse(password, len(password), settings, len(settings), C.byref(result), C.byref(diagnostic))
        self.last_diagnostic = (diagnostic.reason.decode(), diagnostic.field.decode())
        self.assertEqual(bool(status), valid)
        self.assertTrue(diagnostic.reason and diagnostic.field)
        if valid:
            self.assertEqual(self.last_diagnostic, ('ok', 'none'))
        if not valid:
            self.assertEqual(bytes(result), bytes(C.sizeof(result)))
        return result

    def test_wpa_known_literal_and_independent_hashlib(self):
        for password, ssid in ((b'password', b'IEEE'), (b'12345678', b'Test AP'),
                               (b'p' * 63, b's' * 32), (b' spaces ', 'MMI Тест'.encode())):
            out = C.create_string_buffer(32)
            self.assertEqual(self.lib.cp_wpa_psk(password, len(password), ssid, len(ssid), out), 1)
            self.assertEqual(out.raw, hashlib.pbkdf2_hmac('sha1', password, ssid, 4096, 32))
            if ssid == b'IEEE':
                self.assertEqual(out.raw.hex(), 'f42c6fc52df0ebef9ebb4b90b38a5f902e83fe1b135a70e23aed762e9710a12e')
        for password, ssid in ((b'short', b'x'), (b'x' * 64, b'x'), (b'12345678', b''), (b'12345678', b'x' * 33)):
            out = C.create_string_buffer(b'x' * 32, 32)
            self.assertFalse(self.lib.cp_wpa_psk(password, len(password), ssid, len(ssid), out))
            self.assertEqual(out.raw, bytes(32))

    def test_valid_snapshot_and_spaces_are_preserved(self):
        for ssid, password in ((b'Test AP', b'12345678'), (b' SSID ', b' passphrase '),
                               ('Тест'.encode(), b'password')):
            result = self.parse(password + b'\n', self.settings(ssid, password))
            self.assertEqual(bytes(result.ssid)[:result.ssid_size], ssid)
            self.assertEqual(bytes(result.password)[:result.password_size], password)
            self.assertEqual(result.channel, 36)

    def test_changed_wrong_masked_and_invalid_credentials_are_refused(self):
        settings = self.settings()
        for password in (b'wrongpass\n', b'********\n', b'12345678', b'12345678\nnoise\n', b'bad\x00pass\n', b'12345678\r\n'):
            self.parse(password, settings, False)
        for original, replacement in ((b'BSS status = started', b'BSS status = stopped'),
                                       (b'PROTOCOL = WPA2 ', b'PROTOCOL = WPA '),
                                       (b'KeyMgmt = PSK', b'KeyMgmt = EAP'),
                                       (b'PairwiseCipher = AES CCMP', b'PairwiseCipher = TKIP'),
                                       (b'GroupCipher = AES CCMP', b'GroupCipher = TKIP'),
                                       (b'Channel = 36', b'Channel = 0'),
                                       (b'Channel = 36', b'Channel = 256'),
                                       (b'Channel = 36', b'Channel = auto'),
                                       (b'SSID = Test AP', b'SSID = Other AP')):
            self.parse(b'12345678\n', settings.replace(original, replacement), False)
        for suffix in (b'SSID = Test AP\n', b'Channel = 36\n', b'BSS status = started\n', b'WPA passphrase = ' + b'0' * 64 + b'\n'):
            self.parse(b'12345678\n', settings + suffix, False)
        self.parse(b'12345678\n', settings.replace(b'Test AP', b'bad\xffutf8'), False)
        self.parse(b'12345678\n', settings + b'\0', False)
        self.parse(b'12345678\n', settings + b'x' * 8192, False)
        # Truncated key output must not pass just because command exit was zero.
        at = settings.index(b'WPA passphrase = ')
        for end in range(at, len(settings)):
            self.parse(b'12345678\n', settings[:end], False)

    def test_failure_reasons_identify_fields_without_echoing_values(self):
        settings = self.settings()
        cases = (
            (b'wrongpass\n', settings, ('psk_mismatch', 'driver_psk')),
            (b'12345678', settings, ('password_framing', 'password')),
            (b'short\n', settings, ('password_length', 'password')),
            (b'bad\x00pass\n', settings, ('password_invalid_text', 'password')),
            (b'12345678\n', settings[:-1], ('settings_framing', 'settings')),
            (b'12345678\n', settings.replace(b'BSS status = started', b'BSS status = stopped'), ('ap_not_started', 'bss_status')),
            (b'12345678\n', settings.replace(b'PROTOCOL = WPA2 ', b'PROTOCOL = WPA'), ('unsupported_security', 'protocol')),
            (b'12345678\n', settings.replace(b'KeyMgmt = PSK', b'KeyMgmt = EAP'), ('unsupported_security', 'key_management')),
            (b'12345678\n', settings.replace(b'PairwiseCipher = AES CCMP', b'PairwiseCipher = TKIP'), ('unsupported_security', 'pairwise_cipher')),
            (b'12345678\n', settings.replace(b'GroupCipher = AES CCMP', b'GroupCipher = TKIP'), ('unsupported_security', 'group_cipher')),
            (b'12345678\n', settings.replace(b'SSID = Test AP\n', b''), ('field_missing', 'ssid')),
            (b'12345678\n', settings + b'SSID = other\n', ('field_duplicate', 'ssid')),
            (b'12345678\n', settings.replace(b'Test AP', b'bad\xff'), ('ssid_invalid_utf8', 'ssid')),
            (b'12345678\n', settings.replace(b'Channel = 36', b'Channel = auto'), ('channel_format', 'channel')),
            (b'12345678\n', settings.replace(b'Channel = 36', b'Channel = 0'), ('channel_range', 'channel')),
            (b'12345678\n', settings.replace(b'WPA passphrase = ', b'not-a-key = '), ('field_missing', 'driver_psk')),
        )
        for password, data, expected in cases:
            with self.subTest(reason=expected):
                self.parse(password, data, False)
                self.assertEqual(self.last_diagnostic, expected)
                tokens = ' '.join(self.last_diagnostic).encode()
                self.assertNotIn(b'Test AP', tokens)
                self.assertNotIn(b'12345678', tokens)

    def test_identify_uses_runtime_ssid_with_independent_literal_vector(self):
        out = C.create_string_buffer(128)
        size = self.lib.iap2_identity_wireless_component(b'AP', 2, out, len(out))
        self.assertEqual(out.raw[:size], bytes.fromhex(
            '0023001800060000000200070001415000000400020006000300010004000400040005'))
        self.assertFalse(self.lib.iap2_identity_wireless_component(b'AP', 2, out, size - 1))


if __name__ == '__main__':
    unittest.main()
