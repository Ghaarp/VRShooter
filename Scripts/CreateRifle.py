"""Create the bare native Rifle Blueprint, or verify its saved defaults."""
import sys
import unreal

BP_PATH = '/Game/Items/Rifle/BP_Rifle'
MESH_PATH = '/Game/Items/Weapons/BlockoutRifle/SK_BlockoutRifle'


def mesh_component(blueprint):
    subsystem = unreal.get_engine_subsystem(unreal.SubobjectDataSubsystem)
    library = unreal.SubobjectDataBlueprintFunctionLibrary
    components = [library.get_associated_object(library.get_data(handle))
                  for handle in subsystem.k2_gather_subobject_data_for_blueprint(blueprint)]
    meshes = [obj for obj in components if isinstance(obj, unreal.SkeletalMeshComponent)]
    assert len(meshes) == 1, str(meshes)
    return meshes[0]


if '--verify-only' not in sys.argv:
    assert not unreal.EditorAssetLibrary.does_asset_exist(BP_PATH), 'Refusing to overwrite BP_Rifle'
    mesh = unreal.load_asset(MESH_PATH)
    assert isinstance(mesh, unreal.SkeletalMesh)
    factory = unreal.BlueprintFactory()
    factory.set_editor_property('parent_class', unreal.load_class(None, '/Script/VRShooter.Rifle'))
    blueprint = unreal.AssetToolsHelpers.get_asset_tools().create_asset(
        'BP_Rifle', '/Game/Items/Rifle', unreal.Blueprint, factory)
    assert blueprint is not None
    mesh_component(blueprint).set_skeletal_mesh_asset(mesh)
    unreal.BlueprintEditorLibrary.compile_blueprint(blueprint)
    assert unreal.EditorAssetLibrary.save_asset(BP_PATH, only_if_is_dirty=False)

blueprint = unreal.load_asset(BP_PATH)
tags = unreal.EditorAssetLibrary.get_tag_values(BP_PATH)
assert '/Script/VRShooter.Rifle' in tags['ParentClass'], str(tags)
native = unreal.get_default_object(unreal.load_class(None, '/Script/VRShooter.Rifle'))
assert isinstance(native, unreal.InteractableActor)
default = unreal.get_default_object(unreal.EditorAssetLibrary.load_blueprint_class(BP_PATH))
root = default.get_editor_property('root_component')
assert isinstance(root, unreal.SkeletalMeshComponent)
assert root.get_name() == 'RifleMesh'
assert root.get_editor_property('skeletal_mesh_asset') == unreal.load_asset(MESH_PATH)
assert mesh_component(blueprint).get_editor_property('skeletal_mesh_asset') == unreal.load_asset(MESH_PATH)
assert len(default.get_components_by_class(unreal.ActorComponent)) == 1
unreal.log('RIFLE_VERIFIED: BP_Rifle -> Rifle -> InteractableActor; sole root RifleMesh = ' + MESH_PATH)
