#!/usr/bin/env python3
"""Workstation-only, interactive one-visit wireless CarPlay survey (stdlib only)."""
import argparse
import concurrent.futures
import datetime
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import re
import shlex
import shutil
import subprocess
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
COLLECTOR = ROOT / 'scripts/collect_wireless_carplay.sh'
PHASES = [
    ('A-idle', 'HU загружена; iPhone не подключён, USB отключён.'),
    ('B-bluetooth', 'Подключите iPhone штатным Bluetooth, USB оставьте отключённым.'),
    ('C-wifi', 'Подключите тот же iPhone к hotspot MMI, без USB.'),
    ('D-usb', 'Подключите USB и дождитесь рабочего CarPlay.'),
    ('E-unplug', 'Отключите USB, подождите 10–15 секунд.'),
]
PHASE_GUIDANCE = {
    'A-idle': (
        'Отключите USB от iPhone. На iPhone в приложении «Настройки» выключите Bluetooth и Wi-Fi. '
        'MMI должна быть включена и полностью загружена. Hotspot самой MMI и связь Mac с машиной оставьте включёнными.',
        'Ничего не подключайте. Проверьте, что MMI не показывает подключённый iPhone.',
        'USB отключён, Bluetooth и Wi-Fi на iPhone выключены, CarPlay не работает.'),
    'B-bluetooth': (
        'USB отключён. Wi-Fi и Bluetooth на iPhone пока выключены. '
        'Телефон и MMI могут оставаться ранее сопряжёнными — удалять сопряжение не нужно.',
        'На iPhone включите Bluetooth в «Настройках» и подключитесь к MMI. '
        'При необходимости выберите телефон в меню устройств MMI. Wi-Fi не включайте, USB не подключайте.',
        'В настройках Bluetooth iPhone у MMI указано «Подключено». CarPlay по USB не работает.'),
    'C-wifi': (
        'USB отключён. iPhone подключён к MMI по Bluetooth, Wi-Fi на iPhone пока выключен. '
        'Hotspot MMI включён; его пароль должен быть под рукой.',
        'Включите Wi-Fi на iPhone и выберите сеть hotspot MMI, введите пароль при необходимости. '
        'Bluetooth оставьте включённым. USB не подключайте.',
        'В настройках Wi-Fi iPhone стоит галочка рядом с сетью MMI. '
        'Отсутствие интернета допустимо; появления CarPlay на этом этапе ждать не нужно.'),
    'D-usb': (
        'USB пока отключён. Bluetooth и Wi-Fi на iPhone включены. '
        'Если этап C прошёл успешно, сохраните подключение к hotspot MMI. Подготовьте USB-кабель.',
        'Подключите iPhone USB-кабелем к порту CarPlay. '
        'Подтвердите запросы на iPhone/MMI, если они появились, и откройте CarPlay на MMI.',
        'На экране MMI виден работающий интерфейс CarPlay. '
        'Если он не появился, введите сообщение об ошибке вместо пустого Enter.'),
    'E-unplug': (
        'iPhone подключён по USB, на MMI работает CarPlay. Bluetooth и Wi-Fi на iPhone оставьте включёнными. '
        'Если запускаете этот этап отдельно, сначала добейтесь рабочего USB CarPlay.',
        'Отключите USB-кабель от iPhone и подождите 10–15 секунд. '
        'Bluetooth и Wi-Fi не переключайте, вручную повторно к MMI не подключайтесь.',
        'USB отключён уже 10–15 секунд. Исчезновение CarPlay нормально. '
        'Если CarPlay остался или телефон переподключился автоматически, напишите это в ответе.'),
}
SSH_OPTIONS = ['-T', '-o', 'BatchMode=yes', '-o', 'ConnectTimeout=8',
               '-o', 'ConnectionAttempts=1', '-o', 'ServerAliveInterval=5',
               '-o', 'ServerAliveCountMax=3', '-o', 'ControlMaster=no',
               '-o', 'ControlPath=none']
MAX_FILE = 40 * 1024 * 1024
MAX_TOTAL = 240 * 1024 * 1024
PROTOCOL_MARKERS = re.compile(
    rb'wireless|carplay|rfcomm|bonjour|_airplay|iap2|mfi|authsetup|'
    rb'ctrl-int|5702|5703|4e0d|4e0e|4300|4301|hostap|vendor.?ie|'
    rb'AccessoryWiFi|TransportIdentifier|StartSession', re.I)


def utc():
    return datetime.datetime.now(datetime.timezone.utc).isoformat()


def valid_source(source):
    # Accept only scoped absolute paths, never shell syntax or traversal.
    return (bool(re.fullmatch(r'/[a-zA-Z0-9_./+:-]+', source))
            and '..' not in PurePosixPath(source).parts
            and source.startswith(('/etc/', '/mnt/system/etc/', '/mnt/app/',
                                   '/eso/', '/lib/dll/', '/proc/boot/')))


