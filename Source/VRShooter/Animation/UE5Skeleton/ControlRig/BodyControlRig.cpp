#include "Animation/UE5Skeleton/ControlRig/BodyControlRig.h"

#include "Animation/AnimInstance.h"
#include "Animation/UE5Skeleton/ControlRig/BodyRigSupport.h"
#include "Animation/UE5Skeleton/ControlRig/Interface/BodyIKCalculator.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/World.h"
#include "Player/Component/IK/Interface/HandsIKCompatible.h"
#include "Units/Execution/RigUnit_BeginExecution.h"

bool UBodyControlRig::Execute(const FName& InEventName)
{
	USkeletalMeshComponent* Mesh = BodyRigSupport::FindMesh(*this, OuterSceneComponent.Get());
	const UAnimInstance* AnimInstance = Mesh ? Mesh->GetAnimInstance() : nullptr;
	const AActor* Owner = Mesh ? Mesh->GetOwner() : nullptr;
	if (const UWorld* World = GetWorld())
		bIsInEditor = World->WorldType == EWorldType::EditorPreview;

	const auto* IKOwner = Cast<IHandsIKCompatible>(Owner);
	const bool bEnableSpineAndHead = !IKOwner || IKOwner->IsTrackedIKEnabled();
	TGuardValue<bool> SpineGuard(bUseSpineIK, bUseSpineIK && bEnableSpineAndHead);
	TGuardValue<bool> HeadGuard(bUseHeadIK, bUseHeadIK && bEnableSpineAndHead);

	const bool bBodySolve = InEventName == FRigUnit_BeginExecution::EventName && AnimInstance;
	if (bBodySolve && Owner)
	{
		if (auto* Calculator = Owner->FindComponentByInterface<IBodyIKCalculator>())
		{
			if (bUseLegsIK)
			{
				FIKParams Params = PrepareLegsIKParams(*Mesh, *AnimInstance);
				const FLegsIKData Legs = Calculator->CalculateLegsIK(Params);
				LeftFootTransform = Legs.LeftFootTransform;
				RightFootTransform = Legs.RightFootTransform;
				LeftCalfTransform = Legs.LeftFootPole;
				RightCalfTransform = Legs.RightFootPole;
				RootTransform = Legs.RootTransform;
			}
			if (bUseSpineIK)
				SpineRotation = Calculator->CalculateSpineIK(Mesh->GetComponentTransform());
		}
	}

	const bool bSolved = Super::Execute(InEventName);
	if (bBodySolve && bSolved)
		LastSolveFrame = GFrameCounter;
	return bSolved;
}

FIKParams UBodyControlRig::PrepareLegsIKParams(const USkeletalMeshComponent& Mesh, const UAnimInstance& AnimInstance) const
{
	FIKParams Params;
	Params.MeshTransform = Mesh.GetComponentTransform();
	Params.BodyBalance = AnimInstance.GetCurveValue(BodyBalanceCurveName);
	const URigHierarchy* Hierarchy = GetHierarchy();
	if (!Hierarchy)
		return Params;

	const auto ReadBone = [&](FName Name, FTransform& ComponentSpace, FTransform& WorldSpace)
	{
		if (BodyRigSupport::TryReadBone(*Hierarchy, Name, ComponentSpace))
			WorldSpace = ComponentSpace * Params.MeshTransform;
	};

	ReadBone(LeftFootBone, Params.LeftFoot.FootLocalTransform, Params.LeftFoot.FootWorldTransform);
	ReadBone(RightFootBone, Params.RightFoot.FootLocalTransform, Params.RightFoot.FootWorldTransform);
	ReadBone(LeftCalfBone, Params.LeftFoot.CalfLocalTransform, Params.LeftFoot.CalfWorldTransform);
	ReadBone(RightCalfBone, Params.RightFoot.CalfLocalTransform, Params.RightFoot.CalfWorldTransform);
	ReadBone(PelvisBone, Params.PelvisLocal, Params.PelvisWorld);
	return Params;
}

TArray<FRigVMExternalVariable> UBodyControlRig::GetExternalVariablesImpl(bool bFallbackToBlueprint) const
{
	auto Variables = Super::GetExternalVariablesImpl(bFallbackToBlueprint);
	BodyRigSupport::AppendNativeVariables(*this, *StaticClass(), Variables);
	return Variables;
}
