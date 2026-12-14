#pragma once

#include "CoreMinimal.h"
#include "Camera/CameraComponent.h"
#include "VRViewCameraComponent.generated.h"

class IXRCamera;
class FVRRotationViewExtension;
class UXRRecenterComponent;

// The capsule anchors XY. Body IK aligns the tracked eye height before hand physics.
UCLASS()
class VRSHOOTER_API UVRViewCameraComponent : public UCameraComponent
{
	GENERATED_BODY()

public:
	UVRViewCameraComponent();
	void SetFollowVRViewPoint(bool bEnabled) { bFollowVRViewPoint = bEnabled; }
	bool IsFollowingVRViewPoint() const { return bFollowVRViewPoint; }
	FVector2D GetHorizontalAnchor() const;
	void InvalidateBodyView() { BodyViewFrame = MAX_uint64; }
	TOptional<float> CaptureBodyTrackingHeight();
	void SetBodyViewHeight(double ViewHeight);
	FQuat GetViewHMDOrientation() const { return ViewHMDOrientation; }
	uint64 GetViewSpaceRevision() const { return ViewSpaceRevision; }
	uint64 GetViewBridgeRevision() const { return ViewBridgeRevision; }
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;
	virtual void GetCameraView(float DeltaTime, FMinimalViewInfo& DesiredView) override;

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void HandleXRCamera(float DeltaTime) override;
	void UpdateSocketView(bool bAlignTrackingOrigin);
	void ConfigureXRCamera(IXRCamera& XRCamera, float DeltaTime);
	void CaptureSpaceRevision();

private:
	friend struct FVRViewCameraTestAccess;
	bool HasCurrentBodySample(const UXRRecenterComponent& Recenter) const;
	FVector BodyTrackingPosition = FVector::ZeroVector;
	uint64 BodySampleFrame = MAX_uint64;
	uint64 BodySpaceRevision = 0;
	uint64 BodyBridgeRevision = 0;
	bool bFollowVRViewPoint = true;
	FQuat ViewHMDOrientation = FQuat::Identity;
	uint64 ViewSpaceRevision = 0;
	uint64 ViewBridgeRevision = 0;
	uint64 BodyViewFrame = MAX_uint64;
	double BodyViewHeight = 0.;
	TSharedPtr<FVRRotationViewExtension, ESPMode::ThreadSafe> RotationViewExtension;
};
