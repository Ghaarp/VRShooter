#include "Animation/UE5Skeleton/ControlRig/BodyControlRig.h"
#include "Animation/UE5Skeleton/Locomotion/LocomotionAnimation.h"
#include "Animation/UE5Skeleton/Locomotion/FootSupportBalance.h"

#include "Animation/AnimInstance.h"
#include "Animation/UE5Skeleton/ControlRig/BodyRigSupport.h"
#include "Animation/UE5Skeleton/ControlRig/Interface/BodyIKCalculator.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/World.h"
#include "Player/Component/IK/FlatBodyMeshComponent.h"
#include "Player/Component/IK/Interface/HandsIKCompatible.h"
#include "Player/Component/IK/VRBodyMeshComponent.h"
#include "Player/VRPlayer.h"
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

FRigUnit_LimitGroundedLegEffector_Execute()
{
	LimitedEffector = Effector;
	const auto* BodyRig = Cast<UBodyControlRig>(ExecuteContext.ControlRig);
	const URigHierarchy* Hierarchy = ExecuteContext.Hierarchy;
	if (!BodyRig || !Hierarchy || !BodyRig->GroundedReachFraction.IsSet())
		return;

	const int32 HipIndex = Hierarchy->GetIndex(Thigh);
	const int32 KneeIndex = Hierarchy->GetIndex(Calf);
	const int32 AnkleIndex = Hierarchy->GetIndex(Foot);
	if (HipIndex == INDEX_NONE || KneeIndex == INDEX_NONE || AnkleIndex == INDEX_NONE)
		return;

	const FTransform Hip = Hierarchy->GetGlobalTransformByIndex(HipIndex);
	const FTransform InitialHip = Hierarchy->GetGlobalTransformByIndex(HipIndex, true);
	const FTransform InitialKnee = Hierarchy->GetGlobalTransformByIndex(KneeIndex, true);
	const FTransform InitialAnkle = Hierarchy->GetGlobalTransformByIndex(AnkleIndex, true);

	// Match Basic IK's inferred lengths. It seeds both joint transforms with the current thigh scale.
	const auto Length = [&Hip](const FTransform& Start, const FTransform& End)
	{
		const FVector Ratio = Start.GetScale3D().SizeSquared() > SMALL_NUMBER
			? Hip.GetScale3D() / Start.GetScale3D() : FVector::OneVector;
		return ((End.GetLocation() - Start.GetLocation()) * Ratio).Size();
	};
	const double Maximum = (Length(InitialHip, InitialKnee) + Length(InitialKnee, InitialAnkle))
		* *BodyRig->GroundedReachFraction;
	LimitedEffector = BodyRigSupport::LimitEffectorReach(Effector, Hip.GetLocation(), Maximum);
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
	if (Centering.EyeHeightAboveSupport.IsSet() && Centering.SupportZ.IsSet())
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
	const double TargetZ = *Centering.SupportZ + *Centering.EyeHeightAboveSupport;
	if (!FMath::IsFinite(TargetZ))
		return;
	Centering.BoundedViewHeight = TargetZ;
	const double DeltaZ = TargetZ - ViewHeight;

	FTransform Pelvis = Hierarchy.GetGlobalTransformByIndex(PelvisIndex);
	// Consume the available leg travel first. Move the torso alone for the remainder.
	const double Travel = Centering.PelvisTravel.IsSet()
		? Centering.PelvisTravel->Constrain(DeltaZ) : DeltaZ;
	Pelvis.AddToTranslation(Centering.MeshTransform.InverseTransformVector(FVector::UpVector * Travel));
	Hierarchy.SetGlobalTransform(PelvisIndex, Pelvis);
	if (!FMath::IsNearlyEqual(Travel, DeltaZ))
	{
		int32 Torso = Hierarchy.GetIndex(FRigElementKey(Centering.ViewBone, ERigElementType::Bone));
		while (Torso != INDEX_NONE && Hierarchy.GetFirstParent(Torso) != PelvisIndex)
			Torso = Hierarchy.GetFirstParent(Torso);
		if (Torso != INDEX_NONE)
		{
			FTransform Transform = Hierarchy.GetGlobalTransformByIndex(Torso);
			Transform.AddToTranslation(Centering.MeshTransform.InverseTransformVector(FVector::UpVector * (DeltaZ - Travel)));
			Hierarchy.SetGlobalTransform(Torso, Transform);
		}
	}
	Hierarchy.SetGlobalTransform(LeftControl, LeftTarget);
	Hierarchy.SetGlobalTransform(RightControl, RightTarget);
}

void UBodyControlRig::Initialize(bool bInitRigUnits)
{
	bResetLegInterpolation = true;
	LegReferences[0] = {};
	LegReferences[1] = {};
	Super::Initialize(bInitRigUnits);
}

