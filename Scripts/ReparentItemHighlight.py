"""Reparent the authored Price Tag without changing its designer content."""
import unreal

path = '/Game/UI/UW_ItemHighlight'
blueprint = unreal.load_asset(path)
parent = unreal.load_class(None, '/Script/VRShooter.UI_ItemHighlightBase')
assert blueprint is not None and parent is not None
unreal.BlueprintEditorLibrary.reparent_blueprint(blueprint, parent)
unreal.BlueprintEditorLibrary.compile_blueprint(blueprint)
generated = unreal.EditorAssetLibrary.load_blueprint_class(path)
assert generated is not None
default = unreal.get_default_object(generated)
assert isinstance(default, unreal.UI_ItemHighlightBase)
assert unreal.EditorAssetLibrary.save_loaded_asset(blueprint, False)
unreal.log('ITEM_HIGHLIGHT_PARENT_SAVED ' + path + ' ' + parent.get_path_name())
