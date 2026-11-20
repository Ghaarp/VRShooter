"""Configure the rifle's existing root/bolt bodies; --verify-only reloads/checks.

Run with UE Editor Python or the Python commandlet. Only the Physics Asset is
saved. Existing shapes and body settings are preserved; no Blueprint is edited.
Dimensions match GenerateBlockoutRifle.py and use Unreal centimeters.
"""
import sys
import unreal


FOLDER = '/Game/Items/Weapons/BlockoutRifle'
MESH_PATH = FOLDER + '/SK_BlockoutRifle'
PHYSICS_PATH = FOLDER + '/SK_BlockoutRifle_Physics'
PREFIX = 'RifleCollision_'

# Name, center, full dimensions, pitch. Root shapes use mesh coordinates.
BOXES = [
    ('StockBeam', (-10, 0, 7), (6, 3, 3), 0),
    ('ButtPad', (-24.5, 0, 5.5), (1, 5.6, 11), 0),
    ('PistolGrip', (-1.4, 0, -4), (4.4, 3.2, 10.5), -15),
    ('GripHeel', (-2.7, 0, -8.8), (4.8, 3.5, 1), -15),
    ('TriggerGuardBottom', (4.9, 0, -4.7), (8.8, 1.4, 0.7), 0),
    ('TriggerGuardFront', (8.9, 0, -1.9), (0.7, 1.4, 5.8), 0),
    ('TopRail', (17.5, 0, 11.6), (49, 2.7, 1.2), 0),
    ('SightBase', (7, 0, 12.9), (6, 3.8, 1.4), 0),
    ('SightLeft', (7, -1.6, 15.5), (3.5, 0.6, 4.8), 0),
    ('SightRight', (7, 1.6, 15.5), (3.5, 0.6, 4.8), 0),
    ('SightTop', (7, 0, 17.7), (3.5, 3.8, 0.6), 0),
    ('ChargingHandle', (-6, 0, 12), (1, 5, 1), 0),
    ('FrontSightBase', (40.5, 0, 13), (2, 2, 1.6), 0),
    ('FrontSightPost', (40.5, 0, 15), (0.7, 0.7, 3), 0),
]
# Bolt-local coordinates preserve the reference-pose position after reparenting.
BOLT_BOXES = [
    ('BoltHandle', (-3, 0.7, 0), (1.8, 1.5, 1.4), 0),
    ('Bolt', (0, -0.05, 0), (8, 0.7, 2.3), 0),
]
# Name, center, radius, full tip-to-tip length. Capsules run along X.
CAPSULES = [
    ('Barrel', (52.5, 0, 8), 0.95, 19),
    ('Muzzle', (63.5, 0, 8), 1.45, 3),
]


def root_body(asset):
    # SkeletalBodySetups is not exposed to Python. The existing subobject can
    # still be edited through its public BodySetup base without changing arrays.
    bodies = [body for body in unreal.ObjectIterator(unreal.BodySetup)
              if body.get_outer() == asset]
    assert len(bodies) == 2, 'Expected existing root and bolt bodies'
    by_bone = {str(body.get_editor_property('bone_name')): body for body in bodies}
    assert set(by_bone) == {'root', 'bolt'}
    assert len(asset.get_constraints(True)) == 1, 'Expected the authored BoltSlide constraint'
    return by_bone['root']


def bolt_body(asset):
    return next(body for body in unreal.ObjectIterator(unreal.BodySetup)
                if body.get_outer() == asset and str(body.get_editor_property('bone_name')) == 'bolt')


def configure(asset, body):
    geometry = body.get_editor_property('agg_geom').copy()
    boxes = [box for box in geometry.get_editor_property('box_elems')
             if not str(box.get_editor_property('name')).startswith(PREFIX)]
    capsules = [capsule for capsule in geometry.get_editor_property('sphyl_elems')
                if not str(capsule.get_editor_property('name')).startswith(PREFIX)]
    assert len(boxes) == 3, 'Expected the three authored receiver/handguard/stock boxes'
    previous_boxes = [box.export_text() for box in boxes]
    previous_settings = body.get_editor_property('default_instance').export_text()
    for name, center, size, pitch in BOXES:
        box = unreal.KBoxElem()
        box.set_editor_properties(dict(name=PREFIX + name, center=unreal.Vector(*center),
                                      rotation=unreal.Rotator(pitch=pitch, yaw=0, roll=0),
                                      x=size[0], y=size[1], z=size[2]))
        boxes.append(box)
    for name, center, radius, full_length in CAPSULES:
        capsule = unreal.KSphylElem()
        capsule.set_editor_properties(dict(name=PREFIX + name, center=unreal.Vector(*center),
                                          rotation=unreal.Rotator(pitch=90, yaw=0, roll=0),
                                          radius=radius, length=full_length - 2 * radius))
        capsules.append(capsule)
    geometry.set_editor_properties(dict(box_elems=boxes, sphyl_elems=capsules))
    asset.modify()
    body.modify()
    body.set_editor_property('agg_geom', geometry)
    bolt = bolt_body(asset)
    bolt_geometry = bolt.get_editor_property('agg_geom').copy()
    bolt_boxes = [box for box in bolt_geometry.get_editor_property('box_elems')
                  if not str(box.get_editor_property('name')).startswith(PREFIX)]
    for name, center, size, pitch in BOLT_BOXES:
        box = unreal.KBoxElem()
        box.set_editor_properties(dict(name=PREFIX + name, center=unreal.Vector(*center),
                                      rotation=unreal.Rotator(pitch=pitch, yaw=0, roll=0),
                                      x=size[0], y=size[1], z=size[2]))
        bolt_boxes.append(box)
    bolt_geometry.set_editor_property('box_elems', bolt_boxes)
    bolt.modify()
    bolt.set_editor_property('agg_geom', bolt_geometry)
    assert body.get_editor_property('default_instance').export_text() == previous_settings
    assert [box.export_text() for box in body.get_editor_property('agg_geom').get_editor_property('box_elems')[:3]] == previous_boxes
    assert unreal.EditorAssetLibrary.save_asset(PHYSICS_PATH, only_if_is_dirty=False)


