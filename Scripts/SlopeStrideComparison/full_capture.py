"""Launch the isolated Unreal comparison. One job can batch several cases at one rate."""
from decimal import Decimal
import hashlib
import json
import math
from pathlib import Path
import re
import subprocess
import sys
import time
import uuid

import ik
from report import ANGLES, require

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
OUT = ROOT / 'Out/FullRangeFootSupport'
JOBS = OUT / 'jobs'
EDITOR = Path(sys.executable).parents[4] / 'Binaries/Win64/UnrealEditor-Cmd.exe'
TEST = 'FullRangeFootSupport'
CLOCKS = ('raw', 'direct', 'clip', 'game')
BOX_MODES = {'clip': (4, 5, 6), 'game': (7, 8, 9)}
SMOOTH_MODES = {'clip': (10, 11, 12), 'game': (13, 14, 15)}
FINAL_Z_MODES = {'clip': (16, 17, 18), 'game': (19, 20, 21)}


def box_modes(clock, shorten=None, finalz=False, lead=False, strideab=False, lockab=False):
    require(not (strideab and lockab), 'Выбери одно сравнение')
    require(not (strideab or lockab) or lead, 'Для парного сравнения нужно динамическое опережение')
    if lead:
        require(finalz and shorten is not None and clock == 'clip', 'Для опережения нужны кадры клипа и фильтр Z')
        if lockab:
            return (27, 28)
        return (25, 26) if strideab else (22, 23, 24)
    if finalz:
        require(shorten is not None, 'Для сравнения по Z укажи сокращение шага')
        return FINAL_Z_MODES[clock]
    return (SMOOTH_MODES if shorten is not None else BOX_MODES)[clock]


def box_mask(clock, shorten=None, finalz=False, lead=False, strideab=False, lockab=False):
    return sum(1 << mode for mode in box_modes(clock, shorten, finalz, lead, strideab, lockab))


def box_options(p):
    return p['clock'],p.get('shorten'),p.get('finalz'),p.get('lead'),p.get('strideab'),p.get('lockab')


def parameters(p):
    require(type(p) is dict, 'Ожидаются параметры записи')
    terrain = p.get('terrain')
    fields = {'terrain', 'mode', 'speed', 'hz', 'offset', 'clock'}
    if 'boxes' in p:
        require(p['boxes'] is True, 'Неверный режим сравнения стоп')
        fields.add('boxes')
        if 'shorten' in p:
            fields.add('shorten')
            if 'finalz' in p:
                require(p['finalz'] is True, 'Неверный режим сравнения по Z')
                fields.add('finalz')
    if 'lead' in p:
        require('finalz' in fields and p['lead'] is True and p.get('clock') == 'clip',
                'Опережение задаётся в кадрах клипа для режима с фильтром Z')
        fields.update(('lead', 'rate', 'section', 'baseline', 'degrees'))
    require(not ('strideab' in p and 'lockab' in p), 'Выбери одно сравнение')
    for pair in ('strideab','lockab'):
        if pair in p:
            require('lead' in fields and p[pair] is True, 'Для парного сравнения нужно динамическое опережение')
            fields.add(pair)
    if terrain == 'slope':
        fields.add('grade')
    else:
        require(terrain in ('stairs', 'blocks') or (terrain == 'course' and 'lead' in fields), 'Неизвестная поверхность')
        fields.update(('count', 'depth', 'height'))
        fields.update(['down'] if terrain == 'stairs' else ['seed', 'gap', 'tilt'])
    require(p.keys() == fields, 'Неверный набор параметров')
    require(p['clock'] in CLOCKS[2:] and p['mode'] in ('Flat', 'VR'), 'Проверь режим и единицы сдвига')
    for k, values in [('speed', (150, 300)), ('hz', (60, 90)), ('grade', ANGLES)]:
        if k in p:
            require(type(p[k]) is int and p[k] in values, 'Неверное значение ' + k)
    for k, lo, hi in [('count', 1, 50), ('seed', 0, 2147483647), ('shorten', 1, 45),
                      ('baseline', 1, 45), ('rate', 1, 60), ('section', 100, 600)]:
        if k in p:
            require(type(p[k]) is int and lo <= p[k] <= hi, f'{k} вне диапазона {lo}…{hi}')
    if 'lead' in p:
        require(type(p['degrees']) in (int, float) and 1 <= p['degrees'] <= 90, 'Укажи от 1 до 90 градусов на кадр клипа')
    for k, lo, hi in [('depth', 5, 200), ('height', 1, 45), ('gap', 0, 500), ('tilt', -44, 44)]:
        if k in p:
            r = p[k]
            require(type(r) is list and len(r) == 2 and all(type(x) in (float, int) for x in r)
                    and lo <= r[0] <= r[1] <= hi, f'Проверь диапазон {k} ({lo}…{hi})')
            require(terrain != 'stairs' or r[0] == r[1], 'Размер ступени должен быть постоянным')
    require('down' not in p or type(p['down']) is bool, 'Неверное направление')
    raw = p['offset']
    require(isinstance(raw, str) and re.fullmatch(r'[+-]?(?:[0-9]+(?:[.,][0-9]*)?|[.,][0-9]+)(?:[Ee][+-]?[0-9]+)?',
            raw.strip()), 'Укажи число кадров со знаком или без него')
    raw = raw.strip().replace(',', '.')
    number = float(raw)
    require(math.isfinite(number) and Decimal(raw) == Decimal(str(number)), 'Сдвиг вне доступной точности')
    return dict(p, offset=str(number) if number else '0')


