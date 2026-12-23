"""Only complete manifests are visible. A new offset can refer to an existing pair."""
import gzip
import hashlib
import json
import os
import re
import uuid

from full_capture import (OUT, JOBS, CLOCKS, box_options, box_mask, capture, digest, encode, fingerprint, parameters,
                          request_row, require, verify_job)
from full_data import read_case, compare, original, check_trace_pair

CACHE = OUT / 'records'
HEX = re.compile('[0-9a-f]{64}')
DOCS = ['request.csv','request.json','editor.log','exit','report/index.json','fingerprint']


def store(data, suffix):
    CACHE.mkdir(parents=True, exist_ok=True)
    name = hashlib.sha256(data).hexdigest()
    dest = CACHE / (name+suffix)
    if not dest.is_file() or digest(dest) != name:
        temp = CACHE / (uuid.uuid4().hex+'.part')
        temp.write_bytes(data)
        os.replace(temp,dest)
    return name


def verified(name, suffix):
    require(HEX.fullmatch(name), 'Некорректный ключ записи')
    data = (CACHE / (name+suffix)).read_bytes()
    require(hashlib.sha256(data).hexdigest()==name, 'Повреждённая запись')
    return data


def catalog():
    for path in sorted(CACHE.glob('*.json'),key=lambda a:a.stat().st_mtime_ns,reverse=True):
        try:
            entry = json.loads(verified(path.stem,'.json'))
            if all(HEX.fullmatch(h) and (CACHE/(h+'.gz')).is_file() for h in entry['panels']):
                yield dict(entry,id=path.stem)
        except (ValueError,TypeError,KeyError,OSError):
            continue


def panel_data(h):
    return json.loads(gzip.decompress(verified(h,'.gz')))


def replay_entry(name):
    item = json.loads(verified(name,'.json'))
    evidence(item)
    return item


def replay(name):
    item = replay_entry(name)
    return dict(params=item['params'],layout=item['layout'],panels=[panel_data(h) for h in item['panels']])


def replay_parts(name):
    # The long walk is about 190 MB of JSON. Serve the verified panel JSON directly
    # instead of building and serializing every frame again on each browser request.
    item = replay_entry(name)
    parts = [b'{"layout":',encode(item['layout']).encode(),b',"panels":[']
    for i,h in enumerate(item['panels']):
        if i:
            parts.append(b',')
        parts.append(gzip.decompress(verified(h,'.gz')))
    return parts + [b'],"params":',encode(item['params']).encode(),b'}']


def base(p):
    return {k:v for k,v in p.items() if k not in ('clock','offset')}


def evidence(entry):
    seen = set()
    while True:
        require(re.fullmatch('[0-9a-f]{32}',entry['job']) and type(entry['index']) is int,'Неверный ID прогона')
        folder = JOBS / entry['job']
        names = DOCS + [f"{entry['index']}.{ext}" for ext in ('csv','sources','ends')]
        require(all(digest(folder/f)==entry['files'][f] for f in names),'Изменились файлы исходной записи')
        key = entry['controls']
        if not key:
            return entry
        require(key not in seen,'Цикл в списке записей')
        seen.add(key)
        parent = json.loads(verified(key,'.json'))
        require(parent['build']==entry['build'] and parent['layout']==entry['layout']
                and base(parent['params'])==base(entry['params']) and parent['panels'][:2]==entry['panels'][:2],
                'Контрольные записи не совпали')
        entry = dict(parent,id=key)


def reuse(p, build):
    controls = None
    for item in catalog():
        if build != item['build'] or base(p) != base(item['params']):
            continue
        same = p == item['params']
        if not same and (controls or p.get('boxes')):
            continue
        try:
            source = evidence(item)
            for h in item['panels'][:3 if same else 2]:
                verified(h,'.gz')
        except (OSError,ValueError,TypeError,KeyError):
            continue
        if same:
            return item['id'],None
        if not source['diverged']:
            controls = source
    return None,controls


