"""Verify saved BP_VRPlayer has no obsolete capsule collision templates.

Run with UnrealEditor-Cmd -run=pythonscript -script=<this file>.
Does not compile or save assets; checks loaded defaults and an editor-world instance.
"""
import warnings
import unreal

PATH = '/Game/Player/BP_VRPlayer'
LEGACY = {'LeftDisableCapsuleCollision', 'RightDisableCapsuleCollision'}
DRIVES = {'LeftControllerPhysicsConstraint', 'RightControllerPhysicsConstraint'}
HANDS = {'LeftHandSimulated', 'RightHandSimulated'}

bp = unreal.load_asset(PATH)
assert isinstance(bp, unreal.Blueprint)
cls = unreal.EditorAssetLibrary.load_blueprint_class(PATH)
cdo = unreal.get_default_object(cls)


def verify(actor, label):
    components = actor.get_components_by_class(unreal.ActorComponent)
    names = {component.get_name() for component in components}
    assert not LEGACY.intersection(names), label + ': obsolete templates remain'
    assert DRIVES.issubset(names) and HANDS.issubset(names), label + ': hand components missing'
    constraints = actor.get_components_by_class(unreal.PhysicsConstraintComponent)
    assert {component.get_name() for component in constraints} == DRIVES, label + ': unexpected constraints'
    unreal.log('VR_TEMPLATES_VERIFIED: ' + label + '; legacy=0, drives=2, physical_hands=2')


verify(cdo, 'saved defaults before compilation')
actors = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
actor = actors.spawn_actor_from_class(cls, unreal.Vector(0, 0, 1000))
assert actor is not None
try:
    verify(actor, 'constructed editor instance before BeginPlay')
finally:
    actors.destroy_actor(actor)
unreal.log('VR_TEMPLATE_RELOAD_VERIFIED: no asset compilation or saving performed')
