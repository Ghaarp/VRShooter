// Fill out your copyright notice in the Description page of Project Settings.


#include "Animation/UE5Skeleton/ControlRig/FullBodyControlRig.h"
#include "Animation/UE5Skeleton/ControlRig/BodyRigSupport.h"
#include "Animation/UE5Skeleton/ControlRig/Interface/BodyIKCalculator.h"
#include "Animation/UE5Skeleton/ControlRig/Interface/HandsIKCalculator.h"
#include "Animation/UE5Skeleton/Locomotion/LocomotionAnimation.h"
#include "Animation/UE5Skeleton/Locomotion/FootSupportBalance.h"
#include "Engine/World.h"
#include "Components/SkeletalMeshComponent.h"
#include "Player/Component/IK/Interface/HandsIKCompatible.h"
#include "Player/VRPlayer.h"
#include "Player/Component/IK/FlatBodyMeshComponent.h"
#include "Player/Component/IK/VRBodyMeshComponent.h"
#include "Units/Execution/RigUnit_BeginExecution.h"
#include "ControlRigObjectBinding.h"

bool UFullBodyControlRig::Execute(const FName& InEventName)
{
	SetDefaultValues();
	const IHandsIKCompatible* IKOwner = ParentSkeletalMeshComponent
		? Cast<IHandsIKCompatible>(ParentSkeletalMeshComponent->GetOwner()) : nullptr;
	const bool bEnableTrackedIK = !IKOwner || IKOwner->IsTrackedIKEnabled();
	// Gate the authored rig branches as well as the native calculator. Restore the
	// incoming settings after evaluation so preview/owner changes cannot latch them off.
	TGuardValue<bool> HandsGuard(bUseHandsIK, bUseHandsIK && bEnableTrackedIK);
	TGuardValue<bool> ClavicleGuard(bUseClavicleIK, bUseClavicleIK && bEnableTrackedIK);
	TGuardValue<bool> SpineGuard(bUseSpineIK, bUseSpineIK && bEnableTrackedIK);
	TGuardValue<bool> HeadGuard(bUseHeadIK, bUseHeadIK && bEnableTrackedIK);

	const auto* Flat = Cast<UFlatBodyMeshComponent>(ParentSkeletalMeshComponent);
	const auto* VR = Cast<UVRBodyMeshComponent>(ParentSkeletalMeshComponent);
	const bool bMeshOwnsBody = (Flat && Flat->UsesMeshBodyRig()) || (VR && VR->UsesMeshBodyRig());
	TGuardValue<bool> LegsGuard(bUseLegsIK, bUseLegsIK
		&& !bMeshOwnsBody
		&& InEventName == FRigUnit_BeginExecution::EventName
		&& IsInGameThread());
	if (ParentSkeletalMeshComponent && AnimInstance)
	{
		FIKParams IKParams = PrepareIKParams();
		if (bUseLegsIK)
			CalculateLegsIK(IKParams);
		if (bEnableTrackedIK)
			CalculateHandsAndSpineIK(IKParams);
	}

	TraceArmTargets(InEventName);

	return Super::Execute(InEventName);
}

void UFullBodyControlRig::SetDefaultValues()
{
	// Preview compilation can replace the mesh's anim instance while retaining this rig.
	// Resolve dependencies for every execution instead of retaining the old instance.
	ParentSkeletalMeshComponent = nullptr;
	AnimInstance = nullptr;
	BodyCalculator = nullptr;
	HandsCalculator = nullptr;

	USceneComponent* Component = OuterSceneComponent.Get();
	if (!Component)
		Component = GetTypedOuter<USkeletalMeshComponent>();
	if (!Component && GetObjectBinding().IsValid())
		Component = Cast<USceneComponent>(GetObjectBinding()->GetBoundObject());
	if (!Component)
		return;

	UWorld* World = GetWorld();
	if (World)
		bIsInEditor = World->WorldType == EWorldType::EditorPreview;

	ParentSkeletalMeshComponent = Cast<USkeletalMeshComponent>(Component);
	if (!ParentSkeletalMeshComponent)
		return;

	AnimInstance = ParentSkeletalMeshComponent->GetAnimInstance();
	AActor* OwnerActor = Component->GetOwner();
	if (!OwnerActor)
		return;

	IBodyIKCalculator* ObjBodyCalculator = OwnerActor->FindComponentByInterface<IBodyIKCalculator>();
	if (ObjBodyCalculator)
	{
		BodyCalculator.SetObject(Cast<UObject>(ObjBodyCalculator));
		BodyCalculator.SetInterface(ObjBodyCalculator);
	}

	IHandsIKCalculator* ObjHandsCalculator = OwnerActor->FindComponentByInterface<IHandsIKCalculator>();
	if (ObjHandsCalculator)
	{
		HandsCalculator.SetObject(Cast<UObject>(ObjHandsCalculator));
		HandsCalculator.SetInterface(ObjHandsCalculator);
	}
}

void UFullBodyControlRig::CalculateLegsIK(FIKParams IKParams)
{
	if (!(bUseLegsIK && BodyCalculator.GetInterface()))
		return;

	FLegsIKData Result = BodyCalculator->CalculateLegsIK(IKParams);

	LeftFootTransform = Result.LeftFootTransform;
	RightFootTransform = Result.RightFootTransform;
	LeftCalfTransform = Result.LeftFootPole;
	RightCalfTransform = Result.RightFootPole;
	RootTransform = Result.RootTransform;
}

