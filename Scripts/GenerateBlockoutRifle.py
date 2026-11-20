"""Generate the rigid-skinned rifle source using only Python's standard library.

Coordinates below are Unreal centimeters: +X muzzle, +Y right, +Z up.
glTF stores meters with Y up. No DCC installation or external packages needed.
Run with a regular Python interpreter; import with CreateBlockoutRifle.py.
"""
import base64
import json
import math
from pathlib import Path
import struct


ROOT = Path(__file__).resolve().parents[1]
OUTPUT = ROOT / 'SourceArt/Weapons/BlockoutRifle/SK_BlockoutRifle.gltf'
BONES = [
    ('root', (0, 0, 0)),
    ('stock', (-7, 0, 7)),
    ('handguard', (20, 0, 8)),
    ('barrel', (43, 0, 8)),
    ('magazine', (11, 0, 1)),
    ('trigger', (4, 0, 0)),
    ('bolt', (8, 3.3, 7)),
    ('charging_handle', (-5, 0, 12)),
    ('sight', (7, 0, 12)),
]
MATERIALS = [
    ('M_RifleReceiver', (0.105, 0.125, 0.145), 0.35, 0.65),
    ('M_RifleFurniture', (0.27, 0.32, 0.20), 0.0, 0.85),
    ('M_RifleSteel', (0.32, 0.36, 0.40), 0.65, 0.45),
    ('M_RifleAccent', (0.90, 0.40, 0.07), 0.15, 0.65),
]


def gltf_vector(v, scale=0.01):
    return (v[0] * scale, v[2] * scale, v[1] * scale)


def rotate_y(v, angle):
    c, s = math.cos(math.radians(angle)), math.sin(math.radians(angle))
    return (v[0] * c + v[2] * s, v[1], v[2] * c - v[0] * s)


