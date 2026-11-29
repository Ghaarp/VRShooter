#pragma once

#include "ControlRig.h"

namespace BodyRigSupport
{
	USkeletalMeshComponent* FindMesh(const UControlRig& Rig, USceneComponent* OuterSceneComponent);
	bool TryReadBone(const URigHierarchy& Hierarchy, FName BoneName, FTransform& Transform);
	void AppendNativeVariables(const UControlRig& Rig, const UClass& NativeClass, TArray<FRigVMExternalVariable>& Variables);
}
