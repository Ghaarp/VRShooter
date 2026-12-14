#include "Player/Component/VRController/VRViewCameraComponent.h"

#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/Engine.h"
#include "IXRCamera.h"
#include "IXRTrackingSystem.h"
#include "Player/VRPlayer.h"
#include "Player/Component/IK/VRBodyMeshComponent.h"
#include "Player/Component/VRController/VRRotationViewExtension.h"
#include "Player/Component/VRController/VRRotationTrace.h"
#include "HAL/IConsoleManager.h"
#include "Misc/App.h"
#include "Player/Component/VRController/XRRecenterComponent.h"
#include "Player/Component/VRController/VRPoseReplicatorComponent.h"

namespace
{
	double RotationCaptureEnd = 0.;
	FAutoConsoleCommand RotationCaptureCommand(TEXT("vr.TraceRotation"),
		TEXT("Capture five seconds of VR rotation diagnostics into the Bookmark trace channel. Pass a segment label."),
		FConsoleCommandWithArgsDelegate::CreateLambda([](const TArray<FString>& Args)
		{
			if (!SHOULD_TRACE_BOOKMARK())
			{
				UE_LOG(LogTemp, Warning, TEXT("Start Unreal Trace with the Bookmark channel before calling vr.TraceRotation."));
				return;
			}
			RotationCaptureEnd = FPlatformTime::Seconds() + 5.;
			TRACE_BOOKMARK(TEXT("VRRotation Segment label=%s frame=%llu"), Args.IsEmpty() ? TEXT("unlabeled") : *Args[0], GFrameCounter);
		}));
}

bool VRRotationTrace::IsCapturing()
{
	return RotationCaptureEnd > 0. && FPlatformTime::Seconds() < RotationCaptureEnd;
}

UVRViewCameraComponent::UVRViewCameraComponent()
{
	bLockToHmd = false;
	bUsePawnControlRotation = false;
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.TickGroup = TG_PostPhysics;
}

void UVRViewCameraComponent::BeginPlay()
{
	Super::BeginPlay();
	if (AVRPlayer* Player = Cast<AVRPlayer>(GetOwner()))
	{
		AddTickPrerequisiteComponent(Player->GetFullBodyMesh());
		AddTickPrerequisiteActor(Player);
	}
	RotationViewExtension = FSceneViewExtensions::NewExtension<FVRRotationViewExtension>(GetWorld(), this);
}

FVector2D UVRViewCameraComponent::GetHorizontalAnchor() const
{
	const auto* Player = CastChecked<AVRPlayer>(GetOwner());
	const auto* Pose = Player->GetVRPoseReplicator();
	if (Player->GetVRBodyMesh()->UsesSplitBodyRig() && Pose->HasRemotePose())
		return FVector2D(Pose->GetPresentationCapsuleTransform().GetLocation());
	return FVector2D(Player->GetCapsuleComponent()->GetComponentLocation());
}

TOptional<float> UVRViewCameraComponent::CaptureBodyTrackingHeight()
{
	const auto* Player = CastChecked<AVRPlayer>(GetOwner());
	const auto* Recenter = Player->GetXRRecenterComponent();
	InvalidateBodyView();
	BodySampleFrame = MAX_uint64;
	FTransform Tracking;
	if (!Player->SampleHMDTransform(Tracking) || !Recenter->IsHMDPositionTracked())
		return {};
	BodyTrackingPosition = Tracking.GetLocation();
	BodySpaceRevision = Recenter->GetRenderState()->Revision.Load();
	BodyBridgeRevision = Recenter->GetBridgeRevision();
	BodySampleFrame = GFrameCounter;
	return Recenter->GetTrackingHeight(Tracking);
}

bool UVRViewCameraComponent::HasCurrentBodySample(const UXRRecenterComponent& Recenter) const
{
	return BodySampleFrame == GFrameCounter && Recenter.IsTrackingSpaceCurrent(BodySpaceRevision, BodyBridgeRevision)
		&& Recenter.IsHMDPositionTracked();
}

void UVRViewCameraComponent::SetBodyViewHeight(double ViewHeight)
{
	if (!bFollowVRViewPoint)
		return;
	const auto* Player = CastChecked<AVRPlayer>(GetOwner());
	if (Player->IsLocallyControlled())
	{
		FTransform Tracking;
		const bool bMeshBody = Player->GetVRBodyMesh()->UsesMeshBodyRig();
		const auto* Recenter = Player->GetXRRecenterComponent();
		if (bMeshBody && !HasCurrentBodySample(*Recenter))
		{
			InvalidateBodyView();
			return;
		}
		USceneComponent* Origin = Player->GetVROrigin();
		if (bMeshBody || Player->SampleHMDTransform(Tracking))
		{
			const FVector Position = bMeshBody ? BodyTrackingPosition : Tracking.GetLocation();
			const double Offset = ViewHeight - Origin->GetComponentTransform().TransformPosition(Position).Z;
			if (!FMath::IsNearlyZero(Offset))
				Origin->AddWorldOffset(FVector(0., 0., Offset));
			if (bMeshBody)
				ViewHeight = Origin->GetComponentTransform().TransformPosition(Position).Z;
		}
	}
	BodyViewFrame = GFrameCounter;
	BodyViewHeight = ViewHeight;
}

void UVRViewCameraComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	RotationViewExtension.Reset();
	Super::EndPlay(EndPlayReason);
}

