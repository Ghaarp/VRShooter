#include "Player/Component/VRController/VRRotationViewExtension.h"
#include "Player/Component/VRController/VRRotationTrace.h"

#include "Engine/Engine.h"
#include "IXRTrackingSystem.h"
#include "IOpenXRHMD.h"
#include "Player/Component/VRController/VRViewCameraComponent.h"
#include "Player/VRPlayer.h"
#include "Player/Component/VRController/XRRecenterComponent.h"
#include "SceneView.h"
#include "StereoRendering.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#endif

namespace
{
struct FVRFamilyPose final : ISceneViewFamilyExtentionData
{
	static constexpr const TCHAR* GSubclassIdentifier = TEXT("VRShooter.VRFamilyPose");
	const TCHAR* GetSubclassIdentifier() const override { return GSubclassIdentifier; }

	const FVRRotationViewExtension* Extension = nullptr;
	TSharedPtr<IXRTrackingSystem, ESPMode::ThreadSafe> Tracking;
	TSharedPtr<FXRRecenterRenderState, ESPMode::ThreadSafe> Recenter;
	TArray<int32, TInlineAllocator<2>> Eyes;
	FQuat BaseOrientation = FQuat::Identity;
	FQuat BaseWorldOrientation = FQuat::Identity;
	FVector WorldCenter = FVector::ZeroVector;
	FVector TrackingCenter = FVector::ZeroVector;
	uint64 Frame = 0;
	uint64 SpaceRevision = 0;
	uint64 BridgeRevision = 0;
	uint32 ViewActorId = 0;
	bool bTraceRotation = false;

	// Written once during the render-family callback, then read by each eye.
	FQuat SubmittedOrientation = FQuat::Identity;
	const TCHAR* Outcome = nullptr;

	bool Matches(const FSceneView& View) const
	{
		return !View.bIsSceneCapture && !View.bIsPlanarReflection
			&& View.ViewActor.ActorUniqueId == ViewActorId && Eyes.Contains(View.StereoViewIndex)
			&& IStereoRendering::IsStereoEyeView(View);
	}

	void Resolve(FQuat Latest, const TCHAR* RejectedReason)
	{
		SubmittedOrientation = RejectedReason ? BaseOrientation : Latest;
		Outcome = RejectedReason ? RejectedReason : TEXT("applied");
	}

	FQuat GetWorldOrientation() const
	{
		return FVRRotationViewExtension::LateRotation(BaseWorldOrientation, BaseOrientation, SubmittedOrientation);
	}
};
}

FVRRotationViewExtension::FVRRotationViewExtension(const FAutoRegister& AutoRegister, UWorld* World, UVRViewCameraComponent* InCamera)
	: FWorldSceneViewExtension(AutoRegister, World), Camera(InCamera) {}

void FVRRotationViewExtension::SetupView(FSceneViewFamily& ViewFamily, FSceneView& View)
{
	const UVRViewCameraComponent* Component = Camera.Get();
	const AVRPlayer* Player = Component ? Cast<AVRPlayer>(Component->GetOwner()) : nullptr;
	if (!Component
		|| !Component->IsActive()
		|| !Component->IsFollowingVRViewPoint()
		|| !Player
		|| !Player->IsLocallyControlled()
		|| !Player->GetVROrigin()
		|| View.ViewActor.ActorUniqueId != Player->GetUniqueID()
		|| View.bIsSceneCapture
		|| !IStereoRendering::IsStereoEyeView(View))
		return;

	const bool bTraceRotation = VRRotationTrace::IsCapturing();
	const bool bLateUpdateAvailable = GEngine && GEngine->XRSystem.IsValid()
		&& GEngine->XRSystem->IsHeadTrackingAllowed() && GEngine->XRSystem->DoesSupportLateUpdate();
	if (bTraceRotation)
	{
		TRACE_BOOKMARK(TEXT("VRRotation Setup frame=%llu eye=%d eligible=%d scene=%s"),
			GFrameCounter, View.StereoViewIndex, int32(bLateUpdateAvailable), *View.ViewRotation.Quaternion().ToString());
	}
	if (!bLateUpdateAvailable)
		return;

	// FSceneRenderer copies both the family and the views. The family owns this payload.
	FVRFamilyPose& Pose = *ViewFamily.GetOrCreateExtentionData<FVRFamilyPose>();
	if (!Pose.Extension)
	{
		Pose.Extension = this;
		Pose.Tracking = GEngine->XRSystem;
		Pose.Recenter = Player->GetXRRecenterComponent()->GetRenderState();
		Pose.BaseOrientation = Component->GetViewHMDOrientation();
		Pose.BaseWorldOrientation = View.ViewRotation.Quaternion();
		Pose.WorldCenter = View.ViewLocation;
		Pose.TrackingCenter = Player->GetVROrigin()->GetComponentTransform().InverseTransformPosition(Pose.WorldCenter);
		Pose.Frame = GFrameCounter;
		Pose.SpaceRevision = Component->GetViewSpaceRevision();
		Pose.BridgeRevision = Component->GetViewBridgeRevision();
		Pose.ViewActorId = View.ViewActor.ActorUniqueId;
		Pose.bTraceRotation = bTraceRotation;
	}
	if (Pose.Extension == this)
		Pose.Eyes.AddUnique(View.StereoViewIndex);
}