def parse_manifest(data):
    entries = {}
    for line in data.splitlines():
        fields = line.split()
        if len(fields) != 3:
            continue
        crc, size, source = fields
        if crc.isdigit() and size.isdigit() and valid_source(source):
            entries[source] = (int(crc), int(size))
    return entries


def interfaces(text):
    names = re.findall(r'^([A-Za-z][A-Za-z0-9_.:-]*):\s+flags=', text, re.M)
    return list(dict.fromkeys(n for n in names if not n.startswith(('lo', 'pflog'))))


def pcap_packets(path):
    """Validate classic pcap framing; reject a header-only or truncated capture."""
    import struct
    data = path.read_bytes()
    if len(data) < 24 or data[:4] not in (b'\xd4\xc3\xb2\xa1', b'\xa1\xb2\xc3\xd4',
                                        b'\x4d\x3c\xb2\xa1', b'\xa1\xb2\x3c\x4d'):
        return 0
    endian = '<' if data[0] in (0xd4, 0x4d) else '>'
    pos, count = 24, 0
    while pos < len(data):
        if len(data) - pos < 16:
            return -1
        size = struct.unpack_from(endian + 'I', data, pos + 8)[0]
        pos += 16 + size
        if pos > len(data):
            return -1
        count += 1
    return count


