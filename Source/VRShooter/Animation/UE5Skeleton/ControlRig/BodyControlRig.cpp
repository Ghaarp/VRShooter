#include "Animation/UE5Skeleton/ControlRig/BodyControlRig.h"

#include "Animation/AnimInstance.h"
#include "Animation/UE5Skeleton/ControlRig/BodyRigSupport.h"
#include "Animation/UE5Skeleton/ControlRig/Interface/BodyIKCalculator.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/World.h"
#include "Player/Component/IK/Interface/HandsIKCompatible.h"
#include "Player/Component/IK/VRBodyMeshComponent.h"
#include "Units/Execution/RigUnit_BeginExecution.h"

TOptional<FVector> UBodyControlRig::GetCenteringViewLocation() const
{
	FTransform Parent;
	if (!BodyRigSupport::TryReadBone(*GetHierarchy(), Centering.ViewBone, Parent))
		return {};
	const FVector Location = (Centering.ViewSocket * Parent * Centering.MeshTransform).GetLocation();
	return Location.ContainsNaN() ? TOptional<FVector>() : TOptional<FVector>(Location);
}

FRigUnit_CenterVRBody_Execute()
{
	auto* BodyRig = Cast<UBodyControlRig>(ExecuteContext.ControlRig);
	bCentered = BodyRig && BodyRig->ApplyCentering();
}

bool UBodyControlRig::ApplyCentering()
{
	if (!Centering.bHasFootTargets)
		return false;

	URigHierarchy* Hierarchy = GetHierarchy();
	const auto View = GetCenteringViewLocation();
	const int32 Root = Hierarchy->GetIndex(FRigElementKey(TEXT("root"), ERigElementType::Bone));
	const int32 Left = Hierarchy->GetIndex(FRigElementKey(TEXT("C_LeftFoot"), ERigElementType::Control));
	const int32 Right = Hierarchy->GetIndex(FRigElementKey(TEXT("C_RightFoot"), ERigElementType::Control));
	if (!View.IsSet() || Root == INDEX_NONE || Left == INDEX_NONE || Right == INDEX_NONE)
		return false;

#if WITH_DEV_AUTOMATION_TESTS
	UncenteredViewLocation = *View;
#endif
	const FVector Offset(Centering.Anchor - FVector2D(*View), 0.);
	FTransform CenteredRoot = Hierarchy->GetGlobalTransformByIndex(Root);
	CenteredRoot.AddToTranslation(Centering.MeshTransform.InverseTransformVector(Offset));
	Hierarchy->SetGlobalTransform(Root, CenteredRoot);

	const auto PlaceFoot = [&](int32 Control, const FVector2D& WorldXY)
	{
		FTransform Transform = Hierarchy->GetGlobalTransformByIndex(Control);
		const double WorldZ = Centering.MeshTransform.TransformPosition(Transform.GetLocation()).Z;
		Transform.SetLocation(Centering.MeshTransform.InverseTransformPosition(FVector(WorldXY, WorldZ)));
		Hierarchy->SetGlobalTransform(Control, Transform);
	};
	PlaceFoot(Left, Centering.LeftFoot);
	PlaceFoot(Right, Centering.RightFoot);
	if (Centering.TrackingViewHeight.IsSet())
		ConstrainViewHeight(*Hierarchy, View->Z, Left, Right);
	Centering.bApplied = true;
	return true;
}