bool UBodyControlRig::Execute(const FName& InEventName)
{
	USkeletalMeshComponent* Mesh = BodyRigSupport::FindMesh(*this, OuterSceneComponent.Get());
	const UAnimInstance* AnimInstance = Mesh ? Mesh->GetAnimInstance() : nullptr;
	const AActor* Owner = Mesh ? Mesh->GetOwner() : nullptr;
	const auto* VRMesh = Cast<UVRBodyMeshComponent>(Mesh);
	const auto* FlatMesh = Cast<UFlatBodyMeshComponent>(Mesh);
	const bool bMeshOwned = (VRMesh && VRMesh->GetMeshBodyRig() == this) || (FlatMesh && FlatMesh->GetMeshBodyRig() == this);
	const bool bMeshRunsBody = (VRMesh && VRMesh->UsesMeshBodyRig()) || (FlatMesh && FlatMesh->UsesMeshBodyRig());
	if (InEventName == FRigUnit_BeginExecution::EventName && bMeshRunsBody && !bMeshOwned)
		return true;
	if (const UWorld* World = GetWorld())
		bIsInEditor = World->WorldType == EWorldType::EditorPreview;

	const auto* IKOwner = Cast<IHandsIKCompatible>(Owner);
	const bool bEnableSpineAndHead = !IKOwner || IKOwner->IsTrackedIKEnabled();
	TGuardValue<bool> SpineGuard(bUseSpineIK, bUseSpineIK && bEnableSpineAndHead);
	TGuardValue<bool> HeadGuard(bUseHeadIK, bUseHeadIK && bEnableSpineAndHead);

	const bool bBodySolve = InEventName == FRigUnit_BeginExecution::EventName && (AnimInstance || bMeshOwned);
	TGuardValue<bool> LegsGuard(bUseLegsIK, bUseLegsIK && bBodySolve && IsInGameThread());
	bRunLegsBeforeSpine = true;
	Centering = {};
	GroundedReachFraction.Reset();
	if (bBodySolve && Owner)
	{
		if (auto* Calculator = Owner->FindComponentByInterface<IBodyIKCalculator>())
		{
			if (bUseSpineIK)
				SpineRotation = Calculator->CalculateSpineIK(Mesh->GetComponentTransform());
			if (bUseLegsIK)
			{
				const float BodyBalance = FootSupport::ReadBalance([&](FName Name, float& Value)
				{
					return bMeshOwned ? Mesh->GetCurveValue(Name, 0.f, Value) : AnimInstance->GetCurveValue(Name, Value);
				}, BodyBalanceCurveName);
				FIKParams Params = PrepareLegsIKParams(*Mesh, BodyBalance);
				if (const auto* Locomotion = Cast<ULocomotionAnimation>(AnimInstance))
					Params.Stride = Locomotion->GetStride();
				Params.bResetLegInterpolation = bResetLegInterpolation;
				bResetLegInterpolation = false;
				if (bUseCenteredLegSweeps)
					PrepareCenteredSweeps(Params, *Mesh, InEventName);
				const FLegsIKData Legs = Calculator->CalculateLegsIK(Params);
				Centering.SupportZ = Legs.ViewSupportZ;
				Centering.PelvisTravel = Legs.PelvisTravel;
				GroundedReachFraction = Legs.GroundedReachFraction;
				SetLegTargets(Legs);
			}
			else
				bResetLegInterpolation = true;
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
	if (Params.LeftFoot.Geometry.IsSet())
		Params.LeftFoot.Geometry->Hip += Offset;
	if (Params.RightFoot.Geometry.IsSet())
		Params.RightFoot.Geometry->Hip += Offset;
	Centering.LeftFoot = FVector2D(Params.LeftFoot.FootWorldTransform.GetLocation());
	Centering.RightFoot = FVector2D(Params.RightFoot.FootWorldTransform.GetLocation());
	Centering.bHasFootTargets = true;
	if (BodyMesh->GetMeshBodyRig() == this)
	{
		const auto TrackedHeight = BodyMesh->CaptureTrackingViewHeight();
		const double StandingHeight = CastChecked<AVRPlayer>(Mesh.GetOwner())->GetStandingEyeHeight();
		if (TrackedHeight.IsSet() && FMath::IsFinite(StandingHeight) && StandingHeight > UE_SMALL_NUMBER)
			Centering.EyeHeightAboveSupport = FMath::Min(*TrackedHeight, StandingHeight);
		Params.bUseFlatBodyPolicy = true;
		bRunLegsBeforeSpine = true;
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

FIKParams UBodyControlRig::PrepareLegsIKParams(const USkeletalMeshComponent& Mesh, float BodyBalance)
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

	BodyRigSupport::ReadLeg(*Hierarchy, Mesh, Params.MeshTransform, LeftFootBone, LeftCalfBone, LeftSoleBone, LegReferences[0], Params.LeftFoot);
	BodyRigSupport::ReadLeg(*Hierarchy, Mesh, Params.MeshTransform, RightFootBone, RightCalfBone, RightSoleBone, LegReferences[1], Params.RightFoot);
	FTransform Root;
	if (BodyRigSupport::TryReadBone(*Hierarchy, TEXT("root"), Root))
		Params.AnimatedRootZ = Params.MeshTransform.TransformPosition(Root.GetLocation()).Z;
	ReadBone(PelvisBone, Params.PelvisLocal, Params.PelvisWorld);
	return Params;
}

TArray<FRigVMExternalVariable> UBodyControlRig::GetExternalVariablesImpl(bool bFallbackToBlueprint) const
{
	auto Variables = Super::GetExternalVariablesImpl(bFallbackToBlueprint);
	BodyRigSupport::AppendNativeVariables(*this, *StaticClass(), Variables);
	return Variables;
}
