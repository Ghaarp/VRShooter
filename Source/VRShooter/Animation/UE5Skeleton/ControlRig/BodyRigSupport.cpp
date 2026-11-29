#include "Animation/UE5Skeleton/ControlRig/BodyRigSupport.h"

#include "Components/SkeletalMeshComponent.h"
#include "ControlRigObjectBinding.h"

USkeletalMeshComponent* BodyRigSupport::FindMesh(const UControlRig& Rig, USceneComponent* OuterSceneComponent)
{
	if (auto* Mesh = Cast<USkeletalMeshComponent>(OuterSceneComponent))
		return Mesh;
	if (auto* Mesh = Rig.GetTypedOuter<USkeletalMeshComponent>())
		return Mesh;
	const auto Binding = Rig.GetObjectBinding();
	return Binding ? Cast<USkeletalMeshComponent>(Binding->GetBoundObject()) : nullptr;
}

bool BodyRigSupport::TryReadBone(const URigHierarchy& Hierarchy, FName BoneName, FTransform& Transform)
{
	const FRigElementKey Key(BoneName, ERigElementType::Bone);
	const int32 Index = Hierarchy.GetIndex(Key, /*bFollowRedirector=*/false);
	if (Index == INDEX_NONE || Hierarchy.GetKey(Index) != Key)
		return false;

	Transform = Hierarchy.GetGlobalTransformByIndex(Index);
	return true;
}

void BodyRigSupport::AppendNativeVariables(const UControlRig& Rig, const UClass& NativeClass, TArray<FRigVMExternalVariable>& Variables)
{
	// The split rigs mark every graph input BlueprintVisible. Property flags are
	// also available in cooked builds, where editor metadata may be stripped.
	for (TFieldIterator<FProperty> It(&NativeClass, EFieldIterationFlags::None); It; ++It)
	{
		FProperty* Property = *It;
		if (!Property->HasAnyPropertyFlags(CPF_BlueprintVisible))
			continue;

		FRigVMExternalVariable Variable = FRigVMExternalVariable::Make(Property, const_cast<UControlRig*>(&Rig));
		if (Variable.IsValid())
			Variables.Add(Variable);
	}
}
