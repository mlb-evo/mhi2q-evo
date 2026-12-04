"""Parse and save private identity sources without interpreting or normalizing them."""
import re

IDENTITY_CONFIGS = ('/etc/eso/production/dio_manager.json',
                    '/mnt/system/etc/eso/production/dio_manager.json',
                    '/etc/eso/presets/dio_manager.json', '/eso/config/dio_manager.json')
IDENTITY_LIMITS = {p: 128 * 1024 for p in IDENTITY_CONFIGS}
IDENTITY_LIMITS['/dev/nvsku/serial_num'] = 255


def parse(data, limits=None):
    limits = IDENTITY_LIMITS if limits is None else limits
    marker = b'BTFILES_BEGIN\n'
    start = data.find(marker)
    if start < 0 or start > 16384:
        raise ValueError('Missing file stream marker')
    pos = start + len(marker)
    files = {}
    while data[pos:pos + 12] != b'BTFILES_END\n':
        end = data.find(b'\n', pos, pos + 256)
        if end < 0:
            raise ValueError('Truncated file header')
        match = re.fullmatch(rb'BTFILE (/[A-Za-z0-9_./-]+) ([0-9]{1,8})', data[pos:end])
        if not match:
            raise ValueError('Invalid file header')
        path, size = match[1].decode('ascii'), int(match[2])
        if path not in limits or path in files or not 0 < size <= limits[path]:
            raise ValueError('Unexpected path, duplicate or size')
        pos = end + 1
        payload = data[pos:pos + size]
        if len(payload) != size or data[pos + size:pos + size + 1] != b'\n':
            raise ValueError('Truncated file body')
        files[path] = payload
        pos += size + 1
    if data[pos:] != b'BTFILES_END\n':
        raise ValueError('Trailing data after file stream')
    return files


def save_identity(data, folder, code):
    try:
        files = parse(data, IDENTITY_LIMITS)
    except ValueError as exc:
        return False, 'INCOMPLETE\nSSH exit=%d\n%s\nRaw stream retained.\n' % (code, exc)
    for path, payload in files.items():
        target = folder / 'files' / path.lstrip('/')
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(payload)
    complete = code == 0 and '/dev/nvsku/serial_num' in files and any(p in files for p in IDENTITY_CONFIGS)
    return complete, ('COMPLETE' if complete else 'INCOMPLETE') + '\nRead-only source capture; private raw serial retained.\nNot a replacement identity: effective config, name/language sources and stock digest formatting still need validation.\n'