void UFullBodyControlRig::CalculateHandsAndSpineIK(FIKParams IKParams)
{
	if (!HandsCalculator.GetInterface())
		return;

	const FHandsAndSpineIKData HandsAndSpine = HandsCalculator->CalculateHandsAndSpineIK(IKParams);
	SetArmTargets(HandsAndSpine);
	SpineRotation = HandsAndSpine.SpineRotation;
}

void UFullBodyControlRig::SetArmTargets(const FHandsIKData& Arms)
{
	LeftHandTransform = Arms.LeftHandTransform;
	RightHandTransform = Arms.RightHandTransform;
	LeftClavicleRotation = Arms.LeftClavicleRotation;
	RightClavicleRotation = Arms.RightClavicleRotation;
}

void UFullBodyControlRig::TraceArmTargets(const FName& EventName) const
{
	if (UE_LOG_ACTIVE(LogVRHandFrames, VeryVerbose)
		&& EventName == FRigUnit_BeginExecution::EventName
		&& bUseHandsIK
		&& HandsCalculator.GetInterface())
	{
		const FTransform& Mesh = ParentSkeletalMeshComponent->GetComponentTransform();
		UE_LOG(LogVRHandFrames, VeryVerbose, TEXT("Solve f=%llu pawn=%u L=%.6f R=%.6f"),
			GFrameCounter, ParentSkeletalMeshComponent->GetOwner()->GetUniqueID(),
			Mesh.TransformPosition(LeftHandTransform.GetLocation()).Z, Mesh.TransformPosition(RightHandTransform.GetLocation()).Z);
	}
}

TArray<FRigVMExternalVariable> UFullBodyControlRig::GetExternalVariablesImpl(bool bFallbackToBlueprint) const
{
	TArray<FRigVMExternalVariable> ExternalVariables;

	for (TFieldIterator<FProperty> PropertyIt(GetClass()); PropertyIt; ++PropertyIt)
	{
		FProperty* Property = *PropertyIt;
		if (Property->IsNative() && !Property->HasMetaData(TEXT("ExposeToBP")))
		{
			continue;
		}

		FRigVMExternalVariable ExternalVariable = FRigVMExternalVariable::Make(Property, (UObject*)this);
		if (!ExternalVariable.IsValid())
		{
			UE_LOG(LogRigVM, Warning, TEXT("%s: Property '%s' of type '%s' is not supported."), *GetClass()->GetName(), *Property->GetName(), *Property->GetCPPType());
			continue;
		}

		ExternalVariables.Add(ExternalVariable);
	}

	return ExternalVariables;
}

void UFullBodyControlRig::Initialize(bool bInitRigUnits)
{
	LegReferences[0] = {};
	LegReferences[1] = {};
	Super::Initialize(bInitRigUnits);
}

FIKParams UFullBodyControlRig::PrepareIKParams()
{
	FIKParams Params;

	if (!ParentSkeletalMeshComponent || !AnimInstance)
		return Params;

	Params.MeshTransform = ParentSkeletalMeshComponent->GetComponentTransform();

	const URigHierarchy* Hierarchy = GetHierarchy();
	if (!Hierarchy)
		return Params;

	const auto ReadBone = [Hierarchy, &Params](
		FName BoneName, FTransform& ComponentSpace, FTransform* WorldSpace = nullptr)
	{
		const FRigElementKey Key(BoneName, ERigElementType::Bone);
		const int32 BoneIndex = Hierarchy->GetIndex(Key, /*bFollowRedirector=*/false);
		if (BoneIndex == INDEX_NONE || Hierarchy->GetKey(BoneIndex) != Key)
			return;

		ComponentSpace = Hierarchy->GetGlobalTransformByIndex(BoneIndex);
		if (WorldSpace)
			*WorldSpace = ComponentSpace * Params.MeshTransform;
	};

	if (bUseLegsIK)
	{
		Params.BodyBalance = FootSupport::ReadBalance([this](FName Name, float& Value)
		{
			return AnimInstance->GetCurveValue(Name, Value);
		}, BodyBalanceCurveName);
		if (const auto* Locomotion = Cast<ULocomotionAnimation>(AnimInstance))
			Params.Stride = Locomotion->GetStride();
		// Initialization clears the leg references. Only the next owning forward pass consumes the reset.
		Params.bResetLegInterpolation = LegReferences[0].Hierarchy != Hierarchy
			|| LegReferences[0].MeshAsset != ParentSkeletalMeshComponent->GetSkeletalMeshAsset();
		BodyRigSupport::ReadLeg(*Hierarchy, *ParentSkeletalMeshComponent, Params.MeshTransform, LeftFootBone, LeftCalfBone,
			LeftSoleBone, LegReferences[0], Params.LeftFoot);
		BodyRigSupport::ReadLeg(*Hierarchy, *ParentSkeletalMeshComponent, Params.MeshTransform, RightFootBone, RightCalfBone,
			RightSoleBone, LegReferences[1], Params.RightFoot);
		FTransform Root;
		if (BodyRigSupport::TryReadBone(*Hierarchy, TEXT("root"), Root))
			Params.AnimatedRootZ = Params.MeshTransform.TransformPosition(Root.GetLocation()).Z;
	}
	ReadBone(PelvisBone, Params.PelvisLocal, &Params.PelvisWorld);
	ReadBone(LeftUpperArm, Params.LeftClavicleTransform);
	ReadBone(RightUpperArm, Params.RightClavicleTransform);

	return Params;
}