void UBodyControlRig::ConstrainViewHeight(URigHierarchy& Hierarchy, double ViewHeight, int32 LeftControl, int32 RightControl)
{
	const int32 PelvisIndex = Hierarchy.GetIndex(FRigElementKey(PelvisBone, ERigElementType::Bone));
	if (PelvisIndex == INDEX_NONE)
		return;

	const FTransform LeftTarget = Hierarchy.GetGlobalTransformByIndex(LeftControl);
	const FTransform RightTarget = Hierarchy.GetGlobalTransformByIndex(RightControl);
	const double Desired = *Centering.TrackingViewHeight + Centering.TerrainViewOffset - ViewHeight;
	const auto LimitForFoot = [&](FName FootBone, FName CalfBone, const FTransform& Target)
	{
		const FRigElementKey CalfKey(CalfBone, ERigElementType::Bone);
		const FRigElementKey ThighKey = Hierarchy.GetFirstParent(CalfKey);
		FTransform Thigh, Calf, Foot;
		if (!BodyRigSupport::TryReadBone(Hierarchy, ThighKey.Name, Thigh)
			|| !BodyRigSupport::TryReadBone(Hierarchy, CalfBone, Calf)
			|| !BodyRigSupport::TryReadBone(Hierarchy, FootBone, Foot))
			return Desired;

		const FTransform& ToWorld = Centering.MeshTransform;
		const FVector HipLocation = ToWorld.TransformPosition(Thigh.GetLocation());
		const FVector KneeLocation = ToWorld.TransformPosition(Calf.GetLocation());
		const FVector AnkleLocation = ToWorld.TransformPosition(Foot.GetLocation());
		const double Reach = FVector::Dist(HipLocation, KneeLocation) + FVector::Dist(KneeLocation, AnkleLocation);
		const FVector ToTarget = ToWorld.TransformPosition(Target.GetLocation()) - HipLocation;
		const double VerticalReach = FMath::Sqrt(FMath::Max(0., FMath::Square(Reach) - ToTarget.SizeSquared2D()));
		return FMath::Clamp(Desired, ToTarget.Z - VerticalReach, ToTarget.Z + VerticalReach);
	};
	double DeltaZ = Desired;
	if (Centering.bLeftPlanted)
		DeltaZ = LimitForFoot(LeftFootBone, LeftCalfBone, LeftTarget);
	if (Centering.bRightPlanted)
	{
		const double RightDelta = LimitForFoot(RightFootBone, RightCalfBone, RightTarget);
		// During double support, maintain the contact that permits the closest reachable head height.
		if (!Centering.bLeftPlanted || FMath::Abs(RightDelta - Desired) < FMath::Abs(DeltaZ - Desired))
			DeltaZ = RightDelta;
	}
	FTransform Pelvis = Hierarchy.GetGlobalTransformByIndex(PelvisIndex);
	Pelvis.AddToTranslation(Centering.MeshTransform.InverseTransformVector(FVector(0., 0., DeltaZ)));
	Hierarchy.SetGlobalTransform(PelvisIndex, Pelvis);
	Hierarchy.SetGlobalTransform(LeftControl, LeftTarget);
	Hierarchy.SetGlobalTransform(RightControl, RightTarget);
}

bool UBodyControlRig::Execute(const FName& InEventName)
{
	USkeletalMeshComponent* Mesh = BodyRigSupport::FindMesh(*this, OuterSceneComponent.Get());
	const UAnimInstance* AnimInstance = Mesh ? Mesh->GetAnimInstance() : nullptr;
	const AActor* Owner = Mesh ? Mesh->GetOwner() : nullptr;
	const auto* VRMesh = Cast<UVRBodyMeshComponent>(Mesh);
	const bool bMeshOwned = VRMesh && VRMesh->GetMeshBodyRig() == this;
	if (InEventName == FRigUnit_BeginExecution::EventName && VRMesh && VRMesh->UsesMeshBodyRig() && !bMeshOwned)
		return true;
	if (const UWorld* World = GetWorld())
		bIsInEditor = World->WorldType == EWorldType::EditorPreview;

	const auto* IKOwner = Cast<IHandsIKCompatible>(Owner);
	const bool bEnableSpineAndHead = !IKOwner || IKOwner->IsTrackedIKEnabled();
	TGuardValue<bool> SpineGuard(bUseSpineIK, bUseSpineIK && bEnableSpineAndHead);
	TGuardValue<bool> HeadGuard(bUseHeadIK, bUseHeadIK && bEnableSpineAndHead);

	const bool bBodySolve = InEventName == FRigUnit_BeginExecution::EventName && (AnimInstance || bMeshOwned);
	bRunLegsBeforeSpine = true;
	Centering = {};
	if (bBodySolve && Owner)
	{
		if (auto* Calculator = Owner->FindComponentByInterface<IBodyIKCalculator>())
		{
			if (bUseSpineIK)
				SpineRotation = Calculator->CalculateSpineIK(Mesh->GetComponentTransform());
			if (bUseLegsIK)
			{
				float BodyBalance = 0.f;
				if (bMeshOwned)
					Mesh->GetCurveValue(BodyBalanceCurveName, 0.f, BodyBalance);
				else
					BodyBalance = AnimInstance->GetCurveValue(BodyBalanceCurveName);
				FIKParams Params = PrepareLegsIKParams(*Mesh, BodyBalance);
				if (bUseCenteredLegSweeps)
					PrepareCenteredSweeps(Params, *Mesh, InEventName);
				const FLegsIKData Legs = Calculator->CalculateLegsIK(Params);
				Centering.TerrainViewOffset = Legs.TerrainViewOffset;
				Centering.bLeftPlanted = Legs.bLeftPlanted;
				Centering.bRightPlanted = Legs.bRightPlanted;
				SetLegTargets(Legs);
			}
		}
	}

	const bool bSolved = Super::Execute(InEventName);
	if (bBodySolve && bSolved)
	{
		LastSolveFrame = GFrameCounter;
		LastCenteredSolveFrame = Centering.bApplied ? GFrameCounter : MAX_uint64;
	}
	return bSolved;
}

