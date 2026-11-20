"""Add grip frames to BP_Rifle; --verify-only checks saved data.

Socket components show the corresponding XR hand mesh in the editor and are
hidden in game. These are initial wrist frames, not authored finger poses.
Creation stages root-relative components; the saved Blueprint additionally has
an SCS bone binding for the foreend, authored through the native editor API.
"""
import sys
import unreal

BP_PATH = '/Game/Items/Weapons/BlockoutRifle/BP_Rifle'
POINTS = [
    ('GripHandle', (-1.4, 0, -4), -15, 3.2, True),
    ('GripForeend', (31.5, 0, 7.5), 0, 4, False),
]
subsystem = unreal.get_engine_subsystem(unreal.SubobjectDataSubsystem)
library = unreal.SubobjectDataBlueprintFunctionLibrary


def create(bp):
    handles = subsystem.k2_gather_subobject_data_for_blueprint(bp)
    objects = [library.get_associated_object(library.get_data(h)) for h in handles]
    assert not any(isinstance(obj, unreal.InteractionPoint) and obj.get_name() not in ('GripBolt', 'InventoryPoint')
                   for obj in objects), 'Refusing to duplicate existing points'
    root_handle = next(h for h in handles if library.get_associated_object(library.get_data(h)).get_name() == 'RifleMesh')
    root = library.get_associated_object(library.get_data(root_handle))
    physics_before = root.get_editor_property('body_instance').export_text()

    def add(name, cls, parent):
        handle, reason = subsystem.add_new_subobject(unreal.AddNewSubobjectParams(
            parent_handle=parent, new_class=cls, blueprint_context=bp))
        assert library.is_handle_valid(handle), str(reason)
        assert subsystem.rename_subobject(handle, unreal.Text(name))
        return handle, library.get_associated_object(library.get_data(handle))

    for name, position, pitch, offset, main in POINTS:
        point_handle, point = add(name, unreal.InteractionPoint, root_handle)
        point.set_editor_properties(dict(relative_location=unreal.Vector(*position),
                                         relative_rotation=unreal.Rotator(pitch=pitch),
                                         point_type=unreal.InteractablePointType.HAND,
                                         is_main_point=main, interaction_range=16.0))
        for suffix, hand, side in [('Left', unreal.InteractablePointHand.LEFT, -1),
                                   ('Right', unreal.InteractablePointHand.RIGHT, 1)]:
            _, socket = add(name + suffix, unreal.InteractionPointSocket, point_handle)
            socket.set_editor_properties(dict(hand=hand,
                                              relative_location=unreal.Vector(0, side * offset, 0),
                                              relative_rotation=unreal.Rotator(roll=side * 90)))
            socket.set_collision_profile_name('NoCollision')
            socket.set_simulate_physics(False)
            mesh = unreal.load_asset('/Game/XRMannequins/Meshes/SKM_MannyXR_' + suffix.lower())
            assert isinstance(mesh, unreal.SkeletalMesh)
            socket.set_skeletal_mesh_asset(mesh)
            socket.set_visibility(True)
            socket.set_hidden_in_game(True)
    unreal.BlueprintEditorLibrary.compile_blueprint(bp)
    default = unreal.get_default_object(unreal.EditorAssetLibrary.load_blueprint_class(BP_PATH))
    default.set_editor_property('actor_type', unreal.InteractionActorType.TWO_HANDED)
    unreal.BlueprintEditorLibrary.compile_blueprint(bp)
    assert root.get_editor_property('body_instance').export_text() == physics_before
    assert unreal.EditorAssetLibrary.save_asset(BP_PATH, only_if_is_dirty=False)


def verify():
    actors = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
    actor = actors.spawn_actor_from_class(unreal.EditorAssetLibrary.load_blueprint_class(BP_PATH),
                                         unreal.Vector(10000, 0, 10000), transient=True)
    try:
        points = actor.get_components_by_class(unreal.InteractionPoint)
        sockets = actor.get_components_by_class(unreal.InteractionPointSocket)
        assert sum(p.get_editor_property('point_type') == unreal.InteractablePointType.HAND for p in points) == 3 and len(sockets) == 6
        bolt = next(p for p in points if p.get_name() == 'GripBolt')
        assert str(bolt.get_attach_socket_name()) == 'bolt' and str(bolt.get_editor_property('grip_body_bone')) == 'bolt'
        assert {s.get_editor_property('hand') for s in sockets if s.get_attach_parent() == bolt} == {
            unreal.InteractablePointHand.LEFT, unreal.InteractablePointHand.RIGHT}
        root = actor.get_editor_property('root_component')
        assert isinstance(root, unreal.SkeletalMeshComponent)
        for name, position, pitch, offset, main in POINTS:
            point = next(p for p in points if p.get_name() == name)
            assert point.get_attach_parent() == root
            assert point.get_editor_property('point_type') == unreal.InteractablePointType.HAND
            assert point.get_editor_property('is_main_point') == main
            assert point.get_editor_property('interaction_range') == 16.0
            assert point.get_editor_property('relative_scale3d') == unreal.Vector(1, 1, 1)
            if '--verify-only' in sys.argv:
                expected_bone = {'GripHandle': 'None', 'GripForeend': 'handguard'}[name]
                assert str(point.get_attach_socket_name()) == expected_bone
            actual = root.get_world_transform().inverse_transform_location(point.get_world_location())
            assert (actual - unreal.Vector(*position)).length() < 0.01, str((name, actual))
            children = [s for s in sockets if s.get_attach_parent() == point]
            assert len(children) == 2
            assert {s.get_editor_property('hand') for s in children} == {
                unreal.InteractablePointHand.LEFT, unreal.InteractablePointHand.RIGHT}
            assert all(s.get_collision_enabled() == unreal.CollisionEnabled.NO_COLLISION for s in children)
            assert all(not s.get_editor_property('body_instance').get_editor_property('simulate_physics') for s in children)
            for socket in children:
                side = -1 if socket.get_editor_property('hand') == unreal.InteractablePointHand.LEFT else 1
                assert socket.get_editor_property('relative_location') == unreal.Vector(0, side * offset, 0)
                assert socket.get_editor_property('relative_scale3d') == unreal.Vector(1, 1, 1)
        assert actor.get_editor_property('actor_type') == unreal.InteractionActorType.TWO_HANDED
        unreal.log('RIFLE_POINTS_VERIFIED: three hand points, six wrist frames and a bone-targeted bolt grip')
    finally:
        actors.destroy_actor(actor)


bp = unreal.load_asset(BP_PATH)
assert isinstance(bp, unreal.Blueprint)
if '--verify-only' not in sys.argv:
    create(bp)
verify()
