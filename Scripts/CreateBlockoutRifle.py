"""Import the blockout Skeletal Mesh and create a bare InteractableActor BP.

Run in UE Editor Python, or UnrealEditor-Cmd with -run=pythonscript -script=...
Use --verify-only as a script argument for an independent saved-asset check.
Only this rifle's new packages are saved. No map or existing item is edited.
"""
from pathlib import Path
import sys
import unreal


FOLDER = '/Game/Items/Weapons/BlockoutRifle'
MESH_PATH = FOLDER + '/SK_BlockoutRifle'
BP_PATH = FOLDER + '/BP_BlockoutRifle'
EXPECTED_BONES = ['root', 'stock', 'handguard', 'barrel', 'magazine', 'trigger', 'bolt', 'charging_handle', 'sight']
EXPECTED_PIVOTS = [(0, 0, 0), (-7, 0, 7), (20, 0, 8), (43, 0, 8), (11, 0, 1),
                   (4, 0, 0), (8, 3.3, 7), (-5, 0, 12), (7, 0, 12)]
SOURCE = Path(__file__).resolve().parents[1] / 'SourceArt/Weapons/BlockoutRifle/SK_BlockoutRifle.gltf'


def create():
    # Never overwrite subsequent user-authored work by rerunning this helper.
    assert not unreal.EditorAssetLibrary.does_directory_exist(FOLDER), 'Destination already exists; use --verify-only to inspect it.'
    pipeline = unreal.InterchangeGenericAssetsPipeline()
    pipeline.set_editor_property('asset_name', 'SK_BlockoutRifle')
    pipeline.get_editor_property('mesh_pipeline').set_editor_property('create_physics_asset', False)
    pipeline.get_editor_property('animation_pipeline').set_editor_property('import_animations', False)
    params = unreal.ImportAssetParameters()
    params.set_editor_property('is_automated', True)
    params.set_editor_property('override_pipelines', [unreal.SoftObjectPath(pipeline.get_path_name())])
    manager = unreal.InterchangeManager.get_interchange_manager_scripted()
    source = unreal.InterchangeManager.create_source_data(str(SOURCE))
    assert manager.import_asset(FOLDER, source, params), 'Rifle import failed'
    mesh = unreal.load_asset(MESH_PATH)
    assert isinstance(mesh, unreal.SkeletalMesh)

    factory = unreal.BlueprintFactory()
    factory.set_editor_property('parent_class', unreal.load_class(None, '/Script/VRShooter.InteractableActor'))
    blueprint = unreal.AssetToolsHelpers.get_asset_tools().create_asset('BP_BlockoutRifle', FOLDER, unreal.Blueprint, factory)
    assert blueprint is not None
    subsystem = unreal.get_engine_subsystem(unreal.SubobjectDataSubsystem)
    library = unreal.SubobjectDataBlueprintFunctionLibrary
    context = subsystem.k2_gather_subobject_data_for_blueprint(blueprint)[0]
    handle, reason = subsystem.add_new_subobject(unreal.AddNewSubobjectParams(
        parent_handle=context, new_class=unreal.SkeletalMeshComponent, blueprint_context=blueprint))
    assert library.is_handle_valid(handle), str(reason)
    assert subsystem.rename_subobject(handle, unreal.Text('RifleMesh'))
    assert subsystem.make_new_scene_root(context, handle, blueprint)
    component = library.get_associated_object(library.get_data(handle))
    component.set_skeletal_mesh_asset(mesh)
    component.set_collision_profile_name('NoCollision')
    component.set_simulate_physics(False)
    unreal.BlueprintEditorLibrary.compile_blueprint(blueprint)
    default = unreal.get_default_object(unreal.EditorAssetLibrary.load_blueprint_class(BP_PATH))
    default.set_editor_property('actor_type', unreal.InteractionActorType.TWO_HANDED)
    default.set_editor_property('interaction_display_name', unreal.Text('Blockout Rifle'))
    unreal.BlueprintEditorLibrary.compile_blueprint(blueprint)
    for path in unreal.EditorAssetLibrary.list_assets(FOLDER, recursive=True, include_folder=False):
        assert unreal.EditorAssetLibrary.save_asset(path, only_if_is_dirty=False), path
    unreal.log('RIFLE_CREATED ' + FOLDER)


def verify():
    mesh = unreal.load_asset(MESH_PATH)
    assert isinstance(mesh, unreal.SkeletalMesh)
    assert mesh.get_editor_property('skeleton') is not None
    assert mesh.get_editor_property('physics_asset') is None
    assert len(mesh.get_editor_property('materials')) == 4
    assert all(slot.get_editor_property('material_interface') is not None for slot in mesh.get_editor_property('materials'))
    blueprint = unreal.load_asset(BP_PATH)
    tags = unreal.EditorAssetLibrary.get_tag_values(BP_PATH)
    assert '/Script/VRShooter.InteractableActor' in tags['ParentClass'], str(tags)
    generated = unreal.EditorAssetLibrary.load_blueprint_class(BP_PATH)
    default = unreal.get_default_object(generated)
    assert isinstance(default, unreal.InteractableActor)
    assert default.get_editor_property('actor_type') == unreal.InteractionActorType.TWO_HANDED
    subsystem = unreal.get_engine_subsystem(unreal.SubobjectDataSubsystem)
    library = unreal.SubobjectDataBlueprintFunctionLibrary
    data = [library.get_data(h) for h in subsystem.k2_gather_subobject_data_for_blueprint(blueprint)]
    objects = [library.get_associated_object(entry) for entry in data]
    components = [obj for obj in objects if isinstance(obj, unreal.ActorComponent)]
    skeletal = [obj for obj in components if isinstance(obj, unreal.SkeletalMeshComponent)]
    assert len(skeletal) == 1
    assert not any(isinstance(obj, unreal.InteractionPoint) for obj in components)
    component = skeletal[0]
    assert any(library.get_associated_object(entry) == component and library.is_root_component(entry) for entry in data)
    assert component.get_editor_property('skeletal_mesh_asset') == mesh
    assert component.get_collision_profile_name() == 'NoCollision'
    assert not component.get_editor_property('body_instance').get_editor_property('simulate_physics')
    assert component.get_editor_property('relative_location').is_nearly_zero()
    assert component.get_editor_property('relative_scale3d') == unreal.Vector(1, 1, 1)
    bone_names = [str(component.get_bone_name(i)) for i in range(component.get_num_bones())]
    assert bone_names == EXPECTED_BONES, str(bone_names)
    for index, pivot in enumerate(EXPECTED_PIVOTS):
        actual = component.get_ref_pose_position(index)
        assert (actual - unreal.Vector(*pivot)).length() < 0.01, str((bone_names[index], actual))
        if index > 0:
            assert str(component.get_parent_bone(bone_names[index])) == 'root'
    bounds = mesh.get_bounds()
    size = bounds.box_extent * 2
    assert abs(size.x - 90) < 0.1, str(size)
    assert 7 < size.y < 9, str(size)
    assert 27 < size.z < 29, str(size)
    assert unreal.get_editor_subsystem(unreal.SkeletalMeshEditorSubsystem).get_num_verts(mesh, 0) > 0
    unreal.log('RIFLE_VERIFIED bounds_cm=' + str(size) + ' bones=' + str(EXPECTED_BONES)
               + ' parent=InteractableActor; one SkeletalMesh; no interaction points or physics asset')


if '--verify-only' not in sys.argv:
    create()
verify()