def publish(job, controls=None, status=print, cancelled=lambda:False, baselines=None):
    report = verify_job(job)
    build = (job/'fingerprint').read_text()
    require(build == fingerprint(), 'Другая сборка, ассеты или разметка')
    batch = json.loads((job/'request.json').read_text())
    require([request_row(parameters(p),mask) for p,mask in batch]==(job/'request.csv').read_text().splitlines(),
            'Параметры запроса не совпали')
    queued = []
    original.cache_clear()
    common = {f:digest(job/f) for f in DOCS}
    for i,(p,mask) in enumerate(batch):
        require(not cancelled(),'Запись отменена')
        status(f'Проверяю запись {i+1} из {len(batch)}')
        files = {f'{i}.{ext}':digest(job/f'{i}.{ext}') for ext in ('csv','sources','ends')}
        layout,panels = read_case(job,i,p,mask)
        boxes = p.get('boxes')
        if controls:
            require(not boxes and controls['build']==build and base(controls['params'])==base(p) and controls['layout']==layout,
                    'Изменилась геометрия или версия контрольной записи')
            panels.update({n:panel_data(h) for n,h in enumerate(controls['panels'][:2])})
        compare([panels[k] for k in sorted(panels)], lockab=p.get('lockab',False))
        hashes = {k:store(gzip.compress(encode(panel).encode(),compresslevel=1,mtime=0),'.gz') for k,panel in panels.items()}
        groups = [sorted(panels)] if boxes else [(0,1,k) for k in (2,3) if k in panels]
        for group in groups:
            params = p if boxes else dict(p,clock=CLOCKS[group[-1]])
            entry = dict(params=params,layout=layout,build=build,job=job.name,index=i,
                         files={**common,**files},controls=controls['id'] if controls else None,
                         panels=[hashes[n] for n in group], warnings=report['warnings'],
                         diverged=any(panels[n]['outcome']=='diverged' for n in group[1:]))
            if baselines and not boxes and p['terrain']!='slope':
                key = baselines[encode(entry['params'])]
                prior = replay(key)
                require(prior['params']==entry['params'] and prior['layout']==layout,'different trace course')
                for n,panel in zip(group,prior['panels'],strict=True):
                    check_trace_pair(panel,panels[n])
                entry['baseline'] = key
            queued.append(encode(entry).encode())
    require(build==fingerprint(),'Входные данные изменились при проверке')
    if controls:
        evidence(controls)
    require(not cancelled(),'Запись отменена')
    return [store(contents,'.json') for contents in queued]


def request(p, status, cancelled):
    p = parameters(p)
    status('Сверяю записи, версию сборки и ассеты')
    same,controls = reuse(p,fingerprint())
    require(not cancelled(),'Запись отменена')
    if same:
        return same,'Готово · повтор проверенной записи'
    mask = (box_mask(*box_options(p)) if p.get('boxes') else
            (0 if controls else 3) | (1 << CLOCKS.index(p['clock'])))
    job = capture([(p,mask)],status,cancelled)
    result, = publish(job,controls,status,cancelled)
    if p.get('lockab'):
        return result,'Записаны варианты с фиксацией стоп и без неё'
    if p.get('strideab'):
        return result,'Записан вариант 3 с интерполяцией Stride в Blend Space и без неё'
    if p.get('lead'):
        return result,'Записаны прежний вариант 3, динамический сдвиг и сдвиг с новыми настройками'
    if p.get('finalz'):
        return result,'Записаны прежний вариант 3, прямые XY и прямые XY со сглаживанием по Z'
    if 'shorten' in p:
        return result,'Записаны Box Max, сглаживание и укороченный шаг'
    if p.get('boxes'):
        return result,'Записаны C++, Box и Box Max'
    return result,('Записан C++ · C и C+ из кеша' if controls else 'Записаны C, C+ и C++')
