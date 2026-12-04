"""Pin the exact BT loader binding; inspect complete generated replacement bytes."""
import hashlib
from pathlib import Path
import struct
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
from prepare_bt_hook_host import prepare, BT_SHA, CALLBACK_ADDRESS, CALLBACK_SLOT, CALLBACK
from tools.firmware.inspect_p5092_comm_runtime import DynamicELF, DT_SYMTAB
from tools.firmware.inspect_p5092_wireless_path import SavedELF


class HostTest(unittest.TestCase):
    def test_only_callback_definition_becomes_import(self):
        source = ROOT / 'local_logs/wireless-btstack/files/eso/bin/apps/btstack'
        elf = SavedELF(source, BT_SHA)
        dynamic = DynamicELF(elf)
        symbol = dynamic.symbol(CALLBACK)
        index = dynamic.symbols.index(symbol)
        self.assertEqual(symbol['value'], CALLBACK_ADDRESS)
        self.assertEqual(dynamic.relocations[CALLBACK_SLOT], (21, index))
        raw = source.read_bytes()
        changed = prepare(raw)
        self.assertEqual(len(raw), len(changed))
        offset = dynamic.tags[DT_SYMTAB] - 0x100000 + index * 16
        allowed = set(range(offset + 4, offset + 12)) | set(range(offset + 14, offset + 16))
        differences = {i for i, (a, b) in enumerate(zip(raw, changed)) if a != b}
        self.assertTrue(differences)
        self.assertTrue(differences <= allowed)
        self.assertEqual(struct.unpack_from('<II', changed, offset + 4), (0, 0))
        self.assertEqual(struct.unpack_from('<H', changed, offset + 14)[0], 0)
        self.assertEqual(hashlib.sha256(source.read_bytes()).hexdigest(), BT_SHA)
        with self.assertRaises(ValueError):
            prepare(changed)


if __name__ == '__main__':
    unittest.main()
