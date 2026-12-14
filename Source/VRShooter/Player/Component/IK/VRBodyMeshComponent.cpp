#include "Player/Component/IK/VRBodyMeshComponent.h"

#include "Animation/UE5Skeleton/ControlRig/BodyControlRig.h"
#include "Animation/UE5Skeleton/ControlRig/BodyRigSupport.h"
#include "Animation/UE5Skeleton/ControlRig/HandsControlRig.h"
#include "Components/CapsuleComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Player/Component/VRController/VRPoseReplicatorComponent.h"
#include "Player/Component/VRController/VRViewCameraComponent.h"
#include "Player/VRPlayer.h"

void UVRBodyMeshComponent::BeginPlay()
{
	Super::BeginPlay();
	if (UsesSplitBodyRig())
		SetHandsRigClass(HandsRigClass);
}

bool UVRBodyMeshComponent::UsesSplitBodyRig() const
{
	return HandsRigClass != nullptr;
}

bool UVRBodyMeshComponent::UsesMeshBodyRig() const
{
	return UsesSplitBodyRig() && BodyRigClass != nullptr;
}

void UVRBodyMeshComponent::SetHandsRigClass(TSubclassOf<UHandsControlRig> RigClass)
{
	HandsRigClass = RigClass;
	const ETickingGroup Group = UsesSplitBodyRig() ? TG_PrePhysics : TG_PostPhysics;
	SetTickGroup(Group);
	PrimaryComponentTick.EndTickGroup = Group;
	if (UsesSplitBodyRig())
		bEnableUpdateRateOptimizations = false;
}

void UVRBodyMeshComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	TGuardValue<bool> EvaluatingBodyPose(bEvaluatingBodyPose, UsesSplitBodyRig());
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	if (!UsesSplitBodyRig() || !IsRegistered())
		return;

	auto* Player = CastChecked<AVRPlayer>(GetOwner());
	if (PendingHandsFrame == GFrameCounter)
	{
		const bool bSolved = !UsesMeshBodyRig() || SolveBody(DeltaTime);

		const auto ViewLocation = GetBufferedViewLocation(Player->GetVRViewSocketName());
		TOptional<double> ViewHeight;
		if (bSolved && ViewLocation.IsSet() && FMath::IsFinite(ViewLocation->Z))
		{
			if (UsesMeshBodyRig() && Player->IsLocallyControlled())
				ViewHeight = MeshBodyRig->GetBoundedViewHeight();
			else
				ViewHeight = ViewLocation->Z;
		}
		auto* Camera = CastChecked<UVRViewCameraComponent>(Player->GetCamera());
		if (ViewHeight.IsSet())
			Camera->SetBodyViewHeight(*ViewHeight);
		else
			Camera->InvalidateBodyView();

#if WITH_DEV_AUTOMATION_TESTS
		BodyPoseFrame = ViewHeight.IsSet() ? GFrameCounter : MAX_uint64;
		const UBodyControlRig* Rig = BodyRig.Get();
		UncenteredBodyViewLocation = Rig && Rig->CenteredCurrentPose()
			? Rig->GetUncenteredViewLocation() : ViewLocation.Get(FVector::ZeroVector);
		HandTargetZ[0] = Player->GetHandPhysicsTargetZ(true);
		HandTargetZ[1] = Player->GetHandPhysicsTargetZ(false);
#endif
		if (UE_LOG_ACTIVE(LogVRHandFrames, VeryVerbose))
			UE_LOG(LogVRHandFrames, VeryVerbose, TEXT("Body f=%llu pawn=%u L=%.6f R=%.6f"),
				GFrameCounter, Player->GetUniqueID(), Player->GetHandPhysicsTargetZ(true), Player->GetHandPhysicsTargetZ(false));
	}
	if (Player->IsLocallyControlled())
		Player->GetVRPoseReplicator()->SendLocalPose();
}

void UVRBodyMeshComponent::RefreshBoneTransforms(FActorComponentTickFunction* TickFunction)
{
	// Complete the locomotion pose inside the PrePhysics tick so Chaos sees the aligned targets.
	Super::RefreshBoneTransforms(bEvaluatingBodyPose ? nullptr : TickFunction);
}