class Survey:
    def __init__(self, target, out):
        self.target, self.out = target, out
        self.events = []
        self.script = COLLECTOR.read_bytes()

    def record(self, **event):
        self.events.append(dict(time=utc(), **event))
        (self.out / 'report.json').write_text(json.dumps(self.events, ensure_ascii=False, indent=2))

    def remote(self, name, mode=None, command=None, timeout=240):
        command = command or ('sh -s -- ' + shlex.quote(mode or 'snapshot'))
        start = time.monotonic()
        with (self.out / name).open('wb') as output, (self.out / (name + '.stderr')).open('wb') as err:
            try:
                result = subprocess.run(['ssh', *SSH_OPTIONS, self.target, command],
                                        input=self.script if mode else None,
                                        stdin=None if mode else subprocess.DEVNULL,
                                        stdout=output, stderr=err, timeout=timeout)
                code = result.returncode
            except subprocess.TimeoutExpired:
                code = 124
        self.record(file=name, exit=code, elapsed=round(time.monotonic() - start, 1))
        return code

    def fetch_firmware(self):
        print('Собираю конфиги и бинарники для анализа офлайн…', flush=True)
        rc = self.remote('manifest-before.txt', mode='manifest')
        entries = parse_manifest((self.out / 'manifest-before.txt').read_text(errors='replace'))
        if rc or not entries:
            self.record(collection='firmware', status='incomplete manifest')
        total = 0
        for source, (crc, size) in entries.items():
            if size > MAX_FILE or total + size > MAX_TOTAL:
                self.record(source=source, status='skipped size limit', size=size)
                continue
            total += size
            relative = Path('files') / source.lstrip('/')
            destination = self.out / relative
            destination.parent.mkdir(parents=True, exist_ok=True)
            # Check the same path is still a regular file; never open device nodes.
            quoted = shlex.quote(source)
            rc = self.remote(str(relative) + '.part',
                             command=f'test -f {quoted} && cat {quoted}', timeout=90)
            if rc == 255:
                raise RuntimeError('SSH недоступен при копировании. Сбор остановлен; полученные файлы сохранены.')
            part = Path(str(destination) + '.part')
            actual = subprocess.check_output(['cksum', str(part)], text=True).split()[:2]
            if rc == 0 and actual == [str(crc), str(size)]:
                part.rename(destination)
                content = destination.read_bytes()
                self.record(source=source, status='verified transfer', size=size,
                            sha256=hashlib.sha256(content).hexdigest())
                # Offline hints only: strings are NOT proof that a feature works.
                if content[:4] == b'\x7fELF':
                    strings = re.findall(rb'[\x20-\x7e]{5,}', content)
                    matches = [s.decode('ascii') for s in strings if PROTOCOL_MARKERS.search(s)]
                    Path(str(destination) + '.protocol-strings.txt').write_text('\n'.join(matches))
            else:
                self.record(source=source, status='FAILED transfer/checksum', exit=rc)
        self.remote('manifest-after.txt', mode='manifest')
        after = parse_manifest((self.out / 'manifest-after.txt').read_text(errors='replace'))
        for source, identity in entries.items():
            if after.get(source) != identity:
                self.record(source=source, status='CHANGED or unavailable after collection')

    def phase(self, name, instruction, capture, selected):
        if self.remote(name + '-ssh-check.txt', command='uname -s', timeout=15) != 0:
            raise RuntimeError(f'{name}: нет SSH-связи с HU. Действие с телефоном выполнять не нужно.')
        prepare, action, expected = PHASE_GUIDANCE[name]
        print(f'\n=== {name} ===\nПЕРЕД СБОРОМ:\n{prepare}\n\n'
              f'ПОСЛЕ СИГНАЛА «СЕЙЧАС»:\n{action}\n\n'
              f'КОГДА НАЖИМАТЬ ВТОРОЙ ENTER:\n{expected}', flush=True)
        answer = input('Подготовьте исходное состояние выше. Enter — начать запись; s — пропустить; q — закончить: ').strip().lower()
        if answer == 'q':
            return False
        if answer == 's':
            self.record(phase=name, status='skipped')
            return True
        self.record(phase=name, status='transition begins', instruction=instruction)
        with concurrent.futures.ThreadPoolExecutor(max_workers=max(1, len(selected))) as pool:
            jobs = []
            if capture and name != 'A-idle':
                for iface in selected:
                    # Interface names are separately validated, and still shell-quoted.
                    filename = f'{name}-{iface}.pcap'
                    command = 'sh -s -- capture ' + shlex.quote(iface)
                    jobs.append((filename, pool.submit(self.capture, filename, command)))
                time.sleep(1)
            if jobs and all(job.done() and job.result() == 255 for _, job in jobs):
                raise RuntimeError('SSH потерян при запуске трасс. Этап остановлен.')
            print(f'\nСЕЙЧАС: {action}\n\nОЖИДАЕМЫЙ РЕЗУЛЬТАТ: {expected}', flush=True)
            if jobs:
                print('Выполните действие сейчас, не ждите 45 секунд: это длительность записи.\n'
                      'Ожидание появления USB-интерфейса скрипт выполняет сам.', flush=True)
            note = input('После выполнения действия нажмите Enter; если не получилось — напишите причину: ')
            self.record(phase=name, status='state reached', note=note)
            print('Снимаю состояние…', flush=True)
            print('До завершения этого этапа оставьте телефон и MMI в текущем состоянии.', flush=True)
            code = self.remote(name + '.log', mode='snapshot')
            if code != 0:
                raise RuntimeError(f'{name}: снимок не завершён (код {code}). Проверьте связь перед повтором.')
            for filename, job in jobs:
                code = job.result()
                packets = pcap_packets(self.out / filename)
                self.record(file=filename, exit=code, packets=packets,
                            status='captured' if packets > 0 and code == 0 else 'CHECK capture stderr')
                print(f'  {filename}: packets={packets}, exit={code}', flush=True)
        print(f'{name}: сбор завершён. Можно переходить к подготовке следующего этапа.', flush=True)
        return True

    def capture(self, filename, command):
        # No report writes from workers: report.json is owned by the main thread.
        with (self.out / filename).open('wb') as output, (self.out / (filename + '.stderr')).open('wb') as err:
            try:
                result = subprocess.run(['ssh', *SSH_OPTIONS, self.target, command], input=self.script,
                                        stdout=output, stderr=err, timeout=85)
                return result.returncode
            except subprocess.TimeoutExpired:
                return 124

    def finish(self):
        problems = [e for e in self.events if e.get('exit', 0) != 0
                    or any(word in e.get('status', '') for word in
                           ('FAILED', 'CHECK', 'skipped', 'CHANGED', 'incomplete', 'interrupted'))]
        # Remote run() emits per-command exit codes even when the overall script finishes.
        for path in self.out.glob('*.log'):
            exits = re.findall(r'\[exit ([1-9][0-9]*)\]', path.read_text(errors='replace'))
            if exits:
                problems.append({'file': path.name, 'unavailable_or_failed_commands': len(exits)})
        summary = ['Wireless CarPlay survey', f'UTC: {utc()}', f'Target: {self.target}',
                   'Review report.json and *.stderr; missing tools are not evidence of missing capabilities.',
                   'No HCI/EIR or Wi-Fi beacon capture is claimed. Local SDP is attempted only if sdptool exists.',
                   f'Items to review: {len(problems)}', json.dumps(problems, ensure_ascii=False, indent=2)]
        (self.out / 'SUMMARY.txt').write_text('\n'.join(summary) + '\n')
        archive = shutil.make_archive(str(self.out), 'gztar', root_dir=self.out.parent, base_dir=self.out.name)
        print(f'\nАрхив сохранён: {archive}\nПроверить на месте: {self.out / "SUMMARY.txt"}', flush=True)
        print('Архив приватный: конфиги/трафик могут содержать пароли и идентификаторы.')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('target', nargs='?', default='mmi')
    parser.add_argument('--no-pcap', action='store_true', help='disable optional tcpdump capture')
    parser.add_argument('--interfaces', help='comma-separated capture interfaces; default: auto + carplay0')
    parser.add_argument('--phase', choices=[p[0] for p in PHASES], help='repeat just one phase in a new collection')
    parser.add_argument('--reuse', type=Path, metavar='PREVIOUS_DIRECTORY',
                        help='reuse saved inventory; skip inventory and firmware collection')
    parser.add_argument('--plan', action='store_true', help='print visit sequence without contacting the HU')
    args = parser.parse_args()
    if args.plan:
        for name, instruction in PHASES:
            prepare, action, expected = PHASE_GUIDANCE[name]
            print(f'\n{name}\nПодготовка: {prepare}\nДействие: {action}\nРезультат: {expected}')
        return 0
    if not re.fullmatch(r'[a-zA-Z0-9_][a-zA-Z0-9_@.:-]*', args.target):
        parser.error('Invalid SSH destination')
    selected = args.interfaces.split(',') if args.interfaces else []
    if any(not re.fullmatch(r'[a-zA-Z][a-zA-Z0-9_.:-]*', value) for value in selected) or len(selected) > 4:
        parser.error('Expected 1–4 interface names')
    reused_inventory = None
    if args.reuse:
        try:
            reused_inventory = (args.reuse / 'inventory.log').read_text(errors='replace')
        except OSError as error:
            parser.error(f'Cannot read previous inventory: {error}')
        if not interfaces(reused_inventory):
            parser.error('Previous inventory has no interface list; use a full collection')
    for tool in ('ssh', 'cksum'):
        if not shutil.which(tool):
            parser.error(f'Missing workstation tool: {tool}')
    os.umask(0o077)
    logs = ROOT / 'local_logs'
    logs.mkdir(exist_ok=True)
    survey = Survey(args.target, Path(tempfile.mkdtemp(prefix='wireless-visit.', dir=logs)))
    exit_code = 0
    print(f'Результаты: {survey.out}\nSSH должен работать без запроса пароля (BatchMode).', flush=True)
    try:
        if survey.remote('preflight.txt', command='uname -s', timeout=15) != 0 or (survey.out / 'preflight.txt').read_text().strip() != 'QNX':
            raise RuntimeError('Нет SSH-доступа к QNX. Проверьте ssh mmi до визита.')
        note = input('Модель iPhone, версия/build iOS, MU/train, патчи, LTE/SIM и способ SSH-подключения: ')
        survey.record(metadata=note)
        if reused_inventory is not None:
            print('Использую сохранённый inventory. Повторного скачивания файлов не будет.', flush=True)
            inventory = reused_inventory
            (survey.out / 'inventory-reused.log').write_text(inventory)
            survey.record(reused_from=str(args.reuse.resolve()),
                          inventory_sha256=hashlib.sha256(inventory.encode()).hexdigest(),
                          firmware_collection='not repeated; refer to previous archive')
        else:
            print('Собираю начальную инвентаризацию…', flush=True)
            print('Оставьте телефон как есть; сейчас подключать или отключать его не нужно. '
                  'Сохраняйте питание MMI и SSH-связь Mac. Подготовка телефона будет перед этапом A.', flush=True)
            survey.remote('inventory.log', mode='inventory')
            inventory = (survey.out / 'inventory.log').read_text(errors='replace')
        if not selected:
            candidates = interfaces(inventory)
            # Prefer radio interfaces; include wired CarPlay even before it exists.
            selected = [n for n in candidates if re.search(r'wlan|mlan|uap|wifi|ath|en', n)][:3]
            selected = list(dict.fromkeys(selected + ['carplay0']))
        capture = not args.no_pcap and 'TOOL tcpdump ' in inventory
        survey.record(capture_enabled=capture, capture_interfaces=selected)
        print(f'Packet capture: {capture}; интерфейсы: {", ".join(selected)}', flush=True)
        if not capture:
            print('PCAP не будет: tcpdump не найден либо выбран --no-pcap. Остальной сбор продолжится.')
        if reused_inventory is None:
            survey.fetch_firmware()
        for name, instruction in PHASES:
            if args.phase and name != args.phase:
                continue
            if not survey.phase(name, instruction, capture, selected):
                survey.record(status='interrupted by user')
                break
        print('Финальный снимок: оставьте телефон в состоянии последнего этапа. '
              'Ничего дополнительно подключать или отключать не нужно.', flush=True)
        survey.remote('final.log', mode='snapshot')
    except (KeyboardInterrupt, EOFError, RuntimeError) as error:
        exit_code = 1
        survey.record(status='interrupted', reason=str(error))
        print(f'Сбор прерван: {error}', flush=True)
    finally:
        survey.finish()
    return exit_code


if __name__ == '__main__':
    raise SystemExit(main())