def request_row(p, mask):
    require(type(mask) is int and (mask == box_mask(*box_options(p))
            if p.get('boxes') else 0 < mask < 16), 'Неверная маска записи')
    zero = (0, 0)
    row = (int(p['mode'] == 'VR'), p['speed'], p.get('grade', 0),
        ('slope', 'stairs', 'blocks', 'course').index(p['terrain']), int(p.get('down', False)), p.get('count', 0),
        p.get('seed', 0), *p.get('depth', zero), *p.get('height', zero), *p.get('gap', zero),
        *p.get('tilt', zero), p['offset'], mask)
    if 'shorten' in p:
        row += (p['shorten'],)
    if p.get('lead'):
        row += (p['rate'], p['section'], p['baseline'], p['degrees'])
    return ','.join(map(str,row))


def digest(path):
    with path.open('rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()


def encode(obj):
    return json.dumps(obj, ensure_ascii=False, sort_keys=True, separators=(',', ':'), allow_nan=False)


def identity(obj):
    return hashlib.sha256(encode(obj).encode()).hexdigest()


def fingerprint():
    files = [ROOT / x for x in ('VRShooter.uproject', 'Binaries/Win64/UnrealEditor-VRShooter.dll',
             'Out/AnchoredSlopeIK/marks.csv', 'Out/WeightedPelvis/Capture60.csv', 'Out/WeightedPelvis/Capture90.csv')]
    files.extend([EDITOR, EDITOR.parents[2] / 'Build/Build.version'])
    for folder in ('Config', 'Content/Player', 'Content/PlayerAnimation', 'Content/LocomotionPack/Demo/Characters/Mannequins'):
        files.extend(sorted(f for f in (ROOT / folder).rglob('*') if f.is_file()))
    return identity([(str(f.relative_to(ROOT)) if f.is_relative_to(ROOT) else f.name, digest(f)) for f in files])


def command(job, hz):
    return [str(EDITOR), str(ROOT / 'VRShooter.uproject'), '/Engine/Maps/Entry', '-usefixedtimestep',
            '-unattended', '-nop4', '-NoSound', '-nullrhi', '-NoSplash', '-NoXR', '-NoHMD', '-NoLiveCoding',
            '-NoSteam', '-DisablePlugins=FunplayMCP,RiderLink', '-DDC=InstalledNoZenLocalFallback',
            '-DDC-ForceMemoryCache', f'-ExecCmds=Automation RunTests VRShooter.Movement.BodyMesh.{TEST};Quit',
            '-TestExit=Automation Test Queue Empty', '-stdout', '-FullStdOutLogOutput', f'-fps={hz}',
            f'-abslog={job / "editor.log"}', f'-ReportExportPath={job / "report"}', f'-FootRun={job.name}']


def verify_job(job):
    log = (job / 'editor.log').read_text(encoding='utf-8', errors='replace')
    if (job / 'exit').read_text() != '0' or 'TEST COMPLETE. EXIT CODE: 0' not in log:
        why = next((line.split('Error: ')[-1] for line in log.splitlines() if 'LogAutomationController: Error:' in line), '')
        raise ValueError(f'Unreal прервал запись {job.name[:8]}. {why[:220]}')
    return ik.check_result(job / 'report', TEST)


def capture(batch, status=print, cancelled=lambda: False):
    batch = [(parameters(p),mask) for p,mask in batch]
    hz, = {p['hz'] for p, mask in batch}
    job = JOBS / uuid.uuid4().hex
    job.mkdir(parents=True)
    (job / 'request.csv').write_text(''.join(request_row(p, mask)+'\n' for p, mask in batch))
    (job / 'request.json').write_text(encode(batch))
    status('Проверяю сборку и ассеты')
    before = fingerprint()
    (job / 'fingerprint').write_text(before)
    require(not cancelled(), 'Запись отменена')
    status('Запускаю Unreal Engine')
    start = time.monotonic()
    with subprocess.Popen(command(job, hz), cwd=ROOT, stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT,
                          creationflags=subprocess.CREATE_NO_WINDOW) as child:
        try:
            while child.poll() is None:
                require(not cancelled(), 'Запись отменена')
                elapsed = int(time.monotonic() - start)
                require(elapsed < 240 + 90 * len(batch), 'Тайм-аут Unreal')
                status(f'Unreal · {elapsed} с · готово {len(list(job.glob("*.ends")))} из {len(batch)}')
                time.sleep(.5)
        finally:
            if child.poll() is None:
                child.kill()
                child.wait()
    (job / 'exit').write_text(str(child.returncode))
    result = verify_job(job)
    status(f'{job.name} · {result["state"]} · предупреждений {result["warnings"]}')
    require(before == fingerprint(), 'Сборка или ассеты изменились во время записи')
    return job