void UVRBodyMeshComponent::FinalizeBoneTransform()
{
	if (bEvaluatingBodyPose && bNeedToFlipSpaceBaseBuffers)
	{
		if (UsesMeshBodyRig())
		{
			PendingHandsFrame = GFrameCounter;
			return;
		}

		const UBodyControlRig* Rig = BodyRig.Get();
		if (!Rig || Rig->GetLastSolveFrame() != GFrameCounter)
			for (UControlRig* Candidate : UControlRig::FindControlRigs(this, UBodyControlRig::StaticClass()))
			{
				auto* CurrentBodyRig = CastChecked<UBodyControlRig>(Candidate);
				if (CurrentBodyRig->GetLastSolveFrame() == GFrameCounter)
				{
					BodyRig = CurrentBodyRig;
					Rig = CurrentBodyRig;
					break;
				}
			}
		if (Rig && Rig->GetLastSolveFrame() == GFrameCounter)
		{
			// Keep Unreal's pose, curve and attribute buffers together until Hands solves.
			PendingHandsFrame = GFrameCounter;
			return;
		}
	}
	Super::FinalizeBoneTransform();
}

int32 UVRBodyMeshComponent::ResolveViewSocket(FName ViewSocket, FTransform& SocketLocal) const
{
	SocketLocal = FTransform::Identity;
	int32 BoneIndex = INDEX_NONE;
	if (!GetSocketInfoByName(ViewSocket, SocketLocal, BoneIndex))
		BoneIndex = GetBoneIndex(ViewSocket);
	return BoneIndex;
}

bool UVRBodyMeshComponent::GetBodyCenteringInputs(FVector2D& Anchor, FName& ViewBone, FTransform& SocketLocal) const
{
	const auto* Player = CastChecked<AVRPlayer>(GetOwner());
	const auto* Camera = CastChecked<UVRViewCameraComponent>(Player->GetCamera());
	if (!bEvaluatingBodyPose || !Player->IsLocallyControlled() || !Camera->IsFollowingVRViewPoint())
		return false;

	const int32 BoneIndex = ResolveViewSocket(Player->GetVRViewSocketName(), SocketLocal);
	if (BoneIndex == INDEX_NONE)
		return false;
	ViewBone = GetBoneName(BoneIndex);
	Anchor = Camera->GetHorizontalAnchor();
	return !Anchor.ContainsNaN() && !ViewBone.IsNone();
}

TOptional<double> UVRBodyMeshComponent::CaptureTrackingViewHeight() const
{
	const auto* Player = CastChecked<AVRPlayer>(GetOwner());
	const auto Height = CastChecked<UVRViewCameraComponent>(Player->GetCamera())->CaptureBodyTrackingHeight();
	if (!Height.IsSet())
		return {};
	const double WorldZ = *Height * Player->GetVROrigin()->GetComponentScale().Z;
	return FMath::IsFinite(WorldZ) ? TOptional<double>(WorldZ) : TOptional<double>();
}

TOptional<FVector> UVRBodyMeshComponent::GetBufferedViewLocation(FName ViewSocket) const
{
	FTransform SocketLocal;
	const int32 BoneIndex = ResolveViewSocket(ViewSocket, SocketLocal);
	const auto& Pose = GetEditableComponentSpaceTransforms();
	if (!Pose.IsValidIndex(BoneIndex))
		return {};
	return (SocketLocal * Pose[BoneIndex] * GetComponentTransform()).GetLocation();
}

void UVRBodyMeshComponent::CenterBodyOnCamera()
{
	const auto* Player = CastChecked<AVRPlayer>(GetOwner());
	if (!Player->IsLocallyControlled())
		return;

	const auto* Camera = CastChecked<UVRViewCameraComponent>(Player->GetCamera());
	if (!Camera->IsFollowingVRViewPoint())
		return;
	const auto ViewLocation = GetBufferedViewLocation(Player->GetVRViewSocketName());
	if (!ViewLocation.IsSet() || ViewLocation->ContainsNaN())
		return;
	const FVector2D Offset = Camera->GetHorizontalAnchor() - FVector2D(*ViewLocation);
	if (Offset.IsNearlyZero())
		return;

	// Shift the staged pose in component space. Hands will solve against the original physics targets.
	const FVector ComponentOffset = GetComponentTransform().InverseTransformVector(FVector(Offset, 0.));
	for (FTransform& Bone : GetEditableComponentSpaceTransforms())
		Bone.AddToTranslation(ComponentOffset);
}