void UVRViewCameraComponent::UpdateSocketView(bool bAlignTrackingOrigin)
{
	AVRPlayer* Player = Cast<AVRPlayer>(GetOwner());
	if (!bFollowVRViewPoint || !Player)
		return;

	// Enforce this at runtime as existing Blueprints can serialize the old camera defaults.
	bLockToHmd = false;
	bUsePawnControlRotation = false;
	const bool bSplitBodyRig = Player->GetVRBodyMesh()->UsesSplitBodyRig();
	const FVRControllableSocketTransform ViewPoint = Player->GetVRViewPoint();

	FTransform Tracking;
	USceneComponent* Origin = Player->GetVROrigin();
	if (Origin && (Player->IsLocallyControlled() || Player->GetVRPoseReplicator()->HasRemotePose()))
	{
		Player->GetVRPoseReplicator()->PrepareForAnimation();
		const bool bTracked = Player->SampleHMDTransform(Tracking);
		ViewHMDOrientation = Tracking.GetRotation();
		if (Player->IsLocallyControlled())
		{
			if (BodyViewFrame == GFrameCounter && Player->GetVRBodyMesh()->UsesMeshBodyRig())
			{
				const auto* Recenter = Player->GetXRRecenterComponent();
				if (!bTracked || !HasCurrentBodySample(*Recenter))
					InvalidateBodyView();
			}
			if (bAlignTrackingOrigin && !bSplitBodyRig && bTracked && ViewPoint.bIsSocketFound)
			{
				const double HeightOffset = ViewPoint.SocketTransform.GetLocation().Z
					- Origin->GetComponentTransform().TransformPosition(Tracking.GetLocation()).Z;
				if (!FMath::IsNearlyZero(HeightOffset))
					Origin->AddWorldOffset(FVector(0., 0., HeightOffset));
			}
			CaptureSpaceRevision();
		}
		SetWorldRotation(Origin->GetComponentTransform().TransformRotation(ViewHMDOrientation));
	}
	// Sampling may compensate our parent origin. Anchor the view afterward.
	double ViewHeight = ViewPoint.bIsSocketFound ? ViewPoint.SocketTransform.GetLocation().Z : GetComponentLocation().Z;
	if (bSplitBodyRig && BodyViewFrame == GFrameCounter)
		ViewHeight = BodyViewHeight;
	if (Player->IsLocallyControlled() && Player->GetVRBodyMesh()->UsesMeshBodyRig())
		ViewHeight = FMath::Min(ViewHeight, Player->GetViewCeilingZ());
	SetWorldLocation(FVector(GetHorizontalAnchor(), ViewHeight));
}

void UVRViewCameraComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	// The legacy rig publishes its view socket after physics.
	UpdateSocketView(true);
	if (UE_LOG_ACTIVE(LogVRHandFrames, VeryVerbose))
		if (const AVRPlayer* Player = Cast<AVRPlayer>(GetOwner()))
			Player->TracePublishedHandHeights();
}

void UVRViewCameraComponent::GetCameraView(float DeltaTime, FMinimalViewInfo& DesiredView)
{
	// Refresh after animation and network smoothing, immediately before building the POV.
	UpdateSocketView(false);
	Super::GetCameraView(DeltaTime, DesiredView);
	if (VRRotationTrace::IsCapturing())
		if (auto* Player = Cast<AVRPlayer>(GetOwner()); Player && Player->IsLocallyControlled())
		{
			const auto Socket = Player->GetVRViewPoint();
			TRACE_BOOKMARK(TEXT("VRRotation Camera frame=%llu dt=%.6f camera=%s base=%s position=%s socketZ=%.4f socketValid=%d"),
				GFrameCounter, FApp::GetDeltaTime(), *DesiredView.Rotation.Quaternion().ToString(), *ViewHMDOrientation.ToString(),
				*DesiredView.Location.ToString(), Socket.SocketTransform.GetLocation().Z, int32(Socket.bIsSocketFound));
		}
}

void UVRViewCameraComponent::ConfigureXRCamera(IXRCamera& XRCamera, float DeltaTime)
{
	const AVRPlayer* Player = Cast<AVRPlayer>(GetOwner());
	if (!Player || !Player->IsLocallyControlled() || !Player->GetVROrigin())
		return;

	// Stereo must only add the eye offsets, never the raw HMD position again.
	XRCamera.UseImplicitHMDPosition(true);
	// Engine late update applies both translation and rotation. Its translation would
	// bypass capsule collision. FVRRotationViewExtension supplies rotation-only late update.
	XRCamera.SetupLateUpdate(Player->GetVROrigin()->GetComponentTransform(), this, true);
	if (Player->GetXRRecenterComponent()->IsWaitingForTracking())
		return;
	FQuat Orientation = FQuat::Identity;
	FVector IgnoredPosition = FVector::ZeroVector;
	if (XRCamera.UpdatePlayerCamera(Orientation, IgnoredPosition, DeltaTime) && Orientation.IsNormalized())
	{
		ViewHMDOrientation = Orientation;
		CaptureSpaceRevision();
		SetWorldRotation(Player->GetVROrigin()->GetComponentTransform().TransformRotation(ViewHMDOrientation));
	}
	XRCamera.OverrideFOV(FieldOfView);
}

void UVRViewCameraComponent::HandleXRCamera(float DeltaTime)
{
	if (!bFollowVRViewPoint)
	{
		Super::HandleXRCamera(DeltaTime);
		return;
	}
	if (GEngine && GEngine->XRSystem.IsValid())
		if (const auto XRCamera = GEngine->XRSystem->GetXRCamera())
			ConfigureXRCamera(*XRCamera, DeltaTime);
}

void UVRViewCameraComponent::CaptureSpaceRevision()
{
	if (const AVRPlayer* Player = Cast<AVRPlayer>(GetOwner()))
	{
		const UXRRecenterComponent* Recenter = Player->GetXRRecenterComponent();
		ViewSpaceRevision = Recenter->GetRenderState()->Revision.Load();
		ViewBridgeRevision = Recenter->GetBridgeRevision();
	}
}
