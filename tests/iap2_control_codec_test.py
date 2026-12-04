"""Compare synthetic native frames against the independent Python control core."""
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from tools.wireless.control import Endpoint

def endpoint(addresses):
    return Endpoint('LIVI','secret123',36,addresses,7000,
                    '02:00:00:00:00:01','test-public-key','test-version')

if __name__ == '__main__':
    actual=[bytes.fromhex(x) for x in Path(sys.argv[1]).read_text().splitlines()]
    one=endpoint(('192.0.2.1',));two=endpoint(('192.0.2.1','2001:db8::1'))
    assert actual==[one.wifi_frame(),one.start_frame(),two.start_frame()]
    print('Native/Python wireless codec: 3 synthetic wire vectors matched')
