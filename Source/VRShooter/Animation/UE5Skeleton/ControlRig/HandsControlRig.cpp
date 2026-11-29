#include "Animation/UE5Skeleton/ControlRig/HandsControlRig.h"

#include "Animation/UE5Skeleton/ControlRig/BodyRigSupport.h"
#include "Animation/UE5Skeleton/ControlRig/Interface/HandsIKCalculator.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/World.h"
#include "Player/Component/IK/Interface/HandsIKCompatible.h"
#include "Player/VRPlayer.h"
#include "Units/Execution/RigUnit_BeginExecution.h"

bool UHandsControlRig::Execute(const FName& InEventName)
{
	USkeletalMeshComponent* Mesh = BodyRigSupport::FindMesh(*this, OuterSceneComponent.Get());
	const AActor* Owner = Mesh ? Mesh->GetOwner() : nullptr;
	if (const UWorld* World = GetWorld())
		bIsInEditor = World->WorldType == EWorldType::EditorPreview;

	const auto* IKOwner = Cast<IHandsIKCompatible>(Owner);
	const bool bEnableArms = !IKOwner || IKOwner->IsTrackedIKEnabled();
	TGuardValue<bool> HandsGuard(bUseHandsIK, bUseHandsIK && bEnableArms);
	TGuardValue<bool> ClavicleGuard(bUseClavicleIK, bUseClavicleIK && bEnableArms);

	const bool bBodySolve = InEventName == FRigUnit_BeginExecution::EventName && Mesh && Mesh->GetAnimInstance();
	if (bBodySolve && bEnableArms && Owner && GetHierarchy())
	{
		if (auto* Calculator = Owner->FindComponentByInterface<IHandsIKCalculator>())
		{
			FIKParams Params;
			Params.MeshTransform = Mesh->GetComponentTransform();
			const URigHierarchy& Hierarchy = *GetHierarchy();
			BodyRigSupport::TryReadBone(Hierarchy, LeftUpperArm, Params.LeftClavicleTransform);
			BodyRigSupport::TryReadBone(Hierarchy, RightUpperArm, Params.RightClavicleTransform);

			const FHandsIKData Arms = Calculator->CalculateHandsIK(Params);
			LeftHandTransform = Arms.LeftHandTransform;
			RightHandTransform = Arms.RightHandTransform;
			LeftClavicleRotation = Arms.LeftClavicleRotation;
			RightClavicleRotation = Arms.RightClavicleRotation;

			if (bUseHandsIK && UE_LOG_ACTIVE(LogVRHandFrames, VeryVerbose))
				UE_LOG(LogVRHandFrames, VeryVerbose, TEXT("Hands f=%llu pawn=%u L=%.6f R=%.6f"),
					GFrameCounter, Owner->GetUniqueID(),
					Params.MeshTransform.TransformPosition(LeftHandTransform.GetLocation()).Z,
					Params.MeshTransform.TransformPosition(RightHandTransform.GetLocation()).Z);
		}
	}

	const bool bSolved = Super::Execute(InEventName);
	if (bBodySolve && bSolved)
		LastSolveFrame = GFrameCounter;
	return bSolved;
}

TArray<FRigVMExternalVariable> UHandsControlRig::GetExternalVariablesImpl(bool bFallbackToBlueprint) const
{
	auto Variables = Super::GetExternalVariablesImpl(bFallbackToBlueprint);
	BodyRigSupport::AppendNativeVariables(*this, *StaticClass(), Variables);
	return Variables;
}
