#include "Player/Component/VRController/VRViewCameraComponent.h"

#include "Components/SkeletalMeshComponent.h"
#include "Engine/Engine.h"
#include "IXRCamera.h"
#include "IXRTrackingSystem.h"
#include "Player/VRPlayer.h"
#include "Player/Component/VRController/VRRotationViewExtension.h"
#include "Player/Component/VRController/XRRecenterComponent.h"
#include "Player/Component/VRController/VRPoseReplicatorComponent.h"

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
	if (const AVRPlayer* Player = Cast<AVRPlayer>(GetOwner()))
		AddTickPrerequisiteComponent(Player->GetFullBodyMesh());
	RotationViewExtension = FSceneViewExtensions::NewExtension<FVRRotationViewExtension>(GetWorld(), this);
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
			if (bAlignTrackingOrigin && bTracked && ViewPoint.bIsSocketFound)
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
	FVector ViewLocation = Player->GetActorLocation();
	ViewLocation.Z = ViewPoint.bIsSocketFound ? ViewPoint.SocketTransform.GetLocation().Z : GetComponentLocation().Z;
	SetWorldLocation(ViewLocation);
}

void UVRViewCameraComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	// Align once per frame, after the skeletal mesh tick publishes the IK pose.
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
