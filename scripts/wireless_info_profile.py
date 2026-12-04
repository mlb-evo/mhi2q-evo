"""Host inspection of the C-built profile; no runtime plist/configuration file."""
import base64
import os
from pathlib import Path
import plistlib
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def profile(device_id, bluetooth_id, cluster=True, transport="wireless"):
    with tempfile.TemporaryDirectory(prefix='carplay-info-') as folder:
        binary = str(Path(folder) / 'profile')
        subprocess.run([os.environ.get('CC', 'cc'), '-std=c99', '-Wall', '-Wextra', '-Werror',
                        str(ROOT / 'tools/wireless/info_profile_dump.c'),
                        str(ROOT / 'src/carplay_manager/profile/info.c'),
                        str(ROOT / 'src/carplay_manager/profile/modes.c'),
                        str(ROOT / 'src/carplay_manager/airplay/plist.c'), '-o', binary], check=True)
        result = subprocess.run([binary, device_id, bluetooth_id, str(int(cluster)), transport],
                                check=True, capture_output=True)
    return plistlib.loads(result.stdout)


def review_json(value):
    if isinstance(value, bytes):
        return {'base64': base64.b64encode(value).decode('ascii')}
    if isinstance(value, dict):
        return {key: review_json(item) for key, item in value.items()}
    if isinstance(value, list):
        return [review_json(item) for item in value]
    return value
