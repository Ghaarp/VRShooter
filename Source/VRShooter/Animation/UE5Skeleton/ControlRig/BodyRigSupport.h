#pragma once

#include "ControlRig.h"

struct FFootSupportTargets;
struct FLegIKGeometry;
struct FSocketParams;

struct FPelvisReach
{
	TOptional<FVector2D> Primary;
	TOptional<FVector2D> Both;

	double ClampToSupport(double Shift) const;
	double ClampToPrimary(double Shift) const;
};

namespace BodyRigSupport
{
	USkeletalMeshComponent* FindMesh(const UControlRig& Rig, USceneComponent* OuterSceneComponent);
	bool TryReadBone(const URigHierarchy& Hierarchy, FName BoneName, FTransform& Transform, bool bInitial = false);
	void ReadLeg(const URigHierarchy& Hierarchy, const FTransform& Mesh, FName Foot, FName Calf, FName Sole, FSocketParams& Leg,
		bool bInitial = false);
	FPelvisReach FindPelvisReach(const FFootSupportTargets& Support, const TOptional<FLegIKGeometry>& Left,
		const TOptional<FLegIKGeometry>& Right, double ReachFraction = 1.);
	FTransform LimitEffectorReach(const FTransform& Effector, const FVector& Hip, double MaximumDistance);
	void AppendNativeVariables(const UControlRig& Rig, const UClass& NativeClass, TArray<FRigVMExternalVariable>& Variables);
}