FQuat FVRRotationViewExtension::LateRotation(const FQuat& ViewRotation, const FQuat& BaseHMD, const FQuat& LatestHMD)
{
	return (ViewRotation * (BaseHMD.Inverse() * LatestHMD)).GetNormalized();
}

void FVRRotationViewExtension::PreRenderViewFamily_RenderThread(FRDGBuilder& GraphBuilder, FSceneViewFamily& ViewFamily)
{
	FVRFamilyPose* Pose = ViewFamily.GetExtentionData<FVRFamilyPose>();
	if (!Pose || Pose->Extension != this || Pose->Outcome
		|| Pose->Frame != ViewFamily.FrameCounter
		|| Pose->Eyes.Num() < 2
		|| Pose->Eyes.Num() != ViewFamily.Views.Num()
		|| !Pose->BaseOrientation.IsNormalized())
		return;
	for (const FSceneView* View : ViewFamily.Views)
		if (!Pose->Matches(*View))
			return;

	FQuat Latest = FQuat::Identity;
	FVector IgnoredPosition = FVector::ZeroVector;
	IOpenXRHMD* OpenXR = Pose->Tracking->GetIOpenXRHMD();
	const TCHAR* RejectedReason = nullptr;
	if (!Pose->Recenter->bSafe.Load() || Pose->Recenter->Revision.Load() != Pose->SpaceRevision)
		RejectedReason = TEXT("recenter");
	else if (OpenXR && !XRRecenterBridge::CanLateUpdate(Pose->BridgeRevision, OpenXR->GetDisplayTime()))
		RejectedReason = TEXT("reference-space");
	else if (!Pose->Tracking->GetCurrentPose(IXRTrackingSystem::HMDDeviceId, Latest, IgnoredPosition) || !Latest.IsNormalized())
		RejectedReason = TEXT("invalid-pose");
	Pose->Resolve(Latest, RejectedReason);

	// The native XR family callback updates projection metadata even with native view late update disabled.
	// Submit our matching pose after that callback (the extension runs at lower priority).
	if (OpenXR)
		Pose->Tracking->OnLateUpdateApplied_RenderThread(GraphBuilder, FTransform(Pose->SubmittedOrientation, Pose->TrackingCenter));
}

