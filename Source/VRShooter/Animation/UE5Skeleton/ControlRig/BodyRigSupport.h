#pragma once

#include "ControlRig.h"

struct FFootSupportTargets;
struct FLegIKGeometry;
struct FSocketParams;
class USkeletalMesh;
class UBodyControlRig;
struct FReferenceSkeleton;

struct FBodyRigLegReference
{
	TWeakObjectPtr<USkeletalMesh> MeshAsset;
	const URigHierarchy* Hierarchy = nullptr;
	uint32 TopologyVersion = 0;
	FName Foot;
	FName Calf;
	FRigElementKey Hip;
	FVector Upper = FVector::ZeroVector;
	FVector Lower = FVector::ZeroVector;
	FVector InverseHipScale = FVector::OneVector;
	FVector InverseKneeScale = FVector::OneVector;
	double NominalLength = 0.;
};

struct FPelvisReach
{
	TOptional<FVector2D> Primary;
	TOptional<FVector2D> Both;

	double ClampToSupport(double Shift) const;
	double ClampToPrimary(double Shift) const;
};

namespace BodyRigSupport
{
	using FFrameRigBones = TArray<int32, TInlineAllocator<256>>;

	USkeletalMeshComponent* FindMesh(const UControlRig& Rig, USceneComponent* OuterSceneComponent);
	void InitializePoseRig(UControlRig& Rig, USkeletalMeshComponent& Component, USkeletalMesh& MeshAsset);
	void EvaluatePoseRig(UControlRig& Rig, float DeltaTime, const FReferenceSkeleton& Skeleton,
		TConstArrayView<FTransform> Pose, FFrameRigBones& RigBones);
	bool SolveMeshBody(USkeletalMeshComponent& Component, TSubclassOf<UBodyControlRig> RigClass,
		TObjectPtr<UBodyControlRig>& Rig, TWeakObjectPtr<USkeletalMesh>& RigMesh, TArrayView<FTransform> Pose, float DeltaTime);
	bool TryReadBone(const URigHierarchy& Hierarchy, FName BoneName, FTransform& Transform, bool bInitial = false);
	void ReadLeg(const URigHierarchy& Hierarchy, const USkeletalMeshComponent& Component, const FTransform& Mesh,
		FName Foot, FName Calf, FName Sole, FBodyRigLegReference& Reference, FSocketParams& Leg, bool bInitial = false);
	FPelvisReach FindPelvisReach(const FFootSupportTargets& Support, const TOptional<FLegIKGeometry>& Left,
		const TOptional<FLegIKGeometry>& Right, double ReachFraction = 1.);
	FTransform LimitEffectorReach(const FTransform& Effector, const FVector& Hip, double MaximumDistance);
	void AppendNativeVariables(const UControlRig& Rig, const UClass& NativeClass, TArray<FRigVMExternalVariable>& Variables);
}