void UBodyControlRig::PrepareCenteredSweeps(FIKParams& Params, const USkeletalMeshComponent& Mesh, const FName& InEventName)
{
	const auto* BodyMesh = Cast<UVRBodyMeshComponent>(&Mesh);
	URigHierarchy* Hierarchy = GetHierarchy();
	if (!BodyMesh || !Hierarchy || !BodyMesh->GetBodyCenteringInputs(Centering.Anchor, Centering.ViewBone, Centering.ViewSocket))
		return;

	Centering.MeshTransform = Params.MeshTransform;
	if (!GetCenteringViewLocation().IsSet())
		return;

	FTransform AnimatedRoot;
	if (!BodyRigSupport::TryReadBone(*Hierarchy, TEXT("root"), AnimatedRoot))
		return;

	// Run only the torso graph on the incoming pose. Restore it before applying the ground result.
	const FRigPose IncomingPose = Hierarchy->GetPose();
	const TGuardValue<FTransform> RootGuard(RootTransform, AnimatedRoot);
	const float FrameDeltaTime = GetDeltaTime();
	bRunLegsBeforeSpine = false;
	const bool bPrepared = Super::Execute(InEventName);
	SetDeltaTime(FrameDeltaTime);
	const auto PreparedView = GetCenteringViewLocation();
	Hierarchy->SetPose(IncomingPose);
	if (!bPrepared || !PreparedView.IsSet())
	{
		bRunLegsBeforeSpine = true;
		return;
	}

	const FVector Offset(Centering.Anchor - FVector2D(*PreparedView), 0.);
	Params.LeftFoot.FootWorldTransform.AddToTranslation(Offset);
	Params.RightFoot.FootWorldTransform.AddToTranslation(Offset);
	Centering.LeftFoot = FVector2D(Params.LeftFoot.FootWorldTransform.GetLocation());
	Centering.RightFoot = FVector2D(Params.RightFoot.FootWorldTransform.GetLocation());
	Centering.bHasFootTargets = true;
	if (BodyMesh->GetMeshBodyRig() == this)
	{
		Centering.TrackingViewHeight = BodyMesh->GetTrackingViewHeight(Params.SupportReferenceZ);
		Params.bConstrainViewHeight = Centering.TrackingViewHeight.IsSet();
	}
}

void UBodyControlRig::SetLegTargets(const FLegsIKData& Legs)
{
	LeftFootTransform = Legs.LeftFootTransform;
	RightFootTransform = Legs.RightFootTransform;
	LeftCalfTransform = Legs.LeftFootPole;
	RightCalfTransform = Legs.RightFootPole;
	RootTransform = Legs.RootTransform;
}

FIKParams UBodyControlRig::PrepareLegsIKParams(const USkeletalMeshComponent& Mesh, float BodyBalance) const
{
	FIKParams Params;
	Params.MeshTransform = Mesh.GetComponentTransform();
	Params.BodyBalance = BodyBalance;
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