def verify(mesh, asset, body):
    assert mesh.get_editor_property('physics_asset') == asset
    assert body.get_editor_property('physics_type') == unreal.PhysicsType.PHYS_TYPE_DEFAULT
    assert body.get_editor_property('consider_for_bounds')
    geometry = body.get_editor_property('agg_geom')
    assert len(geometry.get_editor_property('box_elems')) == 17
    assert len(geometry.get_editor_property('sphyl_elems')) == 2
    assert len(geometry.get_editor_property('convex_elems')) == 0
    bolt = bolt_body(asset)
    assert bolt.get_editor_property('physics_type') == unreal.PhysicsType.PHYS_TYPE_DEFAULT
    bolt_geometry = bolt.get_editor_property('agg_geom')
    assert len(bolt_geometry.get_editor_property('box_elems')) == 2
    assert {str(box.get_editor_property('name')) for box in bolt_geometry.get_editor_property('box_elems')} == {
        PREFIX + 'Bolt', PREFIX + 'BoltHandle'}
    # Exercise actual simple collision in Chaos, including deliberately open gaps.
    # This actor is transient and destroyed; no level or Blueprint is saved.
    subsystem = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
    origin = unreal.Vector(10000, 0, 10000)
    actor = subsystem.spawn_actor_from_class(unreal.SkeletalMeshActor, origin, transient=True)
    assert actor is not None
    try:
        component = actor.get_component_by_class(unreal.SkeletalMeshComponent)
        component.set_skeletal_mesh_asset(mesh)
        component.set_collision_profile_name('PhysicsActor')
        assert component.get_editor_property('physics_asset_override') is None
        # Across the width of the rifle, covering original and added shapes.
        for name, x, z in [('Receiver', 6, 6), ('Handguard', 31, 8), ('Stock', -18, 6),
                           ('StockBeam', -10, 7), ('ButtPad', -24.5, 5.5),
                           ('PistolGrip', -1.4, -4), ('GripHeel', -2.7, -8.8),
                           ('Barrel', 50, 8), ('Muzzle', 64, 8),
                           ('TriggerGuardBottom', 3, -4.7), ('TriggerGuardFront', 8.9, -2),
                           ('TopRail', 30, 11.6), ('SightFrame', 7, 15.5),
                           ('SightTop', 7, 17.7),
                           ('ChargingHandle', -6, 12), ('FrontSight', 40.5, 15)]:
            hit = component.line_trace_component(origin + unreal.Vector(x, -20, z),
                                                 origin + unreal.Vector(x, 20, z), False, False, False)
            assert hit is not None and str(hit[2]) == 'root', name + ': ' + str(hit)
            unreal.log('RIFLE_COLLISION_HIT ' + name)
        for name, x in [('BoltHandle', 5), ('Bolt', 9)]:
            hit = component.line_trace_component(origin + unreal.Vector(x, 10, 7),
                                                 origin + unreal.Vector(x, 3.4, 7), False, False, False)
            assert hit is not None and str(hit[2]) == 'bolt', name + ': ' + str(hit)
            unreal.log('RIFLE_COLLISION_HIT ' + name + ' bone=bolt')
        for name, start, end in [
                ('RemovedMagazine', (12, -20, -8), (12, 20, -8)),
                ('TriggerGuardOpening', (3, -20, -2), (3, 20, -2)),
                ('SightOpening', (0, 0, 15.5), (15, 0, 15.5)),
                ('BelowBarrel', (50, -20, 3), (50, 20, 3)),
                ('OutsideStock', (-27, -20, 6), (-27, 20, 6))]:
            assert component.line_trace_component(origin + unreal.Vector(*start),
                                                  origin + unreal.Vector(*end), False, False, False) is None, name
            unreal.log('RIFLE_COLLISION_CLEAR ' + name)
    finally:
        subsystem.destroy_actor(actor)
    # Verify BP_Rifle uses the assigned asset without a conflicting override.
    blueprint = unreal.load_asset(FOLDER + '/BP_Rifle')
    subsystem = unreal.get_engine_subsystem(unreal.SubobjectDataSubsystem)
    library = unreal.SubobjectDataBlueprintFunctionLibrary
    entries = [library.get_data(handle) for handle in subsystem.k2_gather_subobject_data_for_blueprint(blueprint)]
    roots = [entry for entry in entries if library.is_root_component(entry)]
    assert len(roots) == 1 and not library.is_inherited_component(roots[0])
    root = library.get_associated_object(roots[0])
    assert isinstance(root, unreal.SkeletalMeshComponent)
    assert root.get_editor_property('physics_asset_override') is None
    assert root.get_editor_property('skeletal_mesh_asset').get_editor_property('physics_asset') == asset
    unreal.log('RIFLE_PHYSICS_VERIFIED: root and bolt shapes, slide constraint, 18 hits and 5 gaps passed')


mesh = unreal.load_asset(MESH_PATH)
asset = unreal.load_asset(PHYSICS_PATH)
assert isinstance(mesh, unreal.SkeletalMesh) and isinstance(asset, unreal.PhysicsAsset)
body = root_body(asset)
if '--verify-only' not in sys.argv:
    configure(asset, body)
verify(mesh, asset, body)