class Rifle:
    def __init__(self):
        self.groups = [dict(positions=[], normals=[], uvs=[], joints=[], indices=[]) for _ in MATERIALS]
        self.parts = []

    def face(self, points, material, bone):
        # Cross products are calculated after converting handedness. This gives
        # glTF outward CCW faces; the UE importer performs its own conversion.
        points = [gltf_vector(p) for p in points]
        u = [points[1][i] - points[0][i] for i in range(3)]
        v = [points[2][i] - points[0][i] for i in range(3)]
        n = (u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0])
        length = math.sqrt(sum(x * x for x in n))
        assert length > 1e-10
        n = tuple(x / length for x in n)
        group = self.groups[material]
        start = len(group['positions'])
        group['positions'].extend(points)
        group['normals'].extend([n] * len(points))
        group['uvs'].extend([(0, 0), (1, 0), (1, 1), (0, 1)][:len(points)])
        group['joints'].extend([(bone, 0, 0, 0)] * len(points))
        for i in range(1, len(points) - 1):
            group['indices'].extend([start, start + i, start + i + 1])

    def box(self, name, center, size, material, bone=0, angle=0):
        vertices = []
        for x, y, z in [(-1, -1, -1), (1, -1, -1), (1, 1, -1), (-1, 1, -1),
                        (-1, -1, 1), (1, -1, 1), (1, 1, 1), (-1, 1, 1)]:
            p = rotate_y((x * size[0] / 2, y * size[1] / 2, z * size[2] / 2), angle)
            vertices.append(tuple(p[i] + center[i] for i in range(3)))
        for indices in [(0, 1, 2, 3), (4, 7, 6, 5), (0, 4, 5, 1),
                        (3, 2, 6, 7), (0, 3, 7, 4), (1, 5, 6, 2)]:
            self.face([vertices[i] for i in indices], material, bone)
        self.parts.append(dict(name=name, bone=BONES[bone][0]))

    def tube(self, name, start, end, radius, inner_radius, material, bone, segments=12):
        # Hollow cylinders, including the actual muzzle opening, along +X.
        def p(x, r, i):
            angle = 2 * math.pi * i / segments
            return (x, r * math.cos(angle), 8 + r * math.sin(angle))
        for i in range(segments):
            j = (i + 1) % segments
            self.face([p(start, radius, i), p(end, radius, i), p(end, radius, j), p(start, radius, j)], material, bone)
            self.face([p(start, inner_radius, j), p(end, inner_radius, j), p(end, inner_radius, i), p(start, inner_radius, i)], material, bone)
            self.face([p(end, inner_radius, i), p(end, inner_radius, j), p(end, radius, j), p(end, radius, i)], material, bone)
            self.face([p(start, radius, i), p(start, radius, j), p(start, inner_radius, j), p(start, inner_radius, i)], material, bone)
        self.parts.append(dict(name=name, bone=BONES[bone][0]))

    def build(self):
        self.box('Receiver', (6.5, 0, 6), (27, 6, 10), 0)
        self.box('MagazineWell', (11, 0, 0.5), (8, 4.5, 3), 0)
        self.box('StockBeam', (-10, 0, 7), (6, 3, 3), 2, 1)
        self.box('Stock', (-18, 0, 6), (12, 5, 8), 1, 1)
        self.box('ButtPad', (-24.5, 0, 5.5), (1, 5.6, 11), 0, 1)
        self.box('PistolGrip', (-1.4, 0, -4), (4.4, 3.2, 10.5), 1, angle=15)
        self.box('GripHeel', (-2.7, 0, -8.8), (4.8, 3.5, 1), 0, angle=15)
        self.box('Handguard', (31.5, 0, 7.5), (23, 5.4, 8), 1, 2)
        self.box('HandguardEnd', (42.4, 0, 7.5), (1.2, 5.8, 8.4), 0, 2)
        self.box('TopRail', (17.5, 0, 11.6), (49, 2.7, 1.2), 2)
        # Sparse straight ribs make the support-hand area easy to read.
        for x in (24, 29, 34, 39):
            self.box('HandguardRib', (x, 0, 3.4), (0.8, 5.8, 0.8), 0, 2)
        self.tube('Barrel', 43, 62, 0.95, 0.4, 2, 3)
        self.tube('Muzzle', 62, 65, 1.45, 0.65, 0, 3)
        self.box('TriggerGuardBottom', (4.9, 0, -4.7), (8.8, 1.4, 0.7), 0)
        self.box('TriggerGuardFront', (8.9, 0, -1.9), (0.7, 1.4, 5.8), 0)
        self.box('Trigger', (4.5, 0, -1.45), (0.65, 0.9, 3.2), 3, 5, angle=-12)
        self.box('Bolt', (8, 3.25, 7), (8, 0.7, 2.3), 2, 6)
        self.box('BoltHandle', (5, 4, 7), (1.8, 1.5, 1.4), 0, 6)
        self.box('ChargingHandleStem', (-5, 0, 12), (3, 1.2, 0.8), 2, 7)
        self.box('ChargingHandleCrossbar', (-6, 0, 12), (1, 5, 1), 0, 7)
        # Open rectangular sight, without glass or a curved scope body.
        self.box('SightBase', (7, 0, 12.9), (6, 3.8, 1.4), 0, 8)
        self.box('SightLeft', (7, -1.6, 15.5), (3.5, 0.6, 4.8), 0, 8)
        self.box('SightRight', (7, 1.6, 15.5), (3.5, 0.6, 4.8), 0, 8)
        self.box('SightTop', (7, 0, 17.7), (3.5, 3.8, 0.6), 0, 8)
        self.box('FrontSightBase', (40.5, 0, 13), (2, 2, 1.6), 0, 2)
        self.box('FrontSightPost', (40.5, 0, 15), (0.7, 0.7, 3), 3, 2)
        return self

    def save(self, path, skinned=True):
        data = bytearray()
        views, accessors = [], []

        def accessor(values, fmt, component_type, kind, bounds=False):
            while len(data) % 4:
                data.append(0)
            offset = len(data)
            for value in values:
                data.extend(struct.pack('<' + fmt, *value))
            views.append(dict(buffer=0, byteOffset=offset, byteLength=len(data) - offset))
            entry = dict(bufferView=len(views) - 1, componentType=component_type, count=len(values), type=kind)
            if bounds:
                entry['min'] = [min(v[i] for v in values) for i in range(len(values[0]))]
                entry['max'] = [max(v[i] for v in values) for i in range(len(values[0]))]
            accessors.append(entry)
            return len(accessors) - 1

        primitives = []
        for material, group in enumerate(self.groups):
            if not group['indices']:
                continue
            attributes = {
                'POSITION': accessor(group['positions'], '3f', 5126, 'VEC3', True),
                'NORMAL': accessor(group['normals'], '3f', 5126, 'VEC3'),
                'TEXCOORD_0': accessor(group['uvs'], '2f', 5126, 'VEC2'),
            }
            if skinned:
                attributes['JOINTS_0'] = accessor(group['joints'], '4H', 5123, 'VEC4')
                attributes['WEIGHTS_0'] = accessor([(1, 0, 0, 0)] * len(group['positions']), '4f', 5126, 'VEC4')
            indices = accessor([(i,) for i in group['indices']], 'H', 5123, 'SCALAR')
            primitives.append(dict(attributes=attributes, indices=indices, material=material))
        nodes, inverse_bind = [], []
        for index, (name, position) in enumerate(BONES):
            x, y, z = gltf_vector(position)
            node = dict(name=name, translation=[x, y, z])
            if index == 0:
                node['children'] = list(range(1, len(BONES)))
            nodes.append(node)
            inverse_bind.append((1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -x, -y, -z, 1))
        inverse = accessor(inverse_bind, '16f', 5126, 'MAT4') if skinned else None
        nodes.append(dict(name='SK_BlockoutRifle', mesh=0, skin=0))
        document = dict(
            asset=dict(version='2.0', generator='VRShooter primitive rifle generator'),
            scene=0, scenes=[dict(nodes=[0, len(BONES)])], nodes=nodes,
            meshes=[dict(name='SK_BlockoutRifle', primitives=primitives)],
            skins=[dict(name='SKEL_BlockoutRifle', joints=list(range(len(BONES))), skeleton=0, inverseBindMatrices=inverse)],
            materials=[dict(name=name, pbrMetallicRoughness=dict(baseColorFactor=[*color, 1], metallicFactor=metal, roughnessFactor=rough))
                       for name, color, metal, rough in MATERIALS],
            buffers=[dict(byteLength=len(data), uri='data:application/octet-stream;base64,' + base64.b64encode(data).decode('ascii'))],
            bufferViews=views, accessors=accessors,
            extras=dict(parts=self.parts, units='meters', unreal_forward='+X', unreal_up='+Z'),
        )
        if not skinned:
            del document['skins']
            document['meshes'][0]['name'] = path.stem
            document['nodes'] = [dict(name=path.stem, mesh=0)]
            document['scenes'] = [dict(nodes=[0])]
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(json.dumps(document, indent=2) + '\n', encoding='utf-8')
        triangles = sum(len(g['indices']) // 3 for g in self.groups)
        print(f'{path.name}: {len(self.parts)} primitives, {triangles} triangles')


if __name__ == '__main__':
    Rifle().build().save(OUTPUT)
    # The magazine origin is its insertion anchor, matching the empty magazine bone.
    magazine = Rifle()
    magazine.box('Magazine', (0.9, 0, -6.5), (6, 3.6, 14), 2, angle=-8)
    magazine.box('MagazineFloor', (1.9, 0, -13.2), (6.5, 4.1, 1), 0, angle=-8)
    magazine.save(OUTPUT.with_name('SM_RifleMagazine.gltf'), skinned=False)