void FVRRotationViewExtension::PreRenderView_RenderThread(FRDGBuilder& GraphBuilder, FSceneView& View)
{
	const FVRFamilyPose* Pose = View.Family->GetExtentionData<FVRFamilyPose>();
	if (!Pose || Pose->Extension != this || !Pose->Outcome || !Pose->Matches(View) || !View.Family->Views.Contains(&View))
		return;

	if (Pose->Tracking->DoesSupportLateProjectionUpdate())
		if (const auto Stereo = Pose->Tracking->GetStereoRenderingDevice())
			View.UpdateProjectionMatrix(Stereo->GetStereoProjectionMatrix(View.StereoViewIndex));

	View.ViewLocation = Pose->WorldCenter;
	View.ViewRotation = Pose->GetWorldOrientation().Rotator();
	View.UpdateViewMatrix(); // Applies the current stereo eye offset around the anchored head center.

	if (Pose->bTraceRotation)
	{
		FQuat EyeOrientation = FQuat::Identity;
		FVector EyeOffset = FVector::ZeroVector;
		const bool bEyePose = Pose->Tracking->GetRelativeEyePose(IXRTrackingSystem::HMDDeviceId,
			View.StereoViewIndex, EyeOrientation, EyeOffset);
		const FQuat WorldToTracking = Pose->BaseOrientation * Pose->BaseWorldOrientation.Inverse();
		const FQuat RenderedEye = WorldToTracking * View.ViewRotation.Quaternion();
		const FQuat ProjectionEye = Pose->SubmittedOrientation * EyeOrientation;
		const double EyeError = FMath::RadiansToDegrees(RenderedEye.AngularDistance(ProjectionEye));
		TRACE_BOOKMARK(TEXT("VRRotation Render frame=%llu eye=%d status=%s base=%s submitted=%s view=%s eyeValid=%d eyeErrorDeg=%.6f"),
			Pose->Frame, View.StereoViewIndex, Pose->Outcome, *Pose->BaseOrientation.ToString(),
			*Pose->SubmittedOrientation.ToString(), *View.ViewRotation.Quaternion().ToString(), int32(bEyePose), EyeError);
	}
}

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVRFamilyRotationTest, "VRShooter.Movement.RoomScale.StereoFamilyRotation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FVRFamilyRotationTest::RunTest(const FString& Parameters)
{
	FSceneViewFamily::ConstructionValues Options(nullptr, nullptr, FEngineShowFlags(ESFIM_Game));
	Options.SetTime(FGameTime::CreateUndilated(0., 1.f / 90.f));
	FSceneViewFamily GameFamily(Options);
	FVRFamilyPose* GamePose = GameFamily.GetOrCreateExtentionData<FVRFamilyPose>();
	const FQuat Origin = FRotator(0., 37., 0.).Quaternion();
	GamePose->BaseOrientation = FRotator(15., 20., -10.).Quaternion();
	GamePose->BaseWorldOrientation = Origin * GamePose->BaseOrientation;
	GamePose->Eyes = {0, 1};
	const FQuat Latest = FRotator(16., 22., -8.).Quaternion();

	FSceneViewFamily RenderFamily(GameFamily);
	FSceneViewFamily OtherFamily(Options);
	if (!TestTrue(TEXT("The renderer copy shares the captured pose"), RenderFamily.GetExtentionData<FVRFamilyPose>() == GamePose))
		return false;
	TestNull(TEXT("A separate family cannot read an abandoned capture"), OtherFamily.GetExtentionData<FVRFamilyPose>());

	FVRFamilyPose& RenderPose = *RenderFamily.GetExtentionData<FVRFamilyPose>();
	RenderPose.Resolve(Latest, nullptr);
	for (const double EyeYaw : {-4., 4.})
	{
		const FQuat Eye = FRotator(0., EyeYaw, 0.).Quaternion();
		const FQuat Rendered = Origin.Inverse() * RenderPose.GetWorldOrientation() * Eye;
		const FQuat Submitted = RenderPose.SubmittedOrientation * Eye;
		TestTrue(TEXT("Each eye's rendered orientation matches projection submission"), Rendered.Equals(Submitted, 0.0001));
		TestTrue(TEXT("A valid newer pose is applied once"), Submitted.Equals(Latest * Eye, 0.0001));
	}
	RenderPose.Resolve(Latest, TEXT("reference-space"));
	TestTrue(TEXT("A reference-space mismatch preserves the rendered fallback"),
		RenderPose.GetWorldOrientation().Equals(RenderPose.BaseWorldOrientation, 0.0001));
	TestTrue(TEXT("The submitted pose uses the same fallback"),
		RenderPose.SubmittedOrientation.Equals(RenderPose.BaseOrientation, 0.0001));
	return true;
}
#endif