void UVRBodyMeshComponent::FinishSplitPose(float DeltaTime)
{
	if (PendingHandsFrame != GFrameCounter)
		return;
	PendingHandsFrame = MAX_uint64;
	if (!IsRegistered())
		return;
	if (!BodyRig.IsValid() || !BodyRig->CenteredCurrentPose())
		CenterBodyOnCamera();
#if WITH_DEV_AUTOMATION_TESTS
	const int32 SpineIndex = GetBoneIndex(TEXT("spine_05"));
	if (GetEditableComponentSpaceTransforms().IsValidIndex(SpineIndex))
		BodySpineTransform = GetEditableComponentSpaceTransforms()[SpineIndex];
#endif
	SolveHands(DeltaTime);
	Super::FinalizeBoneTransform();
	if (!IsRegistered())
		return;

	UpdateChildTransforms(EUpdateTransformFlags::OnlyUpdateIfUsingSocket);
	InvalidateCachedBounds();
	UpdateBounds();
	MarkRenderTransformDirty();
	MarkRenderDynamicDataDirty();
	RefreshFollowerComponents();
}

bool UVRBodyMeshComponent::SolveBody(float DeltaTime)
{
#if WITH_DEV_AUTOMATION_TESTS
	IncomingRootWorldZ.Reset();
	const auto Root = GetBufferedViewLocation(TEXT("root"));
	if (Root.IsSet())
		IncomingRootWorldZ = Root->Z;
#endif
	if (!BodyRigSupport::SolveMeshBody(*this, BodyRigClass, MeshBodyRig, BodyRigMesh,
		GetEditableComponentSpaceTransforms(), DeltaTime))
		return false;
	BodyRig = MeshBodyRig;
	return true;
}

void UVRBodyMeshComponent::SolveHands(float DeltaTime)
{
	USkeletalMesh* MeshAsset = GetSkeletalMeshAsset();
	if (!HandsRigClass || !MeshAsset)
		return;

	if (!HandsRig || HandsRig->GetClass() != HandsRigClass.Get() || HandsRigMesh.Get() != MeshAsset)
	{
		HandsRig = NewObject<UHandsControlRig>(this, HandsRigClass);
		HandsRigMesh = MeshAsset;
		BodyRigSupport::InitializePoseRig(*HandsRig, *this, *MeshAsset);
	}

	const FReferenceSkeleton& Skeleton = MeshAsset->GetRefSkeleton();
	BodyRigSupport::FFrameRigBones RigBones;
	auto& Pose = GetEditableComponentSpaceTransforms();
	BodyRigSupport::EvaluatePoseRig(*HandsRig, DeltaTime, Skeleton, Pose, RigBones);
	if (RigBones.IsEmpty() || HandsRig->GetLastSolveFrame() != GFrameCounter)
		return;

	const auto* Hierarchy = HandsRig->GetHierarchy();
	const int32 LeftShoulder = Skeleton.FindBoneIndex(TEXT("clavicle_l"));
	const int32 RightShoulder = Skeleton.FindBoneIndex(TEXT("clavicle_r"));
	for (int32 Bone = Pose.Num() - 1; Bone >= 0; --Bone)
		if (RigBones[Bone] != INDEX_NONE
			&& ((LeftShoulder != INDEX_NONE && (Bone == LeftShoulder || Skeleton.BoneIsChildOf(Bone, LeftShoulder)))
				|| (RightShoulder != INDEX_NONE && (Bone == RightShoulder || Skeleton.BoneIsChildOf(Bone, RightShoulder)))))
			Pose[Bone] = Hierarchy->GetGlobalTransform(RigBones[Bone]);
}
