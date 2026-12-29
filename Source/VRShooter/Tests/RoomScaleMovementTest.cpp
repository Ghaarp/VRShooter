#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "AssetCompilingManager.h"
#include "Animation/Palms/PalmAnimInstance.h"
#include "Tests/PalmPoseFixture.h"
#include "Tests/AttachmentTestTypes.h"
#include "InteractiveSystem/Component/InteractionPoint.h"
#include "InteractiveSystem/Component/InteractionPointSocket.h"
#include "InputAction.h"
#include "Tests/RoomScaleTestTypes.h"
#include "Items/ItemCube.h"
#include "Tests/BodySupportFixture.h"
#include "Tests/AnchoredSlopeIK.h"
#include "Tests/FullFootCapture.h"
#include "Tests/PivotFootTrial.h"
#include "Algo/AllOf.h"
#include "Animation/UE5Skeleton/ControlRig/BodyRigSupport.h"
#include "Player/Component/Locomotion/RoomScaleMovementComponent.h"
#include "Player/Component/Locomotion/LocomotionComponent.h"
#include "Player/Component/Locomotion/VRLocomotionSettings.h"
#include "Animation/UE5Skeleton/Locomotion/LocomotionAnimation.h"
#include "Animation/UE5Skeleton/Locomotion/FootPoseBalance.h"
#include "Animation/UE5Skeleton/Locomotion/FootSupportBalance.h"
#include "Curves/CurveFloat.h"
#include <limits>
#include "Player/FlatScreenPlayer.h"
#include "Player/VRController.h"
#include "EnhancedInputComponent.h"
#include "EnhancedInputSubsystemInterface.h"
#include "EnhancedPlayerInput.h"
#include "InputMappingContext.h"
#include "Player/Component/VRController/VRViewCameraComponent.h"
#include "Player/Component/VRController/VRControllerComponent.h"
#include "Player/Component/VRController/VRPoseReplicatorComponent.h"
#include "Player/Component/VRController/VRRotationViewExtension.h"
#include "Camera/CameraTypes.h"
#include "IXRCamera.h"
#include "Components/BoxComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Animation/AnimClassInterface.h"
#include "Animation/AnimBlueprint.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimMontage.h"
#include "Animation/AnimSequence.h"
#include "Animation/BlendSpace.h"
#include "AnimNodes/AnimNode_BlendSpacePlayer.h"
#include "InteractiveSystem/Player/Component/ItemSlot.h"
#include "Kismet2/ComponentEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Factories/AnimBlueprintFactory.h"
#include "Player/Component/IK/LegsIKComponent.h"
#include "Player/Component/IK/FlatBodyMeshComponent.h"
#include "Player/Component/IK/HandsIKHelper.h"
#include "Player/Component/IK/VRBodyMeshComponent.h"
#include "Animation/UE5Skeleton/ControlRig/FullBodyCRStructs.h"
#include "Animation/UE5Skeleton/ControlRig/BodyControlRig.h"
#include "Animation/UE5Skeleton/ControlRig/HandsControlRig.h"
#include "PhysicsEngine/BodyInstance.h"
#include "PhysicsEngine/PhysicsConstraintComponent.h"
#include "Physics/Experimental/PhysScene_Chaos.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Engine/Level.h"
#include "GameFramework/PlayerController.h"
#include "Serialization/BitReader.h"
#include "Serialization/BitWriter.h"
#include "MotionControllerComponent.h"
#include "GameFramework/WorldSettings.h"
#include "OpenXRCore.h"
#include "UObject/CoreRedirects.h"
#include "UObject/SoftObjectPtr.h"
#include "UObject/UnrealType.h"

struct FRoomScaleMovementTestAccess
{
	static FVector2D GetIdleViewHeights(const URoomScaleMovementComponent* Movement) { return Movement->IdleViewHeights; }
	static void SmoothVisuals(URoomScaleMovementComponent* Movement) { Movement->SmoothClientPosition_UpdateVisuals(); }
	static void Prepare(URoomScaleMovementComponent* Movement) { Movement->PrepareRoomScaleMove(); }
	static void UseAuthoredHeight(URoomScaleMovementComponent* Movement)
	{
		Movement->TrackingState.StandingScaleRatio = 1.f;
		ReceiveTrackingState(Movement, 1, Movement->GetAuthoredStandingViewHeight());
	}
	static void ReceiveTrackingState(URoomScaleMovementComponent* Movement, uint32 Generation, float Height)
	{
		Movement->TrackingState.Generation = Generation;
		Movement->TrackingState.Height = Height;
		Movement->OnRep_TrackingState();
	}
	static void Replay(URoomScaleMovementComponent* Movement, float DeltaTime)
	{
		Movement->CharacterOwner->bClientUpdating = true;
		Movement->PerformMovement(DeltaTime);
		Movement->CharacterOwner->bClientUpdating = false;
	}
	static void Receive(URoomScaleMovementComponent* Movement, FRoomScaleNetworkMoveData& Data, float DeltaTime, bool bThroughServer = false)
	{
		Movement->CharacterOwner->bClientUpdating = true;
		Movement->SetCurrentNetworkMoveData(&Data);
		if (bThroughServer)
			Movement->ServerMove_PerformMovement(Data);
		else
			Movement->MoveAutonomous(Data.TimeStamp, DeltaTime, Data.CompressedMoveFlags, Data.Acceleration);
		Movement->SetCurrentNetworkMoveData(nullptr);
		Movement->CharacterOwner->bClientUpdating = false;
	}
};

struct FVRViewCameraTestAccess
{
	static bool HasLateUpdate(UVRViewCameraComponent* Camera) { return Camera->RotationViewExtension.IsValid(); }
	static void Configure(UVRViewCameraComponent* Camera, IXRCamera& XR)
	{
		Camera->ConfigureXRCamera(XR, 0.1f);
	}
};

namespace
{
float BodyTestDeltaSeconds()
{
	float Rate = 90.f;
	FParse::Value(FCommandLine::Get(), TEXT("fps="), Rate);
	return 1.f / FMath::Max(1.f, Rate);
}

UClass* CreatePoseOnlyAnimationClass(USkeleton* Skeleton)
{
	auto* Factory = NewObject<UAnimBlueprintFactory>();
	Factory->TargetSkeleton = Skeleton;
	Factory->ParentClass = UAnimInstance::StaticClass();
	const FName AnimName = MakeUniqueObjectName(GetTransientPackage(), UAnimBlueprint::StaticClass(), TEXT("VRPoseOnly"));
	const auto* Blueprint = Cast<UAnimBlueprint>(Factory->FactoryCreateNew(UAnimBlueprint::StaticClass(), GetTransientPackage(),
		AnimName, RF_Transient, nullptr, GWarn));
	return Blueprint ? Blueprint->GeneratedClass.Get() : nullptr;
}

class FPositionInjectingXRCamera : public IXRCamera
{
public:
	FQuat Orientation = FRotator(25.f, 40.f, 10.f).Quaternion();
	FVector Position = FVector(500., 600., 1000.);
	bool bImplicitPosition = false;
	bool bSkipLateUpdate = false;
	int32 CameraUpdates = 0;
	virtual FName GetSystemName() const override { return TEXT("PositionInjection"); }
	virtual int32 GetSystemDeviceId() const override { return 0; }
	virtual void UseImplicitHMDPosition(bool bImplicit) override { bImplicitPosition = bImplicit; }
	virtual bool GetUseImplicitHMDPosition() const override { return bImplicitPosition; }
	virtual void ApplyHMDRotation(APlayerController*, FRotator&) override {}
	virtual bool UpdatePlayerCamera(FQuat& OutOrientation, FVector& OutPosition, float) override
	{
		++CameraUpdates;
		OutOrientation = Orientation;
		OutPosition = Position;
		return true;
	}
	virtual void OverrideFOV(float&) override {}
	virtual void SetupLateUpdate(const FTransform&, USceneComponent*, bool bSkip) override { bSkipLateUpdate = bSkip; }
	virtual void CalculateStereoCameraOffset(const int32, FRotator&, FVector&) override {}
};

struct FRoomScaleWorld
{
	UWorld* World;
	ARoomScaleTestPlayer* Player;
	URoomScaleMovementComponent* Movement;
	ULocomotionComponent* Locomotion;
	UVRViewCameraComponent* Camera;
	UBoxComponent* Ground;

	explicit FRoomScaleWorld(bool bUseConfiguredBody = false, bool bCalibrateHeight = false, float WorldToMeters = 100.f,
		float RadiusOverride = 0.f, TFunction<void(ARoomScaleTestPlayer&)> BeforePossess = {})
	{
		const FName Name = MakeUniqueObjectName(GetTransientPackage(), UWorld::StaticClass());
		const auto Settings = UWorld::InitializationValues().CreatePhysicsScene(true).CreateNavigation(false).CreateAISystem(false);
		World = UWorld::CreateWorld(EWorldType::Game, false, Name, nullptr, true, ERHIFeatureLevel::Num, &Settings);
		GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
		World->GetWorldSettings()->WorldToMeters = WorldToMeters;
		World->InitializeActorsForPlay(FURL());
		Ground = CastChecked<UBoxComponent>(AddBox(FVector(0., 0., -50.), FVector(5000., 5000., 50.))->GetRootComponent());
		Player = World->SpawnActor<ARoomScaleTestPlayer>(FVector(0., 0., 98.), FRotator::ZeroRotator);
		if (RadiusOverride > 0.f)
			Player->GetCapsuleComponent()->SetCapsuleRadius(RadiusOverride);
		Player->bTestHeightCalibration = bCalibrateHeight;
		CastChecked<UXRRecenterTestComponent>(Player->GetXRRecenterComponent())->bTestHMDPositionTracked = bUseConfiguredBody || bCalibrateHeight;
		if (bCalibrateHeight)
			Player->TrackingPose.SetLocation(FVector::UpVector * (174. * WorldToMeters / 100.));
		if (bUseConfiguredBody)
			Player->ConfigureFromSavedVRPlayer(true);
		if (BeforePossess)
			BeforePossess(*Player);
		APlayerController* Controller = World->SpawnActor<APlayerController>();
		Controller->SetAsLocalPlayerController();
		Controller->Possess(Player);
		World->BeginPlay();
		if (!Player->HasActorBegunPlay())
			Player->DispatchBeginPlay();
		Movement = CastChecked<URoomScaleMovementComponent>(Player->GetCharacterMovement());
		Locomotion = Player->FindComponentByClass<ULocomotionComponent>();
		Camera = CastChecked<UVRViewCameraComponent>(Player->GetCamera());
		Tick();
	}

	~FRoomScaleWorld()
	{
		World->DestroyWorld(false);
		GEngine->DestroyWorldContext(World);
	}

	AActor* AddBox(FVector Location, FVector Extent)
	{
		AActor* Actor = World->SpawnActor<AActor>();
		UBoxComponent* Box = NewObject<UBoxComponent>(Actor);
		Actor->AddInstanceComponent(Box);
		Actor->SetRootComponent(Box);
		Box->SetBoxExtent(Extent);
		Box->SetCollisionProfileName(TEXT("BlockAll"));
		Box->SetWorldLocation(Location);
		Box->SetMobility(EComponentMobility::Static);
		Box->RegisterComponent();
		return Actor;
	}

	void Tick(float DeltaTime = 0.1f)
	{
		Movement->TickComponent(DeltaTime, LEVELTICK_All, &Movement->PrimaryComponentTick);
		Locomotion->TickComponent(DeltaTime, LEVELTICK_All, &Locomotion->PrimaryComponentTick);
		Camera->TickComponent(DeltaTime, LEVELTICK_All, &Camera->PrimaryComponentTick);
	}

	FTransform WristOffsets[2];

	bool SetUpTrackedWrists(FAutomationTestBase& Test, bool bUseAuthoredHandTargets = false, bool bUseSavedDrives = false)
	{
		const UClass* PlayerClass = LoadClass<AVRPlayer>(nullptr, TEXT("/Game/Player/BP_VRPlayer.BP_VRPlayer_C"));
		if (!Test.TestNotNull(TEXT("The player Blueprint loads"), PlayerClass))
			return false;
		auto* Defaults = PlayerClass->GetDefaultObject<AVRPlayer>();
		auto* Template = Defaults->GetVRBodyMesh();
		if (bUseAuthoredHandTargets)
		{
			auto* Hands = Player->FindComponentByClass<UHandsIKHelper>();
			const auto* Authored = Defaults->FindComponentByClass<UHandsIKHelper>();
			if (!Test.TestTrue(TEXT("Wrist fixture has production Body and Hands inputs"),
				Player->GetVRBodyMesh()->UsesMeshBodyRig() && Player->bTrackingValid && Hands && Authored))
				return false;
			for (const FName Name : {TEXT("ClavicleXFunction"), TEXT("ClavicleYFunction"), TEXT("ClavicleZFunction"),
				TEXT("LeftClavicleAxis"), TEXT("RightClavicleAxis"), TEXT("LeftClavicleDeltaAxis"), TEXT("RightClavicleDeltaAxis"),
				TEXT("LeftHandOffset"), TEXT("RightHandOffset")})
				FindFieldChecked<FProperty>(Hands->GetClass(), Name)->CopyCompleteValue_InContainer(Hands, Authored);
			for (int32 Index = 0; Index < 2; ++Index)
				WristOffsets[Index] = *FindFieldChecked<FStructProperty>(Hands->GetClass(),
					Index == 0 ? TEXT("LeftHandOffset") : TEXT("RightHandOffset"))->ContainerPtrToValuePtr<FTransform>(Authored);
		}
		auto* Mesh = Player->GetVRBodyMesh();
		Mesh->SetHandsRigClass(Template->GetHandsRigClass());
		Mesh->SetRelativeTransform(Template->GetRelativeTransform());
		Mesh->SetSkeletalMeshAsset(Template->GetSkeletalMeshAsset());
		Mesh->SetAnimInstanceClass(Template->GetAnimClass());
		Player->bUseMeshSocket = true;
		Movement->BeginTrackingStream();
		if (!Test.TestTrue(TEXT("Walking uses the skeletal camera socket"), Player->GetVRViewPoint().bIsSocketFound))
			return false;
		Tick();
		auto* Sphere = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Sphere.Sphere"));
		if (!Test.TestNotNull(TEXT("Hand collision mesh loads"), Sphere))
			return false;
		for (bool bLeft : {true, false})
		{
			if (bUseSavedDrives)
			{
				const TCHAR* Name = bLeft ? TEXT("LeftControllerPhysicsConstraint") : TEXT("RightControllerPhysicsConstraint");
				const auto* Saved = FindObject<UPhysicsConstraintComponent>(Defaults, Name);
				if (!Test.TestNotNull(Name, Saved))
					return false;
				auto* Drive = FindObjectChecked<UPhysicsConstraintComponent>(Player, Name);
				Drive->ConstraintInstance.CopyProfilePropertiesFrom(Saved->ConstraintInstance.ProfileInstance);
			}
			auto* Controller = bLeft ? Player->GetLeftMotionController() : Player->GetRightMotionController();
			Controller->SetRelativeLocation(FVector(25., bLeft ? -24. : 24., 135.));
			for (const TCHAR* Name : {bLeft ? TEXT("LeftControllerPhysicsPoint") : TEXT("RightControllerPhysicsPoint"),
				bLeft ? TEXT("LeftHandSimulated") : TEXT("RightHandSimulated")})
			{
				auto* Body = FindObjectChecked<UStaticMeshComponent>(Player, Name);
				Body->SetStaticMesh(Sphere);
				Body->SetWorldScale3D(FVector(0.05));
				Body->SetCollisionEnabled(ECollisionEnabled::PhysicsOnly);
				Body->SetCollisionResponseToAllChannels(ECR_Ignore);
				Body->SetEnableGravity(false);
			}
		}
		Player->StartHandPhysics();
		return true;
	}

	void MoveTracking(FVector Delta)
	{
		Player->TrackingPose.AddToTranslation(Delta);
		Tick();
	}

	bool HasCurrentRigPose() const
	{
		const auto* Mesh = Player->GetVRBodyMesh();
		return Mesh->GetBodyPoseFrame() == GFrameCounter && Mesh->GetMeshBodyRig()
			&& Mesh->GetMeshBodyRig()->GetLastSolveFrame() == GFrameCounter && Mesh->GetHandsRig()
			&& Mesh->GetHandsRig()->GetLastSolveFrame() == GFrameCounter;
	}

	double ExpectedBodyViewZ() const
	{
		const auto* IK = Player->FindComponentByClass<ULegsIKComponent>();
		if (!HasCurrentRigPose() || !IK)
			return TNumericLimits<double>::Max();
		const double TrackedHeight = Player->GetHeightValue().Height * Player->GetVROrigin()->GetComponentScale().Z;
		const double StandingHeight = Movement->GetAuthoredStandingViewHeight() * Player->GetScaleRatio();
		return IK->GetLastViewSupportZ() + FMath::Min(TrackedHeight, StandingHeight);
	}

	FVector GetExpectedCameraLocation() const
	{
		FVector Location = Player->GetActorLocation();
		Location.Z = Player->GetVRViewPoint().SocketTransform.GetLocation().Z;
		return Location;
	}
};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBilateralFootSupportTest, "VRShooter.Movement.BodyMesh.BilateralSupport",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FBilateralFootSupportTest::RunTest(const FString& Parameters)
{
	FRoomScaleWorld Scene(true);
	auto* DesktopClass = LoadClass<AFlatScreenPlayer>(nullptr, TEXT("/Game/Player/BP_FlatScreenPlayer.BP_FlatScreenPlayer_C"));
	if (!TestNotNull(TEXT("Saved desktop Blueprint"), DesktopClass))
		return false;

	auto* Desktop = Scene.World->SpawnActor<AFlatScreenPlayer>(DesktopClass, FVector(0., 400., 98.), FRotator::ZeroRotator);
	if (!TestNotNull(TEXT("Desktop fixture started"), Desktop))
		return false;
	auto* Controller = Scene.World->SpawnActor<APlayerController>();
	Controller->SetAsLocalPlayerController();
	Controller->Possess(Desktop);
	if (!Desktop->HasActorBegunPlay())
		Desktop->DispatchBeginPlay();
	const auto* DesktopIK = Desktop->FindComponentByClass<ULegsIKComponent>();
	const auto* VRIK = Scene.Player->FindComponentByClass<ULegsIKComponent>();
	if (!TestTrue(TEXT("Body IK is configured on both playable pawns"), DesktopIK && VRIK))
		return false;

	TGuardValue<uint64> FrameGuard(GFrameCounter, GFrameCounter);
	const float Delta = BodyTestDeltaSeconds();
	const auto Tick = [&]
	{
		++GFrameCounter;
		Scene.World->Tick(LEVELTICK_All, Delta);
	};
	Scene.Player->TrackingPose.SetLocation(FVector(0., 0., 150.));
	for (int32 Frame = 0; Frame < 60; ++Frame)
		Tick();

	if (!TestTrue(TEXT("Desktop evaluates the saved Body rig"), DesktopIK->GetLegSolveCount() > 0)
		|| !TestTrue(TEXT("Local VR evaluates the configured Body rig"), VRIK->GetLegSolveCount() > 0))
		return false;
	BodySupportFixture::AddStep(*Desktop, *DesktopIK, 0., false);
	auto* Cover = BodySupportFixture::AddStep(*Scene.Player, *VRIK, 0., true);
	for (int32 Frame = 0; Frame < 90; ++Frame)
		Tick();
	BodySupportFixture::CheckFeet(*this, *Desktop, *DesktopIK, 0.);

	const auto* Mesh = Scene.Player->GetVRBodyMesh();
	const double ViewBefore = Scene.Camera->GetComponentLocation().Z;
	const double CapsuleBefore = Scene.Player->GetActorLocation().Z;
	double BriefViewError = 0.;
	Cover->SetCollisionResponseToChannel(ECC_Visibility, ECR_Ignore);
	for (int32 Frame = 0; Frame < 4; ++Frame)
	{
		Tick();
		BriefViewError = FMath::Max(BriefViewError, FMath::Abs(Scene.Camera->GetComponentLocation().Z - Scene.ExpectedBodyViewZ()));
	}
	Cover->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
	for (int32 Frame = 0; Frame < 30; ++Frame)
	{
		Tick();
		BriefViewError = FMath::Max(BriefViewError, FMath::Abs(Scene.Camera->GetComponentLocation().Z - Scene.ExpectedBodyViewZ()));
	}
	TestTrue(TEXT("A brief support change follows the current bounded Body result"), BriefViewError < 0.02);

	double Previous = ViewBefore;
	double LargestDrop = 0.;
	double LargestRise = 0.;
	double LargestSocketError = 0.;
	Cover->SetCollisionResponseToChannel(ECC_Visibility, ECR_Ignore);
	for (int32 Frame = 0; Frame < 120; ++Frame)
	{
		Tick();
		const double Z = Scene.Camera->GetComponentLocation().Z;
		LargestDrop = FMath::Max(LargestDrop, Previous - Z);
		LargestRise = FMath::Max(LargestRise, Z - Previous);
		LargestSocketError = FMath::Max(LargestSocketError,
			FMath::Abs(Z - Mesh->GetSocketLocation(Scene.Player->GetVRViewSocketName()).Z));
		Previous = Z;
	}
	BodySupportFixture::CheckFeet(*this, *Scene.Player, *VRIK, 0.);
	TestEqual(TEXT("Desktop at rest has no default pelvis contribution on split support"), DesktopIK->GetLastScaledDefaultPelvisOffset(), 0.f);
	TestEqual(TEXT("VR at rest has no default pelvis contribution on split support"), VRIK->GetLastScaledDefaultPelvisOffset(), 0.f);
	const double TotalDrop = ViewBefore - Previous;
	AddInfo(FString::Printf(TEXT("VR split support view: %.3f cm total drop, %.3f cm maximum frame drop, %.3f cm maximum reversal, %.5f cm socket error"),
		TotalDrop, LargestDrop, LargestRise, LargestSocketError));
	for (const bool bLeft : {true, false})
	{
		const auto& Probe = VRIK->GetLastSweep(bLeft);
		AddInfo(FString::Printf(TEXT("VR %s terrain probe: %s to %s, hit=%d, surface Z=%.3f cm"),
			bLeft ? TEXT("left") : TEXT("right"), *Probe.Start.ToCompactString(), *Probe.End.ToCompactString(),
			Probe.Hit.IsValidBlockingHit(), Probe.Hit.ImpactPoint.Z));
	}
	TestTrue(TEXT("The capsule remains at its original height"), FMath::IsNearlyEqual(Scene.Player->GetActorLocation().Z, CapsuleBefore, 0.1));
	TestTrue(TEXT("Stationary VR makes a smooth, monotonic correction"), TotalDrop > 10.
		&& LargestDrop <= TotalDrop * VRIK->PelvisInterpolationSpeed * Delta + 0.1
		&& LargestRise < 0.02);
	TestTrue(TEXT("Local VR uses the same-frame solved socket throughout the transition"), LargestSocketError < 0.02);
	return true;
}

// Keep the synthetic steps and reference pose independent of per-pawn Blueprint tuning.
static void UseDefaultLegTestSettings(ULegsIKComponent& IK)
{
	const auto* Defaults = GetDefault<ULegsIKComponent>();
	IK.MaximumFootHeightDifferencePercent = Defaults->MaximumFootHeightDifferencePercent;
	IK.MaximumLegIKReachPercent = Defaults->MaximumLegIKReachPercent;
	IK.LegSweepUpPercent = Defaults->LegSweepUpPercent;
	IK.LegSweepDownPercent = Defaults->LegSweepDownPercent;
	IK.FootSupportStationarySpeed = Defaults->FootSupportStationarySpeed;
	IK.FootSupportSurfaceTolerance = Defaults->FootSupportSurfaceTolerance;
	IK.AnimatedSoleContactTolerance = Defaults->AnimatedSoleContactTolerance;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDesktopGaitSupportTest, "VRShooter.Movement.BodyMesh.DesktopGaitSupport",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FDesktopGaitSupportTest::RunTest(const FString& Parameters)
{
	FRoomScaleWorld Scene;
	auto* DesktopClass = LoadClass<AFlatScreenPlayer>(nullptr, TEXT("/Game/Player/BP_FlatScreenPlayer.BP_FlatScreenPlayer_C"));
	if (!TestNotNull(TEXT("Saved desktop Blueprint"), DesktopClass))
		return false;
	const FVector Center(0., 500., 80.);
	const FRotator Rotation(25., 0., 0.);
	auto* Ramp = BodySupportFixture::AddBox(*Scene.Player, Center, FVector(250., 150., 12.), Rotation, ECC_Camera);
	auto* Desktop = Scene.World->SpawnActor<AFlatScreenPlayer>(DesktopClass, Center + FVector(0., 0., 130.), FRotator::ZeroRotator);
	if (!TestNotNull(TEXT("Desktop fixture started"), Desktop))
		return false;
	auto* Controller = Scene.World->SpawnActor<APlayerController>();
	Controller->SetAsLocalPlayerController();
	Controller->Possess(Desktop);
	if (!Desktop->HasActorBegunPlay())
		Desktop->DispatchBeginPlay();
	auto* IK = Desktop->FindComponentByClass<ULegsIKComponent>();
	if (!TestNotNull(TEXT("Desktop Body IK helper"), IK))
		return false;
	UseDefaultLegTestSettings(*IK);

	TGuardValue<uint64> FrameGuard(GFrameCounter, GFrameCounter);
	const float Delta = BodyTestDeltaSeconds();
	for (int32 Frame = 0; Frame < 60; ++Frame)
	{
		++GFrameCounter;
		Scene.World->Tick(LEVELTICK_All, Delta);
	}
	auto* Movement = Desktop->GetCharacterMovement();
	if (!TestTrue(TEXT("The capsule is supported by the ramp"), Movement->IsMovingOnGround()
		&& Movement->CurrentFloor.HitResult.GetComponent() == Ramp))
		return false;
	Movement->Velocity = FVector(-150., 0., 0.);
	FIKParams Params;
	Params.bHasMovementPhase = true;
	FVector Base = Desktop->GetMesh()->GetComponentLocation();
	const auto Prepare = [&](FVector Origin, double LeftLift, double RightLift)
	{
		Base = Origin;
		Params.MeshTransform.SetLocation(Base);
		Params.AnimatedRootZ = Base.Z;
		const auto SetFoot = [&](FSocketParams& Foot, double Sign, double Lift)
		{
			const FVector Ankle = Base + FVector(Sign * 20., Sign * 40., 8. + Lift);
			Foot.FootWorldTransform.SetLocation(Ankle);
			Foot.FootLocalTransform.SetLocation(Ankle - Base);
			Foot.Geometry = FLegIKGeometry{Ankle + FVector(0., 0., 72. - Lift), FVector(8., 0., -8.), 42., 42., 84.};
		};
		SetFoot(Params.LeftFoot, -1., LeftLift);
		SetFoot(Params.RightFoot, 1., RightLift);
	};
	Prepare(Base, 0., 0.);
	Params.bResetLegInterpolation = true;
	Params.RightFoot.FootWorldTransform.SetRotation(FRotator(20., 35., 10.).Quaternion());
	const auto Sloped = IK->CalculateLegsIK(Params);
	const auto& Sample = IK->GetLastSweep(false);
	double Lowest = TNumericLimits<double>::Max();
	for (double X : {-1., 1.})
		for (double Y : {-1., 1.})
			for (double Z : {-1., 1.})
				Lowest = FMath::Min(Lowest, Sample.Hit.Location.Z + Sample.Rotation.RotateVector(Sample.Extent * FVector(X, Y, Z)).Z);
	TestTrue(TEXT("Oriented box bottom matches its lowest corner"), Sample.Bottom.IsSet()
		&& Sloped.Support.RightAnkle.IsSet() && FMath::IsNearlyEqual(Sample.RequestedZ, Lowest, 0.001)
		&& FMath::IsNearlyEqual(Sloped.Support.RightAnkle->Z - 8., Sample.SmoothedZ, 0.001));

	const auto& Floor = Movement->CurrentFloor.HitResult;
	const FVector Anchor = Desktop->GetActorLocation();
	const double CenterZ = Anchor.Z - ((Anchor - Floor.ImpactPoint) | Floor.ImpactNormal) / Floor.ImpactNormal.Z;
	TestTrue(TEXT("A continuous ramp uses center height for the local eye"),
		FMath::IsNearlyEqual(Sloped.ViewSupportZ.Get(-1.), CenterZ, 0.02));
	Params.RightFoot.FootWorldTransform.SetRotation(FQuat::Identity);
	Params.BodyBalance = 1.f;
	const FVector LedgePosition(Base.X + 20., Base.Y + 40., CenterZ + 20.);
	auto* Ledge = BodySupportFixture::AddBox(*Desktop, LedgePosition, FVector(15., 26., 4.), FRotator::ZeroRotator, ECC_Pawn);
	const auto Edge = IK->CalculateLegsIK(Params);
	TestTrue(TEXT("A platform at the ramp edge follows its own loaded height"),
		Edge.Support.RightAnkle.IsSet() && FMath::IsNearlyEqual(Edge.ViewSupportZ.Get(-1.), CenterZ + 24., 0.1));
	Ledge->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	auto* Steep = BodySupportFixture::AddBox(*Desktop, LedgePosition, FVector(10., 26., 4.), FRotator(60., 0., 0.), ECC_Pawn);
	const auto Rejected = IK->CalculateLegsIK(Params);
	TestTrue(TEXT("A blocking hit on an unwalkable face is not a contact"),
		Sample.Hit.IsValidBlockingHit() && Sample.Hit.GetComponent() == Steep && !Sample.Bottom.IsSet() && !Rejected.Support.RightAnkle.IsSet());
	{
		TGuardValue<float> SmallLimit(IK->MaximumFootHeightDifferencePercent, 0.f);
		auto* LeftStep = BodySupportFixture::AddBox(*Desktop, FVector(Base.X - 20., Base.Y - 40., CenterZ + 10.),
			FVector(15., 26., 4.), FRotator::ZeroRotator, ECC_Pawn);
		const auto Guarded = IK->CalculateLegsIK(Params);
		const auto& Valid = IK->GetLastSweep(true);
		TestTrue(TEXT("A distant side can suspend legs without removing the single valid view reference"),
			Guarded.bTerrainSuspended && Sample.Clearance.IsSet() && !Sample.Bottom.IsSet()
			&& Valid.Hit.GetComponent() == LeftStep
			&& Valid.Bottom.IsSet()
			&& FMath::IsNearlyEqual(Valid.RequestedViewZ, CenterZ + 14., 0.02));
		LeftStep->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	}
	Steep->SetCollisionEnabled(ECollisionEnabled::NoCollision);

	const FVector Lane(1500., 500., 0.);
	const auto Step = [&](double Z)
	{
		return BodySupportFixture::AddBox(*Desktop, Lane + FVector(0., 40., Z / 2.), FVector(60., 26., Z / 2.),
			FRotator::ZeroRotator, ECC_Pawn);
	};
	auto* Box = Step(3.);
	const auto Check = [&](double LiftL, double LiftR, double Balance, double Expected)
	{
		Prepare(Lane, LiftL, LiftR);
		Params.BodyBalance = Balance;
		const auto Result = IK->CalculateLegsIK(Params);
		Params.bResetLegInterpolation = false;
		TestTrue(FString::Printf(TEXT("Support %.3f cm matches %.3f"), Result.RequestedSupportZ, Expected),
			FMath::IsNearlyEqual(Result.RequestedSupportZ, Expected, 0.02));
		return Result;
	};
	Check(0., 0., -1., 0.);
	const double PlantedZ = Sample.SmoothedZ;
	Check(0., 8., -1., 0.);
	TestTrue(TEXT("Toe-off keeps the requested lift and applies the same world Z filter"), FMath::IsNearlyEqual(Sample.RequestedZ, 8., 0.02)
		&& FMath::IsNearlyEqual(Sample.SmoothedZ, FMath::Lerp(PlantedZ, 8., Sample.FootAlpha), 0.02));
	Box->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Box = Step(10.);
	Params.bResetLegInterpolation = true;
	Check(0., 20., -1., 0.);
	TestTrue(TEXT("Swing preserves 20 cm authored lift over a 10 cm obstacle"), FMath::IsNearlyEqual(Sample.RequestedZ, 20., 0.1));
	Box->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Box = Step(20.);
	Check(0., 8., -1., 0.);
	TestTrue(TEXT("An obstacle raises a swing target independently of its share"),
		FMath::IsNearlyEqual(Sample.RequestedZ, 20., 0.1) && !Sample.SupportAnkle.IsSet());
	Box->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Box = Step(30.);
	Check(0., 20., -1., 0.);
	TestTrue(TEXT("A 30 cm obstacle raises a 20 cm swing"), FMath::IsNearlyEqual(Sample.RequestedZ, 30., 0.1));
	for (double LeftLift : {0., 8.})
		for (double RightLift : {0., 8.})
			Check(LeftLift, RightLift, -0.4, 9.);

	Params.bResetLegInterpolation = true;
	const auto Flight = Check(8., 8., 1., 30.);
	TestTrue(TEXT("The first airborne pose over a grounded capsule follows the curve without pinning a foot"),
		!Flight.Support.LeftAnkle.IsSet() && !Flight.Support.RightAnkle.IsSet()
		&& FMath::IsNearlyEqual(Sample.RequestedZ, 38., 0.02));
	TestFalse(TEXT("Tie retains previous right primary"), Check(0., 0., 0., 15.).Support.bLeftPrimary);
	{
		TGuardValue<float> Stationary(IK->FootSupportStationarySpeed, 5.f);
		TGuardValue<float> Contact(IK->AnimatedSoleContactTolerance, 2.f);
		Movement->Velocity = FVector(IK->FootSupportStationarySpeed, 0., 0.);
		TestTrue(TEXT("First stopped frame uses the lower box"), Check(8., 0., 1., 0.).Support.bLeftPrimary);
		Movement->Velocity.X += 0.1;
		TestTrue(TEXT("Contact includes the component tolerance"),
			Check(0., IK->AnimatedSoleContactTolerance, 1., 30.).Support.RightAnkle.IsSet());
		TestFalse(TEXT("Swing begins above the component tolerance"),
			Check(0., IK->AnimatedSoleContactTolerance + 0.1, 1., 30.).Support.RightAnkle.IsSet());
	}
	Prepare(Lane + FVector::UpVector * 30., 0., 8.);
	const auto Raised = IK->CalculateLegsIK(Params);
	TestTrue(TEXT("Stepping the capsule preserves curve-weighted world support"),
		FMath::IsNearlyEqual(Raised.RequestedSupportZ, 30., 0.02));

	Movement->Velocity = FVector(150., 0., 0.);
	for (int32 Rate : {60, 90})
	{
		TGuardValue<float> TimeStep(Scene.World->DeltaTimeSeconds, 1.f / Rate);
		for (float Speed : {12.f, 20.f})
		{
			TGuardValue<float> Pelvis(IK->PelvisInterpolationSpeed, Speed);
			double Previous = 0.;
			const auto Advance = [&](double LeftLift, double RightLift, double Balance, double Target)
			{
				const auto Result = Check(LeftLift, RightLift, Balance, Target);
				TestTrue(TEXT("Animation contact controls only the planted targets"), Result.Support.LeftAnkle.IsSet() == (LeftLift == 0.)
					&& Result.Support.RightAnkle.IsSet() == (RightLift == 0.));
				if (LeftLift == 0. && RightLift == 0.)
					TestTrue(TEXT("Double support preserves both sole targets"), FMath::IsNearlyZero(IK->GetLastSweep(true).RequestedZ, 0.02)
						&& FMath::IsNearlyEqual(Sample.RequestedZ, 30., 0.02));
				Previous = FMath::Lerp(Previous, Sample.TargetWorldZ, Speed / Rate);
				const double Applied = Result.RootTransform.GetLocation().Z;
				TestTrue(FString::Printf(TEXT("%d Hz, rate %.1f, bounded target %.2f cm, expected %.3f, got %.3f"),
					Rate, Speed, Sample.TargetWorldZ, Previous, Applied),
					FMath::IsNearlyEqual(Applied, Previous, 0.02));
			};
			const auto Start = [&]
			{
				Params.bResetLegInterpolation = true;
				Previous = 0.;
				Advance(0., 8., -1., 0.);
			};
			Start();
			for (int32 Index = 0; Index <= 4; ++Index)
				Advance(0., 8., -1. + 0.5 * Index, 7.5 * Index);
			Advance(0., 0., -0.5, 7.5);
			for (bool bFlight : {false, true})
			{
				Start();
				Advance(8., bFlight ? 8. : 0., 1., 30.);
				Advance(0., 8., -1., 0.);
			}
			Start();
			Advance(0., 0., 0., 15.);
			Advance(8., 0., 1., 30.);
			TGuardValue<FVector> Stop(Movement->Velocity, FVector::ZeroVector);
			Advance(0., 0., 1., 0.);
		}

		TGuardValue<float> ReachPercent(IK->MaximumLegIKReachPercent, 99.f);
		// With vertical 84 cm legs and 72 cm between hip and ankle, the highest
		// feasible pelvis shift is the filtered sole height plus this margin.
		const double Margin = 84. * IK->MaximumLegIKReachPercent / 100. - 72.;
		const double FootStep = IK->FeetInterpolationSpeed / Rate;
		const double BodyStep = IK->PelvisInterpolationSpeed / Rate;
		const auto& Lower = IK->GetLastSweep(true);
		Params.bResetLegInterpolation = true;
		const auto Weighted = Check(0., 0., 0.5, 22.5);
		const double Proposal = 0.75 * (Margin + 30. * FootStep);
		const double Desired = (Margin - Proposal) * 0.5;
		TestTrue(TEXT("Both proposals constrain the moving pelvis with smooth half-load influence"),
			FMath::IsNearlyEqual(Weighted.RootTransform.GetLocation().Z, Proposal + Desired, 0.02)
			&& FMath::IsNearlyEqual(Sample.SmoothedZ, 30. * FootStep, 0.01)
			&& FMath::IsNearlyEqual(Lower.PelvisRequest, Desired, 0.02)
			&& Lower.LimitedZ > Lower.SmoothedZ
			&& Weighted.PelvisTravel.IsSet()
			&& Weighted.PelvisTravel->Constrain(8.) == 0.);
		const auto Returning = Check(0., 0., -1., 0.);
		TestTrue(TEXT("The returning sole starts from the filtered control while the constraint fades"),
			FMath::IsNearlyZero(Lower.SmoothedZ, 0.01)
			&& FMath::IsNearlyZero(Lower.PelvisRequest, 0.01)
			&& FMath::IsNearlyEqual(Lower.PelvisAdjust, Desired * (1. - BodyStep), 0.01)
			&& FMath::IsNearlyEqual(Returning.RootTransform.GetLocation().Z, (Proposal + Desired) * (1. - BodyStep), 0.02));
		Params.bResetLegInterpolation = true;
		Check(0., 0., -1., 0.);
		Params.PreviousSoleZ[1] = 31.;
		const auto Swing = Check(0., 8., 0.5, 22.5);
		Params.PreviousSoleZ[1].Reset();
		const double ReleasedZ = FMath::Lerp(30. * FootStep, 31., FootStep);
		const double SwingProposal = 0.75 * (Margin + ReleasedZ);
		const double SwingCorrection = 0.5 * (Margin - SwingProposal);
		TestTrue(TEXT("The released leg still proposes reach at its filtered control"),
			Sample.bReleased && !Sample.SupportAnkle.IsSet()
			&& FMath::IsNearlyEqual(Sample.RequestedZ, 31., 0.01)
			&& FMath::IsNearlyEqual(Sample.SmoothedZ, ReleasedZ, 0.01)
			&& FMath::IsNearlyEqual(Swing.RootTransform.GetLocation().Z, BodyStep * (SwingProposal + SwingCorrection), 0.02));

		Params.bResetLegInterpolation = true;
		for (int32 Frame = 0; Frame < Rate / 2; ++Frame)
			Check(0., 0., -1., 0.);
		auto* Side = BodySupportFixture::AddBox(*Desktop, Lane + FVector(-20., -40., 35.),
			FVector(10., 26., 4.), FRotator(60., 0., 0.), ECC_Pawn);
		Check(0., 0., -1., 0.);
		TestTrue(TEXT("A side hit raises the sole without supporting it"),
			Lower.Hit.GetComponent() == Side && Lower.Clearance.IsSet() && !Lower.SupportAnkle.IsSet());
		const double ReturningZ = Lower.SmoothedZ * (1. - FootStep);
		Side->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		const auto Landing = Check(0., 0., 0.5, 22.5);
		const double Correction = 0.5 * (Margin + ReturningZ - 22.5);
		TestTrue(TEXT("On landing the stance correction uses the returning ankle, even before it reaches the floor"),
			Lower.SupportAnkle.IsSet() && FMath::IsNearlyZero(Lower.RequestedZ, 0.01)
			&& FMath::IsNearlyEqual(Lower.SupportAnkle->Z, 8. + ReturningZ, 0.01)
			&& FMath::IsNearlyEqual(Lower.PelvisRequest, Correction, 0.01)
			&& FMath::IsNearlyEqual(Landing.RootTransform.GetLocation().Z, BodyStep * (22.5 + Correction), 0.02));
		Check(0., 0., -1., 0.);
		TestTrue(TEXT("Reach limiting does not feed back into the next control"), Lower.SweepCount == 1
			&& Sample.SweepCount == 1
			&& FMath::IsNearlyEqual(Lower.SmoothedZ, ReturningZ * (1. - FootStep), 0.01));

		Params.bResetLegInterpolation = true;
		for (int32 Frame = 0; Frame < Rate / 2; ++Frame)
			Check(0., 0., -1., 0.);
		Check(0., 0., 0., 15.);
		TestTrue(TEXT("Equal shares apply the full supported range"),
			FMath::IsNearlyEqual(Lower.PelvisRequest, Margin - 15., 0.02));
		const double LastZ = Sample.SmoothedZ;
		Params.bHasMovementPhase = false;
		Check(0., 0., 1., 0.);
		TestTrue(TEXT("Phase loss drops the moving correction and preserves filter history"),
			!Sample.bMovingSolve && FMath::IsNearlyZero(Sample.PelvisAdjust)
			&& FMath::IsNearlyEqual(Sample.SmoothedZ, FMath::Lerp(LastZ, 30., Sample.FootAlpha), 0.01));
		Params.bHasMovementPhase = true;
	}
	Box->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	const auto* ScaleProperty = FindFieldChecked<FFloatProperty>(ABasicPlayer::StaticClass(), TEXT("PlayerScaleRatio"));
	const float SavedScale = Desktop->GetScaleRatio();
	for (int32 Rate : {60, 90})
	for (float Scale : {0.75f, 1.f, 1.5f})
	for (bool bLeft : {true, false})
	{
		TGuardValue<float> TimeStep(Scene.World->DeltaTimeSeconds, 1.f / Rate);
		ScaleProperty->SetPropertyValue_InContainer(Desktop, Scale);
		const double Band = IK->AnimatedSoleContactTolerance * Scale;
		const auto& Foot = IK->GetLastSweep(bLeft);
		const auto MoveSole = [&](double Lift, float Load, bool bReset = false, double BaseHeight = 0.)
		{
			Prepare(Lane + FVector::UpVector * BaseHeight, bLeft ? Lift : 0., bLeft ? 0. : Lift);
			Params.BodyBalance = bLeft ? -Load : Load;
			Params.bResetLegInterpolation = bReset;
			IK->CalculateLegsIK(Params);
		};
		MoveSole(0., 0.f, true);
		MoveSole(Band * 0.2, -0.1f);
		TestTrue(TEXT("One unloading frame retains contact"), Foot.bStance && Foot.SupportAnkle.IsSet());
		MoveSole(Band * 0.3, 0.3f);
		MoveSole(Band * 0.4, 0.2f);
		TestTrue(TEXT("Reloading restarts confirmation"), Foot.bStance);
		Params.PreviousSoleZ[bLeft ? 0 : 1] = 4.;
		MoveSole(Band * 0.6, 0.1f);
		TestTrue(TEXT("Two uninterrupted frames release from the last successful toe"),
			Foot.bReleased && !Foot.SupportAnkle.IsSet() && FMath::IsNearlyEqual(Foot.RequestedZ, 4., 0.01));
		Params.PreviousSoleZ[bLeft ? 0 : 1].Reset();
		MoveSole(Band * 0.3, 0.2f);
		TestFalse(TEXT("No second contact inside the same band"), Foot.bStance);
		MoveSole(Band + 0.1, 0.2f);
		MoveSole(Band, 0.2f);
		TestTrue(TEXT("Descending back into the band rearms stance"), Foot.bStance && Foot.SupportAnkle.IsSet());
		MoveSole(Band + 0.1, 0.3f);
		TestTrue(TEXT("Leaving the contact band releases even while loading"), Foot.bReleased);
		MoveSole(0., 0.5f, true);
		MoveSole(Band * 0.25, 0.4f);
		MoveSole(Band * 0.25, 0.3f, false, 2.);
		TestTrue(TEXT("Raising the base alone cannot release contact"), Foot.bStance);
		ScaleProperty->SetPropertyValue_InContainer(Desktop, Scale * 1.01f);
		MoveSole(Band * 0.8, 0.1f);
		TestTrue(TEXT("Scale changes seed the filter from the new pose"),
			Foot.bStance && FMath::IsNearlyEqual(Foot.SmoothedZ, Band * 0.8 * (1. - Foot.FootAlpha), 0.01));
	}
	ScaleProperty->SetPropertyValue_InContainer(Desktop, SavedScale);
	for (int32 Rate : {60, 90})
	{
		TGuardValue<float> TimeStep(Scene.World->DeltaTimeSeconds, 1.f / Rate);
		Params.bResetLegInterpolation = true;
		TGuardValue<float> Pelvis(IK->PelvisInterpolationSpeed, 20.f);
		Check(0., 0., 1., 0.);
		Box = Step(25.);
		double Previous = 0.;
		for (int32 Frame = 0; Frame < Rate / 5; ++Frame)
		{
			const double Height = Check(0., 0., 1., 25.).RootTransform.GetLocation().Z;
			const double Target = FMath::Min(25., Sample.SmoothedZ + 84. * IK->MaximumLegIKReachPercent / 100. - 72.);
			TestTrue(TEXT("Body advances from its previous world height toward the reachable height"),
				FMath::IsNearlyEqual(Height, FMath::Lerp(Previous, Target, 20. / Rate), 0.02));
			TestTrue(TEXT("World support rises monotonically"), Height >= Previous && Height <= 25.1);
			Previous = Height;
		}
		TestTrue(TEXT("25 cm step converges within 0.20 seconds"), Previous >= 22.5);
		Box->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	}
	Box = Step(30.);
	Prepare(Lane, 0., 0.);
	Params.bResetLegInterpolation = true;
	const auto BeforeLoss = IK->CalculateLegsIK(Params);
	Params.bResetLegInterpolation = false;
	Ramp->SetCollisionResponseToChannel(ECC_Visibility, ECR_Ignore);
	Prepare(Lane + FVector::UpVector * 80., 0., 0.);
	Params.BodyBalance = -1.f;
	const auto Miss = IK->CalculateLegsIK(Params);
	TestTrue(TEXT("A single hit supplies the full height even with zero curve weight"), !Miss.Support.LeftAnkle.IsSet()
		&& Miss.Support.RightAnkle.IsSet() && FMath::IsNearlyEqual(Miss.RequestedSupportZ, 30., 0.02));
	Prepare(Base, 8., 8.);
	const auto OneSwingHit = IK->CalculateLegsIK(Params);
	TestTrue(TEXT("A single hit remains valid in swing"), !OneSwingHit.Support.RightAnkle.IsSet()
		&& FMath::IsNearlyEqual(OneSwingHit.RequestedSupportZ, 30., 0.02));
	Box->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	const auto Lost = IK->CalculateLegsIK(Params);
	TestTrue(TEXT("No contacts ease toward the movement floor"), !Lost.Support.RightAnkle.IsSet()
		&& !FMath::IsNearlyEqual(Lost.RequestedSupportZ, BeforeLoss.RequestedSupportZ, 0.1)
		&& !FMath::IsNearlyEqual(*Lost.ViewSupportZ, Lost.RequestedSupportZ, 0.1));
	Params.bResetLegInterpolation = true;
	Prepare(Base, 8., 8.);
	const auto FirstFlight = IK->CalculateLegsIK(Params);
	TestTrue(TEXT("Missing both hits in swing initializes from the movement floor"),
		FMath::IsNearlyEqual(FirstFlight.RequestedSupportZ, Lost.RequestedSupportZ, 0.1));
	auto& FloorHit = Movement->CurrentFloor.HitResult;
	Prepare(Desktop->GetMesh()->GetComponentLocation(), 0., 0.);
	// Feed both calculators the same skeleton, support samples, floor and movement history.
	auto* VRIK = Scene.Player->FindComponentByClass<ULegsIKComponent>();
	Ramp->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
	Desktop->SetActorEnableCollision(false);
	Scene.Player->SetActorEnableCollision(false);
	Scene.Player->SetActorLocation(Desktop->GetActorLocation());
	const auto* Ratio = FindFProperty<FFloatProperty>(ABasicPlayer::StaticClass(), TEXT("PlayerScaleRatio"));
	Ratio->SetPropertyValue_InContainer(Scene.Player, Desktop->GetScaleRatio());
	const auto* VRClass = LoadClass<AVRPlayer>(nullptr, TEXT("/Game/Player/BP_VRPlayer.BP_VRPlayer_C"));
	const auto* Template = VRClass ? VRClass->GetDefaultObject<AVRPlayer>()->FindComponentByClass<ULegsIKComponent>() : nullptr;
	if (!TestTrue(TEXT("VR fixture and saved component exist"), VRIK && Template))
		return false;
	// The native tracking fixture does not inherit Blueprint component overrides.
	VRIK->FeetInterpolationSpeed = Template->FeetInterpolationSpeed;
	VRIK->PelvisInterpolationSpeed = Template->PelvisInterpolationSpeed;
	Scene.Movement->SetMovementMode(MOVE_Walking);
	Scene.Movement->Velocity = Movement->Velocity;
	Scene.Movement->CurrentFloor = Movement->CurrentFloor;
	const FVector RampBase = Base;
	Prepare(Lane, 0., 0.);
	{
		TGuardValue<float> FlatLimit(IK->MaximumFootHeightDifferencePercent, 30.f);
		TGuardValue<float> VRLimit(VRIK->MaximumFootHeightDifferencePercent, 40.f);
		Box->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
		const auto Flat = IK->CalculateLegsIK(Params);
		const auto VR = VRIK->CalculateLegsIK(Params);
		TestTrue(TEXT("The same 30 cm split exceeds only the Flat component's limit"),
			Flat.bTerrainSuspended && !VR.bTerrainSuspended
			&& VR.Support.LeftAnkle.IsSet() && VR.Support.RightAnkle.IsSet());
		Box->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	}
	for (int32 Rate : {60, 90})
	{
		TGuardValue<float> TimeStep(Scene.World->DeltaTimeSeconds, 1.f / Rate);
		Params.bResetLegInterpolation = true;
		IK->CalculateLegsIK(Params);
		VRIK->CalculateLegsIK(Params);
		Params.bResetLegInterpolation = false;
		Box->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
		// Interleave the players in opposite directions to expose shared timing history.
		Scene.Movement->Velocity = -Movement->Velocity;
		for (float Balance : {-0.5f, 0.f, 1.f, -1.f})
		{
			Params.BodyBalance = Balance;
			for (auto* Solver : {IK, VRIK})
			{
				const double View = Solver->GetLastViewSupportZ();
				const double Foot = Solver->GetLastSweep(false).SmoothedZ;
				const double PreviousTiming = Solver->GetLastSweep(false).TerrainOffsetFrames;
				const double Target = 15. * (1. + Balance);
				const double BodyStep = FMath::Min(1.f, Solver->PelvisInterpolationSpeed / Rate);
				const double FootStep = FMath::Min(1.f, Solver->FeetInterpolationSpeed / Rate);
				const auto Result = Solver->CalculateLegsIK(Params);
				const auto& L = Solver->GetLastSweep(true);
				const auto& R = Solver->GetLastSweep(false);
				const FVector Direction = Solver == IK ? Movement->Velocity : Scene.Movement->Velocity;
				const double Angle = FootSupport::TravelAngle(L.Hit.ImpactPoint, R.Hit.ImpactPoint, Direction);
				const double Timing = FootSupport::FrameOffset(Angle, 0.f, GetDefault<UVRLocomotionSettings>()->SupportDegreesPerFrame);
				TestTrue(TEXT("Terrain timing follows each player's direction and rate"),
					(Solver == IK ? R.TerrainOffsetFrames < 0. : R.TerrainOffsetFrames > 0.)
					&& FMath::IsNearlyEqual(R.TerrainOffsetFrames, FMath::Lerp(PreviousTiming, Timing, BodyStep), 0.001));
				TestTrue(TEXT("Both roles request the same support and planted targets"),
					FMath::IsNearlyEqual(Result.RequestedSupportZ, Target, 0.02)
					&& FMath::IsNearlyZero(Solver->GetLastSweep(true).RequestedZ, 0.02)
					&& FMath::IsNearlyEqual(Solver->GetLastSweep(false).RequestedZ, 30., 0.02));
				TestTrue(TEXT("Each component follows its own rates"),
					FMath::IsNearlyEqual(Solver->GetLastViewSupportZ(), View + (Target - View) * BodyStep, 0.02)
					&& FMath::IsNearlyEqual(Solver->GetLastSweep(false).SmoothedZ, Foot + (30. - Foot) * FootStep, 0.02));
			}
		}
		Box->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	}
	Prepare(RampBase, 0., 0.);
	TGuardValue<float> MatchedPelvis(VRIK->PelvisInterpolationSpeed, IK->PelvisInterpolationSpeed);
	TGuardValue<float> MatchedFeet(VRIK->FeetInterpolationSpeed, IK->FeetInterpolationSpeed);
	Params.bResetLegInterpolation = true;
	Params.Stride = 0.75f;
	double MaxRootError = 0.;
	double MaxFootError = 0.;
	for (int32 Frame = 0; Frame < 90; ++Frame)
	{
		const bool bAirborne = Frame >= 40 && Frame < 60;
		const EMovementMode Mode = bAirborne ? MOVE_Falling : MOVE_Walking;
		Movement->SetMovementMode(Mode);
		Scene.Movement->SetMovementMode(Mode);
		FloorHit.ImpactNormal = Frame < 20 ? FVector::UpVector : Rotation.RotateVector(FVector::UpVector);
		Scene.Movement->CurrentFloor = Movement->CurrentFloor;
		Scene.Movement->Velocity = Movement->Velocity = FVector(-150., 0., 0.);
		Params.BodyBalance = Frame % 2 ? -0.5f : 0.5f;
		Params.AnimatedRootZ = Base.Z + (Frame >= 30 && Frame < 60 ? 8. : 0.);
		Params.bUseFlatBodyPolicy = false;
		const auto Flat = IK->CalculateLegsIK(Params);
		Params.bUseFlatBodyPolicy = true;
		const auto VR = VRIK->CalculateLegsIK(Params);
		Params.bResetLegInterpolation = false;
		const double RootError = FMath::Abs(Flat.RootTransform.GetLocation().Z - VR.RootTransform.GetLocation().Z);
		if (RootError > MaxRootError + 0.02)
			AddInfo(FString::Printf(TEXT("Parity frame %d root %.3f/%.3f left hit %.3f/%.3f right hit %.3f/%.3f"),
				Frame, Flat.RootTransform.GetLocation().Z, VR.RootTransform.GetLocation().Z,
				IK->GetLastSweep(true).Hit.ImpactPoint.Z, VRIK->GetLastSweep(true).Hit.ImpactPoint.Z,
				IK->GetLastSweep(false).Hit.ImpactPoint.Z, VRIK->GetLastSweep(false).Hit.ImpactPoint.Z));
		MaxRootError = FMath::Max(MaxRootError, RootError);
		MaxFootError = FMath::Max3(MaxFootError,
			FVector::Dist(Flat.LeftFootTransform.GetLocation(), VR.LeftFootTransform.GetLocation()),
			FVector::Dist(Flat.RightFootTransform.GetLocation(), VR.RightFootTransform.GetLocation()));
	}
	AddInfo(FString::Printf(TEXT("Matched flat/VR lower-body inputs: root error %.5f, foot error %.5f cm"), MaxRootError, MaxFootError));
	TestTrue(TEXT("Both local modes apply equivalent root and foot corrections"), MaxRootError < 0.02 && MaxFootError < 0.02);

	Prepare(Lane, 0., 0.);
	Box->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
	Params.Stride = 0.f;
	Params.BodyBalance = 0.5f;
	Params.bResetLegInterpolation = true;
	FLegsIKData ReferenceTransfer;
	const auto CheckRelease = [&](ULegsIKComponent& Solver, const TCHAR* Role)
	{
		const auto Legs = Solver.CalculateLegsIK(Params);
		const double SoleZ = Legs.LeftFootTransform.GetLocation().Z + Legs.RootTransform.GetLocation().Z - 8.;
		TestTrue(FString::Printf(TEXT("%s keeps the filtered lower sole before alignment (%.3f cm)"), Role, SoleZ),
			FMath::IsNearlyZero(SoleZ, 0.02) && Solver.GetLastSweep(true).bMovingSolve);
		// Start a new step with matched settings and compare the history-dependent controls too.
		Prepare(Lane, 0., 0.);
		Params.BodyBalance = 0.25f;
		Params.bResetLegInterpolation = true;
		Solver.CalculateLegsIK(Params);
		Prepare(Lane, 0.9, 0.);
		Params.BodyBalance = 0.5f;
		Params.bResetLegInterpolation = false;
		const auto Rising = Solver.CalculateLegsIK(Params);
		if (&Solver == IK)
			ReferenceTransfer = Rising;
		TestTrue(FString::Printf(TEXT("%s follows the same unloading trajectory"), Role),
			Rising.RootTransform.GetLocation().Equals(ReferenceTransfer.RootTransform.GetLocation(), 0.02)
			&& Rising.LeftFootTransform.GetLocation().Equals(ReferenceTransfer.LeftFootTransform.GetLocation(), 0.02)
			&& Rising.RightFootTransform.GetLocation().Equals(ReferenceTransfer.RightFootTransform.GetLocation(), 0.02)
			&& FMath::IsNearlyEqual(Rising.RequestedSupportZ, ReferenceTransfer.RequestedSupportZ, 0.02));
		Prepare(Lane, 0., 0.);
		Params.bResetLegInterpolation = true;
	};
	CheckRelease(*IK, TEXT("Flat"));
	CheckRelease(*VRIK, TEXT("Local VR"));
	Scene.Player->GetController()->UnPossess();
	Scene.Movement->Velocity = Movement->Velocity;
	CheckRelease(*VRIK, TEXT("Nonlocal authority"));
	Scene.Player->SetRole(ROLE_SimulatedProxy);
	FindFieldChecked<FByteProperty>(ACharacter::StaticClass(), TEXT("ReplicatedMovementMode"))->SetPropertyValue_InContainer(
		Scene.Player, Scene.Movement->PackNetworkMovementMode());
	CheckRelease(*VRIK, TEXT("Simulated proxy"));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLegTraceTransitionsTest, "VRShooter.Movement.BodyMesh.LegTraceTransitions",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FLegTraceTransitionsTest::RunTest(const FString& Parameters)
{
	FRoomScaleWorld Scene(true, true);
	auto* IK = Scene.Player->FindComponentByClass<ULegsIKComponent>();
	if (!TestTrue(TEXT("Grounded fixture with gameplay rates"), IK
		&& Scene.Movement->IsMovingOnGround()
		&& IK->FeetInterpolationSpeed == 20.f
		&& IK->PelvisInterpolationSpeed == 17.f))
		return false;

	// Keep the capsule on the floor while removing only the surfaces visible to the foot sweeps.
	Scene.Ground->SetCollisionResponseToChannel(ECC_Visibility, ECR_Ignore);
	Scene.Movement->ResetPresentationMotion();
	Scene.Movement->Velocity = FVector(150., 0., 0.);
	const FVector Base(800., 500., 0.);
	const auto Surface = [&](double Y, double Z)
	{
		return BodySupportFixture::AddBox(*Scene.Player, Base + FVector(0., Y, Z - 2.),
			FVector(50., 30., 2.), FRotator::ZeroRotator, ECC_Pawn);
	};
	auto* Low = Surface(-50., 0.);
	auto* Step = Surface(50., 10.);
	auto* Tall = Surface(50., 30.);
	const auto Place = [&](FSocketParams& Leg, double Y)
	{
		Leg.FootLocalTransform.SetLocation(FVector(0., Y, 8.));
		Leg.FootWorldTransform.SetLocation(Base + Leg.FootLocalTransform.GetLocation());
		Leg.Geometry = FLegIKGeometry{Leg.FootWorldTransform.GetLocation() + 72. * FVector::UpVector,
			FVector(0., 0., -8.), 42., 42., 84.};
	};
	FIKParams Params;
	Params.MeshTransform.SetLocation(Base);
	Params.bHasMovementPhase = true;
	for (int32 Rate : {60, 90})
	for (float Speed : {13.f, 17.f})
	for (bool bLeft : {true, false})
	{
		TGuardValue<float> TimeStep(Scene.World->DeltaTimeSeconds, 1.f / Rate);
		TGuardValue<float> BodyRate(IK->PelvisInterpolationSpeed, Speed);
		TGuardValue<float> FootRate(IK->FeetInterpolationSpeed, Speed == 13.f ? 15.f : 20.f);
		const double Alpha = IK->PelvisInterpolationSpeed / Rate;
		const double FootAlpha = IK->FeetInterpolationSpeed / Rate;
		const FString Label = FString::Printf(TEXT("%s at %d Hz, rate %.0f"), bLeft ? TEXT("Left") : TEXT("Right"), Rate, Speed);
		Params.BodyBalance = bLeft ? -1.f : 1.f;
		Place(Params.LeftFoot, bLeft ? 50. : -50.);
		Place(Params.RightFoot, bLeft ? -50. : 50.);
		const auto& Upper = IK->GetLastSweep(bLeft);
		const auto& Lower = IK->GetLastSweep(!bLeft);
		IK->ResetLegInterpolation();
		Step->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Tall->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		double Root = IK->CalculateLegsIK(Params).RootTransform.GetLocation().Z;
		TestTrue(Label + TEXT(" starts with only the low surface"), Lower.Hit.GetComponent() == Low
			&& !Upper.Clearance.IsSet() && FMath::IsNearlyZero(Root, 0.02));
		const auto Check = [&](const TCHAR* Event, UBoxComponent* Hit, double Target, bool bSuspended = false)
		{
			const double Expected = FMath::Lerp(Root, Target, Alpha);
			const double Sole = Upper.SmoothedZ;
			const auto Result = IK->CalculateLegsIK(Params);
			Root = Result.RootTransform.GetLocation().Z;
			const bool bMoving = Params.bHasMovementPhase && !Scene.Movement->Velocity.IsZero();
			TestTrue(FString::Printf(TEXT("%s %s root %.4f, expected %.4f"), *Label, Event, Root, Expected),
				FMath::IsNearlyEqual(Root, Expected, 0.02)
				&& FMath::IsNearlyEqual(Upper.TargetWorldZ, Target, 0.02)
				&& FMath::IsNearlyEqual(Upper.PelvisOffset, Root, 0.02)
				&& Upper.Clearance.IsSet() == (Hit != nullptr)
				&& Upper.Hit.GetComponent() == Hit
				&& Lower.Hit.GetComponent() == Low
				&& Result.bTerrainSuspended == bSuspended
				&& Upper.bMovingSolve == (bMoving && Hit && !bSuspended)
				&& FMath::IsNearlyEqual(Upper.SmoothedZ, FMath::Lerp(Sole, Upper.RequestedZ, FootAlpha), 0.02));
		};
		Step->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
		Check(TEXT("recover 10 cm"), Step, 10.);
		TestTrue(Label + TEXT(" applies the new foot request once"), FMath::IsNearlyEqual(Upper.SmoothedZ, 10. * FootAlpha, 0.02));
		Params.bHasMovementPhase = false;
		Check(TEXT("stop during recovery"), Step, 0.);
		Params.bHasMovementPhase = true;
		Check(TEXT("resume movement during recovery"), Step, 10.);
		for (int32 Frame = 0; Frame < Rate; ++Frame)
			Root = IK->CalculateLegsIK(Params).RootTransform.GetLocation().Z;
		TestTrue(Label + TEXT(" settled on step"), FMath::IsNearlyEqual(Root, 10., 0.02));
		// No change in sweep availability. Only the movement solver changes.
		Scene.Movement->Velocity = FVector::ZeroVector;
		Check(TEXT("stop on two hits"), Step, 0.);
		Scene.Movement->Velocity = FVector(-150., 0., 0.);
		Check(TEXT("reverse after one stopped frame"), Step, 10.);
		Params.bHasMovementPhase = false;
		Check(TEXT("lose phase"), Step, 0.);
		for (int32 Frame = 0; Frame < Rate; ++Frame)
			Root = IK->CalculateLegsIK(Params).RootTransform.GetLocation().Z;
		TestTrue(Label + TEXT(" settled at rest"), FMath::IsNearlyZero(Root, 0.02));
		Params.bHasMovementPhase = true;
		Check(TEXT("start on two hits"), Step, 10.);
		Step->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Check(TEXT("lose 10 cm"), nullptr, 0.);
		Step->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
		Check(TEXT("return after one miss"), Step, 10.);
		{
			TGuardValue<float> Split(IK->MaximumFootHeightDifferencePercent, 5.f);
			Check(TEXT("suspend"), Step, 0., true);
		}
		Check(TEXT("resume"), Step, 10.);
		Scene.Movement->SetMovementMode(MOVE_Falling);
		const double Takeoff = Root;
		const auto Air = IK->CalculateLegsIK(Params);
		TestTrue(Label + TEXT(" airborne release starts at the applied height"),
			!Upper.SweepCount && !Lower.SweepCount
			&& FMath::IsNearlyEqual(Air.RootTransform.GetLocation().Z, Takeoff * (1. - Alpha), 0.02));
		Scene.Movement->SetMovementMode(MOVE_Walking);
		Scene.Movement->Velocity = FVector(150., 0., 0.);
		Root = Air.RootTransform.GetLocation().Z;
		Check(TEXT("landing continues airborne release"), Step, 10.);

		const double Terrain = FMath::Lerp(Root, 10., Alpha);
		Params.Stride = 1.f;
		Check(TEXT("apply stride in target"), Step, 10. - 2. * Scene.Player->GetScaleRatio());
		Params.Stride = 0.f;
		Scene.Movement->SetMovementMode(MOVE_Falling);
		Root = IK->CalculateLegsIK(Params).RootTransform.GetLocation().Z;
		TestTrue(Label + TEXT("takeoff releases terrain without an unapplied stride offset"),
			FMath::IsNearlyEqual(Root, Terrain * (1. - Alpha), 0.02));
		Scene.Movement->SetMovementMode(MOVE_Walking);
		Scene.Movement->Velocity = FVector(150., 0., 0.);
		Check(TEXT("land without stride"), Step, 10.);

		Step->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		IK->ResetLegInterpolation();
		Root = IK->CalculateLegsIK(Params).RootTransform.GetLocation().Z;
		TestTrue(Label + TEXT(" reset clears transition"), FMath::IsNearlyZero(Root, 0.02) && FMath::IsNearlyZero(Upper.SmoothedZ, 0.02));
		Tall->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
		const double SpareReach = 84. * IK->MaximumLegIKReachPercent / 100. - 72.;
		Check(TEXT("one high hit"), Tall, 30. * FootAlpha + SpareReach);
		Tall->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Check(TEXT("lose high hit"), nullptr, 0.);
		for (int32 Frame = 0; Frame < Rate; ++Frame)
		{
			const double Previous = Root;
			Root = IK->CalculateLegsIK(Params).RootTransform.GetLocation().Z;
			if (!TestTrue(Label + TEXT(" no rebound after losing high hit"), Root >= -0.001 && Root <= Previous + 0.001))
				break;
		}
		TestTrue(Label + TEXT(" settles on remaining support"), FMath::IsNearlyZero(Root, 0.02));
	}

	// The shifted load puts the root at 10 cm while the eye reference starts at 5 cm.
	const FPelvisTravel Moving{0., 0., 1.};
	const FPelvisTravel Limit{-72., 11.16, 1.};
	const FPelvisTravel Wider{-72., 21.16, 1.};
	for (int32 Rate : {60, 90})
	{
		const double Alpha = IK->PelvisInterpolationSpeed / Rate;
		const double Weight = 1. - Alpha;
		const double Stopped = FBodyViewSplit{6., 0.}.Resolve(6., Weight, Limit, 0.);
		const FBodyViewSplit Restart{6., Stopped};
		TestTrue(TEXT("A single stopped frame moves only the new share, with no inherited split after a reset"),
			FMath::IsNearlyEqual(Stopped, 6. * Alpha, 0.001)
			&& FMath::IsNearlyEqual(Restart.Resolve(6., Weight, Moving, 0.), Weight * Stopped, 0.001)
			&& FMath::IsNearlyEqual(Restart.Resolve(8., Weight, {}, 0.), 8. - Weight * (6. - Stopped), 0.001)
			&& FMath::IsNearlyEqual(Restart.Resolve(15., 0., Limit, 0.), 11.16, 0.001));

		FBodyViewSplit Split{5., 0.};
		FBodyViewSplit Standing{15., 11.16};
		FBodyViewSplit High{15., 15.};
		double Remaining = 1.;
		double MaxError = 0.;
		for (int32 Frame = 0; Frame < Rate; ++Frame)
		{
			Remaining *= Weight;
			const double RootZ = 10. * Remaining;
			const double Delta = 10. + 5. * Remaining - RootZ;
			Split = {Delta, Split.Resolve(Delta, Weight, Limit, 0.)};
			MaxError = FMath::Max(MaxError, FMath::Abs(RootZ + Split.PelvisZ - 10.));

			// Losing the low support widens travel, regaining it restores the binding upper limit.
			Standing.PelvisZ = Standing.Resolve(15., Weight, Wider, 0.);
			High.PelvisZ = High.Resolve(15., Weight, Limit, 0.);
			MaxError = FMath::Max(MaxError, FMath::Abs(Standing.PelvisZ - FMath::Lerp(15., 11.16, Remaining)));
			MaxError = FMath::Max(MaxError, FMath::Abs(High.PelvisZ - FMath::Lerp(11.16, 15., Remaining)));
		}
		TestTrue(FString::Printf(TEXT("VR height split at %d Hz, peak error %.5f cm"), Rate, MaxError), MaxError <= 0.02);
	}
	return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FObstacleTimingTest, "VRShooter.Movement.BodyMesh.ObstacleTiming",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FObstacleTimingTest::RunTest(const FString& Parameters)
{
	TGuardValue<uint64> FrameGuard(GFrameCounter, GFrameCounter);
	FRoomScaleWorld Scene(true, true);
	auto* Anim = CastChecked<ULocomotionAnimation>(Scene.Player->GetMesh()->GetAnimInstance());
	auto* IK = Scene.Player->FindComponentByClass<ULegsIKComponent>();
	if (!TestNotNull(TEXT("VR leg solver"), IK))
		return false;

	// Hold a real pose on a changing part of the curve. A manual offset must
	// change the sampled load even when the terrain term is disabled.
	FIKParams Params;
	Params.SupportAnimation = Anim;
	for (int32 Frame = 0; Frame < 180; ++Frame)
	{
		Scene.Player->AddMovementInput(FVector::ForwardVector * (150. / Scene.Movement->GetMaxSpeed()));
		++GFrameCounter;
		Scene.World->Tick(LEVELTICK_All, 1.f / 90.f);
		Params.BodyBalance = IK->GetLastBodyBalance();
		if (Anim->HasCurrentSupportSources() && Anim->HasMovementPhase()
			&& FMath::Abs(Anim->GetSupportBalanceAtOffset(1.25f, Params.BodyBalance) - Anim->GetSupportSources().Direct) > 0.05)
		{
			Params.bHasMovementPhase = true;
			break;
		}
	}
	if (!TestTrue(TEXT("A moving pose with a measurable fractional shift"), Params.bHasMovementPhase))
		return false;

	const FVector Base(800., 500., 0.);
	Params.MeshTransform.SetLocation(Base);
	const auto Place = [&](FSocketParams& Leg, double Sign)
	{
		// Align the sweep centers along the ramp's steepest direction.
		Leg.FootLocalTransform.SetLocation(FVector(Sign * 20., -Sign * IK->GetTraceOffset(), 8.));
		Leg.FootWorldTransform = Leg.FootLocalTransform * Params.MeshTransform;
		Leg.Geometry = FLegIKGeometry{Leg.FootWorldTransform.GetLocation() + 72. * FVector::UpVector,
			FVector(0., 0., -8.), 42., 42., 84.};
	};
	Place(Params.LeftFoot, -1.);
	Place(Params.RightFoot, 1.);
	auto* Ramp = BodySupportFixture::AddBox(*Scene.Player, Base + FVector(0., 0., 20.),
		FVector(75., 60., 3.), FRotator(30., 0., 0.), ECC_Pawn);
	auto* Side = BodySupportFixture::AddBox(*Scene.Player, Base + FVector(20., 0., 38.),
		FVector(10., 26., 4.), FRotator(60., 0., 0.), ECC_Pawn);
	Side->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	auto* Timing = GetMutableDefault<UVRLocomotionSettings>();
	const auto& L = IK->GetLastSweep(true);
	const auto& R = IK->GetLastSweep(false);
	const auto* Ratio = FindFieldChecked<FFloatProperty>(ABasicPlayer::StaticClass(), TEXT("PlayerScaleRatio"));
	const float Scale = Scene.Player->GetScaleRatio();
	Scene.Movement->ResetPresentationMotion();
	auto& Velocity = Scene.Movement->Velocity;
	// Chaos can return different lateral points on the same pair of box faces.
	// Use the measured separation for the expected slope and the perpendicular travel direction.
	Velocity = FVector(150., 0., 0.);
	IK->CalculateLegsIK(Params);
	const FVector Across = R.Hit.ImpactPoint - L.Hit.ImpactPoint;
	if (!TestTrue(TEXT("Both hits ascend the ramp"), L.Hit.GetComponent() == Ramp
		&& R.Hit.GetComponent() == Ramp
		&& Across.X > 0.
		&& Across.Z > 0.))
		return false;
	const double Downhill = FMath::RadiansToDegrees(FMath::Atan2(Across.Z, Across.Size2D())) / 10.;
	for (int32 Rate : {60, 90})
	{
		TGuardValue<float> TimeStep(Scene.World->DeltaTimeSeconds, 1.f / Rate);
		const double Alpha = 17. / Rate;
		const auto Check = [&](const TCHAR* Event, double Frames, bool bActive = true)
		{
			IK->CalculateLegsIK(Params);
			const FString Label = FString::Printf(TEXT("%s at %d Hz, expected %.5f frames, got %.5f"),
				Event, Rate, Frames, R.TerrainOffsetFrames);
			TestTrue(Label, R.bMovingSolve == bActive && FMath::IsNearlyEqual(R.TerrainOffsetFrames, Frames, 0.001));
			if (bActive)
			{
				const auto& Pose = Anim->GetSupportSources();
				const float Offset = float(Frames + Timing->SupportOffsetFrames);
				TestTrue(Label + TEXT(" applies the full manual offset and preserves direct load"),
					FMath::IsNearlyEqual(R.Direct, Pose.Direct, 0.001)
					&& FMath::IsNearlyEqual(R.Shifted, double(Pose.Read(Offset, Params.BodyBalance)), 0.001));
			}
		};
		Velocity = FVector(150., 0., 0.);
		Ramp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		IK->ResetLegInterpolation();
		Check(TEXT("Level"), 0.);
		Ramp->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
		Check(TEXT("First uphill step"), -Downhill * Alpha);
		const double Angle = FootSupport::TravelAngle(FVector::ZeroVector, FRotator(30., 0., 0.).Vector(), Velocity);
		const double First = FootSupport::FrameOffset(Angle, 0.f, 10.f) * R.BodyAlpha;
		TestTrue(TEXT("A 30 degree pair shifts by the first-frame pelvis fraction"),
			FMath::IsNearlyEqual(Angle, 30., 0.001)
			&& FMath::IsNearlyEqual(First, Rate == 90 ? -0.5667 : -0.85, 0.001));
		const double ViewTarget = FMath::Lerp(L.Bottom.Get(-1.), R.Bottom.Get(-1.), (1. + Params.BodyBalance) / 2.);
		TestTrue(TEXT("VR follows unshifted balance at the pelvis rate"),
			FMath::IsNearlyEqual(R.RequestedViewZ, ViewTarget, 0.01)
			&& FMath::IsNearlyEqual(IK->GetLastViewSupportZ(), Alpha * ViewTarget, 0.01));
		for (int32 Frame = 0; Frame < Rate; ++Frame)
			IK->CalculateLegsIK(Params);
		Check(TEXT("Steady uphill"), -Downhill);
		Velocity = FVector(-Across.Y, Across.X, 0.).GetSafeNormal() * 150.;
		Check(TEXT("No leader"), -Downhill * (1. - Alpha));
		Velocity = FVector(-150., 0., 0.);
		const double Reversal = FMath::Lerp(-Downhill * (1. - Alpha), Downhill, Alpha);
		Check(TEXT("Reversal"), Reversal);
		Side->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
		Check(TEXT("Side hit"), Reversal * (1. - Alpha));
		TestTrue(TEXT("Side supplies clearance only"), R.Hit.GetComponent() == Side && R.Clearance.IsSet() && !R.Bottom.IsSet());
		Side->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		{
			TGuardValue<float> Manual(Timing->SupportOffsetFrames, 1.25f);
			Check(TEXT("Restored downhill with manual timing"), FMath::Lerp(Reversal * (1. - Alpha), Downhill, Alpha));
			for (float Divisor : {0.f, -1.f, std::numeric_limits<float>::quiet_NaN()})
			{
				IK->CalculateLegsIK(Params);
				TGuardValue<float> Invalid(Timing->SupportDegreesPerFrame, Divisor);
				Check(TEXT("Only manual timing"), 0.);
			}
		}
		Check(TEXT("Re-enabled terrain timing"), Downhill * Alpha);
		{
			TGuardValue<float> ShortSweep(IK->LegSweepUpPercent, 25.f);
			Check(TEXT("Missed support"), 0., false);
			TestTrue(TEXT("Only the upper clearance was lost"), L.Bottom.IsSet() && !R.Clearance.IsSet());
		}
		Check(TEXT("Seed downhill after miss"), Downhill);
		{
			TGuardValue<float> Split(IK->MaximumFootHeightDifferencePercent, 10.f);
			Check(TEXT("Excessive split"), 0., false);
			TestTrue(TEXT("Suspended on the ramp"), R.bTerrainSuspended);
		}
		Velocity = FVector(150., 0., 0.);
		Check(TEXT("Seed uphill after suspension"), -Downhill);
		Velocity = FVector(IK->FootSupportStationarySpeed * Scale, 0., 0.);
		Check(TEXT("Stationary threshold"), 0., false);
		Velocity = FVector(-150., 0., 0.);
		Check(TEXT("Start downhill"), Downhill);
		Params.bHasMovementPhase = false;
		Check(TEXT("Lost phase"), 0., false);
		Params.bHasMovementPhase = true;
		Velocity.X = 150.;
		Check(TEXT("Resume uphill"), -Downhill);
		Ramp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Ratio->SetPropertyValue_InContainer(Scene.Player, Scale * 1.01f);
		Check(TEXT("Scale change"), 0.);
		Ratio->SetPropertyValue_InContainer(Scene.Player, Scale);
		Ramp->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
		Check(TEXT("Restored scale"), -Downhill);
		Velocity.X = -150.;
		Params.bResetLegInterpolation = true;
		Check(TEXT("Rig reset"), Downhill);
		Params.bResetLegInterpolation = false;
	}
	++GFrameCounter;
	IK->CalculateLegsIK(Params);
	TestTrue(TEXT("Stale sources use the evaluated balance for both loads"), R.Direct == Params.BodyBalance && R.Shifted == R.Direct);
	return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLegTraceScaleTest, "VRShooter.Movement.BodyMesh.LegTraceScale",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FLegTraceScaleTest::RunTest(const FString& Parameters)
{
	FRoomScaleWorld Scene(true);
	UClass* DesktopClass = LoadClass<AFlatScreenPlayer>(nullptr, TEXT("/Game/Player/BP_FlatScreenPlayer.BP_FlatScreenPlayer_C"));
	if (!TestNotNull(TEXT("Desktop player asset"), DesktopClass))
		return false;
	auto* Desktop = Scene.World->SpawnActor<AFlatScreenPlayer>(DesktopClass, FVector(0., 500., 98.), FRotator::ZeroRotator);
	if (!TestNotNull(TEXT("Desktop player"), Desktop))
		return false;
	auto* Controller = Scene.World->SpawnActor<APlayerController>();
	Controller->SetAsLocalPlayerController();
	Controller->Possess(Desktop);
	if (!Desktop->HasActorBegunPlay())
		Desktop->DispatchBeginPlay();
	TGuardValue<uint64> FrameGuard(GFrameCounter, GFrameCounter);
	Scene.Player->TrackingPose.SetLocation(FVector(0., 0., 150.));
	for (int32 Frame = 0; Frame < 40; ++Frame)
	{
		++GFrameCounter;
		Scene.World->Tick(LEVELTICK_All, 1.f / 90.f);
	}

	auto* Mesh = Scene.Player->GetVRBodyMesh();
	auto* Rig = Mesh->GetMeshBodyRig();
	if (!TestNotNull(TEXT("Configured Body rig"), Rig) || !TestNotNull(TEXT("Configured rig hierarchy"), Rig->GetHierarchy()))
		return false;
	const auto& Hierarchy = *Rig->GetHierarchy();
	FBodyRigLegReference Reference;
	FSocketParams ReferenceFoot;
	BodyRigSupport::ReadLeg(Hierarchy, *Mesh, Mesh->GetComponentTransform(), TEXT("foot_l"), TEXT("calf_l"), TEXT("ball_l"), Reference, ReferenceFoot, true);
	if (!TestTrue(TEXT("The reference leg is available"), ReferenceFoot.Geometry.IsSet() && Reference.NominalLength > 0.))
		return false;
	Scene.Player->TrackingPose.SetLocation(FVector(0., 0., 105.));
	for (int32 Frame = 0; Frame < 40; ++Frame)
	{
		++GFrameCounter;
		Scene.World->Tick(LEVELTICK_All, 1.f / 90.f);
	}
	FSocketParams CrouchFoot;
	BodyRigSupport::ReadLeg(Hierarchy, *Mesh, Mesh->GetComponentTransform(), TEXT("foot_l"), TEXT("calf_l"), TEXT("ball_l"), Reference, CrouchFoot);
	TestTrue(TEXT("Standing and crouch share nominal leg length"), CrouchFoot.Geometry.IsSet()
		&& FMath::IsNearlyEqual(CrouchFoot.Geometry->NominalTraceLength, ReferenceFoot.Geometry->NominalTraceLength, 0.001));
	FTransform LargerMesh = Mesh->GetComponentTransform();
	LargerMesh.SetScale3D(LargerMesh.GetScale3D() * 1.5);
	FSocketParams LargerFoot;
	BodyRigSupport::ReadLeg(Hierarchy, *Mesh, LargerMesh, TEXT("foot_l"), TEXT("calf_l"), TEXT("ball_l"), Reference, LargerFoot, true);
	TestTrue(TEXT("A different physical mesh scale updates solver lengths without invalidating the nominal reference"), LargerFoot.Geometry.IsSet()
		&& FMath::IsNearlyEqual(LargerFoot.Geometry->UpperLength, ReferenceFoot.Geometry->UpperLength * 1.5, 0.001)
		&& FMath::IsNearlyEqual(LargerFoot.Geometry->NominalTraceLength, ReferenceFoot.Geometry->NominalTraceLength, 0.001));
	auto* ReplacementMesh = NewObject<USkeletalMeshComponent>();
	BodyRigSupport::ReadLeg(Hierarchy, *ReplacementMesh, FTransform::Identity, TEXT("foot_l"), TEXT("calf_l"), TEXT("ball_l"), Reference, LargerFoot, true);
	TestNull(TEXT("Changing the bound mesh invalidates the reference cache"), Reference.MeshAsset.Get());

	const auto* Ratio = FindFProperty<FFloatProperty>(ABasicPlayer::StaticClass(), TEXT("PlayerScaleRatio"));
	for (ACharacter* Player : {static_cast<ACharacter*>(Desktop), static_cast<ACharacter*>(Scene.Player)})
	{
		auto* IK = Player->FindComponentByClass<ULegsIKComponent>();
		if (!TestNotNull(TEXT("Legs IK component"), IK))
			return false;
		UseDefaultLegTestSettings(*IK);
		double LaneX = Player == Desktop ? 600. : 1700.;
		for (const float Scale : {0.75f, 0.8f, 1.f, 1.5f})
		{
			LaneX += 160.;
			Ratio->SetPropertyValue_InContainer(Player, Scale);
			FIKParams Params;
			Params.bResetLegInterpolation = true;
			const auto Solve = [&](double Level, double Length, bool bSwap = false)
			{
				const FVector Base(LaneX, 0., Level);
				Params.MeshTransform.SetLocation(Base);
				Params.MeshTransform.SetScale3D(FVector(Scale));
				Params.AnimatedRootZ = Base.Z;
				const auto Prepare = [&](FSocketParams& Foot, double Sign, double Ref)
				{
					const FVector Ankle(LaneX, Sign * 55. * Scale, Base.Z + 8. * Scale);
					Foot.FootWorldTransform.SetLocation(Ankle);
					Foot.FootLocalTransform.SetLocation(Params.MeshTransform.InverseTransformPosition(Ankle));
					Foot.Geometry = FLegIKGeometry{Ankle + FVector(0., 0., 70. * Scale), FVector(0., 0., -8. * Scale),
						42. * Scale, 42. * Scale, Ref};
				};
				Prepare(Params.LeftFoot, bSwap ? 1. : -1., Length);
				Prepare(Params.RightFoot, bSwap ? -1. : 1., 90.);
				return IK->CalculateLegsIK(Params);
			};
			const auto MakeSplit = [&](double Height)
			{
				return BodySupportFixture::AddBox(*Player, FVector(LaneX, 55. * Scale, Height / 2.),
					FVector(30., 25. * Scale, Height / 2.), FRotator::ZeroRotator, ECC_Pawn);
			};
			auto* Box = MakeSplit(45.);
			for (double Level : {0., 45.})
			{
				const auto Result = Solve(Level, 85.56);
				const auto& L = IK->GetLastSweep(true);
				const auto& R = IK->GetLastSweep(false);
				TestTrue(TEXT("Both 45 cm fixture levels are in the default sweep"), L.Bottom.IsSet() && R.Bottom.IsSet()
					&& FMath::IsNearlyZero(*L.Bottom, 0.1) && FMath::IsNearlyEqual(*R.Bottom, 45., 0.1));
				TestTrue(TEXT("Default sweep range and geometry scale once"),
					FMath::IsNearlyEqual(Level - (L.End.Z - L.Extent.Z), 85.56 * Scale * 0.8, 0.001)
					&& FMath::IsNearlyEqual(L.Start.Z - L.Extent.Z - Level, 85.56 * Scale * 0.8, 0.001)
					&& L.Extent.Equals(FVector(0.5, 14.5, 5.5) * Scale, 0.001)
					&& FMath::IsNearlyEqual(R.Start.Y - R.AnkleTarget.Y, -8.5 * Scale, 0.001));
				TestEqual(TEXT("Visual reach is independent of trace range"), Result.bTerrainSuspended, Scale < 1.f);
				if (Result.bTerrainSuspended)
					TestTrue(TEXT("Suspended terrain initializes the view at the capsule base"),
						FMath::IsNearlyEqual(Result.ViewSupportZ.Get(-1.), Level, 0.02));
				TestTrue(TEXT("The independent leg reach remains a percentage"), FMath::IsNearlyEqual(Result.GroundedReachFraction.Get(0.), 0.99, 0.001));
			}
			Box->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			Box = MakeSplit(40.);
			for (bool bSwap : {false, true})
			{
				const auto Split = Solve(0., 85.56, bSwap);
				TestEqual(TEXT("40 cm split uses shorter reference leg in both directions"), Split.bTerrainSuspended, Scale < 1.f);
				if (Split.bTerrainSuspended)
					TestTrue(TEXT("Excessive split suspends both feet"), !Split.Support.LeftAnkle.IsSet() && !Split.Support.RightAnkle.IsSet());
			}
			if (Scale == 1.f)
			{
				const double Percent = IK->MaximumFootHeightDifferencePercent;
				TestTrue(TEXT("Just over the limit"), ULegsIKComponent::ExceedsHeightLimit(53.01, 0., 100., Percent));
				TestFalse(TEXT("At the limit"), ULegsIKComponent::ExceedsHeightLimit(0., 53., 100., Percent));
				TestFalse(TEXT("Just under the limit"), ULegsIKComponent::ExceedsHeightLimit(0., 52.99, 100., Percent));
				TGuardValue<float> Up(IK->LegSweepUpPercent, 30.f);
				Solve(0., 85.56);
				TestTrue(TEXT("Shortening upward search only excludes the high level"),
					IK->GetLastSweep(true).Bottom.IsSet() && !IK->GetLastSweep(false).Bottom.IsSet());
				Box->SetCollisionEnabled(ECollisionEnabled::NoCollision);
				Box = MakeSplit(80.);
				TGuardValue<float> Down(IK->LegSweepDownPercent, 100.f);
				TestTrue(TEXT("Extended downward search detects the 80 cm split"), Solve(80., 85.56).bTerrainSuspended);
				Params.bResetLegInterpolation = false;
				Box->SetCollisionEnabled(ECollisionEnabled::NoCollision);
				const auto Recovered = Solve(80., 85.56);
				TestTrue(TEXT("Recovery starts at the last applied height"),
					!Recovered.bTerrainSuspended && IK->GetLastSweep(false).SmoothedZ > 0.1 && IK->GetLastSweep(false).SmoothedZ < 80.);
			}
			Box->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			for (const float Stride : {0.f, 0.5f, 1.f, 0.f})
			{
				Params.Stride = Stride;
				Solve(150., 85.56);
				TestTrue(TEXT("Signed pelvis contribution scales with stride and height"),
					!IK->GetLastSweep(true).Bottom.IsSet()
					&& FMath::IsNearlyEqual(IK->GetLastScaledDefaultPelvisOffset(), -2.f * Scale * Stride, 0.001f));
			}
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBodySupportReachTest, "VRShooter.Movement.BodyMesh.SupportReach",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FBodySupportReachTest::RunTest(const FString& Parameters)
{
	const FLegIKGeometry Left{FVector(0., -10., 130.), FVector::ZeroVector, 40., 45.};
	const FLegIKGeometry Right{FVector(0., 10., 130.), FVector::ZeroVector, 40., 45.};
	FFootSupportTargets Support;
	Support.LeftAnkle = FVector(0., -10., 8.);
	Support.RightAnkle = FVector(0., 10., 53.);
	const FPelvisReach Common = BodyRigSupport::FindPelvisReach(Support, Left, Right);
	TestTrue(TEXT("A 45 cm step has a common range"), Common.Both.IsSet());
	TestEqual(TEXT("The lower foot limits maximum pelvis height"), Common.ClampToSupport(0.), -37.);
	const FPelvisReach Limited = BodyRigSupport::FindPelvisReach(Support, Left, Right, 0.99);
	TestTrue(TEXT("The 99 percent leg can reach both feet with a lower pelvis"),
		Limited.Both.IsSet() && FMath::IsNearlyEqual(Limited.ClampToSupport(0.), -37.85, 0.001));
	Support.RightAnkle->Z = 100.;
	const FPelvisReach Disjoint = BodyRigSupport::FindPelvisReach(Support, Left, Right);
	TestFalse(TEXT("Disjoint vertical ranges cannot support both legs"), Disjoint.Both.IsSet());
	TestEqual(TEXT("The established right support remains feasible"), Disjoint.ClampToSupport(0.), 0.);
	Support.RightAnkle->X = 120.;
	const FPelvisReach Missing = BodyRigSupport::FindPelvisReach(Support, Left, Right);
	TestEqual(TEXT("The other contact takes over when the primary is unreachable horizontally"), Missing.ClampToSupport(0.), -37.);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLegEffectorReachTest, "VRShooter.Movement.BodyMesh.LegEffectorReach",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FLegEffectorReachTest::RunTest(const FString& Parameters)
{
	const FVector Hip(14., -27., 93.);
	const FVector Direction = FVector(2., -4., -8.).GetSafeNormal();
	const FQuat Orientation = FRotator(2., 12., -8.).Quaternion();
	const FTransform Near(Orientation, Hip + Direction * 40.);
	const FTransform Far(Orientation, Hip + Direction * 145., FVector(1., 1., 2.));
	for (const double Fraction : {0.98, 0.99, 1.})
	{
		const double Limit = 85. * Fraction;
		const FTransform Result = BodyRigSupport::LimitEffectorReach(Far, Hip, Limit);
		TestTrue(TEXT("The effector is brought onto the limit along its requested direction"),
			Result.GetLocation().Equals(Hip + Direction * Limit, 0.001));
		TestTrue(TEXT("The target orientation and scale are preserved"),
			Result.GetRotation().Equals(Far.GetRotation()) && Result.GetScale3D().Equals(Far.GetScale3D()));
		TestTrue(TEXT("A reachable effector stays in its original pose"),
			BodyRigSupport::LimitEffectorReach(Near, Hip, Limit).Equals(Near));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLocalVRViewHeightTest, "VRShooter.Movement.RoomScale.LocalVRViewHeight",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FLocalVRViewHeightTest::RunTest(const FString& Parameters)
{
	FRoomScaleWorld Scene(true, true);
	auto* Mesh = Scene.Player->GetVRBodyMesh();
	const FVector2D Heights = FRoomScaleMovementTestAccess::GetIdleViewHeights(Scene.Movement) * Scene.Player->GetScaleRatio();
	AddInfo(FString::Printf(TEXT("Calibrated VR view heights crouch=%.3f stand=%.3f cm"), Heights.X, Heights.Y));
	if (!TestTrue(TEXT("VR defaults configure mesh-owned Body IK"), Mesh->UsesMeshBodyRig())
		|| !TestTrue(TEXT("Both saved idle poses were sampled"), Heights.X > 0. && Heights.Y > Heights.X)
		|| !Scene.SetUpTrackedWrists(*this))
		return false;
	TestTrue(TEXT("Physical midpoint gives a half standing blend"),
		FMath::IsNearlyEqual(Scene.Movement->CalculateStandingFraction((Heights.X + Heights.Y) * 0.5), 0.5f, 0.00001f));

	TGuardValue<uint64> FrameGuard(GFrameCounter, GFrameCounter);
	const auto* Body = Scene.Player->FindComponentByClass<ULegsIKComponent>();
	double MinimumCorrection = TNumericLimits<double>::Max();
	double MaximumCorrection = TNumericLimits<double>::Lowest();
	bool bReachedCeiling = false;
	bool bBelowCeiling = false;
	const float Delta = BodyTestDeltaSeconds();
	const auto Tick = [&](float MoveInput = 0.f)
	{
		if (MoveInput > 0.f)
			Scene.Player->AddMovementInput(FVector::ForwardVector * MoveInput);
		++GFrameCounter;
		Scene.World->Tick(LEVELTICK_All, Delta);
		if (Scene.HasCurrentRigPose() && Mesh->GetIncomingRootWorldZ().IsSet())
		{
			const double Correction = Mesh->GetSocketLocation(TEXT("root")).Z - *Mesh->GetIncomingRootWorldZ();
			MinimumCorrection = FMath::Min(MinimumCorrection, Correction);
			MaximumCorrection = FMath::Max(MaximumCorrection, Correction);
			const double Headroom = Body->GetLastViewSupportZ() + Heights.Y - Scene.Camera->GetComponentLocation().Z;
			bReachedCeiling |= FMath::Abs(Headroom) < 0.02;
			bBelowCeiling |= Headroom > 0.02;
		}
	};
	const double StandingHeight = FMath::Lerp(Heights.X, Heights.Y, 0.85);
	Scene.Player->TrackingPose.SetLocation(FVector(0., 0., StandingHeight));
	double MaxSocketError = 0.;
	double MaxContractError = 0.;
	double MinHeight = TNumericLimits<double>::Max();
	double MaxHeight = TNumericLimits<double>::Lowest();
	double WalkSpeed = 0.;
	double SprintSpeed = 0.;
	bool bSawStrideOffset = false;
	int32 IncorrectFrames = 0;
	for (int32 Frame = 0; Frame < 60; ++Frame)
		Tick();
	for (int32 Frame = 0; Frame < 390; ++Frame)
	{
		const int32 PreviousLegSolves = Body->GetLegSolveCount();
		if (Frame == 150)
			TestTrue(TEXT("The calibrated standing posture permits sprint"), Scene.Movement->UpdateSprintInput(FVector2D(0., 1.), FVector2D(0., 1.), true));
		if (Frame == 300)
			Scene.Movement->StopMovementImmediately();
		if (Frame == 330)
			Scene.Movement->AddRoomScaleTurn(45.f);
		Tick(Frame < 150 ? 0.5f : Frame < 300 ? 1.f : 0.f);
		bSawStrideOffset |= !FMath::IsNearlyZero(Body->GetLastScaledDefaultPelvisOffset());
		double& PeakSpeed = Frame < 150 ? WalkSpeed : SprintSpeed;
		PeakSpeed = FMath::Max(PeakSpeed, Scene.Movement->Velocity.Size2D());
		MaxContractError = FMath::Max(MaxContractError, FMath::Abs(Scene.Camera->GetComponentLocation().Z - Scene.ExpectedBodyViewZ()));
		MinHeight = FMath::Min(MinHeight, Scene.Camera->GetComponentLocation().Z);
		MaxHeight = FMath::Max(MaxHeight, Scene.Camera->GetComponentLocation().Z);
		MaxSocketError = FMath::Max(MaxSocketError,
			FMath::Abs(Scene.Camera->GetComponentLocation().Z - Mesh->GetSocketLocation(Scene.Player->GetVRViewSocketName()).Z));
		IncorrectFrames += Mesh->GetBodyPoseFrame() != GFrameCounter
			|| !Mesh->GetHandsRig()
			|| Mesh->GetHandsRig()->GetLastSolveFrame() != GFrameCounter
			|| Body->GetLegSolveCount() != PreviousLegSolves + 1;
	}
	AddInfo(FString::Printf(TEXT("Level camera height %.4f..%.4f cm, HMD %.4f cm, socket error %.5f cm"),
		MinHeight, MaxHeight, StandingHeight, MaxSocketError));
	TestEqual(TEXT("One Body solve and one matching Hands pose per frame"), IncorrectFrames, 0);
	TestTrue(TEXT("The fixture advances both walking and sprinting"), WalkSpeed > 0. && SprintSpeed > WalkSpeed);
	TestTrue(TEXT("The VR Body solve applies a pelvis offset during locomotion"), bSawStrideOffset);
	TestTrue(TEXT("Camera uses the current solved socket"), MaxSocketError < 0.02);

	TestTrue(TEXT("Camera follows support and calibrated tracking"), MaxContractError < 0.02);
	TestTrue(TEXT("Level gait produces no camera bob"), MaxHeight - MinHeight <= 0.1);
	Scene.Movement->StopMovementImmediately();
	const double CrouchingHeight = FMath::Lerp(Heights.X, Heights.Y, 0.2);
	Scene.Player->TrackingPose.SetLocation(FVector(0., 0., CrouchingHeight));
	for (int32 Frame = 0; Frame < 30; ++Frame)
		Tick();
	TestTrue(TEXT("Physical crouch still moves the camera to the new height"), Scene.Camera->GetComponentLocation().Z < MinHeight && FMath::Abs(Scene.Camera->GetComponentLocation().Z - Scene.ExpectedBodyViewZ()) < 0.02);

	const FVector BeforeStep = Scene.Player->GetActorLocation();
	const double BaseViewZ = Scene.Camera->GetComponentLocation().Z;
	constexpr double StepHeight = 8.;
	auto* Step = CastChecked<UBoxComponent>(Scene.AddBox(
		FVector(BeforeStep.X, BeforeStep.Y, StepHeight * 0.5), FVector(70., 70., StepHeight * 0.5))->GetRootComponent());
	Step->SetCollisionResponseToChannel(ECC_Pawn, ECR_Ignore);
	for (int32 Frame = 0; Frame < 60; ++Frame)
		Tick();
	TestTrue(TEXT("Support raises the crouched eye before the capsule moves"),
		FMath::IsNearlyEqual(Scene.Camera->GetComponentLocation().Z, BaseViewZ + StepHeight, 0.02)
		&& FMath::IsNearlyEqual(Scene.Player->GetActorLocation().Z, BeforeStep.Z, 0.1));

	Step->SetCollisionResponseToChannel(ECC_Pawn, ECR_Block);
	Scene.Player->SetActorLocation(BeforeStep + FVector(0., 0., StepHeight));
	Tick();
	TestTrue(TEXT("Moving the capsule onto the same support avoids a second vertical step"),
		FMath::IsNearlyEqual(Scene.Camera->GetComponentLocation().Z, BaseViewZ + StepHeight, 0.02));

	Scene.Player->Jump();
	bool bJumped = false;
	double JumpViewError = 0.;
	for (int32 Frame = 0; Frame < FMath::CeilToInt(2.f / Delta); ++Frame)
	{
		Tick();
		bJumped |= Scene.Movement->IsFalling();
		JumpViewError = FMath::Max(JumpViewError, FMath::Abs(Scene.Camera->GetComponentLocation().Z - Scene.ExpectedBodyViewZ()));
	}
	Scene.Player->StopJumping();
	TestTrue(TEXT("The jump left the ground and landed"), bJumped && Scene.Movement->IsMovingOnGround());
	TestTrue(TEXT("The eye follows support through jump and landing"), JumpViewError < 0.02);
	TestEqual(TEXT("Landing restores the previous support height"), Scene.Camera->GetComponentLocation().Z, BaseViewZ + StepHeight, 0.1);

	UClass* Alternative = CreatePoseOnlyAnimationClass(Mesh->GetSkeletalMeshAsset()->GetSkeleton());
	if (!TestNotNull(TEXT("Independent Animation Blueprint"), Alternative))
		return false;
	Mesh->SetAnimInstanceClass(Alternative);
	const int32 PreviousLegSolves = Body->GetLegSolveCount();
	Tick();
	TestEqual(TEXT("Replacement graph keeps the component-owned Body solve"), Body->GetLegSolveCount(), PreviousLegSolves + 1);
	TestEqual(TEXT("Replacement graph without locomotion supplies zero pelvis offset"), Body->GetLastScaledDefaultPelvisOffset(), 0.f);
	TestTrue(TEXT("Replacement graph keeps the current Hands solve"),
		Mesh->GetHandsRig() && Mesh->GetHandsRig()->GetLastSolveFrame() == GFrameCounter);
	TestTrue(TEXT("Replacement graph preserves the socket camera handoff"),
		FMath::IsNearlyEqual(Scene.Camera->GetComponentLocation().Z, Mesh->GetSocketLocation(Scene.Player->GetVRViewSocketName()).Z, 0.02));
	const double UnreachableHeight = Heights.Y + (Heights.Y - Heights.X);
	Scene.Player->TrackingPose.SetLocation(FVector(0., 0., UnreachableHeight));
	for (int32 Frame = 0; Frame < 90; ++Frame)
		Tick();
	TestEqual(TEXT("Excessive tracking stops at standing height above support"),
		Scene.Camera->GetComponentLocation().Z, Body->GetLastViewSupportZ() + Heights.Y, 0.02);
	TestTrue(TEXT("The socket follows the bounded camera"),
		FMath::IsNearlyEqual(Scene.Camera->GetComponentLocation().Z, Mesh->GetSocketLocation(Scene.Player->GetVRViewSocketName()).Z, 0.02));
	const FTransform OriginBeforeGap = Scene.Player->GetVROrigin()->GetComponentTransform();
	Mesh->SetComponentTickEnabled(false);
	Tick();
	TestFalse(TEXT("Skipped mesh evaluation has no current solve"), Scene.HasCurrentRigPose());
	TestTrue(TEXT("Skipped solve falls back to the published socket"), FMath::IsNearlyEqual(
		Scene.Camera->GetComponentLocation().Z, Mesh->GetSocketLocation(Scene.Player->GetVRViewSocketName()).Z, 0.02));
	TestTrue(TEXT("Fallback preserves the tracking origin height"), FMath::IsNearlyEqual(
		Scene.Player->GetVROrigin()->GetComponentLocation().Z, OriginBeforeGap.GetLocation().Z, 0.02));
	Mesh->SetComponentTickEnabled(true);
	Scene.Player->TrackingPose.SetLocation(FVector(0., 0., CrouchingHeight));
	Tick();
	TestTrue(TEXT("Fresh crouch pose resumes the solved view"), FMath::IsNearlyEqual(
		Scene.Camera->GetComponentLocation().Z, Scene.ExpectedBodyViewZ(), 0.02));
	AddInfo(FString::Printf(TEXT("Signed Body displacement %.4f..%.4f cm"), MinimumCorrection, MaximumCorrection));
	TestTrue(TEXT("Both displacement signs were exercised"), MinimumCorrection < -0.02 && MaximumCorrection > 0.02);
	TestTrue(TEXT("The view exercised both the ceiling and the free range"), bReachedCeiling && bBelowCeiling);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVRBodyTrackingOriginTest, "VRShooter.Movement.RoomScale.BodyTrackingOrigin",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FVRBodyTrackingOriginTest::RunTest(const FString& Parameters)
{
	FRoomScaleWorld Scene(true);
	if (!Scene.SetUpTrackedWrists(*this, true))
		return false;
	auto* Player = Scene.Player;
	auto* Mesh = Player->GetVRBodyMesh();
	auto* Origin = Player->GetVROrigin();
	auto* Recenter = CastChecked<UXRRecenterTestComponent>(Player->GetXRRecenterComponent());
	Recenter->Snapshot.bActive = true;
	Origin->SetWorldScale3D(FVector(1.15));
	TGuardValue<uint64> FrameGuard(GFrameCounter, GFrameCounter);
	const auto Tick = [&]
	{
		++GFrameCounter;
		Scene.World->Tick(LEVELTICK_All, 1.f / 90.f);
	};
	const auto ReadView = [&]
	{
		FMinimalViewInfo View;
		Scene.Camera->GetCameraView(1.f / 90.f, View);
		return View;
	};
	const FTransform First(FQuat::Identity, FVector(0., 0., 132.));
	const FTransform Later(FRotator(9., 25., 0.), FVector(0., 0., 220.));
	Player->TrackingPose = First;
	Tick();
	Player->SampleTrackingPose = [Mesh, First, Later]
	{
		const auto* Rig = Mesh->GetMeshBodyRig();
		return Rig && Rig->GetLastSolveFrame() == GFrameCounter ? Later : First;
	};
	Tick();
	if (!TestTrue(TEXT("Body and Hands solved the measured frame"), Scene.HasCurrentRigPose() && Mesh->GetIncomingRootWorldZ().IsSet()))
		return false;
	const FTransform Corrected = Origin->GetComponentTransform();
	const double EyeZ = Corrected.TransformPosition(First.GetLocation()).Z;
	const double Standing = Scene.Movement->GetAuthoredStandingViewHeight() * Player->GetScaleRatio();
	const auto* Capsule = Player->GetCapsuleComponent();
	const double Target = First.GetLocation().Z * Corrected.GetScale3D().Z;
	TestTrue(TEXT("The original sample is below standing and the next sample exceeds it"),
		Target < Standing && Later.GetLocation().Z * Corrected.GetScale3D().Z > Standing);
	TestEqual(TEXT("The floor at Z zero receives the original sample once"), EyeZ, Target, 0.02);
	for (int32 Read = 0; Read < 2; ++Read)
	{
		const auto POV = ReadView();
		TestTrue(TEXT("POV follows the original sample in the corrected space"), FMath::IsNearlyEqual(POV.Location.Z, EyeZ, 0.02));
		TestTrue(TEXT("POV stays capsule-centered and accepts the newer orientation"),
			FVector::Dist2D(POV.Location, Capsule->GetComponentLocation()) < 0.02
			&& POV.Rotation.Quaternion().Equals(Corrected.TransformRotation(Later.GetRotation()), 0.0001));
		TestTrue(TEXT("Presentation leaves the corrected origin in place"), Origin->GetComponentTransform().Equals(Corrected));
		for (bool bLeft : {true, false})
		{
			const auto* Hand = bLeft ? Player->GetLeftMotionController() : Player->GetRightMotionController();
			const double Expected = EyeZ + Corrected.TransformVector(Hand->GetRelativeLocation() - First.GetLocation()).Z;
			TestTrue(TEXT("Both pre-physics targets follow the same correction as the eye"),
				FMath::IsNearlyEqual(Mesh->GetHandTargetZ(bLeft), Expected, 0.02)
				&& FMath::IsNearlyEqual(Player->GetHandPhysicsTargetZ(bLeft), Expected, 0.02));
		}
	}

	Player->SampleTrackingPose = {};
	Player->TrackingPose = Later;
	Tick();
	TestTrue(TEXT("Next Body frame limits the new sample to standing height above the floor"),
		FMath::IsNearlyEqual(Origin->GetComponentTransform().TransformPosition(Later.GetLocation()).Z, Standing, 0.02)
		&& FMath::IsNearlyEqual(ReadView().Location.Z, Standing, 0.02));

	// A distinct published socket lets the assertions distinguish fallback from a stale solved height.
	Player->bUseMeshSocket = false;
	Player->ViewOffset.Z = 35.;
	const double Fallback = Player->GetVRViewPoint().SocketTransform.GetLocation().Z;
	++Recenter->Snapshot.Revision;
	Recenter->Snapshot.TrackingToStable.AddToTranslation(FVector(0., 0., 0.05));
	TestTrue(TEXT("Recenter between POV reads selects the published socket"), FMath::IsNearlyEqual(ReadView().Location.Z, Fallback, 0.02));
	TestTrue(TEXT("A compensated recenter keeps using fallback until the next solve"), FMath::IsNearlyEqual(ReadView().Location.Z, Fallback, 0.02));

	if (!TestTrue(TEXT("A fresh baseline exists before the next space change"), Mesh->CaptureTrackingViewHeight().IsSet()))
		return false;
	const FTransform BeforeHandoff = Origin->GetComponentTransform();
	++Recenter->Snapshot.Revision;
	Recenter->Snapshot.TrackingToStable.AddToTranslation(FVector(0., 0., 0.08));
	Scene.Camera->SetBodyViewHeight(EyeZ);
	TestTrue(TEXT("A pending recenter rejects the handoff before any Body translation"), Origin->GetComponentTransform().Equals(BeforeHandoff));
	TestTrue(TEXT("Rejected handoff uses the published socket"), FMath::IsNearlyEqual(ReadView().Location.Z, Fallback, 0.02));

	Player->bUseMeshSocket = true;
	Recenter->bTestHMDPositionTracked = false;
	Tick();
	TestFalse(TEXT("Orientation-only tracking cannot produce a Body view"), Scene.HasCurrentRigPose());
	TestTrue(TEXT("Untracked position falls back to the published socket"), FMath::IsNearlyEqual(
		ReadView().Location.Z, Player->GetVRViewPoint().SocketTransform.GetLocation().Z, 0.02));
	Recenter->bTestHMDPositionTracked = true;
	Player->TrackingPose = First;
	Tick();
	TestTrue(TEXT("Fresh Body frame resumes in compensated tracking space"), Scene.HasCurrentRigPose()
		&& FMath::IsNearlyEqual(ReadView().Location.Z, Origin->GetComponentTransform().TransformPosition(First.GetLocation()).Z, 0.02)
		&& FMath::IsNearlyEqual(ReadView().Location.Z, Scene.ExpectedBodyViewZ(), 0.02));
	Player->bUseMeshSocket = false;
	Player->bTrackingValid = false;
	const double HeldSocketZ = Player->GetVRViewPoint().SocketTransform.GetLocation().Z;
	TestTrue(TEXT("A held HMD pose expires the solved view immediately"), FMath::IsNearlyEqual(ReadView().Location.Z, HeldSocketZ, 0.02));
	Player->bTrackingValid = true;
	TestTrue(TEXT("Tracking recovery alone cannot republish the expired Body result"), FMath::IsNearlyEqual(ReadView().Location.Z, HeldSocketZ, 0.02));
	return true;
}

DEFINE_LOG_CATEGORY_STATIC(LogTerrainCamera, Warning, All);

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTerrainCameraTest, "VRShooter.Movement.RoomScale.TerrainCamera",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTerrainCameraTest::RunTest(const FString& Parameters)
{
	TGuardValue<uint64> FrameGuard(GFrameCounter, GFrameCounter);
	const float Delta = BodyTestDeltaSeconds();
	const int32 Hz = FMath::RoundToInt(1.f / Delta);
	const auto Traverse = [&](int32 Angle, int32 Step, float Input)
	{
		FRoomScaleWorld Animated(true, true);
		FRoomScaleWorld Reference(true, true);
		auto* Mesh = Reference.Player->GetVRBodyMesh();
		UClass* FixedPose = CreatePoseOnlyAnimationClass(Mesh->GetSkeletalMeshAsset()->GetSkeleton());
		if (!TestNotNull(TEXT("Reference pose"), FixedPose))
			return;
		Mesh->SetAnimInstanceClass(FixedPose);
		const int32 Course = Step ? Step : Angle;
		const auto* IK = Animated.Player->FindComponentByClass<ULegsIKComponent>();
		const double EyeHeight = Animated.Player->TrackingPose.GetLocation().Z;
		const double Slope = FMath::DegreesToRadians(double(Angle));
		const double FloorZ = Angle ? 900. + 12. / FMath::Cos(Slope) : 0.;
		double FilteredZ = FloorZ;
		double MaxPlaneError = 0., MaxEyeZ = 0.;
		double MaxPhase = 0., MaxSocket = 0., MaxTarget = 0., MaxPath = 0., MaxRise = 0., MaxDrop = 0.;
		for (auto* Scene : {&Animated, &Reference})
		{
			if (Step)
				Scene->AddBox(FVector(250., 0., Step / 2.), FVector(100., 200., Step / 2.));
			else if (Angle)
			{
				const FVector Center(0., 0., 900.);
				BodySupportFixture::AddBox(*Scene->Player, Center, FVector(2000., 300., 12.), FRotator(Angle, 0., 0.), ECC_Camera);
				Scene->Player->SetActorLocation(Center + FVector(0., 0., 130.), false, nullptr, ETeleportType::TeleportPhysics);
			}
		}

		double PreviousZ = 0.;
		for (int32 Frame = -Hz; Frame < 5 * Hz; ++Frame)
		{
			for (auto* Scene : {&Animated, &Reference})
			{
				if (Frame >= 0 && Frame < 4 * Hz)
					Scene->Player->AddMovementInput(FVector::ForwardVector * Input);
				++GFrameCounter;
				Scene->World->Tick(LEVELTICK_All, Delta);
				if (Frame < 0)
					continue;
				FMinimalViewInfo View;
				Scene->Camera->GetCameraView(Delta, View);
				const FVector Socket = Scene->Player->GetVRViewPoint().SocketTransform.GetLocation();
				MaxSocket = FMath::Max(MaxSocket, (View.Location - Socket).GetAbsMax());
				MaxTarget = FMath::Max(MaxTarget, FMath::Abs(View.Location.Z - Scene->ExpectedBodyViewZ()));
				MaxPath = FMath::Max(MaxPath, FVector::Dist2D(View.Location, Scene->Player->GetActorLocation()));
				if (Scene == &Animated)
				{
					const FVector P = Scene->Player->GetActorLocation();
					MaxEyeZ = FMath::Max(MaxEyeZ, View.Location.Z);
					if (!Step)
					{
						// Independent reference from the known plane, without any pose or foot inputs.
						FilteredZ = FMath::Lerp(FilteredZ, FloorZ + P.X * FMath::Tan(Slope), FMath::Min(1.f, Delta * IK->PelvisInterpolationSpeed));
						const double Expected = FilteredZ + EyeHeight;
						MaxPlaneError = FMath::Max(MaxPlaneError, FMath::Abs(View.Location.Z - Expected));
					}
					UE_LOG(LogTerrainCamera, Verbose, TEXT("TerrainView %d %d %.6f %.6f %.6f %.6f %.6f %.6f %.6f %.6f %.6f %.6f %.6f %.6f %.6f"),
						Course, Frame, P.X, P.Z, View.Location.Z, Scene->Player->GetViewCeilingZ(), IK->GetLastViewSupportZ(),
						IK->GetLastBodySupportZ(), IK->GetLastBodyBalance(), IK->GetLastSweep(true).Bottom.Get(-999.),
						IK->GetLastSweep(false).Bottom.Get(-999.), Scene->Player->GetVRBodyMesh()->GetUncenteredBodyViewLocation().Z,
						View.Rotation.Pitch, View.Rotation.Yaw, View.Rotation.Roll);
					if (Frame > 0)
					{
						MaxRise = FMath::Max(MaxRise, View.Location.Z - PreviousZ);
						MaxDrop = FMath::Max(MaxDrop, PreviousZ - View.Location.Z);
					}
					PreviousZ = View.Location.Z;
				}
			}
			if (Frame < 0)
				continue;
			MaxPath = FMath::Max(MaxPath, FVector::Dist(Animated.Player->GetActorLocation(), Reference.Player->GetActorLocation()));
			const double RefZ = Reference.Camera->GetComponentLocation().Z;
			if (!Step)
				MaxPlaneError = FMath::Max(MaxPlaneError, FMath::Abs(RefZ - (FilteredZ + EyeHeight)));
			UE_LOG(LogTerrainCamera, Verbose, TEXT("TerrainRef %d %d %.6f"), Course, Frame, RefZ);
			MaxPhase = FMath::Max(MaxPhase, FMath::Abs(Animated.Camera->GetComponentLocation().Z - RefZ));
		}
		AddInfo(FString::Printf(TEXT("Slope %d, step %d, input %.1f at %d Hz, X %.2f, rise %.4f, drop %.4f, phase %.5f, socket %.5f, target %.5f, path %.5f cm"),
			Angle, Step, Input, Hz, Animated.Player->GetActorLocation().X, MaxRise, MaxDrop, MaxPhase, MaxSocket, MaxTarget, MaxPath));
		TestTrue(TEXT("Both views follow the same path through the course"), Animated.Player->GetActorLocation().X > 450. && MaxPath < 0.02);
		TestTrue(TEXT("Both eyes follow bounded tracking and their sockets"), MaxSocket < 0.02 && MaxTarget < 0.02);
		if (Step)
		{
			TestTrue(TEXT("The camera goes over the step and returns to floor height"),
				FMath::IsNearlyEqual(MaxEyeZ, EyeHeight + Step, 0.1) && FMath::IsNearlyEqual(PreviousZ, EyeHeight, 0.1));
			if (Step == 40 && Input == 1.f && (Hz == 60 || Hz == 90))
				TestTrue(TEXT("Fast descent stays below the former capsule snap"), MaxDrop < (Hz == 60 ? 10.84 : 11.63));
		}
		else
			TestTrue(TEXT("Continuous ground isolates camera height from gait"), MaxPhase <= 0.1 && MaxPlaneError <= 0.02);
	};
	for (float Input : {0.5f, 1.f})
	{
		for (int32 Angle : {0, 15, -15, 30, -30})
			Traverse(Angle, 0, Input);
		for (int32 Step : {20, 40})
			Traverse(0, Step, Input);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVRViewPoseIndependenceTest, "VRShooter.Movement.RoomScale.ViewPoseIndependence",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FVRViewPoseIndependenceTest::RunTest(const FString& Parameters)
{
	FRoomScaleWorld Animated(true, true);
	FRoomScaleWorld Reference(true, true);
	UVRBodyMeshComponent* OtherMesh = Reference.Player->GetVRBodyMesh();
	UClass* Alternative = CreatePoseOnlyAnimationClass(OtherMesh->GetSkeletalMeshAsset()->GetSkeleton());
	if (!TestNotNull(TEXT("Pose-only Animation Blueprint"), Alternative))
		return false;
	OtherMesh->SetAnimInstanceClass(Alternative);

	for (FRoomScaleWorld* Scene : {&Animated, &Reference})
		Scene->Player->TrackingPose.SetLocation(FVector(0., 0., 150.));

	TGuardValue<uint64> FrameGuard(GFrameCounter, GFrameCounter);
	const float Delta = BodyTestDeltaSeconds();
	AddInfo(FString::Printf(TEXT("Pose comparison step %.7f seconds"), Delta));
	double MatchedViewDifference = 0.;
	double LargestPoseDifference = 0.;
	double LargestCapsuleDifference = 0.;
	double LargestViewError = 0.;
	double LargestSocketError = 0.;
	const auto Advance = [&](double Input)
	{
		for (FRoomScaleWorld* Scene : {&Animated, &Reference})
		{
			if (Input != 0.)
				Scene->Player->AddMovementInput(FVector::ForwardVector * Input);
			++GFrameCounter;
			Scene->World->Tick(LEVELTICK_All, Delta);
			LargestViewError = FMath::Max(LargestViewError, FMath::Abs(Scene->Camera->GetComponentLocation().Z - Scene->ExpectedBodyViewZ()));
			const double SocketZ = Scene->Player->GetVRBodyMesh()->GetSocketLocation(Scene->Player->GetVRViewSocketName()).Z;
			LargestSocketError = FMath::Max(LargestSocketError, FMath::Abs(Scene->Camera->GetComponentLocation().Z - SocketZ));
		}
		LargestCapsuleDifference = FMath::Max(LargestCapsuleDifference,
			FVector::Dist(Animated.Player->GetActorLocation(), Reference.Player->GetActorLocation()));
		const double Error = FMath::Abs(Animated.Camera->GetComponentLocation().Z - Reference.Camera->GetComponentLocation().Z);
		MatchedViewDifference = FMath::Max(MatchedViewDifference, Error);
		LargestPoseDifference = FMath::Max(LargestPoseDifference, FMath::Abs(
			Animated.Player->GetVRBodyMesh()->GetUncenteredBodyViewLocation().Z - OtherMesh->GetUncenteredBodyViewLocation().Z));
	};

	for (const double Input : {0.5, -0.5})
		for (int32 Frame = 0; Frame < 240; ++Frame)
			Advance(Input);

	for (FRoomScaleWorld* Scene : {&Animated, &Reference})
		Scene->Movement->StopMovementImmediately();
	for (int32 Frame = 0; Frame < 30; ++Frame)
		Advance(0.);

	TestTrue(TEXT("Gait phase keeps level views aligned"), MatchedViewDifference <= 0.1);
	auto* GroundIK = Animated.Player->FindComponentByClass<ULegsIKComponent>();
	const FLegSweep Left = GroundIK->GetLastSweep(true);
	const FLegSweep Right = GroundIK->GetLastSweep(false);
	TestTrue(TEXT("The calibrated camera fixture starts with both foot sweeps on the floor"),
		Left.Hit.IsValidBlockingHit() && Right.Hit.IsValidBlockingHit());
	auto* AnimatedCover = BodySupportFixture::AddStep(*Animated.Player, Left, Right, 0., true);
	auto* ReferenceCover = BodySupportFixture::AddStep(*Reference.Player, Left, Right, 0., true);
	for (int32 Frame = 0; Frame < 90; ++Frame)
		Advance(0.);

	const double CoveredViewZ = Animated.Camera->GetComponentLocation().Z;
	for (UBoxComponent* Cover : {AnimatedCover, ReferenceCover})
		Cover->SetCollisionResponseToChannel(ECC_Visibility, ECR_Ignore);

	float& Percent = GroundIK->MaximumLegIKReachPercent;
	const float DefaultPercent = Percent;
	TGuardValue<float> ReachGuard(Percent, DefaultPercent);
	for (const float Value : {10.f, 50.f, 98.f, 99.f, 100.f})
	{
		Percent = Value;
		Advance(0.);
		const auto* Rig = Animated.Player->GetVRBodyMesh()->GetMeshBodyRig();
		if (!TestNotNull(TEXT("The local mesh has evaluated its Body rig"), Rig))
			return false;
		const URigHierarchy* Hierarchy = Rig->GetHierarchy();
		bool bLimitedAnkle = false;
		for (const bool bLeft : {true, false})
		{
			const auto Bone = [Hierarchy](const TCHAR* Name)
			{
				return Hierarchy->GetGlobalTransform(FRigElementKey(Name, ERigElementType::Bone)).GetLocation();
			};
			const FVector Hip = Bone(bLeft ? TEXT("thigh_l") : TEXT("thigh_r"));
			const FVector Calf = Bone(bLeft ? TEXT("calf_l") : TEXT("calf_r"));
			const FVector Foot = Bone(bLeft ? TEXT("foot_l") : TEXT("foot_r"));
			const FVector Requested = Hierarchy->GetGlobalTransform(FRigElementKey(
				bLeft ? TEXT("C_LeftFoot") : TEXT("C_RightFoot"), ERigElementType::Control)).GetLocation();
			const double Limit = (FVector::Dist(Hip, Calf) + FVector::Dist(Calf, Foot)) * Value / 100.;
			const double RequestedDistance = FVector::Dist(Hip, Requested);
			bLimitedAnkle |= RequestedDistance > Limit + 0.01;
			TestTrue(TEXT("The centered Body rig solves the requested ankle within the configured reach"),
				FMath::IsNearlyEqual(FVector::Dist(Hip, Foot), FMath::Min(RequestedDistance, Limit), 0.01));
		}
		if (Value == 10.f)
			TestTrue(TEXT("Reduced reach exercises a capped ankle"), bLimitedAnkle);
	}
	Percent = DefaultPercent;
	for (int32 Frame = 0; Frame < 120; ++Frame)
		Advance(0.);

	const double ObstacleDrop = CoveredViewZ - Animated.Camera->GetComponentLocation().Z;
	AddInfo(FString::Printf(TEXT("Pose comparison: %.3f cm input pose difference, %.5f cm capsule error, %.5f cm view error, %.5f cm socket error, %.3f cm obstacle drop"),
		LargestPoseDifference, LargestCapsuleDifference, LargestViewError, LargestSocketError, ObstacleDrop));
	TestTrue(TEXT("The input poses actually differ"), LargestPoseDifference > 0.1);
	TestTrue(TEXT("The physical capsule traces match"), LargestCapsuleDifference < 0.01);
	TestTrue(TEXT("Both animation graphs respect the bounded tracking target"), LargestViewError <= 0.02);
	TestTrue(TEXT("Each camera follows its same-frame solved socket"), LargestSocketError <= 0.02);
	TestTrue(TEXT("Confirmed split terrain still lowers both views"), ObstacleDrop > 10.);

	const FVector RampCenter(2000., 0., 500.);
	const FRotator RampRotation(25., 0., 0.);
	for (FRoomScaleWorld* Scene : {&Animated, &Reference})
	{
		BodySupportFixture::AddBox(*Scene->Player, RampCenter, FVector(800., 250., 12.), RampRotation, ECC_Camera);
		Scene->Player->SetActorLocation(RampCenter + FVector(300., 0., 260.), false, nullptr, ETeleportType::TeleportPhysics);
		Scene->Movement->StopMovementImmediately();
	}
	for (int32 Frame = 0; Frame < 90; ++Frame)
		Advance(0.);
	const double BeforeDescent = Animated.Player->GetActorLocation().Z;
	MatchedViewDifference = LargestPoseDifference = LargestCapsuleDifference = LargestViewError = LargestSocketError = 0.;
	for (int32 Frame = 0; Frame < 240; ++Frame)
		Advance(-0.5);
	const double Descent = BeforeDescent - Animated.Player->GetActorLocation().Z;
	AddInfo(FString::Printf(TEXT("VR ramp comparison: %.3f cm descent, %.3f cm pose difference, %.5f cm capsule error, %.5f cm view error, %.5f cm socket error"),
		Descent, LargestPoseDifference, LargestCapsuleDifference, LargestViewError, LargestSocketError));
	TestTrue(TEXT("The VR pawn descends the ramp with distinct base poses"), Descent > 30. && LargestPoseDifference > 0.1);
	TestTrue(TEXT("The physical capsule traces match on the ramp"), LargestCapsuleDifference < 0.01);
	TestTrue(TEXT("Both ramp trajectories respect calibrated tracking and support"), LargestViewError <= 0.02);
	TestTrue(FString::Printf(TEXT("Ramp view difference with different gait phases %.4f cm"), MatchedViewDifference),
		MatchedViewDifference <= 0.1);
	TestTrue(TEXT("The cameras follow their same-frame sockets on the ramp"), LargestSocketError <= 0.02);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVRAnimationPitchTest, "VRShooter.Movement.RoomScale.AnimationPitch",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FVRAnimationPitchTest::RunTest(const FString& Parameters)
{
	FRoomScaleWorld Scene;
	Scene.Player->GetVROrigin()->SetWorldRotation(FRotator(10.f, 35.f, 5.f));
	Scene.Player->TrackingPose.SetRotation(FRotator(30.f, 20.f, 0.f).Quaternion());
	const FTransform CameraBefore = Scene.Camera->GetComponentTransform();
	const float ExpectedPitch = Scene.Player->GetVROrigin()->GetComponentTransform()
		.TransformRotation(Scene.Player->TrackingPose.GetRotation()).Rotator().Pitch;
	Scene.Locomotion->RefreshAnimationState();
	TestTrue(TEXT("Animation receives current HMD pitch in world space before camera update"),
		FMath::IsNearlyEqual(Scene.Locomotion->GetCameraPitch(), ExpectedPitch, 0.001f));
	TestTrue(TEXT("Preparing animation does not move or rotate the camera"),
		Scene.Camera->GetComponentTransform().Equals(CameraBefore));
	Scene.Player->bTrackingValid = false;
	Scene.Player->TrackingPose.SetRotation(FRotator(-45.f, 0.f, 0.f).Quaternion());
	Scene.Locomotion->RefreshAnimationState();
	TestTrue(TEXT("Tracking loss holds the last valid HMD pitch"),
		FMath::IsNearlyEqual(Scene.Locomotion->GetCameraPitch(), ExpectedPitch, 0.001f));
	Scene.Camera->TickComponent(0.1f, LEVELTICK_All, &Scene.Camera->PrimaryComponentTick);
	TestTrue(TEXT("Camera still follows capsule XY and socket height during its later update"),
		Scene.Camera->GetComponentLocation().Equals(Scene.GetExpectedCameraLocation(), 0.01));
	TestTrue(TEXT("Late camera orientation agrees with the held animation orientation"),
		FMath::IsNearlyEqual(Scene.Camera->GetComponentRotation().Pitch, ExpectedPitch, 0.001f));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FRoomScaleHandTrackingTest, "VRShooter.Movement.RoomScale.HandTracking",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FRoomScaleHandTrackingTest::RunTest(const FString& Parameters)
{
	FRoomScaleWorld Scene;
	UMotionControllerComponent* Left = Scene.Player->GetLeftMotionController();
	UMotionControllerComponent* Right = Scene.Player->GetRightMotionController();
	Left->SetRelativeLocation(FVector(30., -25., 120.));
	Right->SetRelativeLocation(FVector(30., 25., 120.));
	const double StartX = Scene.Player->GetActorLocation().X;
	for (int32 Frame = 0; Frame < 60; ++Frame)
	{
		Scene.Player->ViewOffset.Y = 4. * FMath::Sin(Frame * 0.15);
		Scene.Player->AddMovementInput(FVector::ForwardVector);
		Scene.Tick(1.f / 60.f);
		for (const UMotionControllerComponent* Hand : {Left, Right})
		{
			const FVector Relative = Scene.Camera->GetComponentTransform().InverseTransformPosition(Hand->GetComponentLocation());
			TestTrue(TEXT("Walking preserves the full camera-relative controller position"),
				Relative.Equals(Hand->GetRelativeLocation() - Scene.Player->TrackingPose.GetLocation(), 0.02));
		}
		TestTrue(TEXT("Socket sway leaves the camera centered on the capsule"),
			FVector::Dist2D(Scene.Camera->GetComponentLocation(), Scene.Player->GetActorLocation()) < 0.02);
		TestTrue(TEXT("Head sway does not create lateral capsule motion"), FMath::IsNearlyZero(Scene.Player->GetActorLocation().Y, 0.02));
	}
	TestTrue(TEXT("The pawn walked forward during the stride"), Scene.Player->GetActorLocation().X > StartX + 10.);
	Scene.Movement->StopMovementImmediately();
	for (const double HeightOffset : {20., -15., 0.})
	{
		const FVector LeftBefore = Left->GetComponentLocation();
		const FVector RightBefore = Right->GetComponentLocation();
		Scene.Player->ViewOffset.Z += HeightOffset;
		Scene.MoveTracking(FVector(8., 0., 0.));
		const FVector VerticalShift(0., 0., HeightOffset);
		TestTrue(TEXT("The left controller target follows the socket height without horizontal drift"),
			Left->GetComponentLocation().Equals(LeftBefore + VerticalShift, 0.02));
		TestTrue(TEXT("The right controller target follows the socket height without horizontal drift"),
			Right->GetComponentLocation().Equals(RightBefore + VerticalShift, 0.02));
		TestTrue(TEXT("The camera still follows capsule XY and animated socket height"),
			Scene.Camera->GetComponentLocation().Equals(Scene.GetExpectedCameraLocation(), 0.02));
		const FTransform Origin = Scene.Player->GetVROrigin()->GetComponentTransform();
		const FVector TrackingHead = Scene.Player->TrackingPose.GetLocation();
		for (const UMotionControllerComponent* Hand : {Left, Right})
			TestTrue(TEXT("Camera-relative controller height matches HMD-relative tracking height"),
				FMath::IsNearlyEqual(Hand->GetComponentLocation().Z - Scene.Camera->GetComponentLocation().Z,
					Origin.TransformVector(Hand->GetRelativeLocation() - TrackingHead).Z, 0.02));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FRoomScaleWalkingWristsTest, "VRShooter.Movement.RoomScale.WalkingWrists",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FRoomScaleWalkingWristsTest::RunTest(const FString& Parameters)
{
	FRoomScaleWorld Scene(true);
	if (!Scene.SetUpTrackedWrists(*this, true))
		return false;
	auto* Mesh = Scene.Player->GetVRBodyMesh();
	const auto* Hands = Scene.Player->FindComponentByClass<UHandsIKHelper>();
	TGuardValue<uint64> FrameGuard(GFrameCounter, GFrameCounter);
	const double StartX = Scene.Player->GetActorLocation().X;
	const FVector InitialMeshOffset = Mesh->GetRelativeLocation();
	double MaxWristError = 0.;
	double MaxPhysicalWristError = 0.;
	double MaxCameraOffset = 0.;
	double MaxViewSocketError = 0.;
	double MaxBodyHeightError = 0.;
	double MaxMeshDrift = 0.;
	double MinHeadY = TNumericLimits<double>::Max();
	double MaxHeadY = TNumericLimits<double>::Lowest();
	int32 MissingBodyFrames = 0;
	const auto CheckView = [&]
	{
		const FVector CameraPosition = Scene.Camera->GetComponentLocation();
		MaxCameraOffset = FMath::Max(MaxCameraOffset, FVector::Dist2D(CameraPosition, Scene.Player->GetActorLocation()));
		const FVector ViewPoint = Scene.Player->GetVRViewPoint().SocketTransform.GetLocation();
		MaxViewSocketError = FMath::Max(MaxViewSocketError, FVector::Dist(CameraPosition, ViewPoint));
		MaxBodyHeightError = FMath::Max(MaxBodyHeightError, FMath::Abs(CameraPosition.Z - Scene.ExpectedBodyViewZ()));
		MissingBodyFrames += !Scene.HasCurrentRigPose();
	};
	for (int32 Frame = 0; Frame < 240; ++Frame)
	{
		if (Frame >= 60)
			Scene.Player->AddMovementInput(FVector::ForwardVector);
		++GFrameCounter;
		Scene.World->Tick(LEVELTICK_All, 1.f / 90.f);
		if (Frame < 90)
			continue;
		const FVector CapsuleLocation = Scene.Player->GetActorLocation();
		const double HeadY = Mesh->GetUncenteredBodyViewLocation().Y - CapsuleLocation.Y;
		MinHeadY = FMath::Min(MinHeadY, HeadY);
		MaxHeadY = FMath::Max(MaxHeadY, HeadY);
		CheckView();
		MaxMeshDrift = FMath::Max(MaxMeshDrift, FVector::Dist2D(Mesh->GetRelativeLocation(), InitialMeshOffset));
		for (bool bLeft : {true, false})
		{
			const auto* Controller = bLeft ? Scene.Player->GetLeftMotionController() : Scene.Player->GetRightMotionController();
			const FVector Expected = Controller->GetRelativeTransform().TransformPosition(
				Scene.WristOffsets[bLeft ? 0 : 1].GetLocation()) - Scene.Player->TrackingPose.GetLocation();
			const FVector Wrist = Mesh->GetSocketLocation(bLeft ? TEXT("hand_l") : TEXT("hand_r"));
			const FVector Actual = Scene.Camera->GetComponentTransform().InverseTransformPosition(Wrist);
			MaxWristError = FMath::Max(MaxWristError, FMath::Abs(Actual.Y - Expected.Y));
			const FVector PhysicalTarget = (Hands->GetHandTargetTransform(bLeft) * Mesh->GetComponentTransform()).GetLocation();
			MaxPhysicalWristError = FMath::Max(MaxPhysicalWristError, FVector::Dist2D(Wrist, PhysicalTarget));
		}
	}
	TestTrue(TEXT("The character walked forward"), Scene.Player->GetActorLocation().X > StartX + 50.);
	AddInfo(FString::Printf(TEXT("Body socket lateral travel before correction: %.3f cm, mesh component XY drift: %.3f cm, tracked wrist lateral error: %.3f cm, physical wrist XY error: %.3f cm"),
		MaxHeadY - MinHeadY, MaxMeshDrift, MaxWristError, MaxPhysicalWristError));
	TestTrue(TEXT("The walking animation swayed the socket before centering"), MaxHeadY - MinHeadY > 1.);
	TestTrue(TEXT("The mesh component keeps its authored XY offset during walking"), MaxMeshDrift < 0.02);
	TestTrue(TEXT("Walking wrists stay within 5 mm of the tracked lateral positions"), MaxWristError < 0.5);
	TestTrue(TEXT("Walking wrists stay within 5 mm horizontally of the current calibrated physical targets"), MaxPhysicalWristError < 0.5);

	Scene.Movement->StopMovementImmediately();
	const double StandingViewZ = Scene.Camera->GetComponentLocation().Z;
	Scene.Player->TrackingPose.SetLocation(FVector(0., 0., 110.));
	for (int32 Frame = 0; Frame < 90; ++Frame)
	{
		++GFrameCounter;
		Scene.World->Tick(LEVELTICK_All, 1.f / 90.f);
		CheckView();
	}
	const FVector CrouchedView = Scene.Camera->GetComponentLocation();
	AddInfo(FString::Printf(TEXT("Camera height dropped %.3f cm on crouch"), StandingViewZ - CrouchedView.Z));
	TestTrue(TEXT("Crouching lowers the camera through the animated socket"), StandingViewZ - CrouchedView.Z > 20.);
	TestTrue(TEXT("The crouched camera uses capsule XY and socket height"), CrouchedView.Equals(Scene.GetExpectedCameraLocation(), 0.02));

	Scene.Movement->AddRoomScaleTurn(65.f);
	++GFrameCounter;
	Scene.World->Tick(LEVELTICK_All, 1.f / 90.f);
	CheckView();
	AddInfo(FString::Printf(TEXT("Maximum camera capsule XY error: %.5f cm, presented socket error: %.5f cm, Body IK height error: %.5f cm"),
		MaxCameraOffset, MaxViewSocketError, MaxBodyHeightError));
	TestEqual(TEXT("Body IK produced a height on every measured frame"), MissingBodyFrames, 0);
	TestTrue(TEXT("The camera stays at capsule XY through walking, crouch and turn"), MaxCameraOffset < 0.02);
	TestTrue(TEXT("The presented socket matches the camera through walking, crouch and turn"), MaxViewSocketError < 0.02);
	TestTrue(TEXT("The camera preserves the solved Body IK height"), MaxBodyHeightError < 0.02);
	const FTransform Capsule = Scene.Player->GetCapsuleComponent()->GetComponentTransform();
	TestTrue(TEXT("Room-scale turns the camera's capsule basis"), FMath::IsNearlyEqual(Capsule.Rotator().Yaw, 65., 0.02));
	const FTransform Origin = Scene.Player->GetVROrigin()->GetComponentTransform();
	const FTransform LeftTarget = Scene.Player->GetLeftMotionController()->GetComponentTransform();
	const FTransform RightTarget = Scene.Player->GetRightMotionController()->GetComponentTransform();
	const FTransform SocketBefore = Scene.Player->GetVRViewPoint().SocketTransform;
	FMinimalViewInfo Centered;
	Scene.Camera->GetCameraView(1.f / 90.f, Centered);
	FMinimalViewInfo Reread;
	Scene.Camera->GetCameraView(1.f / 90.f, Reread);
	TestTrue(TEXT("Repeated reads present the same centered pose"), Reread.Location.Equals(Centered.Location, 0.02)
		&& Scene.Player->GetVRViewPoint().SocketTransform.Equals(SocketBefore));
	TestTrue(TEXT("The centered camera follows headset orientation"),
		Centered.Rotation.Quaternion().Equals(Origin.TransformRotation(Scene.Player->TrackingPose.GetRotation()), 0.001));
	TestTrue(TEXT("Camera reads leave capsule, tracking origin and controller targets in place"),
		Scene.Player->GetActorTransform().Equals(Capsule)
		&& Scene.Player->GetVROrigin()->GetComponentTransform().Equals(Origin)
		&& Scene.Player->GetLeftMotionController()->GetComponentTransform().Equals(LeftTarget)
		&& Scene.Player->GetRightMotionController()->GetComponentTransform().Equals(RightTarget));
	TestTrue(TEXT("The local crouch input still uses HMD height"), FMath::IsNearlyEqual(Scene.Locomotion->GetHeightValue().Height, 110.f, 0.01f));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FPostureHandVelocityTest, "VRShooter.Movement.RoomScale.PostureHandVelocity",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FPostureHandVelocityTest::RunTest(const FString& Parameters)
{
	FRoomScaleWorld Scene(true, true);
	auto* Player = Scene.Player;
	const auto* Capsule = Player->GetCapsuleComponent();
	const auto* Mesh = Player->GetVRBodyMesh();
	const double Standing = Player->TrackingPose.GetLocation().Z;
	TGuardValue<uint64> FrameGuard(GFrameCounter, GFrameCounter);
	const auto Tick = [&](double Height)
	{
		Player->TrackingPose.SetLocation(FVector::UpVector * Height);
		++GFrameCounter;
		Scene.World->Tick(LEVELTICK_All, 1.f / 90.f);
	};
	for (int32 Frame = 0; Frame < 90; ++Frame)
		Tick(Standing);

	const double Center = Player->GetActorLocation().Z;
	const double Base = Center - Capsule->GetScaledCapsuleHalfHeight();
	const FVector Origin = Player->GetVROrigin()->GetComponentLocation();
	const FVector Pivot = Mesh->GetComponentLocation();
	for (double Drop : {30., 0.})
	{
		Tick(Standing - Drop);
		const double Z = Player->GetActorLocation().Z;
		TestEqual(TEXT("Capsule center follows half the eye travel"), Z, Center - Drop * 0.5, 0.02);
		TestEqual(TEXT("Capsule base remains grounded"), Z - Capsule->GetScaledCapsuleHalfHeight(), Base, 0.02);
		TestTrue(TEXT("Posture preserves the tracking origin"), Player->GetVROrigin()->GetComponentLocation().Equals(Origin, 0.02));
		TestTrue(TEXT("Posture preserves the mesh pivot"), Mesh->GetComponentLocation().Equals(Pivot, 0.02));
		TestTrue(TEXT("Camera follows the current solved socket"), Scene.HasCurrentRigPose()
			&& Scene.Camera->GetComponentLocation().Equals(Player->GetVRViewPoint().SocketTransform.GetLocation(), 0.02));
	}

	if (!Scene.SetUpTrackedWrists(*this, true, true))
		return false;
	const auto* Hands = Player->FindComponentByClass<UHandsIKHelper>();
	UMotionControllerComponent* Controllers[] = {Player->GetLeftMotionController(), Player->GetRightMotionController()};
	UStaticMeshComponent* Targets[2];
	const UStaticMeshComponent* Bodies[2];
	for (int32 Side = 0; Side < 2; ++Side)
	{
		const auto* Drive = FindObjectChecked<UPhysicsConstraintComponent>(Player,
			Side == 0 ? TEXT("LeftControllerPhysicsConstraint") : TEXT("RightControllerPhysicsConstraint"));
		if (!TestTrue(TEXT("Saved hand drive is active"), Drive->ConstraintInstance.IsValidConstraintInstance()
			&& Drive->ConstraintInstance.ProfileInstance.LinearDrive.XDrive.bEnableVelocityDrive))
			return false;
		Targets[Side] = FindObjectChecked<UStaticMeshComponent>(Player, Side == 0 ? TEXT("LeftControllerPhysicsPoint") : TEXT("RightControllerPhysicsPoint"));
		Bodies[Side] = FindObjectChecked<UStaticMeshComponent>(Player, Side == 0 ? TEXT("LeftHandSimulated") : TEXT("RightHandSimulated"));
	}

	// Keep both samples below the standing cap so every measured frame resizes the capsule.
	const double Eye = Standing - 4.;
	for (bool bWalk : {false, true})
	{
		for (int32 Frame = 0; Frame < 90; ++Frame)
			Tick(Eye);
		double MaxLag[2] = {};
		double MaxWristError[2] = {};
		double MinVelocity[2] = {TNumericLimits<double>::Max(), TNumericLimits<double>::Max()};
		double SteadyStart = 0.;
		const int32 Frames = bWalk ? 135 : 90;
		for (int32 Frame = 0; Frame < Frames; ++Frame)
		{
			if (Frame == 90)
				SteadyStart = Player->GetActorLocation().X;
			const double X = 25. + (bWalk ? 0. : 10. * FMath::Sin(2. * UE_DOUBLE_PI * (Frame + 1) / 90.));
			if (bWalk)
				Player->AddMovementInput(FVector::ForwardVector);
			else
				for (int32 Side = 0; Side < 2; ++Side)
					Controllers[Side]->SetRelativeLocation(FVector(X, Side == 0 ? -24. : 24., 135.));

			const float PreviousHalf = Capsule->GetUnscaledCapsuleHalfHeight();
			Tick(Eye + (Frame % 2 ? 0.01 : -0.01));
			if (!TestTrue(TEXT("Measured frame resized the capsule and solved both rigs"),
				Capsule->GetUnscaledCapsuleHalfHeight() != PreviousHalf && Scene.HasCurrentRigPose()))
				return false;
			for (int32 Side = 0; Side < 2; ++Side)
			{
				const double TargetX = Targets[Side]->GetComponentLocation().X;
				if (!TestEqual(TEXT("Target follows tracked X"), TargetX, Player->GetActorLocation().X + X, 0.02))
					return false;
				MaxLag[Side] = FMath::Max(MaxLag[Side], FMath::Abs(Bodies[Side]->GetComponentLocation().X - TargetX));
				const double WristX = Mesh->GetSocketLocation(Side == 0 ? TEXT("hand_l") : TEXT("hand_r")).X;
				const FTransform Physical = Hands->GetHandTargetTransform(Side == 0) * Mesh->GetComponentTransform();
				MaxWristError[Side] = FMath::Max(MaxWristError[Side], FMath::Abs(WristX - Physical.GetLocation().X));
				if (!bWalk || Frame >= 90)
					MinVelocity[Side] = FMath::Min(MinVelocity[Side], Targets[Side]->GetPhysicsLinearVelocity().X);
			}
		}
		if (bWalk)
			TestTrue(TEXT("Walk covers a metre in the last half second"), Player->GetActorLocation().X - SteadyStart >= 100.);
		for (int32 Side = 0; Side < 2; ++Side)
		{
			const FString Phase = FString(bWalk ? TEXT("Walk ") : TEXT("Swing ")) + (Side == 0 ? TEXT("left") : TEXT("right"));
			AddInfo(FString::Printf(TEXT("%s peak hand error %.4f cm, wrist error %.4f cm, minimum target velocity %.3f cm/s"),
				*Phase, MaxLag[Side], MaxWristError[Side], MinVelocity[Side]));
			TestTrue(Phase + TEXT(" physical hand stays within 5 mm of the target"), MaxLag[Side] <= 0.5);
			if (bWalk)
			{
				TestTrue(Phase + TEXT(" target keeps forward velocity"), MinVelocity[Side] > 0.);
				TestTrue(Phase + TEXT(" wrist stays within 5 mm of the calibrated hand"), MaxWristError[Side] <= 0.5);
			}
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimulatedVRCrouchHeightTest, "VRShooter.Movement.RoomScale.SimulatedCrouchHeight",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FSimulatedVRCrouchHeightTest::RunTest(const FString& Parameters)
{
	FRoomScaleWorld Scene;
	Scene.Player->GetController()->UnPossess();
	Scene.Player->SetRole(ROLE_SimulatedProxy);
	TGuardValue<uint64> FrameGuard(GFrameCounter, GFrameCounter);
	FRoomScaleMovementTestAccess::ReceiveTrackingState(Scene.Movement, 1, 170.f);
	Scene.Locomotion->RefreshAnimationState();
	TestEqual(TEXT("The first simulated crouch height starts at the received value"), Scene.Locomotion->GetHeightValue().Height, 170.f);

	FRoomScaleMovementTestAccess::ReceiveTrackingState(Scene.Movement, 1, 130.f);
	float Height = 170.f;
	bool bMonotonic = true;
	for (int32 Frame = 0; Frame < 60; ++Frame)
	{
		++GFrameCounter;
		Scene.World->Tick(LEVELTICK_All, 1.f / 60.f);
		Scene.Locomotion->RefreshAnimationState();
		const float Next = Scene.Locomotion->GetHeightValue().Height;
		bMonotonic &= Next <= Height && Next >= 130.f;
		Height = Next;
		if (Frame == 0)
		{
			TestTrue(TEXT("A new replicated height produces an intermediate animation value"), Height > 130.f && Height < 170.f);
			Scene.Locomotion->RefreshAnimationState();
			TestEqual(TEXT("A second update in the same frame preserves the animation value"), Scene.Locomotion->GetHeightValue().Height, Height);
		}
	}
	TestTrue(TEXT("Simulated crouch reaches the replicated target without overshoot"), bMonotonic && FMath::IsNearlyEqual(Height, 130.f, 0.01f));
	TestEqual(TEXT("The unsmoothed movement height remains available"), Scene.Movement->GetTrackingHeight(), 130.f);

	FRoomScaleMovementTestAccess::ReceiveTrackingState(Scene.Movement, 2, 145.f);
	Scene.Locomotion->RefreshAnimationState();
	TestEqual(TEXT("The new tracking generation starts at its received height"), Scene.Locomotion->GetHeightValue().Height, 145.f);
	Scene.Player->SetRole(ROLE_Authority);
	FRoomScaleMovementTestAccess::ReceiveTrackingState(Scene.Movement, 2, 168.f);
	Scene.Locomotion->RefreshAnimationState();
	TestEqual(TEXT("Remote authority uses the current movement height directly"), Scene.Locomotion->GetHeightValue().Height, 168.f);
	Scene.Player->SetRole(ROLE_SimulatedProxy);
	FRoomScaleMovementTestAccess::ReceiveTrackingState(Scene.Movement, 2, 152.f);
	Scene.Locomotion->RefreshAnimationState();
	TestEqual(TEXT("Reentering the simulated role seeds a fresh crouch height"), Scene.Locomotion->GetHeightValue().Height, 152.f);
	Scene.Player->SetRole(ROLE_Authority);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSplitBodyRigContractTest, "VRShooter.Movement.RoomScale.SplitBodyRigContract",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FSplitBodyRigContractTest::RunTest(const FString& Parameters)
{
	const auto CheckRig = [this](const TCHAR* Asset, const TCHAR* PreviousAsset, const UClass* NativeParent, TSet<FName> Expected)
	{
		const UClass* RigClass = LoadClass<UControlRig>(nullptr, Asset);
		if (!TestNotNull(Asset, RigClass))
			return;

		TestTrue(TEXT("Rig asset has its stage-specific native parent"), RigClass->GetSuperClass() == NativeParent);
		const FString PreviousClassPath = FString(PreviousAsset) + TEXT("_C");
		const TSoftClassPtr<UControlRig> SavedClass{FSoftObjectPath(PreviousClassPath)};
		TestTrue(TEXT("The previous soft rig class reference resolves"), SavedClass.LoadSynchronous() == RigClass);
		TestTrue(TEXT("The previous soft rig asset reference resolves"), FSoftObjectPath(PreviousAsset).TryLoad() == RigClass->ClassGeneratedBy);
		TestEqual(TEXT("The previous class import redirects"), FCoreRedirects::GetRedirectedName(
			ECoreRedirectFlags::Type_Class, FCoreRedirectObjectName(PreviousClassPath)).ToString(), FString(Asset));

		const UControlRig* Rig = RigClass->GetDefaultObject<UControlRig>();
		for (const FRigVMExternalVariable& Variable : Rig->GetExternalVariables())
		{
			TestTrue(*FString::Printf(TEXT("Expected public RigVM variable %s"), *Variable.Name.ToString()),
				Variable.bIsPublic && Expected.Remove(Variable.Name) == 1);
		}
		TestEqual(TEXT("All stage variables are available to RigVM"), Expected.Num(), 0);
	};

	CheckRig(TEXT("/Game/PlayerAnimation/BPCR_Body.BPCR_Body_C"), TEXT("/Game/PlayerAnimation/BPCR_LowerBody.BPCR_LowerBody"),
		UBodyControlRig::StaticClass(),
		{TEXT("bIsInEditor"), TEXT("bEnableControlsDraggingInEditor"), TEXT("OwnerScaleRatio"),
			TEXT("bUseLegsIK"), TEXT("bUseSpineIK"), TEXT("bUseHeadIK"), TEXT("AimPoint"), TEXT("SpineRotation"),
			TEXT("LeftFootTransform"), TEXT("RightFootTransform"), TEXT("LeftCalfTransform"), TEXT("RightCalfTransform"),
			TEXT("RootTransform"), TEXT("bRunLegsBeforeSpine")});
	CheckRig(TEXT("/Game/PlayerAnimation/BPCR_Hands.BPCR_Hands_C"), TEXT("/Game/PlayerAnimation/BPCR_UpperBody.BPCR_UpperBody"),
		UHandsControlRig::StaticClass(),
		{TEXT("bIsInEditor"), TEXT("bEnableControlsDraggingInEditor"), TEXT("OwnerScaleRatio"),
			TEXT("bUseHandsIK"), TEXT("bUseClavicleIK"), TEXT("LeftHandTransform"), TEXT("RightHandTransform"),
			TEXT("LeftClavicleRotation"), TEXT("RightClavicleRotation")});

	FRoomScaleWorld Scene;
	Scene.World->Tick(LEVELTICK_All, 1.f / 60.f);
	auto* Body = Scene.Player->FindComponentByClass<ULegsIKComponent>();
	auto* Hands = Scene.Player->FindComponentByClass<UHandsIKHelper>();
	auto* Left = FindObjectChecked<UStaticMeshComponent>(Scene.Player, TEXT("LeftHandSimulated"));
	auto* Right = FindObjectChecked<UStaticMeshComponent>(Scene.Player, TEXT("RightHandSimulated"));
	FIKParams Params;
	Params.MeshTransform = Scene.Player->GetMesh()->GetComponentTransform();
	const FVector Origin = Params.MeshTransform.GetLocation();
	const FVector Forward = Scene.Player->GetActorForwardVector() * 100.;
	const FVector Side = Scene.Player->GetActorRightVector() * 100.;

	// Supply distinct tracking and simulated poses before physics, then publish new simulated poses.
	Scene.Player->GetLeftMotionController()->SetWorldLocation(Origin + Forward - Side);
	Scene.Player->GetRightMotionController()->SetWorldLocation(Origin + Forward - Side);
	Left->SetWorldLocation(Origin + Forward + Side);
	Right->SetWorldLocation(Origin + Forward + Side);
	const FQuat Spine = Body->CalculateSpineIK(Params.MeshTransform);
	TestTrue(TEXT("Spine follows the available simulated hands even when tracking is on the opposite side"),
		Spine.Rotator().Roll < -0.1);

	Left->SetWorldLocation(Origin + Forward - Side);
	Right->SetWorldLocation(Origin + Forward - Side * 0.5);
	const FHandsIKData Arms = Hands->CalculateHandsIK(Params);
	TestTrue(TEXT("Hands IK uses both newly published simulated hand poses"),
		Arms.LeftHandTransform.Equals(Scene.Player->GetLeftHandSimulatedTransform())
		&& Arms.RightHandTransform.Equals(Scene.Player->GetRightHandSimulatedTransform()));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHandsIKFrameOrderTest, "VRShooter.Movement.RoomScale.HandsIKFrameOrder",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FHandsIKFrameOrderTest::RunTest(const FString& Parameters)
{
	FRoomScaleWorld Scene(true);
	if (!Scene.SetUpTrackedWrists(*this))
		return false;
	auto* Mesh = Scene.Player->GetVRBodyMesh();
	if (!TestTrue(TEXT("Production VR Blueprint selects a Hands rig"), Mesh->UsesSplitBodyRig()))
		return false;

	TGuardValue<uint64> FrameGuard(GFrameCounter, GFrameCounter);
	for (int32 Frame = 0; Frame < 30; ++Frame)
	{
		++GFrameCounter;
		Scene.World->Tick(LEVELTICK_All, 1.f / 90.f);
	}
	auto* HandsRig = Mesh->GetHandsRig();
	if (!TestNotNull(TEXT("The production Hands rig evaluated"), HandsRig))
		return false;

	const FName Fields[] = {TEXT("LeftHandTransform"), TEXT("RightHandTransform")};
	const FStructProperty* Inputs[] = {FindFProperty<FStructProperty>(HandsRig->GetClass(), Fields[0]),
		FindFProperty<FStructProperty>(HandsRig->GetClass(), Fields[1])};
	if (!TestNotNull(TEXT("Left hand rig input"), Inputs[0]) || !TestNotNull(TEXT("Right hand rig input"), Inputs[1]))
		return false;
	UMotionControllerComponent* Controllers[] = {Scene.Player->GetLeftMotionController(), Scene.Player->GetRightMotionController()};
	FBodyInstance* Bodies[] = {FindObjectChecked<UStaticMeshComponent>(Scene.Player, TEXT("LeftHandSimulated"))->GetBodyInstance(),
		FindObjectChecked<UStaticMeshComponent>(Scene.Player, TEXT("RightHandSimulated"))->GetBodyInstance()};
	if (!TestNotNull(TEXT("Left physics body"), Bodies[0]) || !TestNotNull(TEXT("Right physics body"), Bodies[1]))
		return false;
	const int32 SpineIndex = Mesh->GetBoneIndex(TEXT("spine_05"));
	if (!TestTrue(TEXT("Production mesh has the top spine bone"), SpineIndex != INDEX_NONE))
		return false;

	int32 Solves = 0, OutOfOrder = 0, MissingBody = 0;
	uint64 PhysicsFrame = MAX_uint64;
	FVector Targets[2];
	auto* Physics = Scene.World->GetPhysicsScene();
	const FDelegateHandle PhysicsHandle = Physics->OnPhysScenePreTick.AddLambda([&](FPhysScene_Chaos*, float)
	{
		PhysicsFrame = GFrameCounter;
		MissingBody += Mesh->GetBodyPoseFrame() != GFrameCounter;
		OutOfOrder += Solves != 0;
	});
	const FDelegateHandle HandsHandle = HandsRig->OnPreForwardsSolve_AnyThread().AddLambda([&](UControlRig*, const FName&)
	{
		++Solves;
		OutOfOrder += PhysicsFrame != GFrameCounter;
		for (int32 Hand = 0; Hand < 2; ++Hand)
			Targets[Hand] = Inputs[Hand]->ContainerPtrToValuePtr<FTransform>(HandsRig)->GetLocation();
	});

	double Previous[2] = {Bodies[0]->GetUnrealWorldTransform().GetLocation().Z, Bodies[1]->GetUnrealWorldTransform().GetLocation().Z};
	int32 Missing = 0, Extra = 0, Distinct = 0, Mismatch = 0, SpineChanges = 0;
	int32 ChangedBodyBones = 0;
	for (int32 Frame = 0; Frame < 360; ++Frame)
	{
		Controllers[0]->SetRelativeLocation(FVector(25., -24., 135. + 8. * FMath::Sin(0.13 * Frame)));
		Controllers[1]->SetRelativeLocation(FVector(25., 24., 135. + 6. * FMath::Sin(0.19 * Frame)));
		if (Frame == 120)
			Scene.Player->Jump();
		if (Frame == 121)
			Scene.Player->StopJumping();
		Solves = 0;
		++GFrameCounter;
		const float Delta = Frame < 180 ? 1.f / 90.f : (Frame % 2 ? 1.f / 60.f : 1.f / 120.f);
		Scene.World->Tick(LEVELTICK_All, Delta);
		Missing += Solves == 0;
		Extra += FMath::Max(Solves - 1, 0);
		const UBodyControlRig* BodyRig = Mesh->GetMeshBodyRig();
		if (!BodyRig || !BodyRig->GetHierarchy())
			++ChangedBodyBones;
		else
			for (const FName Bone : {TEXT("head"), TEXT("pelvis"), TEXT("foot_l"), TEXT("foot_r")})
			{
				FTransform BeforeHands;
				ChangedBodyBones += !BodyRigSupport::TryReadBone(*BodyRig->GetHierarchy(), Bone, BeforeHands)
					|| !Mesh->GetSocketTransform(Bone, RTS_Component).Equals(BeforeHands, 0.001);
			}
		SpineChanges += !Mesh->GetComponentSpaceTransforms()[SpineIndex].Equals(Mesh->GetBodySpineTransform(), 0.001);
		for (int32 Hand = 0; Hand < 2; ++Hand)
		{
			const double Current = Bodies[Hand]->GetUnrealWorldTransform().GetLocation().Z;
			Distinct += FMath::Abs(Current - Previous[Hand]) > 0.01;
			if (Solves)
			{
				const double Input = Mesh->GetComponentTransform().TransformPosition(Targets[Hand]).Z;
				Mismatch += !FMath::IsNearlyEqual(Input, Current, 0.001);
			}
			Previous[Hand] = Current;
		}
	}
	HandsRig->OnPreForwardsSolve_AnyThread().Remove(HandsHandle);
	Physics->OnPhysScenePreTick.Remove(PhysicsHandle);
	TestEqual(TEXT("The Body pose and origin alignment precede hand physics"), MissingBody, 0);
	TestEqual(TEXT("Hands solve follows the physics start"), OutOfOrder, 0);
	TestEqual(TEXT("No missed Hands solves"), Missing, 0);
	TestEqual(TEXT("No duplicate Hands solves"), Extra, 0);
	TestTrue(TEXT("Physical hand heights distinguish the frames"), Distinct > 650);
	TestEqual(TEXT("Hands IK receives both current physics samples"), Mismatch, 0);
	TestEqual(TEXT("Hands IK preserves the solved spine"), SpineChanges, 0);
	TestEqual(TEXT("Hands IK preserves the head, pelvis and both feet"), ChangedBodyBones, 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FRoomScaleVerticalWristsTest, "VRShooter.Movement.RoomScale.VerticalWrists",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FRoomScaleVerticalWristsTest::RunTest(const FString& Parameters)
{
	FRoomScaleWorld Scene(true);
	if (!Scene.SetUpTrackedWrists(*this, true))
		return false;
	auto* Mesh = Scene.Player->GetVRBodyMesh();
	if (!TestTrue(TEXT("Production VR Blueprint selects a Hands rig"), Mesh->UsesSplitBodyRig()))
		return false;
	TGuardValue<uint64> FrameGuard(GFrameCounter, GFrameCounter);
	for (int32 Frame = 0; Frame < 90; ++Frame)
	{
		++GFrameCounter;
		Scene.World->Tick(LEVELTICK_All, 1.f / 90.f);
	}
	const auto* Hands = Scene.Player->FindComponentByClass<UHandsIKHelper>();
	const double PlatformX = Scene.Player->GetActorLocation().X + 140.;
	Scene.AddBox(FVector(PlatformX, 0., 12.), FVector(65., 150., 12.));
	for (bool bJump : {false, true})
	{
		const double StartZ = Scene.Player->GetActorLocation().Z;
		double PeakRise = 0.;
		double MaxTargetZError = 0.;
		double MaxWristZError = 0.;
		double MaxBodyTargetError = 0.;
		double MaxWristBodyError = 0.;
		double MaxPrePhysicsTargetError = 0.;
		double MaxWristErrorChange = 0.;
		double PreviousWristError[2] = {};
		double MinIK = Scene.Player->GetIKOffset();
		double MaxIK = MinIK;
		if (bJump)
			Scene.Player->Jump();
		for (int32 Frame = 0; Frame < 180; ++Frame)
		{
			if (!bJump)
				Scene.Player->AddMovementInput(FVector::ForwardVector);
			++GFrameCounter;
			Scene.World->Tick(LEVELTICK_All, 1.f / 90.f);
			if (!TestTrue(TEXT("Both wrist rigs evaluated the measured frame"), Scene.HasCurrentRigPose()))
				return false;
			PeakRise = FMath::Max(PeakRise, Scene.Player->GetActorLocation().Z - StartZ);
			MinIK = FMath::Min(MinIK, double(Scene.Player->GetIKOffset()));
			MaxIK = FMath::Max(MaxIK, double(Scene.Player->GetIKOffset()));
			for (bool bLeft : {true, false})
			{
				const auto* Hand = bLeft ? Scene.Player->GetLeftMotionController() : Scene.Player->GetRightMotionController();
				const FTransform& Origin = Scene.Player->GetVROrigin()->GetComponentTransform();
				const double ExpectedZ = Scene.Camera->GetComponentLocation().Z
					+ Origin.TransformVector(Hand->GetRelativeLocation() - Scene.Player->TrackingPose.GetLocation()).Z;
				const double WristZ = Mesh->GetSocketLocation(bLeft ? TEXT("hand_l") : TEXT("hand_r")).Z;
				const double BodyZ = FindObjectChecked<UStaticMeshComponent>(Scene.Player, bLeft ? TEXT("LeftHandSimulated") : TEXT("RightHandSimulated"))->GetComponentLocation().Z;
				const double PhysicsTargetZ = Mesh->GetHandTargetZ(bLeft);
				MaxPrePhysicsTargetError = FMath::Max(MaxPrePhysicsTargetError, FMath::Abs(PhysicsTargetZ - ExpectedZ));
				MaxBodyTargetError = FMath::Max(MaxBodyTargetError, FMath::Abs(BodyZ - PhysicsTargetZ));
				const FTransform PhysicalWrist = Hands->GetHandTargetTransform(bLeft) * Mesh->GetComponentTransform();
				MaxWristBodyError = FMath::Max(MaxWristBodyError, FMath::Abs(PhysicalWrist.GetLocation().Z - WristZ));
				const double WristOffsetZ = Hand->GetComponentTransform().TransformVectorNoScale(Scene.WristOffsets[bLeft ? 0 : 1].GetLocation()).Z;
				const double WristError = WristZ - (ExpectedZ + WristOffsetZ);
				const int32 HandIndex = bLeft ? 0 : 1;
				if (Frame > 0)
					MaxWristErrorChange = FMath::Max(MaxWristErrorChange, FMath::Abs(WristError - PreviousWristError[HandIndex]));
				PreviousWristError[HandIndex] = WristError;
				MaxWristZError = FMath::Max(MaxWristZError, FMath::Abs(WristError));
				MaxTargetZError = FMath::Max(MaxTargetZError, FMath::Abs(Hand->GetComponentLocation().Z - ExpectedZ));
			}
		}
		if (bJump)
			Scene.Player->StopJumping();
		const FString Phase = bJump ? TEXT("Jump") : TEXT("Step");
		AddInfo(FString::Printf(TEXT("%s: rise %.3f, leg IK range %.3f, maximum controller/wrist height error %.3f / %.3f cm"),
			*Phase, PeakRise, MaxIK - MinIK, MaxTargetZError, MaxWristZError));
		AddInfo(FString::Printf(TEXT("Pre-physics target error %.3f; body-target %.3f; wrist-body %.3f; peak one-frame wrist error change %.3f cm"),
			MaxPrePhysicsTargetError, MaxBodyTargetError, MaxWristBodyError, MaxWristErrorChange));
		TestTrue(Phase + TEXT(" raised the capsule"), PeakRise > (bJump ? 30. : 20.));
		TestTrue(Phase + TEXT(" ended back on the floor"), Scene.Movement->IsMovingOnGround() && FMath::Abs(Scene.Player->GetActorLocation().Z - StartZ) < 1.);
		TestTrue(Phase + TEXT(" exercised leg IK"), MaxIK - MinIK > 1.);
		TestTrue(Phase + TEXT(" keeps the controller targets at tracked height"), MaxTargetZError < 0.02);
		TestTrue(Phase + TEXT(" aligns the physical targets before Chaos"), MaxPrePhysicsTargetError < 0.02);
		TestTrue(Phase + TEXT(" aligns calibrated skeletal wrists to their physical inputs"), MaxWristBodyError < 0.02);
		TestTrue(Phase + TEXT(" keeps the wrists within 5 mm of tracked height"), MaxWristZError < 0.5);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FRoomScaleVelocityTest, "VRShooter.Movement.RoomScale.Velocity",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FRoomScaleVelocityTest::RunTest(const FString& Parameters)
{
	FRoomScaleWorld Scene;
	const FVector Start = Scene.Player->GetActorLocation();
	const FTransform Origin = Scene.Player->GetVROrigin()->GetComponentTransform();
	Scene.MoveTracking(FVector(10., 0., 0.));
	TestTrue(TEXT("Tracked displacement moves the capsule"), FMath::IsNearlyEqual(Scene.Player->GetActorLocation().X - Start.X, 10., 0.02));
	TestTrue(TEXT("Room-scale recentering preserves tracking world XY"), Scene.Player->GetVROrigin()->GetComponentLocation().Equals(Origin.GetLocation(), 0.02));
	TestTrue(TEXT("Animation sees forward room-scale speed"), FMath::IsNearlyEqual(Scene.Locomotion->GetSpeed(), 100.f, 0.1f));
	TestTrue(TEXT("Animation sees forward direction"), FMath::IsNearlyEqual(Scene.Locomotion->GetForwardSpeed(), 1.f));
	TestTrue(TEXT("Room-scale adds no persistent physical velocity"), Scene.Movement->Velocity.IsNearlyZero());
	Scene.Tick();
	TestTrue(TEXT("Animation stops immediately when tracking stops"), FMath::IsNearlyZero(Scene.Locomotion->GetSpeed(), 0.1f));
	Scene.MoveTracking(FVector(-10., 0., 0.));
	TestTrue(TEXT("Backwards direction is negative forward"), FMath::IsNearlyEqual(Scene.Locomotion->GetForwardSpeed(), -1.f));
	TestTrue(TEXT("Pure backwards has a 180-degree movement angle"), FMath::IsNearlyEqual(FMath::Abs(Scene.Locomotion->GetMovementAngle()), 180.f, 0.1f));
	Scene.MoveTracking(FVector(0., 10., 0.));
	TestTrue(TEXT("Right direction reaches animation"), FMath::IsNearlyEqual(Scene.Locomotion->GetRightSpeed(), 1.f));
	Scene.MoveTracking(FVector(0., -10., 0.));
	TestTrue(TEXT("Left direction reaches animation"), FMath::IsNearlyEqual(Scene.Locomotion->GetRightSpeed(), -1.f));
	const FVector BeforeCombined = Scene.Player->GetActorLocation();
	Scene.Movement->MaxWalkSpeed = 100.f;
	Scene.Movement->Velocity = FVector(100., 0., 0.);
	Scene.Player->AddMovementInput(FVector::ForwardVector);
	Scene.MoveTracking(FVector(10., 0., 0.));
	const float CombinedSpeed = (Scene.Player->GetActorLocation().X - BeforeCombined.X) / 0.1f;
	TestTrue(TEXT("Joystick and tracking speed add once"), FMath::IsNearlyEqual(Scene.Locomotion->GetSpeed(), CombinedSpeed, 0.1f));
	TestTrue(TEXT("Ordinary walking remains active"), Scene.Movement->Velocity.X > 0.f);
	Scene.Player->SetActorLocation(FVector(0., 0., 500.));
	Scene.Movement->SetMovementMode(MOVE_Falling);
	Scene.Movement->GravityScale = 0.f;
	Scene.Movement->Velocity = FVector(0., 0., 40.);
	Scene.MoveTracking(FVector(10., 0., 0.));
	TestTrue(TEXT("Room-scale preserves vertical movement velocity"), FMath::IsNearlyEqual(Scene.Locomotion->GetVerticalSpeed(), 40.f, 0.1f));
	TestTrue(TEXT("Airborne tracking reaches horizontal animation"), Scene.Locomotion->GetSpeed() > 90.f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTravelSlopeTest, "VRShooter.Movement.RoomScale.TravelSlope",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTravelSlopeTest::RunTest(const FString& Parameters)
{
	FRoomScaleWorld Scene;
	TGuardValue<uint64> FrameGuard(GFrameCounter, GFrameCounter);
	Scene.MoveTracking(FVector(10., 0., 0.));
	auto* Mesh = Scene.Player->GetMesh();
	const FVector Base = Mesh->GetComponentLocation();
	const FVector Offset = Base + FVector(0., 300., 0.);
	BodySupportFixture::AddBox(*Scene.Player, Offset + FVector::UpVector * 15., FVector(80., 80., 4.),
		FRotator(30., 0., 0.), ECC_Visibility);
	const auto Sample = [&](FVector Pivot)
	{
		Mesh->SetWorldLocation(Pivot);
		Scene.Locomotion->RefreshAnimationState();
		return Scene.Locomotion->GetTravelSlope().Degrees.Get(-1.f);
	};
	TestTrue(TEXT("A flat tread under the pivot has zero grade"), FMath::IsNearlyZero(Sample(Base)));
	TestTrue(TEXT("Room-scale velocity and the shifted mesh, not the capsule, select the slope"),
		FMath::IsNearlyEqual(Sample(Offset), 30.f, 0.02f));
	TestTrue(TEXT("Repeated refresh of the same pivot keeps its slope"), FMath::IsNearlyEqual(Sample(Offset), 30.f, 0.02f));
	Scene.Player->SetActorRotation(FRotator(0., 90., 0.));
	TestTrue(TEXT("Turning sideways leaves world-space grade unchanged"), FMath::IsNearlyEqual(Sample(Offset), 30.f, 0.02f));
	Scene.Player->SetActorRotation(FRotator(0., 180., 0.));
	TestTrue(TEXT("Walking backwards leaves grade unchanged"), FMath::IsNearlyEqual(Sample(Offset), 30.f, 0.02f));
	const auto Serial = Scene.Locomotion->GetTravelSlope().ResetSerial;
	TestTrue(TEXT("Short teleport succeeds"), Scene.Player->TeleportTo(Scene.Player->GetActorLocation() + FVector::ForwardVector,
		FRotator::ZeroRotator, false, true));
	TestTrue(TEXT("A short teleport clears grade history"), Scene.Locomotion->GetTravelSlope().ResetSerial != Serial);
	Scene.Movement->Velocity = FVector(150., 0., 0.);
	TestEqual(TEXT("A pivot over a void loses the sample"), Sample(Base + FVector(0., 7000., 0.)), -1.f);
	const FVector Steep = Base + FVector(0., -300., 0.);
	BodySupportFixture::AddBox(*Scene.Player, Steep + FVector::UpVector * 15., FVector(80., 80., 4.),
		FRotator(65., 0., 0.), ECC_Visibility);
	TestEqual(TEXT("An unwalkable hit cannot shorten stride"), Sample(Steep), -1.f);
	TestTrue(TEXT("A walkable hit recovers after a miss"), FMath::IsNearlyEqual(Sample(Offset), 30.f, 0.02f));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FRoomScaleRotationTest, "VRShooter.Movement.RoomScale.Rotation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FRoomScaleRotationTest::RunTest(const FString& Parameters)
{
	FRoomScaleWorld Scene;
	Scene.Player->ViewOffset.X = 15.;
	Scene.Movement->SetRoomScaleEnabled(false);
	Scene.Movement->SetRoomScaleEnabled(true);
	Scene.Player->TrackingPose.SetLocation(Scene.Player->ViewOffset);
	Scene.Tick();
	const FTransform InitialOrigin = Scene.Player->GetVROrigin()->GetComponentTransform();
	Scene.Player->TrackingPose.SetRotation(FRotator(0.f, 90.f, 0.f).Quaternion());
	Scene.Tick();
	TestTrue(TEXT("Body yaw uses fresh tracking rather than cached camera"), FMath::IsNearlyEqual(Scene.Player->GetActorRotation().Yaw, 90.f, 0.02f));
	TestTrue(TEXT("Physical turn keeps tracking origin in world"), Scene.Player->GetVROrigin()->GetComponentTransform().Equals(InitialOrigin, 0.02f));
	const FVector Head = Scene.Player->GetVROrigin()->GetComponentTransform().TransformPosition(Scene.Player->TrackingPose.GetLocation());
	TestTrue(TEXT("Tracked head remains centered on the capsule after rotation"),
		FVector::Dist2D(Head, Scene.Player->GetActorLocation()) < 0.02);
	Scene.Movement->AddRoomScaleTurn(45.f);
	Scene.Tick();
	const FVector TurnedHead = Scene.Player->GetVROrigin()->GetComponentTransform().TransformPosition(Scene.Player->TrackingPose.GetLocation());
	TestTrue(TEXT("Artificial turn keeps the HMD pivot stationary"), Head.Equals(TurnedHead, 0.02));
	TestTrue(TEXT("Artificial turn reaches body yaw"), FMath::IsNearlyEqual(Scene.Player->GetActorRotation().Yaw, 135.f, 0.02f));
	const FVector Before = Scene.Player->GetActorLocation();
	Scene.Player->ViewOffset.X += 30.;
	Scene.Tick();
	TestTrue(TEXT("Animated socket changes cannot drive capsule feedback"), Scene.Player->GetActorLocation().Equals(Before, 0.02));
	Scene.Player->bTrackingValid = false;
	Scene.MoveTracking(FVector(100., 0., 0.));
	TestTrue(TEXT("Invalid tracking does not move the body"), Scene.Player->GetActorLocation().Equals(Before, 0.02));
	Scene.Movement->SetRoomScaleEnabled(false);
	Scene.Player->bTrackingValid = true;
	Scene.Tick();
	TestTrue(TEXT("Disabled room-scale does not consume tracking"), Scene.Player->GetActorLocation().Equals(Before, 0.02));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FRoomScaleCollisionTest, "VRShooter.Movement.RoomScale.Collision",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FRoomScaleCollisionTest::RunTest(const FString& Parameters)
{
	FRoomScaleWorld Scene;
	Scene.AddBox(FVector(110., 0., 200.), FVector(10., 1000., 200.));
	for (int32 Index = 0; Index < 10; ++Index)
		Scene.MoveTracking(FVector(20., 0., 0.));
	const double Gap = 100. - Scene.Player->GetActorLocation().X - Scene.Player->GetCapsuleComponent()->GetScaledCapsuleRadius();
	TestTrue(TEXT("Room-scale capsule reaches the wall with sweep pullback"), Gap >= 0. && Gap < 5.);
	TestTrue(TEXT("Blocked motion is not reported as animation speed"), Scene.Locomotion->GetSpeed() < 0.1f);
	const double PreviousY = Scene.Player->GetActorLocation().Y;
	Scene.MoveTracking(FVector(20., 10., 0.));
	AddInfo(FString::Printf(TEXT("Slide: location=%s previous Y=%.3f speed=%.3f"), *Scene.Player->GetActorLocation().ToString(), PreviousY, Scene.Locomotion->GetSpeed()));
	TestTrue(TEXT("Room-scale can slide along a blocking wall"), Scene.Player->GetActorLocation().Y > PreviousY + 9.);
	TestTrue(TEXT("Animation gets the actual slide velocity"), FMath::IsNearlyEqual(Scene.Locomotion->GetSpeed(), 100.f, 1.f));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FRoomScalePredictionTest, "VRShooter.Movement.RoomScale.Prediction",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FRoomScalePredictionTest::RunTest(const FString& Parameters)
{
	FRoomScaleWorld Scene;
	Scene.Player->TrackingPose.AddToTranslation(FVector(10., 0., 0.));
	FRoomScaleMovementTestAccess::Prepare(Scene.Movement);
	auto* Prediction = static_cast<FNetworkPredictionData_Client_Character*>(Scene.Movement->GetPredictionData_Client());
	FSavedMovePtr Saved = Prediction->AllocateNewMove();
	Saved->SetMoveFor(Scene.Player, 0.1f, FVector::ZeroVector, *Prediction);
	auto* RoomSaved = static_cast<FSavedMove_RoomScale*>(Saved.Get());
	TestTrue(TEXT("Saved move captures room-scale displacement"), RoomSaved->RoomScale.Delta.Equals(FVector(10., 0., 0.), 0.01));
	FSavedMovePtr Acked = Prediction->AllocateNewMove();
	TestTrue(TEXT("Room-scale changes count as important lost moves"), Saved->IsImportantMove(Acked));
	TestFalse(TEXT("Nonzero displacement cannot be combined"), Saved->CanCombineWith(Saved, Scene.Player, 0.25f));
	FRoomScaleNetworkMoveData Outgoing;
	Outgoing.ClientFillNetworkMoveData(*Saved, FCharacterNetworkMoveData::ENetworkMoveType::NewMove);
	FBitWriter Writer(0, true);
	TestTrue(TEXT("Custom move serializes"), Outgoing.Serialize(*Scene.Movement, Writer, nullptr, FCharacterNetworkMoveData::ENetworkMoveType::NewMove));
	FBitReader Reader(Writer.GetData(), Writer.GetNumBits());
	FRoomScaleNetworkMoveData Incoming;
	TestTrue(TEXT("Custom move deserializes"), Incoming.Serialize(*Scene.Movement, Reader, nullptr, FCharacterNetworkMoveData::ENetworkMoveType::NewMove));
	TestTrue(TEXT("Cumulative room-scale displacement survives transport"), Incoming.RoomScale.AccumulatedDelta.Equals(FVector(10., 0., 0.), 0.01));
	TestTrue(TEXT("Tracking enable flag survives transport"), Incoming.RoomScale.bEnabled);
	TestEqual(TEXT("Tracking generation survives transport"), Incoming.RoomScale.Generation, Scene.Movement->GetTrackingGeneration());
	Scene.Player->TrackingPose.AddToTranslation(FVector(500., 0., 0.));
	const int32 Reads = Scene.Player->TrackingReads;
	const FTransform RelativeOrigin = Scene.Player->GetVROrigin()->GetRelativeTransform();
	Saved->PrepMoveFor(Scene.Player);
	FRoomScaleMovementTestAccess::Replay(Scene.Movement, 0.1f);
	TestTrue(TEXT("Replay uses saved input rather than fresh tracking"), FMath::IsNearlyEqual(Scene.Player->GetActorLocation().X, 10., 0.02));
	TestEqual(TEXT("Replay never polls live XR"), Scene.Player->TrackingReads, Reads);
	TestTrue(TEXT("Replay does not apply origin compensation twice"), Scene.Player->GetVROrigin()->GetRelativeTransform().Equals(RelativeOrigin, 0.02f));
	FRoomScaleMovementTestAccess::Replay(Scene.Movement, 0.1f);
	TestTrue(TEXT("A forced movement tick cannot repeat the consumed displacement"), FMath::IsNearlyEqual(Scene.Player->GetActorLocation().X, 10., 0.02));
	Scene.Player->SetActorLocation(FVector(0., 0., 98.));
	Incoming.RoomScale.AccumulatedDelta = FVector(10., 0., 0.);
	FRoomScaleMovementTestAccess::Receive(Scene.Movement, Incoming, 0.1f);
	Incoming.RoomScale.AccumulatedDelta = FVector(30., 0., 0.);
	FRoomScaleMovementTestAccess::Receive(Scene.Movement, Incoming, 0.1f);
	TestTrue(TEXT("Cumulative input recovers a missing intermediate frame"), FMath::IsNearlyEqual(Scene.Player->GetActorLocation().X, 30., 0.02));
	FRoomScaleMovementTestAccess::Receive(Scene.Movement, Incoming, 0.1f);
	TestTrue(TEXT("Consumed input is not applied twice"), FMath::IsNearlyEqual(Scene.Player->GetActorLocation().X, 30., 0.02));
	RoomSaved->Clear();
	TestFalse(TEXT("Recycled saved move clears room-scale state"), RoomSaved->RoomScale.bEnabled);
	return true;
}

namespace
{
	struct FTestInputSubsystem : IEnhancedInputSubsystemInterface
	{
		UEnhancedPlayerInput* PlayerInput = nullptr;
		TMap<TObjectPtr<const UInputAction>, FInjectedInput> ContinuousInputs;

		UEnhancedPlayerInput* GetPlayerInput() const override { return PlayerInput; }
		TMap<TObjectPtr<const UInputAction>, FInjectedInput>& GetContinuouslyInjectedInputs() override
		{
			return ContinuousInputs;
		}
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FPalmLODTest, "VRShooter.Palms.LOD",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FPalmLODTest::RunTest(const FString&)
{
	const auto* Defaults = LoadClass<AVRPlayer>(nullptr, TEXT("/Game/Player/BP_VRPlayer.BP_VRPlayer_C"))->GetDefaultObject<AVRPlayer>();
	auto* Body = Defaults->GetMesh()->GetSkeletalMeshAsset();
	const auto& Skeleton = Body->GetRefSkeleton();
	FAnimNode_ApplyPalm Node;
	Node.Frame.Weight = 1.f;
	Node.Frame.Pose.Local[8] = FRotator(42., 15., 3.).Quaternion();
	for (bool Left : {true,false})
	{
		FMemMark Mark(FMemStack::Get());
		Node.bLeft = Left;
		const auto Missing = Skeleton.FindBoneIndex(Palm::Bone(Left, 6));
		const auto Middle = Skeleton.FindBoneIndex(Palm::Bone(Left, 8));
		const auto Other = Skeleton.FindBoneIndex(Palm::Bone(!Left, 8));
		TArray<FBoneIndexType> Required;
		for (int32 I = 0; I < Skeleton.GetRawBoneNum(); ++I)
			if (I != Missing && !Skeleton.BoneIsChildOf(I, Missing))
				Required.Add(I);
		FBoneContainer Bones(Required, UE::Anim::FCurveFilterSettings(), *Body);
		Node.ResolveBones(Bones);
		FCompactPose Pose;
		Pose.SetBoneContainer(&Bones);
		Pose.ResetToRefPose();
		const auto Chain = Bones.MakeCompactPoseIndex(FMeshPoseBoneIndex(Middle));
		const FTransform Incoming(FRotator(2., -14., 6.), FVector(1., 2., 3.));
		Pose[Chain] = Incoming;
		Node.Frame.Weight = 0.f;
		Node.Apply(Pose);
		TestTrue(TEXT("No palm override preserves incoming fingers"), Pose[Chain].Equals(Incoming));
		Node.Frame.Weight = 1.f;
		Node.Apply(Pose);
		TestEqual(TEXT("Missing tip has no compact index"), Node.Indices[Left][6], INDEX_NONE);
		TestTrue(TEXT("Remaining middle chain applied"), Pose[Bones.MakeCompactPoseIndex(FMeshPoseBoneIndex(Middle))]
			.GetRotation().Equals(Node.Frame.Pose.Local[8]));
		TestTrue(TEXT("Other side unchanged"), Pose[Bones.MakeCompactPoseIndex(FMeshPoseBoneIndex(Other))]
			.GetRotation().Equals(Skeleton.GetRefBonePose()[Other].GetRotation()));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FPalmBodyTest, "VRShooter.Palms.Body",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FPalmBodyTest::RunTest(const FString& Parameters)
{
	FRoomScaleWorld Scene(true);
	if (!Scene.SetUpTrackedWrists(*this, true))
		return false;
	TGuardValue<uint64> FrameGuard(GFrameCounter, GFrameCounter);
	auto* Player = Scene.Player;
	auto* Body = Player->GetVRBodyMesh();
	auto* Defaults = LoadClass<AVRPlayer>(nullptr, TEXT("/Game/Player/BP_VRPlayer.BP_VRPlayer_C"))->GetDefaultObject<AVRPlayer>();
	auto* PC = CastChecked<APlayerController>(Player->GetController());
	auto* Input = NewObject<UEnhancedPlayerInput>(PC);
	FTestInputSubsystem Subsystem;
	Subsystem.PlayerInput = Input;
	FModifyContextOptions Options;
	Options.bForceImmediately = true;
	Subsystem.AddMappingContext(LoadObject<UInputMappingContext>(nullptr, TEXT("/Game/Input/IMC_VR.IMC_VR")), 0, Options);
	auto* Component = NewObject<UEnhancedInputComponent>(Player);
	auto Tick = [&]
	{
		++GFrameCounter;
		Scene.World->Tick(LEVELTICK_All, 1.f / 90.f);
	};
	Body->SetRelativeScale3D(FVector(1.13));
	Body->SetRelativeRotation(FRotator(0., -62., 0.));
	for (int32 I = 0; I < 30; ++I)
		Tick();
	FTransform Wrists[2];
	for (bool Left : {true,false})
	{
		auto* Arm = Left ? Player->LeftPalmAnimator.Get() : Player->RightPalmAnimator.Get();
		auto* Template = Left ? Defaults->LeftPalmAnimator.Get() : Defaults->RightPalmAnimator.Get();
		auto* Linked = Cast<UPalmAnimInstance>(Body->GetAnimInstance()->GetLinkedAnimGraphInstanceByTag(Left ? TEXT("LeftPalm") : TEXT("RightPalm")));
		bool Side = !Left;
		if (!TestTrue(TEXT("Independent linked instance"), Linked && Linked->ResolvePalm(Side) == Arm && Side == Left))
			return false;
		TestTrue(TEXT("Unconfigured hand passes through"), Arm->Sample(Body->GetSkeletalMeshAsset(), 0.f).Weight == 0.f);
		Wrists[Left] = Body->GetSocketTransform(Left ? TEXT("hand_l") : TEXT("hand_r"), RTS_Component);
		Arm->PreviewHand = Template->PreviewHand;
		Arm->FreeHand = Template->FreeHand;
		if (!TestTrue(TEXT("Free hand configuration"), Arm->PreviewHand && Arm->FreeHand.Channels.Num() == 3))
			return false;
		PalmFixture::Populate(Arm->FreeHand, Arm->PreviewHand, Left, false);
		Arm->ThumbGrabFallback = Template->ThumbGrabFallback;
		Arm->ResetPose();
	}
	Body->InitAnim(true);
	Tick();
	for (bool Left : {true,false})
	{
		auto* Arm = Left ? Player->LeftPalmAnimator.Get() : Player->RightPalmAnimator.Get();
		const FName Wrist = Left ? TEXT("hand_l") : TEXT("hand_r");
		const auto WristWorld = Body->GetSocketTransform(Wrist, RTS_Component);
		TestTrue(TEXT("Stationary wrist unchanged after posing"), WristWorld.Equals(Wrists[Left], .05));
		auto* XR = Arm->PreviewHand.Get();
		const auto& Skeleton = XR->GetRefSkeleton();
		Palm::FRotations Authored;
		Palm::FBinding Binding;
		if (!TestTrue(TEXT("Temporary free hand loads"), Binding.Bind(Arm->FreeHand, XR, Left)))
			return false;
		Binding.Evaluate(Authored, {});
		FTransform XRHand, XRPalm, MannyHand, MannyPalm;
		Palm::Frames(*XR, Left, XRHand, XRPalm);
		Palm::Frames(*Body->GetSkeletalMeshAsset(), Left, MannyHand, MannyPalm);
		FTransform Joint;
		double MaxDistance = 0.;
		const auto Sample = Arm->Sample(Body->GetSkeletalMeshAsset(), 0.f);
		double MaxAngle = 0.;
		for (int32 I = 0; I < Palm::BoneCount; ++I)
		{
			const FName Name = Palm::Bone(Left, I);
			const int32 Index = Skeleton.FindBoneIndex(Name);
			const FTransform Parent = !I || Palm::Finger(I - 1) != Palm::Finger(I) ? XRHand : Joint;
			FTransform Local = Skeleton.GetRefBonePose()[Index];
			Local.SetRotation(Authored.Local[I]);
			Joint = Local * Parent;
			const FTransform Relative = Body->GetSocketTransform(Name, RTS_Component).GetRelativeTransform(WristWorld);
			const auto Expected = Joint.GetRelativeTransform(XRPalm);
			const auto Actual = Relative * MannyHand.GetRelativeTransform(MannyPalm);
			const auto Final = Body->GetSocketTransform(Name, RTS_Component)
				.GetRelativeTransform(Body->GetSocketTransform(Body->GetParentBone(Name), RTS_Component));
			const double Angle = FMath::RadiansToDegrees(Final.GetRotation().AngularDistance(Sample.Pose.Local[I]));
			MaxAngle = FMath::Max(MaxAngle, Angle);
			MaxDistance = FMath::Max(MaxDistance, FVector::Distance(Expected.GetLocation(), Actual.GetLocation()));
		}
		TestTrue(FString::Printf(TEXT("%s after Hands IK, max palm-space error %.5f cm"), *Wrist.ToString(), MaxDistance), MaxDistance < .02);
		TestTrue(FString::Printf(TEXT("%s max local error %.5f degrees"), *Wrist.ToString(), MaxAngle), MaxAngle < .05);
	}

	auto* Left = Player->LeftPalmAnimator.Get();
	auto* Right = Player->RightPalmAnimator.Get();
	PC->PlayerInput = Input;
	const auto& Index = Left->FreeHand.Channels[2];
	const auto* Settings = GetDefault<UPalmSettings>();
	const auto Send = [&](float P, bool bTouch)
	{
		Input->InjectInputForAction(Index.InputAction, FInputActionValue(P));
		Input->InjectInputForAction(Index.TouchAction, FInputActionValue(bTouch));
		Input->ProcessInputStack({Component}, .1f, false);
		return Left->Sample(Body->GetSkeletalMeshAsset(), Settings->ApproachSeconds + Settings->WithdrawSeconds).Pose.Local[4];
	};
	const FQuat Rest = Send(0, false);
	const FQuat Contact = Send(0, true);
	TestTrue(TEXT("Contact without pressure"), Rest.AngularDistance(Contact) > .01);
	const FQuat Half = Send(.5f, false);
	const FQuat Full = Send(1, true);
	TestTrue(TEXT("Full-range pressure"), Half.AngularDistance(FQuat::Slerp(Contact, Full, .5)) < .001);
	TestTrue(TEXT("Sensor release during squeeze"), Send(.05f, false).AngularDistance(Rest) > .01);
	TestTrue(TEXT("Pressure release"), Send(0, true).Equals(Contact));
	Input->ProcessInputStack({Component}, .1f, false);
	TestTrue(TEXT("Canceled input"), Left->Sample(Body->GetSkeletalMeshAsset(), 1.f).Pose.Local[4].Equals(Rest));
	PC->SetActorTickEnabled(false);
	auto* ItemClass = LoadClass<AInteractableActor>(nullptr, TEXT("/Game/Items/Weapons/Colt/BP_SemiAutoRevoler.BP_SemiAutoRevoler_C"));
	auto* Item = Scene.World->SpawnActor<AInteractableActor>(ItemClass, FVector(100., 0., 120.), FRotator(12., -31., 44.));
	if (!TestNotNull(TEXT("Example spawns"), Item))
		return false;
	if (!Item->HasActorBegunPlay())
		Item->DispatchBeginPlay();
	for (bool IsLeft : {true,false})
	{
		const auto Side = IsLeft ? InteractablePointHand::Left : InteractablePointHand::Right;
		auto* Arm = IsLeft ? Left : Right;
		auto* Field = FindFProperty<FObjectPropertyBase>(ItemClass, IsLeft ? TEXT("GripHandleLeft") : TEXT("GripHandleRight"));
		auto* Socket = Field ? Cast<UInteractionPointSocket>(Field->GetObjectPropertyValue_InContainer(Item)) : nullptr;
		if (!TestNotNull(TEXT("Selected authored socket"), Socket)
			|| !TestTrue(TEXT("Selected side"), Socket->GetHand() == Side)
			|| !TestNotNull(TEXT("Selected point"), Socket->GetParent()))
			return false;
		auto* Slot = NewObject<UAttachmentTestSlot>(Player);
		Player->AddInstanceComponent(Slot);
		Slot->SetupAttachment(Player->GetRootComponent());
		Slot->SetPointType(InteractablePointType::Hand);
		Slot->SetPointHand(Side);
		Slot->RegisterComponent();
		Arm->SetSlot(Slot);
		if (!TestTrue(TEXT("Index channel configured"), Socket->HandPose.Channels.Num() == 1 && Socket->GetSkeletalMeshAsset() == Arm->PreviewHand))
			return false;
		PalmFixture::Populate(Socket->HandPose, Arm->PreviewHand, IsLeft, true);
		const auto Channel = Socket->HandPose.Channels[0];
		auto* Mesh = Body->GetSkeletalMeshAsset();
		auto Feed = [&](float P, bool bTouch)
		{
			Input->InjectInputForAction(Channel.InputAction, FInputActionValue(P));
			Input->InjectInputForAction(Channel.TouchAction, FInputActionValue(bTouch));
			Input->ProcessInputStack({Component}, .1f, false);
			Arm->Sample(Mesh, 1.f);
			Tick();
		};
		{
			TGuardValue<TObjectPtr<UAnimSequence>> EmptyFree(Arm->FreeHand.BasePose, nullptr);
			TGuardValue<TObjectPtr<UAnimSequence>> EmptyGrip(Socket->HandPose.BasePose, nullptr);
			Arm->ResetPose();
			Feed(1, true);
			TestEqual(TEXT("No free base during input"), Arm->Sample(Mesh, 0).Weight, 0.f);
			Slot->SetRequestedInteractionPoint(Socket->GetParent(), true);
			Feed(1, true);
			TestEqual(TEXT("No base while held"), Arm->Sample(Mesh, 0).Weight, 0.f);
			Slot->SetRequestedInteractionPoint(nullptr);
			Feed(1, true);
			TestEqual(TEXT("No base after release"), Arm->Sample(Mesh, 0).Weight, 0.f);
		}
		Arm->ResetPose();
		Feed(0, false);
		const auto Free = Arm->Sample(Mesh, 0).Pose;
		Input->InputKey(FInputKeyEventArgs::CreateSimulated(IsLeft ? EKeys::OculusTouch_Left_Grip_Axis : EKeys::OculusTouch_Right_Grip_Axis, IE_Axis, .5f));
		Input->ProcessInputStack({Component}, .1f, false);
		const auto Squeeze = Arm->Sample(Mesh, 1.f).Pose;
		TestTrue(TEXT("Analog grab and thumb fallback without an XR profile"), Squeeze.Local[8].AngularDistance(Free.Local[8]) > .01
			&& Squeeze.Local[0].AngularDistance(Free.Local[0]) > .01);
		auto* XR = Arm->PreviewHand.Get();
		TestTrue(TEXT("Mesh switch refreshes the basis"), Arm->Sample(XR, 1.f).Weight == 1.f && Arm->Sample(Mesh, 1.f).Pose.Local[8].Equals(Squeeze.Local[8]));
		Input->InputKey(FInputKeyEventArgs::CreateSimulated(IsLeft ? EKeys::OculusTouch_Left_Trigger_Axis : EKeys::OculusTouch_Right_Trigger_Axis, IE_Axis, .05f));
		Input->ProcessInputStack({Component}, .1f, false);
		TestTrue(TEXT("Mapped trigger below gameplay threshold"), FMath::IsNearlyEqual(UPalmAnimator::ReadPressure(Input, Channel.InputAction), .05f, .001f));
		Input->InputKey(FInputKeyEventArgs::CreateSimulated(IsLeft ? EKeys::OculusTouch_Left_Trigger_Axis : EKeys::OculusTouch_Right_Trigger_Axis, IE_Axis, 0.f));
		Slot->SetRequestedInteractionPoint(Socket->GetParent(), true);
		Feed(0, false);
		const auto Grip = Arm->Sample(Mesh, 0).Pose;
		TestTrue(TEXT("Held base differs from free"), Grip.Local[8].AngularDistance(Free.Local[8]) > .05);
		Palm::FSet Expected;
		Expected.Bind(Socket->HandPose, Socket->GetSkeletalMeshAsset(), Mesh, IsLeft);
		if (!TestTrue(TEXT("Exactly one usable held channel"), Expected.Signals.Num() == 1))
			return false;
		for (float P : {0.f, .5f, 1.f})
		{
			Feed(P, true);
			Expected.Signals[0] = {P, 1.f};
			const auto Target = Expected.Sample(true);
			double Error = 0.;
			for (int32 I = 0; I < Palm::BoneCount; ++I)
			{
				const FName Bone = Palm::Bone(IsLeft, I);
				const FQuat Actual = Body->GetSocketTransform(Bone, RTS_Component)
					.GetRelativeTransform(Body->GetSocketTransform(Body->GetParentBone(Bone), RTS_Component)).GetRotation();
				const auto& Goal = Palm::Finger(I) == 2 ? Target.Pose.Local[I] : Grip.Local[I];
				Error = FMath::Max(Error, Actual.AngularDistance(Goal));
			}
			TestTrue(FString::Printf(TEXT("Held %s at %.2f after physics. Max error %.4f degrees"),
				*Socket->GetName(), P, FMath::RadiansToDegrees(Error)), Error < .001);
		}
		Slot->SetRequestedInteractionPoint(nullptr);
		Feed(0, false);
		TestTrue(TEXT("Release targets live Grab"), Arm->Sample(Mesh, 0).Pose.Local[8].Equals(Squeeze.Local[8]));
		Input->InputKey(FInputKeyEventArgs::CreateSimulated(IsLeft ? EKeys::OculusTouch_Left_Grip_Axis : EKeys::OculusTouch_Right_Grip_Axis, IE_Axis, 0.f));
		Feed(0, false);
		TestTrue(TEXT("Hand returns to free"), Arm->Sample(Mesh, 0).Pose.Local[8].Equals(Free.Local[8]));
		const auto Channels = Socket->HandPose.Channels;
		Socket->HandPose.Channels.Reset();
		Slot->SetRequestedInteractionPoint(Socket->GetParent(), true);
		Input->InjectInputForAction(Channels[0].InputAction, FInputActionValue(1.f));
		Input->ProcessInputStack({Component}, .1f, false);
		TestTrue(TEXT("Base-only grip ignores pressure"), Arm->Sample(Mesh, 1.f).Pose.Local[4].Equals(Grip.Local[4]));
		Slot->SetRequestedInteractionPoint(nullptr);
		Socket->HandPose.Channels = Channels;
		Feed(0, false);
	}
	Item->Destroy();
	const auto Replay = [&]
	{
		const double Start = FPlatformTime::Seconds();
		for (int32 Frame = 0; Frame < 90; ++Frame)
		{
			Player->GetLeftMotionController()->SetRelativeLocation(FVector(25., -24., 135. + 8. * FMath::Sin(0.13 * Frame)));
			Tick();
		}
		return (FPlatformTime::Seconds() - Start) * 1.e6 / 90.;
	};
	Replay();
	double WithPoses = 0., WithoutPoses = 0.;
	for (int32 Run = 0; Run < 3; ++Run)
	{
		WithPoses += Replay();
		TGuardValue<TObjectPtr<UPalmAnimator>> DisableLeft(Player->LeftPalmAnimator, nullptr);
		TGuardValue<TObjectPtr<UPalmAnimator>> DisableRight(Player->RightPalmAnimator, nullptr);
		WithoutPoses += Replay();
	}
	AddInfo(FString::Printf(TEXT("PALM whole-world replay, enabled %.1f us/frame, disabled %.1f us/frame"), WithPoses / 3., WithoutPoses / 3.));
	Send(1, true);
	PC->UnPossess();
	TestTrue(TEXT("Control lost clears input"), Left->Sample(Body->GetSkeletalMeshAsset(), 1.f).Pose.Local[4].Equals(Rest));
	TestTrue(TEXT("Right independent"), Right->Sample(Body->GetSkeletalMeshAsset(), 1.f).Weight == 1.f);
	PC->PlayerInput = nullptr;
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGaitMixtureTest, "VRShooter.Player.Locomotion.GaitMixture",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FGaitMixtureTest::RunTest(const FString& Parameters)
{
	using namespace LocomotionGait;
	FRequest Request{225., 13. / 14., .5, .5, 1.};
	const FTravel Forward{170., 280., 0.};
	const FTravel Backward{170., 350. * 20. / 30., 0.};
	const FTravel Half{85., 140., 85.};
	constexpr double Period = 34. / 30.;
	for (auto Blend : {Forward, Backward, Half, FTravel{0., 0., 170.}})
		for (double Y : {0., .2, .5, .9, 1.})
			for (double Value : {0., .1, 1. - Y, .8, 1.})
				TestEqual(TEXT("Invert both triangles"), Blend.StrideFor(Blend.Distance(Value, Y), Y), Value, 1.e-6);
	TestEqual(TEXT("Forward cycle"), Forward.Distance(Request.TargetX, .5), 205., .001);
	TestEqual(TEXT("Backward cycle"), Backward.Distance(Request.TargetX, .5), 185., .001);
	const auto Mixed = Request.Solve(Half, Period, 3.f);
	TestEqual(TEXT("Half crouch cycle"), Mixed.Achieved, 181.43, .01);
	TestEqual(TEXT("Half crouch steps/min"), Mixed.PlayRate * 120. / Period, 148.82, .01);
	Request.Ceiling = .58666667;
	TestEqual(TEXT("Achievable distance at 30 degrees"), Request.Solve(Forward, Period, 3.f).Achieved, 109.27, .01);
	for (const auto& Travel : {Forward, Backward, Half})
	for (double Target : {.50, Request.Ceiling, .90})
	{
		Request.TargetX = Target;
		const auto Result = Request.Solve(Travel, Period, 3.f);
		TestEqual(TEXT("Limit the target"), Result.Target, FMath::Min(Target, Request.Ceiling), 1.e-5);
		TestEqual(TEXT("No smoothing"), double(Result.Stride), Result.Target, 1.e-5);
	}
	Request = {350., 1., 1., .5, 1.};
	const auto Full = Request.Solve(Forward, Period, 3.f);
	TestEqual(TEXT("Saturate level"), Full.Stride, 1.f);
	TestEqual(TEXT("Recompute rate on saturation"), double(Full.PlayRate), 350. * Period / 225., .0001);
	constexpr double Steep = .47555556;
	Request = {450., 1., 1., 1., Steep};
	const auto Sprint = Request.Solve(Forward, Period, 3.f);
	TestEqual(TEXT("40 degree sprint request"), Sprint.RequestedRate, 3.83, .01);
	TestEqual(TEXT("Sustained sprint cap"), Sprint.PlayRate, 3.f);
	TestEqual(TEXT("Playback cannot lengthen a step"), double(Sprint.Stride), Steep, .00001);

	Request = {150., 1., 0., 0., 1.};
	const float NaN = std::numeric_limits<float>::quiet_NaN();
	for (float Limit : {.8f, 1.f, 1.5f, 3.f})
		TestEqual(TEXT("Editable playback bound"), Request.Solve(Forward, Period, Limit).PlayRate, FMath::Min(1.f, Limit));
	for (float Invalid : {0.f, -1.f, NaN, std::numeric_limits<float>::infinity()})
	{
		const auto BadRate = Request.Solve(Forward, Period, Invalid);
		TestTrue(TEXT("Only playback stops on an invalid cap"), BadRate.Stride == 1.f && BadRate.PlayRate == 0.f);
		TestEqual(TEXT("Invalid half-life bypasses smoothing"), HalfLifeAlpha(.01f, Invalid), 1.f);
		TestEqual(TEXT("Invalid delta freezes smoothing"), HalfLifeAlpha(Invalid, .06f), 0.f);
		const auto BadPeriod = Request.Solve(Forward, Invalid, 3.f);
		TestTrue(TEXT("Unusable clock"), BadPeriod.Stride == 0.f && BadPeriod.PlayRate == 0.f);
	}
	for (const auto& Invalid : {FTravel{}, FTravel{NaN, 280., 0.}, FTravel{170., 0., 0.}})
	{
		const auto Missing = Request.Solve(Invalid, Period, 3.f);
		TestTrue(TEXT("Invalid cycle data"), Missing.Stride == 0.f && Missing.PlayRate == 0.f);
	}
	Request.Speed = NaN;
	TestEqual(TEXT("Invalid speed clears stride"), Request.Solve(Forward, Period, 3.f).Stride, 0.f);
	Request.Speed = 150.;
	for (int32 Hz : {60, 90})
	{
		Request.Alpha = HalfLifeAlpha(1.f / Hz, .06f);
		const auto First = Request.Solve(Forward, Period, 3.f);
		TestEqual(TEXT("First step"), First.Stride, Hz == 60 ? .17514f : .12046f, .0001f);
		TestEqual(TEXT("First request"), First.RequestedRate, Hz == 60 ? 5.71 : 8.30, .01);
		TestEqual(TEXT("First step cap"), First.PlayRate, 3.f);
	}
	Request.Alpha = HalfLifeAlpha(.06f, .06f);
	TestEqual(TEXT("First half-life"), Request.Solve(Forward, Period, 3.f).Stride, .5f);
	Request.PreviousX = 1.f;
	Request.Ceiling = Steep;
	TestEqual(TEXT("Entering grade"), Request.Solve(Forward, Period, 3.f).Stride, .73778f, .0001f);
	Request.Alpha = HalfLifeAlpha(1.f / 90.f, .06f);
	TestEqual(TEXT("First frame of grade"), Request.Solve(Forward, Period, 3.f).Stride, .93682f, .0001f);
	Request = {150., 1., 0., 0., 1., float(Steep), .5f};
	TestEqual(TEXT("Leaving grade"), Request.Solve(Forward, Period, 3.f).Stride, .73778f, .0001f);
	Request.Speed = 0.;
	const auto Idle = Request.Solve({}, Period, 3.f);
	TestTrue(TEXT("Idle without players"), Idle.Stride == float(Steep) * .5f && Idle.PlayRate == 0.f);

	// Reconstruct each direction's contribution independently from the evaluated moving clips.
	// All moving samples together carry X on either triangle, regardless of WalkRun.
	FRoomScaleWorld World;
	TGuardValue<uint64> FrameGuard(GFrameCounter, GFrameCounter);
	auto* Class = LoadClass<AVRPlayer>(nullptr, TEXT("/Game/Player/BP_VRPlayer.BP_VRPlayer_C"));
	auto* Player = World.World->SpawnActor<AVRPlayer>(Class, FVector(0., 2500., 98.), FRotator::ZeroRotator);
	if (!TestNotNull(TEXT("VR pawn"), Player))
		return false;
	if (!Player->HasActorBegunPlay())
		Player->DispatchBeginPlay();
	auto* Movement = CastChecked<URoomScaleMovementComponent>(Player->GetCharacterMovement());
	auto* Motion = Player->FindComponentByClass<ULocomotionComponent>();
	auto* Mesh = Player->GetMesh();
	FAssetCompilingManager::Get().FinishAllCompilation();
	Mesh->bEnableUpdateRateOptimizations = false;
	Mesh->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
	FRoomScaleMovementTestAccess::UseAuthoredHeight(Movement);
	Movement->SetMovementMode(MOVE_Walking);
	auto* Anim = CastChecked<ULocomotionAnimation>(Mesh->GetAnimInstance());
	Anim->NativeBeginPlay();
	TMap<const UAnimSequence*, FTravel> Roles;
	for (TFieldIterator<FObjectProperty> Field(ULocomotionAnimation::StaticClass()); Field; ++Field)
	{
		if (!Field->PropertyClass->IsChildOf(UBlendSpace::StaticClass()))
			continue;
		const auto* Space = Cast<UBlendSpace>(Field->GetObjectPropertyValue_InContainer(Anim));
		if (!Space || Space->GetBlendParameter(0).DisplayName != TEXT("Stride"))
			continue;
		const bool bStanding = Field->GetName().EndsWith(TEXT("Standing"));
		const auto Role = bStanding ? (Field->GetName().StartsWith(TEXT("BSBackward")) ? Backward : Forward) : FTravel{0., 0., 170.};
		for (const auto& Sample : Space->GetBlendSamples())
			if (Sample.SampleValue.X == 1.)
				Roles.Add(Sample.Animation.Get(), Role);
	}
	TestEqual(TEXT("Unique moving clips"), Roles.Num(), 18);
	int32 Checked = 0, Overlap = 0, Remote = 0;
	double Worst = 0.;
	for (int32 Hz : {60, 90})
	{
		Mesh->InitAnim(true);
		Anim = CastChecked<ULocomotionAnimation>(Mesh->GetAnimInstance());
		Anim->NativeBeginPlay();
		// After the local sequence, smooth one replicated crouch update at running speed.
		for (int32 Frame = 0; Frame <= 6 * Hz + 1; ++Frame)
		{
			++GFrameCounter;
			const double Time = double(Frame) / Hz;
			const bool bRemote = Frame > 6 * Hz;
			if (Frame == 6 * Hz)
				Player->SetRole(ROLE_SimulatedProxy);
			const float Height = bRemote ? 130.f : Time < 3. || Frame == 6 * Hz ? 168.f : 147.f;
			FRoomScaleMovementTestAccess::ReceiveTrackingState(Movement, 1, Height);
			if (bRemote)
				World.World->Tick(LEVELTICK_All, 1.f / Hz);
			const double Yaw = Time < 2. ? 90. * Time : Time < 3. ? 180. : Time < 4. ? 0. : -135.;
			Movement->Velocity = FRotator(0., Yaw, 0.).Vector() * (Time >= 3.5 && Time < 4. ? 0. : 225.);
			Motion->RefreshAnimationState();
			Mesh->TickAnimation(1.f / Hz, false);
			Mesh->RefreshBoneTransforms();
			Mesh->HandleExistingParallelEvaluationTask(true, true);
			if (!Anim->HasCurrentSupportSources() || Anim->GetStride() <= 0.f)
				continue;
			double Sum = 0.;
			FTravel Pose;
			for (const auto& Entry : Anim->GetSupportSources().Samples)
				if (const auto* Role = Roles.Find(Entry.Clip.Get()))
				{
					Sum += Entry.Weight;
					Pose.Walk += Entry.Weight * Role->Walk;
					Pose.Run += Entry.Weight * Role->Run;
					Pose.Crouch += Entry.Weight * Role->Crouch;
				}
			if (Sum < 0.01)
				continue;
			const FTravel Actual = Anim->GetGaitTravel();
			if (bRemote)
			{
				const float Presented = Motion->GetHeightValue().Height;
				TestTrue(TEXT("Remote height is still in transit"), Presented > Movement->GetTrackingHeight() && Presented < 168.f);
				const double Expected = 1. - Movement->CalculateStandingFraction(Presented);
				TestEqual(TEXT("Travel uses presented crouch"), Actual.Crouch / 170., Expected, .001);
				TestEqual(TEXT("Pose uses presented crouch"), Pose.Crouch / (170. * Sum), Expected, .001);
				++Remote;
			}
			const double Error = FMath::Max3(FMath::Abs(Pose.Walk / Sum - Actual.Walk),
				FMath::Abs(Pose.Run / Sum - Actual.Run), FMath::Abs(Pose.Crouch / Sum - Actual.Crouch));
			Worst = FMath::Max(Worst, Error);
			++Checked;
			Overlap += Actual.Walk > 0. && Actual.Run / Actual.Walk > 1.38 && Actual.Run / Actual.Walk < 1.64;
		}
		Player->SetRole(ROLE_Authority);
	}
	TestEqual(TEXT("Evaluated remote posture at both rates"), Remote, 2);
	AddInfo(FString::Printf(TEXT("Evaluated frames %d, mixed directions %d, worst cycle error %.6f cm"), Checked, Overlap, Worst));
	TestTrue(TEXT("Current posture and direction match evaluated samples"), Checked > 700 && Overlap > 15 && Worst < .1);
	return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLocomotionGaitTest, "VRShooter.Player.Locomotion.Gait",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FLocomotionGaitTest::RunTest(const FString& Parameters)
{
	FRoomScaleWorld Scene;
	TGuardValue<uint64> FrameGuard(GFrameCounter, GFrameCounter);
	const auto* CurveProperty = FindFProperty<FObjectProperty>(ULocomotionAnimation::StaticClass(), TEXT("WalkingStrideCurve"));
	const auto* RunCurveProperty = FindFProperty<FObjectProperty>(ULocomotionAnimation::StaticClass(), TEXT("RunningStrideCurve"));
	const auto* Settings = GetDefault<UVRLocomotionSettings>();
	TestEqual(TEXT("Default gameplay walk limit"), Settings->WalkingSpeed, 300.f);
	TestEqual(TEXT("Default gameplay sprint limit"), Settings->SprintSpeed, 450.f);
	TestEqual(TEXT("Default crouch limit"), Settings->CrouchingSpeed, 150.f);
	TestEqual(TEXT("Default sprint posture threshold"), Settings->MinStandingForSprint, 0.75f);
	for (const TCHAR* Path : {
		TEXT("/Game/Player/BP_FlatScreenPlayer.BP_FlatScreenPlayer_C"),
		TEXT("/Game/Player/BP_VRPlayer.BP_VRPlayer_C")})
	{
		UClass* PlayerClass = LoadClass<ABasicPlayer>(nullptr, Path);
		if (!TestNotNull(TEXT("Playable Blueprint loads"), PlayerClass))
			return false;

		const FVector Origin(0., PlayerClass->IsChildOf<AVRPlayer>() ? -2500. : 2500., 98.);
		auto* Player = Scene.World->SpawnActor<ABasicPlayer>(PlayerClass, Origin, FRotator::ZeroRotator);
		if (!TestNotNull(TEXT("Playable Blueprint spawns"), Player))
			return false;

		if (!Player->HasActorBegunPlay())
			Player->DispatchBeginPlay();
		auto* Movement = CastChecked<UPlayerMovementComponent>(Player->GetCharacterMovement());
		// The gait references are authored at unit scale. A spawned VR pawn calibrates to the configured eye height.
		if (auto* RoomScale = Cast<URoomScaleMovementComponent>(Movement))
			FRoomScaleMovementTestAccess::UseAuthoredHeight(RoomScale);
		TestTrue(TEXT("Reference gait fixture runs at unit scale"), FMath::IsNearlyEqual(Player->GetScaleRatio(), 1.f));
		Movement->SetMovementMode(MOVE_Walking);
		auto* Mesh = Player->GetMesh();
		FAssetCompilingManager::Get().FinishAllCompilation();
		Mesh->bEnableUpdateRateOptimizations = false;
		Mesh->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
		auto* Anim = Cast<ULocomotionAnimation>(Mesh->GetAnimInstance());
		if (!TestNotNull(TEXT("Playable Blueprint uses the shared animation instance"), Anim))
			return false;
		auto* Locomotion = Player->FindComponentByClass<ULocomotionComponent>();
		Anim->NativeBeginPlay();

		const auto Read = [Anim](const TCHAR* Name)
		{
			return FindFProperty<FFloatProperty>(ULocomotionAnimation::StaticClass(), Name)->GetPropertyValue_InContainer(Anim);
		};
		constexpr float Step = 1.f / 90.f;
		const auto Evaluate = [&](FVector Velocity, float Delta = 1.f / 90.f)
		{
			++GFrameCounter;
			Movement->Velocity = Velocity;
			Locomotion->RefreshAnimationState();
			Mesh->TickAnimation(Delta, false);
			Mesh->RefreshBoneTransforms();
		};
		const auto Set = [Anim](const TCHAR* Name, float Value)
		{
			FindFProperty<FFloatProperty>(Anim->GetClass(), Name)->SetPropertyValue_InContainer(Anim, Value);
		};
		const auto Gait = [&](float Speed, double X, double Y)
		{
			Evaluate(FVector(Speed, 0., 0.));
			TestTrue(TEXT("Locomotion samples the supplied velocity"), FMath::IsNearlyEqual(Locomotion->GetSpeed(), Speed));
			const double Walk = FMath::Min(X, 1. - Y);
			const double Upright = Walk * 170. + (X - Walk) * 280.;
			const double Distance = FMath::Lerp(Upright, X * 170., double(Read(TEXT("Crouch"))));
			const double Rate = Distance > 0. ? Speed / Player->GetScaleRatio() * (34. / 30.) / Distance : 0.;
			const FVector Actual(Read(TEXT("Stride")), Read(TEXT("Walkrun")), Read(TEXT("PlayRate")));
			const FVector Expected(X, Y, FMath::Min(Rate, double(Read(TEXT("MaxPlayRate")))));
			TestTrue(FString::Printf(TEXT("%s gait at %.1f is %s, expected %s"), *PlayerClass->GetName(), Speed, *Actual.ToString(), *Expected.ToString()),
				Actual.Equals(Expected, 0.002));
		};

		TestEqual(TEXT("Authored walk reference"), Read(TEXT("AnimWalkingSpeed")), 150.f);
		TestEqual(TEXT("Authored run reference"), Read(TEXT("AnimRunningSpeed")), 350.f);
		TestEqual(TEXT("Full run default"), Read(TEXT("FullRunSpeed")), 300.f);
		TestEqual(TEXT("WalkRun half-life"), Read(TEXT("WalkRunHalfLife")), 0.08f);
		TestEqual(TEXT("Stride half-life"), Read(TEXT("StrideHalfLife")), .06f);
		TestEqual(TEXT("Maximum playback"), Read(TEXT("MaxPlayRate")), 3.f);
		auto* AuthoredCurve = Cast<UCurveFloat>(CurveProperty->GetObjectPropertyValue_InContainer(Anim));
		auto* AuthoredRunCurve = Cast<UCurveFloat>(RunCurveProperty->GetObjectPropertyValue_InContainer(Anim));
		if (!TestNotNull(TEXT("Walking stride curve is assigned on the AnimBP"), AuthoredCurve)
			|| !TestNotNull(TEXT("Running stride curve is assigned on the AnimBP"), AuthoredRunCurve))
			return false;
		Set(TEXT("WalkRunHalfLife"), 0.f);
		Set(TEXT("StrideHalfLife"), 0.f);
		Gait(0.f, 0., 0.);
		Gait(37.5f, .5, 0.);
		Gait(149.f, AuthoredCurve->GetFloatValue(149.f / 150.f), 0.);
		Gait(150.f, 1., 0.);
		Gait(151.f, 1. - 1. / 1050., 1. / 150.);
		Gait(225.f, 13. / 14., .5);
		Gait(250.f, 19. / 21., 2. / 3.);
		Gait(300.f, 6. / 7., 1.);
		Gait(350.f, 1., 1.);
		Gait(450.f, 1., 1.);
		auto* FullRunStride = NewObject<UCurveFloat>(Anim);
		FullRunStride->FloatCurve.AddKey(0.f, 1.f);
		RunCurveProperty->SetObjectPropertyValue_InContainer(Anim, FullRunStride);
		Gait(250.f, 1., 2. / 3.);
		RunCurveProperty->SetObjectPropertyValue_InContainer(Anim, nullptr);
		Gait(250.f, 19. / 21., 2. / 3.);
		RunCurveProperty->SetObjectPropertyValue_InContainer(Anim, AuthoredRunCurve);
		for (float Invalid : {150.f, 351.f, std::numeric_limits<float>::quiet_NaN()})
		{
			Set(TEXT("FullRunSpeed"), Invalid);
			Set(TEXT("WalkRunHalfLife"), -1.f);
			Gait(250.f, 1., .5);
		}
		Set(TEXT("FullRunSpeed"), 300.f);
		Set(TEXT("AnimRunningSpeed"), 150.f);
		Gait(225.f, 0., 0.);
		Set(TEXT("AnimRunningSpeed"), 350.f);
		Gait(150.f, 1., 0.);

		FAnimNode_BlendSpacePlayer* StandingPlayer = nullptr;
		FAnimNode_BlendSpacePlayer* CrouchingPlayer = nullptr;
		for (const FStructProperty* Property : IAnimClassInterface::GetFromClass(Anim->GetClass())->GetAnimNodeProperties())
		{
			if (Property->Struct != FAnimNode_BlendSpacePlayer::StaticStruct())
				continue;
			auto* Node = Property->ContainerPtrToValuePtr<FAnimNode_BlendSpacePlayer>(Anim);
			const UBlendSpace* BlendSpace = Node->GetBlendSpace();
			if (!BlendSpace)
				continue;
			if (BlendSpace->GetFName() == TEXT("BS_ForwardWalkRun"))
				StandingPlayer = Node;
			if (BlendSpace->GetFName() == TEXT("BS_CrouchF"))
				CrouchingPlayer = Node;
		}
		if (!TestTrue(TEXT("The real AnimBP contains both forward gait players"), StandingPlayer && CrouchingPlayer))
			return false;

		const auto CheckRates = [&](float Speed, double X, double Y)
		{
			Gait(Speed, X, Y);
			const float ExpectedRate = Read(TEXT("PlayRate"));
			TestTrue(TEXT("Standing forward player reads the shared PlayRate"),
				FMath::IsNearlyEqual(StandingPlayer->GetPlayRate(), ExpectedRate));
			TestTrue(TEXT("Crouching forward player reads the shared PlayRate"),
				FMath::IsNearlyEqual(CrouchingPlayer->GetPlayRate(), ExpectedRate));
			TestTrue(TEXT("Both active nodes receive the same stride"),
				FMath::IsNearlyEqual(StandingPlayer->GetPosition().X, CrouchingPlayer->GetPosition().X));
			TestEqual(TEXT("Crouch remains on its single gait row"), CrouchingPlayer->GetPosition().Y, 0.);
		};
		CheckRates(300.f, 6. / 7., 1.);
		CheckRates(420.f, 1., 1.);
		CheckRates(0.f, 0., 0.);

		Set(TEXT("StrideHalfLife"), .06f);
		Set(TEXT("WalkRunHalfLife"), .08f);
		Evaluate(FVector(350., 0., 0.), .08f);
		const float Retained = FMath::Exp2(-.08f / .06f);
		TestEqual(TEXT("Start from zero"), Anim->GetStride(), 1.f - Retained, .0001f);
		TestEqual(TEXT("One half-life"), Read(TEXT("Walkrun")), .5f, .001f);
		TestEqual(TEXT("No second filter"), StandingPlayer->GetFilteredPosition().Y, .5, .001);
		Evaluate(FVector(-350., 0., 0.), .08f);
		const float Reversed = 1.f - FMath::Square(Retained);
		TestEqual(TEXT("Reversal keeps Stride"), Anim->GetStride(), Reversed, .0001f);
		TestEqual(TEXT("Reversal keeps history"), Read(TEXT("Walkrun")), .75f, .001f);
		Evaluate(FVector::ZeroVector, .08f);
		TestEqual(TEXT("Stop decays WalkRun"), Read(TEXT("Walkrun")), .375f, .001f);
		TestEqual(TEXT("Stop halts playback"), Read(TEXT("PlayRate")), 0.f);
		TestEqual(TEXT("Stop decays Stride"), Anim->GetStride(), Reversed * Retained, .0001f);
		Evaluate(FVector(350., 0., 0.), .06f);
		TestEqual(TEXT("Restart through zero"), Anim->GetStride(), (1.f + Reversed * Retained) * .5f, .0001f);
		Set(TEXT("StrideHalfLife"), 1.f);
		const float BeforeIdle = Anim->GetStride();
		for (int32 Frame = 0; Frame < 90; ++Frame)
			Evaluate(FVector::ZeroVector);
		TestFalse(TEXT("Standing graph leaves movement"), Anim->HasMovementPhase());
		TestEqual(TEXT("Stride keeps decaying through inactive idle"), Anim->GetStride(), BeforeIdle * .5f, .0001f);
		Evaluate(FVector(10., 0., 0.), .06f);
		const float IdleTail = BeforeIdle * .5f * FMath::Exp2(-.06f);
		TestTrue(TEXT("Slow drift remains idle"), Locomotion->GetSpeed() == 10.f && !Anim->HasMovementPhase());
		TestEqual(TEXT("Inactive drift keeps the tail"), Anim->GetStride(), IdleTail, .0001f);
		TestEqual(TEXT("Inactive drift has no playback"), Read(TEXT("PlayRate")), 0.f);
		Set(TEXT("StrideHalfLife"), .06f);
		Evaluate(FVector(350., 0., 0.), .06f);
		TestEqual(TEXT("Idle tail survives player reactivation"), Anim->GetStride(), .5f + IdleTail * .5f, .0001f);
		Locomotion->ResetAfterTeleport();
		Evaluate(FVector(350., 0., 0.), .08f);
		TestEqual(TEXT("Teleport without grade clears WalkRun"), Read(TEXT("Walkrun")), .5f, .001f);
		TestEqual(TEXT("Teleport restarts Stride"), Anim->GetStride(), 1.f - Retained, .0001f);
		Set(TEXT("StrideHalfLife"), 0.f);
		Set(TEXT("WalkRunHalfLife"), 0.f);
		for (int32 Frame = 0; Frame < 90; ++Frame)
			Evaluate(FVector(150., 0., 0.));

		if (auto* RoomScale = Cast<URoomScaleMovementComponent>(Movement))
		{
			float MinCrouch = 1.f;
			float MaxCrouch = 0.f;
			const float StandingHeight = RoomScale->GetAuthoredStandingViewHeight();
			for (const float Height : {StandingHeight, 147.f, 102.f, StandingHeight})
			{
				FRoomScaleMovementTestAccess::ReceiveTrackingState(RoomScale, 1, Height);
				CheckRates(150.f, 1., 0.);
				if (Height == 147.f)
					CheckRates(250.f, 19. / 21., 2. / 3.);
				const float Crouch = Read(TEXT("Crouch"));
				MinCrouch = FMath::Min(MinCrouch, Crouch);
				MaxCrouch = FMath::Max(MaxCrouch, Crouch);
				UE_LOG(LogTemp, Display, TEXT("GAIT_STANCE Height=%.0f Crouch=%.3f Rates=%.3f/%.3f SampleLengths=%.3f/%.3f"),
					Height, Crouch, StandingPlayer->GetPlayRate(), CrouchingPlayer->GetPlayRate(),
					StandingPlayer->GetCurrentAssetLength(), CrouchingPlayer->GetCurrentAssetLength());
			}
			TestTrue(TEXT("VR height exercises the real stance blend"), MaxCrouch - MinCrouch > 0.5f);
			TestTrue(TEXT("VR stance blend returns to standing"), Read(TEXT("Crouch")) < 0.1f);
		}

		const auto* Scale = FindFProperty<FFloatProperty>(ABasicPlayer::StaticClass(), TEXT("PlayerScaleRatio"));
		Scale->SetPropertyValue_InContainer(Player, 0.f);
		Gait(250.f, 0., 0.);
		Scale->SetPropertyValue_InContainer(Player, 2.f);
		Gait(500.f, 19. / 21., 2. / 3.);
		Set(TEXT("StrideHalfLife"), .06f);
		Scale->SetPropertyValue_InContainer(Player, 1.f);
		Evaluate(FVector(150., 0., 0.), .06f);
		TestEqual(TEXT("Changed scale restarts Stride"), Anim->GetStride(), .5f, .0001f);
		Set(TEXT("StrideHalfLife"), 0.f);

		Movement->MaxWalkSpeed = 200.f;
		Movement->MaxRunningSpeed = 500.f;
		TestEqual(TEXT("Configured walk cap is effective"), Movement->GetMaxSpeed(), 200.f);
		const FVector2D BelowThreshold(0., 0.39);
		const FVector2D AtThreshold(0., 0.4);
		TestFalse(TEXT("Sprint rejects a desired speed below the component walk cap"),
			Movement->UpdateSprintInput(BelowThreshold, BelowThreshold, true));
		TestTrue(TEXT("Sprint accepts a desired speed equal to the component walk cap"),
			Movement->UpdateSprintInput(AtThreshold, AtThreshold, true));
		TestEqual(TEXT("Configured run cap is effective"), Movement->GetMaxSpeed(), 500.f);
		Gait(250.f, 19. / 21., 2. / 3.);
		Movement->StopSprint();
		Gait(250.f, 19. / 21., 2. / 3.);

		const auto* SlopeProperty = FindFProperty<FObjectProperty>(Anim->GetClass(), TEXT("SlopeStrideCurve"));
		const auto* HalfLife = FindFProperty<FFloatProperty>(Anim->GetClass(), TEXT("StrideHalfLife"));
		auto* SlopeCurve = LoadObject<UCurveFloat>(nullptr, TEXT("/Game/PlayerAnimation/Curves/C_StrideScaleBySlope.C_StrideScaleBySlope"));
		if (!TestTrue(TEXT("Both graphs use the shared slope curve"), SlopeCurve
			&& HalfLife
			&& SlopeProperty
			&& SlopeProperty->GetObjectPropertyValue_InContainer(Anim) == SlopeCurve))
			return false;
		constexpr double Slope30 = 0.58666667;
		constexpr double HalfSlope = (1. + Slope30) * .5;
		for (FVector2D Key : {FVector2D(0., 1.), FVector2D(7.5, 0.911666665), FVector2D(15., 0.82333333),
			FVector2D(22.5, 0.705), FVector2D(30., Slope30), FVector2D(35., 0.53111111), FVector2D(37.5, 0.503333335),
			FVector2D(40., 0.47555556), FVector2D(45., 0.42), FVector2D(60., 0.42)})
			TestTrue(TEXT("Stride ceiling uses linear keys and holds beyond 45 degrees"),
				FMath::IsNearlyEqual(SlopeCurve->GetFloatValue(Key.X), Key.Y, 0.00001));

		const FVector RampCenter(Origin.X, Origin.Y, 20.);
		auto* Ramp = BodySupportFixture::AddBox(*Player, RampCenter, FVector(100., 100., 4.), FRotator(30., 0., 0.), ECC_Visibility);
		for (int32 Hz : {60, 90})
		{
			Set(TEXT("StrideHalfLife"), 0.f);
			Gait(37.5f, .5, 0.);
			Gait(250.f, Slope30, 2. / 3.);
			Evaluate(FVector(0., 150., 0.));
			TestEqual(TEXT("Immediate contour"), Anim->GetStride(), 1.f);
			Set(TEXT("StrideHalfLife"), .06f);
			for (int32 I = 1; I <= Hz / 2; ++I)
			{
				Evaluate(FVector(150., 0., 0.), 1.f / Hz);
				TestEqual(TEXT("Immediate grade target"), Anim->GetGaitResult().Target, Slope30, .0001);
				const double Expected = Slope30 + (1. - Slope30) * FMath::Exp2(-I / (Hz * .06));
				TestEqual(TEXT("Filtered entry"), double(Anim->GetStride()), Expected, .0001);
			}
			Set(TEXT("StrideHalfLife"), 0.f);
			Gait(150.f, Slope30, 0.);
			Set(TEXT("StrideHalfLife"), .06f);
			Evaluate(FVector(0., 150., 0.), .06f);
			TestEqual(TEXT("Release starts from actual step"), double(Anim->GetStride()), HalfSlope, .002);
			for (int32 I = 1; I < Hz / 2; ++I)
			{
				Evaluate(FVector(0., 150., 0.), 1.f / Hz);
				const double Expected = 1. - (1. - HalfSlope) * FMath::Exp2(-I / (Hz * .06));
				TestEqual(TEXT("Filtered exit"), double(Anim->GetStride()), Expected, .0001);
			}
		}

		const double LastContour = Anim->GetStride();
		Locomotion->ResetTravelSlope();
		Evaluate(FVector(150., 0., 0.), .06f);
		const double Entry = (LastContour + Slope30) * .5;
		TestEqual(TEXT("Grade reset preserves step"), double(Anim->GetStride()), Entry, .0001);
		Ramp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Evaluate(FVector(150., 0., 0.), .06f);
		TestEqual(TEXT("Lost grade releases step"), double(Anim->GetStride()), (Entry + 1.) * .5, .0001);
		Ramp->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
		Evaluate(FVector(150., 0., 0.), .06f);
		TestEqual(TEXT("Restored grade preserves step"), double(Anim->GetStride()), (Entry + 1.) * .25 + .5 * Slope30, .0001);
		Anim->NativeInitializeAnimation();
		Evaluate(FVector(150., 0., 0.), .06f);
		TestEqual(TEXT("First grade after reinitialization"), double(Anim->GetStride()), Slope30 * .5, .002);

		HalfLife->SetPropertyValue_InContainer(Anim, 0.f);
		for (int32 I = 0; I < 120; ++I)
			Evaluate(FVector(150., 0., 0.));
		Gait(420.f, Slope30, 1.);
		CheckRates(150.f, Slope30, 0.);
		CheckRates(250.f, Slope30, 2. / 3.);
		Scale->SetPropertyValue_InContainer(Player, 2.f);
		Gait(300.f, Slope30, 0.);
		Scale->SetPropertyValue_InContainer(Player, 1.f);
		const auto MeasureCycles = [&](float Speed, UCurveFloat* Curve)
		{
			SlopeProperty->SetObjectPropertyValue_InContainer(Anim, Curve);
			double Cycles = 0.;
			for (int32 Frame = 0; Frame < 180; ++Frame)
			{
				const float Phase = StandingPlayer->GetAccumulatedTime();
				Evaluate(FVector(Speed, 0., 0.));
				if (Frame >= 90)
					Cycles += FMath::Fmod(1.5 + StandingPlayer->GetAccumulatedTime() - Phase, 1.) - 0.5;
			}
			return Cycles;
		};
		for (float Speed : {150.f, 250.f, 420.f})
		{
			const double BaseCycles = MeasureCycles(Speed, nullptr);
			const double ShortCycles = MeasureCycles(Speed, SlopeCurve);
			AddInfo(FString::Printf(TEXT("%s at %.0f cm/s, %.4f base cycles vs %.4f with slope in one second"),
				*PlayerClass->GetName(), Speed, BaseCycles, ShortCycles));
			TestTrue(TEXT("Shortening stride advances the evaluated cycle faster"), BaseCycles > 0. && ShortCycles > BaseCycles);
		}
		for (const FVector& Direction : {FVector::ForwardVector, -FVector::ForwardVector, FVector::RightVector, FVector(1., 1., 0.).GetSafeNormal()})
		{
			Evaluate(Direction * 150.);
			const double Angle = Direction.X == 0. ? 0. : Direction.Y == 0. ? 30. : 22.20765;
			TestTrue(TEXT("The angle follows world velocity regardless of facing"),
				FMath::IsNearlyEqual(Locomotion->GetTravelSlope().Degrees.Get(-1.f), Angle, 0.02));
		}
		SlopeProperty->SetObjectPropertyValue_InContainer(Anim, nullptr);
		for (int32 Frame = 0; Frame < 120; ++Frame)
			Evaluate(FVector(150., 0., 0.));
		Gait(150.f, 1., 0.);
		auto* Override = NewObject<UCurveFloat>(Anim);
		SlopeProperty->SetObjectPropertyValue_InContainer(Anim, Override);
		for (float Value : {0.f, -1.f, 2.f, UE_SMALL_NUMBER, std::numeric_limits<float>::quiet_NaN()})
		{
			Override->FloatCurve.Reset();
			Override->FloatCurve.AddKey(30.f, Value);
			Gait(150.f, 1., 0.);
			Gait(250.f, 19. / 21., 2. / 3.);
			TestTrue(TEXT("Curve overrides are tested on a valid slope"), Locomotion->GetTravelSlope().Degrees.IsSet());
		}
		Override->FloatCurve.Reset();
		Override->FloatCurve.AddKey(30.f, 0.5f);
		Gait(150.f, .5, 0.);
		Gait(250.f, .5, 2. / 3.);
		SlopeProperty->SetObjectPropertyValue_InContainer(Anim, SlopeCurve);
		Gait(150.f, Slope30, 0.);
		if (auto* RoomScale = Cast<URoomScaleMovementComponent>(Movement))
		{
			for (float Height : {147.f, 102.f})
			{
				FRoomScaleMovementTestAccess::ReceiveTrackingState(RoomScale, 1, Height);
				CheckRates(150.f, Slope30, 0.);
				CheckRates(250.f, Slope30, 2. / 3.);
			}
			FRoomScaleMovementTestAccess::UseAuthoredHeight(RoomScale);
		}
		Movement->SetMovementMode(MOVE_Falling);
		Gait(150.f, 1., 0.);
		HalfLife->SetPropertyValue_InContainer(Anim, 0.06f);
		Ramp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Set(TEXT("WalkRunHalfLife"), .08f);
		Movement->SetMovementMode(MOVE_Walking);
		Evaluate(FVector::ZeroVector);
		TestEqual(TEXT("Playback stops on landing at rest"), Read(TEXT("PlayRate")), 0.f);

		Movement->bRunPhysicsWithNoController = true;
		const auto SampleFeet = [&](FVector Direction, float Speed)
		{
			Player->SetActorLocation(Origin, false, nullptr, ETeleportType::TeleportPhysics);
			Movement->StopMovementImmediately();
			Movement->SetMovementMode(MOVE_Walking);
			const TGuardValue<float> SpeedLimit(Movement->MaxWalkSpeed, Speed);
			TArray<FVector> Feet[2];
			TArray<FVector> CapsulePositions;
			double CycleTravel = 0.;
			float PreviousPhase = StandingPlayer->GetAccumulatedTime();
			const FName ToeBones[] = {TEXT("ball_l"), TEXT("ball_r")};
			for (int32 Frame = 0; Frame < 440; ++Frame)
			{
				++GFrameCounter;
				Player->AddMovementInput(Direction);
				Scene.World->Tick(LEVELTICK_All, Step);
				const float Phase = StandingPlayer->GetAccumulatedTime();
				if (Frame >= 120)
				{
					if (Direction.Equals(FVector::ForwardVector))
						CycleTravel += FMath::Fmod(1.5 + Phase - PreviousPhase, 1.) - 0.5;
					CapsulePositions.Add(Player->GetActorLocation());
					for (int32 Side = 0; Side < 2; ++Side)
						Feet[Side].Add(Mesh->GetBoneLocation(ToeBones[Side]));
				}
				PreviousPhase = Phase;
			}
			TestTrue(TEXT("Capsule reaches the reference speed over the measurement window"), FMath::IsNearlyEqual(
				FVector::Dist2D(CapsulePositions.Last(), CapsulePositions[0]) / (Step * (CapsulePositions.Num() - 1)), Speed, 1.));

			double DriftSquared = 0.;
			int32 ContactSamples = 0;
			double Excursion = 0.;
			for (const auto& Foot : Feet)
			{
				TArray<double> Heights;
				double Low = TNumericLimits<double>::Max();
				double High = TNumericLimits<double>::Lowest();
				for (int32 Index = 0; Index < Foot.Num(); ++Index)
				{
					Heights.Add(Foot[Index].Z);
					const FVector RelativeTravel = Foot[Index] - Foot[0] - (CapsulePositions[Index] - CapsulePositions[0]);
					const double AlongMovement = FVector::DotProduct(RelativeTravel, Direction);
					Low = FMath::Min(Low, AlongMovement);
					High = FMath::Max(High, AlongMovement);
				}
				Excursion += (High - Low) * 0.5;
				Heights.Sort();
				const double ContactHeight = Heights[Heights.Num() / 5];
				for (int32 Index = 1; Index < Foot.Num(); ++Index)
					if (Foot[Index - 1].Z <= ContactHeight && Foot[Index].Z <= ContactHeight)
					{
						DriftSquared += (Foot[Index] - Foot[Index - 1]).SizeSquared2D() / FMath::Square(Step);
						++ContactSamples;
					}
			}
			TestTrue(TEXT("Evaluated rig produces foot motion and low-height contact samples"), Excursion > 1. && ContactSamples > 20);
			const auto* Group = Anim->GetSyncGroupMapRead().Find(TEXT("MovementSyncGroup"));
			const UAnimationAsset* Leader = Group && Group->ActivePlayers.IsValidIndex(Group->GroupLeaderIndex)
				? Group->ActivePlayers[Group->GroupLeaderIndex].SourceAsset.Get() : nullptr;
			UE_LOG(LogTemp, Display, TEXT("GAIT_RIG %s Dir=%s Speed=%.1f ContactSamples=%d SlipRMS=%.2f FootTravel=%.2f ForwardCycles=%.3f SyncLeader=%s"),
				*PlayerClass->GetName(), *Direction.ToString(), Speed, ContactSamples,
				FMath::Sqrt(DriftSquared / FMath::Max(1, ContactSamples)), Excursion, CycleTravel, *GetNameSafe(Leader));
			return Excursion;
		};

		const double ShortStride = SampleFeet(FVector::ForwardVector, 75.f);
		auto* FullStrideCurve = NewObject<UCurveFloat>(Anim);
		FullStrideCurve->FloatCurve.AddKey(0.5f, 1.f);
		CurveProperty->SetObjectPropertyValue_InContainer(Anim, FullStrideCurve);
		const double FullStride = SampleFeet(FVector::ForwardVector, 75.f);
		TestTrue(TEXT("The real standing pose lengthens its step when stride increases"), FullStride > ShortStride + 0.5);
		CurveProperty->SetObjectPropertyValue_InContainer(Anim, AuthoredCurve);

		for (const FVector& Direction : {FVector::ForwardVector, FVector::RightVector, -FVector::ForwardVector})
			for (const float Speed : {150.f, 250.f, 350.f})
				SampleFeet(Direction, Speed);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVRThumbstickSprintTest, "VRShooter.Input.VRThumbstickSprint",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FVRThumbstickSprintTest::RunTest(const FString& Parameters)
{
	const auto* Context = LoadObject<UInputMappingContext>(nullptr, TEXT("/Game/Input/IMC_VR.IMC_VR"));
	const auto* PhysicalStick = LoadObject<UInputAction>(nullptr, TEXT("/Game/Input/IA_Thumbstick2DLeft.IA_Thumbstick2DLeft"));
	UClass* PlayerClass = LoadClass<AVRPlayer>(nullptr, TEXT("/Game/Player/BP_VRPlayer.BP_VRPlayer_C"));
	if (!TestTrue(TEXT("Saved VR Blueprint and input assets load"), Context && PhysicalStick && PlayerClass))
		return false;

	FRoomScaleWorld Scene;
	APlayerController* Controller = Scene.World->GetFirstPlayerController();
	AVRPlayer* Player = Scene.World->SpawnActor<AVRPlayer>(PlayerClass, FVector(0., 500., 98.), FRotator::ZeroRotator);
	if (!TestNotNull(TEXT("Saved VR Blueprint spawns"), Player))
		return false;
	Controller->Possess(Player);
	if (!Player->HasActorBegunPlay())
		Player->DispatchBeginPlay();
	auto* Movement = CastChecked<URoomScaleMovementComponent>(Player->GetCharacterMovement());
	// With no HMD, match the cached pose to the Blueprint's calibrated standing height.
	Player->ResetHMDTrackingCache(Player->GetStandingEyeHeight());
	Movement->SetMovementMode(MOVE_Walking);
	TestEqual(TEXT("Blueprint walk limit comes from game configuration"), Movement->GetMaxSpeed(), 300.f);
	TestEqual(TEXT("Blueprint sprint limit comes from game configuration"), Player->GetMaxRunningSpeed(), 450.f);

	auto* PlayerInput = NewObject<UEnhancedPlayerInput>(Controller);
	auto* InputComponent = NewObject<UEnhancedInputComponent>(Player);
	Player->SetupPlayerInputComponent(InputComponent);
	auto* VRInput = Player->GetVRControllerComponent();
	FTestInputSubsystem Subsystem;
	Subsystem.PlayerInput = PlayerInput;
	FModifyContextOptions Options;
	Options.bForceImmediately = true;
	Subsystem.AddMappingContext(Context, 0, Options);
	constexpr float Step = 1.f / 90.f;
	const auto SendKey = [&](const FKey& Key, EInputEvent Event, float Value)
	{
		PlayerInput->InputKey(FInputKeyEventArgs::CreateSimulated(Key, Event, Value));
	};
	const auto SendClick = [&](bool bPressed)
	{
		SendKey(EKeys::OculusTouch_Left_Thumbstick_Click, bPressed ? IE_Pressed : IE_Released, bPressed ? 1.f : 0.f);
	};
	const auto Frame = [&](float X, float Y, bool bMove = false)
	{
		Player->ConsumeMovementInputVector();
		SendKey(EKeys::OculusTouch_Left_Thumbstick_X, IE_Axis, X);
		SendKey(EKeys::OculusTouch_Left_Thumbstick_Y, IE_Axis, Y);
		PlayerInput->ProcessInputStack({InputComponent}, Step, false);
		VRInput->ResolveStickInput();
		if (bMove)
			Movement->TickComponent(Step, LEVELTICK_All, &Movement->PrimaryComponentTick);
	};

	Frame(0.f, 0.6f, true);
	TestTrue(TEXT("Partial walk uses proportional analog input"), FMath::IsNearlyEqual(
		Movement->GetMaxSpeed() * Movement->GetAnalogInputModifier(), 150.f, 0.1f));
	Frame(1.f, 1.f);
	TestTrue(TEXT("Full diagonal walk input has the same magnitude as full cardinal input"), FMath::IsNearlyEqual(
		Player->GetPendingMovementInputVector().Size(), 1., 0.001));
	SendKey(EKeys::W, IE_Pressed, 1.f);
	SendClick(true);
	Frame(0.f, 0.f);
	TestEqual(TEXT("Keyboard input cannot arm sprint while the physical stick is centered"), Movement->GetMaxSpeed(), 300.f);
	TestTrue(TEXT("Keyboard locomotion still feeds the VR pawn"), Player->GetPendingMovementInputVector().Size() > 0.9);
	SendKey(EKeys::W, IE_Released, 0.f);
	Frame(0.f, 1.f);
	TestEqual(TEXT("Holding a rejected click cannot arm sprint"), Movement->GetMaxSpeed(), 300.f);
	SendClick(false);
	Frame(0.f, 1.f);
	SendKey(EKeys::OculusTouch_Right_Thumbstick_Click, IE_Pressed, 1.f);
	Frame(0.f, 1.f);
	TestEqual(TEXT("Right click cannot arm sprint"), Movement->GetMaxSpeed(), 300.f);
	SendClick(true);
	Frame(0.f, 1.f);
	TestEqual(TEXT("Mapped left click arms sprint in the same frame"), Movement->GetMaxSpeed(), 450.f);
	SendClick(false);
	Frame(0.f, 0.8f, true);
	TestTrue(TEXT("Release keeps sprint and partial deflection requests 337.5 cm/s"), FMath::IsNearlyEqual(
		Movement->GetMaxSpeed() * Movement->GetAnalogInputModifier(), 337.5f, 0.1f));

	for (const float Side : {-1.f, 1.f})
	{
		Frame(Side, -1.f);
		TestEqual(TEXT("Both rear diagonals cancel sprint"), Movement->GetMaxSpeed(), 300.f);
		SendClick(true);
		Frame(Side, -1.f);
		TestEqual(TEXT("Filtering a rear diagonal cannot arm sprint"), Movement->GetMaxSpeed(), 300.f);
		Frame(Side, 0.f);
		TestEqual(TEXT("Eligible deflection with the same held click stays walking"), Movement->GetMaxSpeed(), 300.f);
		SendClick(false);
		Frame(Side, 0.f);
		SendClick(true);
		Frame(Side, 0.f);
		TestEqual(TEXT("A fresh press starts sprint in either side sector"), Movement->GetMaxSpeed(), 450.f);
		SendClick(false);
		Frame(Side, 0.f);
	}

	PlayerInput->InjectInputForAction(PhysicalStick, FVector2D(0., 2. / 3.));
	Frame(0.f, 0.f);
	TestEqual(TEXT("Exactly the walking limit retains sprint"), Movement->GetMaxSpeed(), 450.f);
	Frame(0.f, 0.7f);
	TestEqual(TEXT("Below the walking limit cancels sprint"), Movement->GetMaxSpeed(), 300.f);
	Frame(0.f, 1.f);
	TestEqual(TEXT("Higher deflection alone cannot restart sprint"), Movement->GetMaxSpeed(), 300.f);

	const double StartX = Player->GetActorLocation().X;
	const FVector WallLocation(130., 500., 100.);
	const FVector WallExtent(10., 240., 100.);
	AActor* Wall = Scene.AddBox(WallLocation, WallExtent);
	SendClick(true);
	for (int FrameIndex = 0; FrameIndex < 90; ++FrameIndex)
		Frame(0.f, 1.f, true);
	const double BlockedX = Player->GetActorLocation().X;
	TestTrue(FString::Printf(TEXT("The obstacle stops forward movement from X=%.2f to X=%.2f at %.2f cm/s"),
		StartX, BlockedX, Player->GetVelocity().Size2D()),
		BlockedX > StartX && BlockedX < WallLocation.X - WallExtent.X && Player->GetVelocity().Size2D() < 1.);
	TestEqual(TEXT("The obstacle does not clear desired sprint"), Movement->GetMaxSpeed(), 450.f);
	Wall->Destroy();
	SendClick(false);
	for (int FrameIndex = 0; FrameIndex < 90; ++FrameIndex)
		Frame(0.f, 1.f, true);
	TestTrue(TEXT("Sprint speed recovers without another click when the route clears"), FMath::IsNearlyEqual(
		Player->GetVelocity().Size2D(), 450., 0.1));
	VRInput->ResetStickInput();
	TestEqual(TEXT("Input reset clears sprint immediately"), Movement->GetMaxSpeed(), 300.f);

	auto* Defaults = GetMutableDefault<UVRLocomotionSettings>();
	const TGuardValue<float> Walking(Defaults->WalkingSpeed, 240.f);
	const TGuardValue<float> Sprint(Defaults->SprintSpeed, 480.f);
	AVRPlayer* TunedPlayer = Scene.World->SpawnActor<AVRPlayer>(PlayerClass, FVector(0., 1000., 98.), FRotator::ZeroRotator);
	if (!TestNotNull(TEXT("Blueprint spawns using alternate configuration"), TunedPlayer))
		return false;
	if (!TunedPlayer->HasActorBegunPlay())
		TunedPlayer->DispatchBeginPlay();
	auto* TunedMovement = CastChecked<URoomScaleMovementComponent>(TunedPlayer->GetCharacterMovement());
	TunedMovement->SetMovementMode(MOVE_Walking);
	TestEqual(TEXT("Alternate walk limit takes effect at spawn"), TunedMovement->GetMaxSpeed(), 240.f);
	const FVector2D TunedThreshold(0., 0.5);
	TestTrue(TEXT("Alternate limits change the sprint activation threshold"),
		TunedMovement->UpdateSprintInput(TunedThreshold, TunedThreshold, true));
	TestEqual(TEXT("Alternate sprint limit takes effect"), TunedMovement->GetMaxSpeed(), 480.f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFlatScreenSprintTest, "VRShooter.Input.FlatScreenSprint",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFlatScreenSprintTest::RunTest(const FString& Parameters)
{
	const auto* Context = LoadObject<UInputMappingContext>(nullptr, TEXT("/Game/Input/IMC_VR.IMC_VR"));
	UClass* PlayerClass = LoadClass<AFlatScreenPlayer>(nullptr, TEXT("/Game/Player/BP_FlatScreenPlayer.BP_FlatScreenPlayer_C"));
	if (!TestTrue(TEXT("Saved flat-screen Blueprint and mapping exist"), Context && PlayerClass))
		return false;

	FRoomScaleWorld Scene;
	APlayerController* Controller = Scene.World->SpawnActor<AVRController>();
	Controller->SetAsLocalPlayerController();
	auto* Player = Scene.World->SpawnActor<AFlatScreenPlayer>(PlayerClass, FVector(0., 500., 98.), FRotator::ZeroRotator);
	if (!TestNotNull(TEXT("Saved flat-screen Blueprint spawns"), Player))
		return false;
	Controller->Possess(Player);
	Controller->AcknowledgedPawn = Player;
	if (!Player->HasActorBegunPlay())
		Player->DispatchBeginPlay();
	auto* Movement = Cast<UPlayerMovementComponent>(Player->GetCharacterMovement());
	if (!TestNotNull(TEXT("Saved Blueprint uses shared movement"), Movement))
		return false;
	Movement->SetMovementMode(MOVE_Walking);
	TestEqual(TEXT("Flat-screen standing uses its authored walk cap"), Movement->GetMaxSpeed(), Movement->MaxWalkSpeed);
	Movement->MaxWalkSpeed = 300.f;
	Movement->MaxRunningSpeed = 450.f;

	auto* PlayerInput = NewObject<UEnhancedPlayerInput>(Controller);
	Controller->PlayerInput = PlayerInput;
	auto* InputComponent = NewObject<UEnhancedInputComponent>(Player);
	Player->SetupPlayerInputComponent(InputComponent);
	FTestInputSubsystem Subsystem;
	Subsystem.PlayerInput = PlayerInput;
	FModifyContextOptions Options;
	Options.bForceImmediately = true;
	Subsystem.AddMappingContext(Context, 0, Options);
	constexpr float Step = 1.f / 90.f;
	const auto SendKey = [&](const FKey& Key, bool bPressed)
	{
		PlayerInput->InputKey(FInputKeyEventArgs::CreateSimulated(Key, bPressed ? IE_Pressed : IE_Released, bPressed ? 1.f : 0.f));
	};
	const auto Frame = [&](bool bMove = false)
	{
		Player->ConsumeMovementInputVector();
		PlayerInput->ProcessInputStack({InputComponent}, Step, false);
		if (bMove)
			Movement->TickComponent(Step, LEVELTICK_All, &Movement->PrimaryComponentTick);
	};
	const auto CheckSpeed = [&](const TCHAR* Message, float Expected)
	{
		TestEqual(Message, Movement->GetMaxSpeed(), Expected);
	};

	SendKey(EKeys::LeftShift, true);
	Frame();
	SendKey(EKeys::W, true);
	Frame();
	CheckSpeed(TEXT("Shift pressed at rest is not buffered"), 300.f);
	SendKey(EKeys::LeftShift, false);
	Frame();
	SendKey(EKeys::LeftShift, true);
	SendKey(EKeys::D, true);
	Frame(true);
	CheckSpeed(TEXT("Shift starts sprint with WASD in the same frame"), 450.f);
	TestTrue(TEXT("A digital diagonal requests the full sprint limit once"), FMath::IsNearlyEqual(Movement->GetAnalogInputModifier(), 1.f));
	SendKey(EKeys::LeftShift, false);
	Frame();
	CheckSpeed(TEXT("Shift release retains sprint"), 450.f);
	SendKey(EKeys::W, false);
	SendKey(EKeys::S, true);
	Frame();
	CheckSpeed(TEXT("Rear-right diagonal cancels sprint"), 300.f);

	SendKey(EKeys::D, false);
	SendKey(EKeys::A, true);
	SendKey(EKeys::LeftShift, true);
	Frame();
	CheckSpeed(TEXT("Rear-left diagonal rejects a new Shift press"), 300.f);
	SendKey(EKeys::S, false);
	Frame();
	CheckSpeed(TEXT("Holding Shift after a rejected press stays walking"), 300.f);
	SendKey(EKeys::LeftShift, false);
	SendKey(EKeys::A, false);
	SendKey(EKeys::W, true);
	Frame();
	SendKey(EKeys::LeftShift, true);
	Frame();
	CheckSpeed(TEXT("A fresh Shift press starts sprint"), 450.f);

	const double StartX = Player->GetActorLocation().X;
	AActor* Wall = Scene.AddBox(FVector(StartX + 130., 500., 100.), FVector(10., 240., 100.));
	for (int FrameIndex = 0; FrameIndex < 90; ++FrameIndex)
		Frame(true);
	TestTrue(TEXT("The obstacle stops the flat-screen pawn"),
		Player->GetActorLocation().X > StartX && Player->GetVelocity().Size2D() < 1.);
	CheckSpeed(TEXT("A collision retains the sprint latch"), 450.f);
	Wall->Destroy();

	const FVector Acceleration(Movement->GetMaxAcceleration(), 0., 0.);
	auto* Prediction = Movement->GetPredictionData_Client_Character();
	FSavedMovePtr Sprint = Prediction->AllocateNewMove();
	Sprint->SetMoveFor(Player, 0.1f, Acceleration, *Prediction);
	SendKey(EKeys::W, false);
	Frame();
	CheckSpeed(TEXT("Releasing movement cancels sprint even with Shift held"), 300.f);
	FSavedMovePtr Walk = Prediction->AllocateNewMove();
	Walk->SetMoveFor(Player, 0.1f, Acceleration, *Prediction);
	TestFalse(TEXT("Flat-screen moves cannot combine across the sprint transition"), Sprint->CanCombineWith(Walk, Player, 0.25f));

	FCharacterNetworkMoveData MoveData;
	MoveData.ClientFillNetworkMoveData(*Sprint, FCharacterNetworkMoveData::ENetworkMoveType::NewMove);
	MoveData.TimeStamp = 0.1f;
	Movement->Velocity = FVector(300., 0., 0.);
	Movement->ServerMove_PerformMovement(MoveData);
	TestTrue(TEXT("Authority applies the saved flat-screen sprint limit"), FMath::IsNearlyEqual(Movement->Velocity.Size2D(), 450., 0.1));
	Movement->Velocity = FVector(300., 0., 0.);
	Sprint->PrepMoveFor(Player);
	Movement->MoveAutonomous(0.1f, 0.1f, Sprint->GetCompressedFlags(), Sprint->Acceleration);
	TestTrue(TEXT("Flat-screen replay applies the saved sprint limit"), FMath::IsNearlyEqual(Movement->Velocity.Size2D(), 450., 0.1));
	CheckSpeed(TEXT("Replaying sprint preserves the live walking state"), 300.f);

	SendKey(EKeys::LeftShift, false);
	SendKey(EKeys::W, true);
	Frame();
	SendKey(EKeys::LeftShift, true);
	Frame();
	CheckSpeed(TEXT("Sprint is active before reset"), 450.f);
	Controller->FlushPressedKeys();
	CheckSpeed(TEXT("Input reset cancels flat-screen sprint"), 300.f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVRSprintPredictionTest, "VRShooter.Movement.RoomScale.SprintPrediction",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FVRSprintPredictionTest::RunTest(const FString& Parameters)
{
	FRoomScaleWorld Scene(true);
	auto* Movement = Scene.Movement;
	const FVector2D Heights = FRoomScaleMovementTestAccess::GetIdleViewHeights(Movement);
	const float HalfStanding = FMath::Lerp(Heights.X, Heights.Y, 0.5);
	const float SprintCutoffHeight = FMath::Lerp(Heights.X, Heights.Y, 0.75) + 0.001;
	const FVector2D Forward(0., 1.);
	const FVector Acceleration(Movement->GetMaxAcceleration(), 0., 0.);
	auto* Prediction = Movement->GetPredictionData_Client_Character();
	FSavedMovePtr Walk = Prediction->AllocateNewMove();
	Walk->SetMoveFor(Scene.Player, 0.1f, Acceleration, *Prediction);
	Movement->UpdateSprintInput(Forward, Forward, true);
	FSavedMovePtr Sprint = Prediction->AllocateNewMove();
	Sprint->SetMoveFor(Scene.Player, 0.1f, Acceleration, *Prediction);
	TestTrue(TEXT("Sprint transition is important for retransmission"), Sprint->IsImportantMove(Walk));
	TestFalse(TEXT("Moves across the sprint transition cannot combine"), Walk->CanCombineWith(Sprint, Scene.Player, 0.25f));

	FRoomScaleNetworkMoveData Outgoing;
	Outgoing.ClientFillNetworkMoveData(*Sprint, FCharacterNetworkMoveData::ENetworkMoveType::NewMove);
	FBitWriter Writer(0, true);
	TestTrue(TEXT("Sprint move serializes"), Outgoing.Serialize(*Movement, Writer, nullptr, FCharacterNetworkMoveData::ENetworkMoveType::NewMove));
	FBitReader Reader(Writer.GetData(), Writer.GetNumBits());
	FRoomScaleNetworkMoveData Incoming;
	TestTrue(TEXT("Sprint move deserializes"), Incoming.Serialize(*Movement, Reader, nullptr, FCharacterNetworkMoveData::ENetworkMoveType::NewMove));
	TestEqual(TEXT("Sprint flag survives transit"), Incoming.CompressedMoveFlags, Sprint->GetCompressedFlags());

	Movement->StopSprint();
	Scene.World->GetFirstPlayerController()->AcknowledgedPawn = Scene.Player;
	Movement->Velocity = FVector(Scene.Player->GetMaxWalkingSpeed(), 0., 0.);
	Incoming.TimeStamp = 0.1f;
	FRoomScaleMovementTestAccess::Receive(Movement, Incoming, 0.1f, true);
	TestTrue(TEXT("Server simulation reaches the saved sprint limit"), FMath::IsNearlyEqual(
		Movement->Velocity.Size2D(), Scene.Player->GetMaxRunningSpeed(), 0.1));

	const auto Replay = [&](const FSavedMovePtr& Saved)
	{
		Movement->Velocity = FVector(Scene.Player->GetMaxWalkingSpeed(), 0., 0.);
		Saved->PrepMoveFor(Scene.Player);
		FRoomScaleNetworkMoveData ReplayMove;
		ReplayMove.ClientFillNetworkMoveData(*Saved, FCharacterNetworkMoveData::ENetworkMoveType::NewMove);
		FRoomScaleMovementTestAccess::Receive(Movement, ReplayMove, 0.1f);
		return Movement->Velocity.Size2D();
	};
	TestTrue(TEXT("Correction replays an old sprint while the live latch is off"), FMath::IsNearlyEqual(
		Replay(Sprint), Scene.Player->GetMaxRunningSpeed(), 0.1));
	TestEqual(TEXT("Replaying a sprint leaves live walking selected"), Movement->GetMaxSpeed(), Scene.Player->GetMaxWalkingSpeed());
	Movement->UpdateSprintInput(Forward, Forward, true);
	TestTrue(TEXT("Correction replays an old walk while the live latch is on"), FMath::IsNearlyEqual(
		Replay(Walk), Scene.Player->GetMaxWalkingSpeed(), 0.1));
	TestEqual(TEXT("Replaying a walk leaves live sprint selected"), Movement->GetMaxSpeed(), Scene.Player->GetMaxRunningSpeed());

	FRoomScaleNetworkMoveData Crouched = Incoming;
	Crouched.RoomScale.Height = HalfStanding;
	Crouched.TimeStamp = 0.2f;
	Movement->Velocity = FVector(225., 0., 0.);
	FRoomScaleMovementTestAccess::Receive(Movement, Crouched, 0.1f, true);
	TestTrue(TEXT("Authority rejects a sprint flag under the saved posture cutoff"),
		FMath::IsNearlyEqual(Movement->Velocity.Size2D(), 225., 0.1));

	const auto ReplayAtHeight = [&](float Height, float ExpectedSpeed)
	{
		Movement->Velocity = FVector(ExpectedSpeed, 0., 0.);
		Crouched.RoomScale.Height = Height;
		FRoomScaleMovementTestAccess::Receive(Movement, Crouched, 0.1f);
		TestTrue(TEXT("Replay uses the saved posture and sprint flag"),
			FMath::IsNearlyEqual(Movement->Velocity.Size2D(), ExpectedSpeed, 0.1));
	};
	ReplayAtHeight(SprintCutoffHeight, 375.f);
	ReplayAtHeight(HalfStanding, 225.f);
	TestEqual(TEXT("Replay preserves the live standing sprint"), Movement->GetMaxSpeed(), Scene.Player->GetMaxRunningSpeed());

	FSavedMovePtr Partial = Prediction->AllocateNewMove();
	Partial->SetMoveFor(Scene.Player, 0.1f, Acceleration, *Prediction);
	static_cast<FSavedMove_RoomScale*>(Partial.Get())->RoomScale.Height = SprintCutoffHeight;
	TestFalse(TEXT("Different posture caps prevent move combining even with the same sprint flag"),
		Sprint->CanCombineWith(Partial, Scene.Player, 0.25f));

	Crouched.RoomScale.Generation++;
	Crouched.TimeStamp = 0.3f;
	Movement->Velocity = FVector(280., 0., 0.);
	FRoomScaleMovementTestAccess::Receive(Movement, Crouched, 0.1f, true);
	TestEqual(TEXT("A stale posture move leaves velocity unchanged"), Movement->Velocity.X, 280.);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCrouchMovementLimitsTest, "VRShooter.Movement.RoomScale.CrouchLimits",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCrouchMovementLimitsTest::RunTest(const FString& Parameters)
{
	FRoomScaleWorld Scene(true);
	auto* Movement = Scene.Movement;
	const FVector2D Heights = FRoomScaleMovementTestAccess::GetIdleViewHeights(Movement);
	const float HalfStanding = FMath::Lerp(Heights.X, Heights.Y, 0.5);
	const FVector2D Forward(0., 1.);
	const auto SetHeight = [&](float Height)
	{
		Scene.Player->TrackingPose.SetLocation(FVector(0., 0., Height));
	};
	TestEqual(TEXT("Full crouch uses the configured default"), Movement->MaxWalkSpeedCrouched, 150.f);
	SetHeight(Heights.Y + 1.);
	TestEqual(TEXT("Full standing walk"), Movement->GetMaxSpeed(), 300.f);
	TestTrue(TEXT("A press starts sprint while standing"), Movement->UpdateSprintInput(Forward, Forward, true));
	TestEqual(TEXT("Full standing sprint"), Movement->GetMaxSpeed(), 450.f);
	SetHeight(FMath::Lerp(Heights.X, Heights.Y, 0.75) + 0.001);
	TestTrue(TEXT("At the cutoff sprint remains active"), Movement->UpdateSprintInput(Forward, Forward, false));
	TestTrue(TEXT("Three-quarter standing sprint"), FMath::IsNearlyEqual(Movement->GetMaxSpeed(), 375.f, 0.01f));
	const FVector2D WeakInput(0., 0.69);
	const FVector2D EligibleInput(0., 0.7);
	TestFalse(TEXT("Desired sprint speed below the adjusted walk cap cancels sprint"),
		Movement->UpdateSprintInput(Forward, WeakInput, false));
	TestTrue(TEXT("The adjusted walk cap allows sprint at equal desired speed"),
		Movement->UpdateSprintInput(Forward, EligibleInput, true));
	SetHeight(FMath::Lerp(Heights.X, Heights.Y, (262.25 - 150.) / (300. - 150.)));
	TestFalse(TEXT("Dropping below the cutoff disables sprint"), Movement->UpdateSprintInput(Forward, Forward, false));
	TestFalse(TEXT("A new press is rejected below the cutoff"), Movement->UpdateSprintInput(Forward, Forward, true));
	TestTrue(TEXT("The new cap follows the walk curve immediately"),
		FMath::IsNearlyEqual(Movement->GetMaxSpeed(), 262.25f, 0.001f));
	SetHeight(HalfStanding);
	TestEqual(TEXT("Half standing walk"), Movement->GetMaxSpeed(), 225.f);
	SetHeight(Heights.X - 1.);
	TestEqual(TEXT("Full crouch"), Movement->GetMaxSpeed(), 150.f);
	Movement->MaxWalkSpeedCrouched = 120.f;
	TestEqual(TEXT("Full crouch uses a per-character override"), Movement->GetMaxSpeed(), 120.f);
	SetHeight(Heights.Y + 1.);
	TestFalse(TEXT("Standing up does not relatch sprint"), Movement->UpdateSprintInput(Forward, Forward, false));
	TestTrue(TEXT("A fresh press starts sprint again"), Movement->UpdateSprintInput(Forward, Forward, true));

	SetHeight(HalfStanding);
	Movement->Velocity = FVector(450., 0., 0.);
	Scene.Tick(1.f / 120.f);
	TestTrue(FString::Printf(TEXT("An over-cap movement step brakes normally (speed %.2f, cap %.2f)"),
		Movement->Velocity.X, Movement->GetMaxSpeed()),
		Movement->Velocity.X < 450. && Movement->Velocity.X > Movement->GetMaxSpeed());
	Scene.Player->bTrackingValid = false;
	SetHeight(170.f);
	TestEqual(TEXT("Tracking loss holds the last crouch cap"), Movement->GetMaxSpeed(), 210.f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FRoomScaleBlueprintTest, "VRShooter.Movement.RoomScale.Blueprint",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FRoomScaleBlueprintTest::RunTest(const FString& Parameters)
{
	UClass* Class = LoadClass<AVRPlayer>(nullptr, TEXT("/Game/Player/BP_VRPlayer.BP_VRPlayer_C"));
	if (!TestNotNull(TEXT("Existing player Blueprint loads"), Class))
		return false;
	const AVRPlayer* Defaults = Class->GetDefaultObject<AVRPlayer>();
	TestTrue(TEXT("Blueprint FullBodyMesh aliases the native character mesh"), Defaults->GetFullBodyMesh() == Defaults->GetMesh());
	TestEqual(TEXT("Blueprint presents the native mesh through the FullBodyMesh variable"),
		FComponentEditorUtils::FindVariableNameGivenComponentInstance(Defaults->GetMesh()), FName(TEXT("FullBodyMesh")));
	TestNotNull(TEXT("Existing Blueprint inherits the new default movement subobject"), Cast<URoomScaleMovementComponent>(Defaults->GetCharacterMovement()));
	TestNotNull(TEXT("Existing Blueprint inherits the socket camera subobject"), Cast<UVRViewCameraComponent>(Defaults->GetCamera()));
	TestTrue(TEXT("Existing Blueprint inherits the replicated pose component"), Defaults->GetVRPoseReplicator()
		&& Defaults->GetVRPoseReplicator()->GetIsReplicated());
	FRoomScaleWorld Scene;
	AVRPlayer* Duplicate = DuplicateObject<AVRPlayer>(Defaults, Scene.World->PersistentLevel);
	TestTrue(TEXT("Duplicated Blueprint defaults reference their own native mesh"), Duplicate->GetFullBodyMesh() == Duplicate->GetMesh());
	TestTrue(TEXT("Duplicating the body never keeps the source component reference"), Duplicate->GetMesh() != Defaults->GetMesh());
	TestTrue(TEXT("Duplicating the player creates its own pose component"), Duplicate->GetVRPoseReplicator()
		&& Duplicate->GetVRPoseReplicator() != Defaults->GetVRPoseReplicator()
		&& Duplicate->GetVRPoseReplicator()->GetOwner() == Duplicate);
	AVRPlayer* Player = Scene.World->SpawnActor<AVRPlayer>(Class, FVector(1000., 0., 98.), FRotator::ZeroRotator);
	if (!TestNotNull(TEXT("Existing Blueprint spawns"), Player))
		return false;
	if (!Player->HasActorBegunPlay())
		Player->DispatchBeginPlay();
	TInlineComponentArray<USkeletalMeshComponent*> Meshes(Player);
	TestEqual(TEXT("The legacy body component is removed"), Meshes.Num(), 1);
	USkeletalMeshComponent* Mesh = Player->GetMesh();
	TestEqual(TEXT("The saved body evaluates locomotion in the configured phase"), Mesh->PrimaryComponentTick.TickGroup.GetValue(),
		Player->GetVRBodyMesh()->UsesSplitBodyRig() ? TG_PrePhysics : TG_PostPhysics);
	TestTrue(TEXT("The saved tracking origin starts at capsule floor height"), FMath::IsNearlyEqual(
		Player->GetVROrigin()->GetRelativeLocation().Z, -Player->GetCapsuleComponent()->GetUnscaledCapsuleHalfHeight(), 0.01));
	TestTrue(TEXT("Body is directly attached to the capsule"), Mesh->GetAttachParent() == Player->GetCapsuleComponent());
	TestTrue(TEXT("Model offset scales from its saved defaults"),
		Mesh->GetRelativeLocation().Equals(Defaults->GetMesh()->GetRelativeLocation() * Player->GetScaleRatio(), 0.01));
	TestTrue(TEXT("Model import rotation survives migration"), Mesh->GetRelativeRotation().Equals(FRotator(0.f, -90.f, 0.f), 0.01));
	TestNotNull(TEXT("Native mesh has the migrated skeletal asset"), Mesh->GetSkeletalMeshAsset());
	UAnimInstance* Animation = Mesh->GetAnimInstance();
	if (!TestNotNull(TEXT("Native mesh runs the migrated AnimBP"), Animation))
		return false;
	for (UItemSlot* Slot : TInlineComponentArray<UItemSlot*>(Player))
	{
		if (Slot->UsesPhysicsAttachment())
		{
			const TCHAR* HandName = Slot->GetInteractablePointHand() == InteractablePointHand::Left ? TEXT("LeftHandSimulated") : TEXT("RightHandSimulated");
			TestTrue(TEXT("Hand slots use their physical hands"), Slot->GetAttachParent() == FindObject<USceneComponent>(Player, HandName));
		}
		else
			TestTrue(TEXT("Inventory sockets use the native body"), Slot->GetAttachParent() == Mesh);
	}
	const FVector CapsuleBefore = Player->GetActorLocation();
	const FVector MeshBefore = Mesh->GetComponentLocation();
	auto* Movement = CastChecked<URoomScaleMovementComponent>(Player->GetCharacterMovement());
	auto* Prediction = Movement->GetPredictionData_Client_Character();
	Prediction->MeshTranslationOffset = FVector(15., -7., 9.);
	Prediction->MeshRotationOffset = FRotator(0.f, 90.f, 0.f).Quaternion();
	FRoomScaleMovementTestAccess::SmoothVisuals(Movement);
	TestTrue(TEXT("CMC smooths the visible body in world space"), (Mesh->GetComponentLocation() - MeshBefore).Equals(Prediction->MeshTranslationOffset, 0.01));
	TestTrue(TEXT("Mesh smoothing never moves the collision capsule"), Player->GetActorLocation().Equals(CapsuleBefore));
	Movement->Velocity = FVector(100., 0., 0.);
	auto* Locomotion = Player->FindComponentByClass<ULocomotionComponent>();
	Locomotion->RefreshAnimationState();
	TestTrue(TEXT("Locomotion direction follows the smoothed body, accounting for model yaw"),
		FMath::IsNearlyZero(Locomotion->GetForwardSpeed(), 0.01f) && FMath::IsNearlyEqual(Locomotion->GetRightSpeed(), -1.f, 0.01f));
	FMinimalViewInfo View;
	Player->GetCamera()->GetCameraView(0.1f, View);
	const FVRControllableSocketTransform Socket = Player->GetVRViewPoint();
	TestTrue(TEXT("Real skeletal VRViewPoint exists"), Socket.bIsSocketFound);
	TestNull(TEXT("The saved Blueprint camera has no horizontal offset property"),
		FindFProperty<FProperty>(Player->GetCamera()->GetClass(), TEXT("CapsuleXYOffset")));
	TestTrue(TEXT("Real Blueprint camera uses capsule XY and skeletal socket height before the first Body solve"),
		FVector::Dist2D(View.Location, Player->GetActorLocation()) < 0.01
		&& FMath::IsNearlyEqual(View.Location.Z, Socket.SocketTransform.GetLocation().Z, 0.01));
	Prediction->MeshTranslationOffset = FVector::ZeroVector;
	Prediction->MeshRotationOffset = FQuat::Identity;
	FRoomScaleMovementTestAccess::SmoothVisuals(Movement);
	UAnimSequence* Source = LoadObject<UAnimSequence>(nullptr, TEXT("/Game/PlayerAnimation/LocomotionReworked/Loop/AS_Neutral_Walk_F.AS_Neutral_Walk_F"));
	if (!TestNotNull(TEXT("Root motion integration test animation loads"), Source))
		return false;
	UAnimSequence* RootMotion = DuplicateObject<UAnimSequence>(Source, GetTransientPackage());
	RootMotion->bEnableRootMotion = true;
	UAnimMontage* Montage = UAnimMontage::CreateSlotAnimationAsDynamicMontage(RootMotion, TEXT("DefaultSlot"));
	TestTrue(TEXT("Root motion montage plays on the native body"), Animation->Montage_Play(Montage) > 0.f);
	TestNotNull(TEXT("ACharacter detects root motion from the visible body"), Player->GetRootMotionAnimMontageInstance());
	Animation->Montage_Stop(0.f, Montage);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCenteredLegSweepsTest, "VRShooter.Movement.BodyMesh.CenteredLegSweeps",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCenteredLegSweepsTest::RunTest(const FString& Parameters)
{
	FRoomScaleWorld Scene(true);
	if (!Scene.SetUpTrackedWrists(*this))
		return false;

	auto* Mesh = Scene.Player->GetVRBodyMesh();
	auto* IK = Scene.Player->FindComponentByClass<ULegsIKComponent>();
	Mesh->AddRelativeLocation(FVector(45., 0., 0.));

	TGuardValue<uint64> FrameGuard(GFrameCounter, GFrameCounter);
	const auto Tick = [&]
	{
		++GFrameCounter;
		Scene.World->Tick(LEVELTICK_All, 1.f / 90.f);
	};
	for (int32 Frame = 0; Frame < 40; ++Frame)
		Tick();

	if (!TestTrue(TEXT("The saved rig evaluated Legs IK"), IK->GetLegSolveCount() > 0))
		return false;

	const auto CheckCenteredPose = [&]
	{
		const auto* Rig = Mesh->GetMeshBodyRig();
		if (!TestNotNull(TEXT("The configured mesh Body rig ran"), Rig))
			return;
		for (bool bLeft : {true, false})
		{
			const FLegSweep& Sample = IK->GetLastSweep(bLeft);
			const FVector ShapeOffset = Sample.Rotation.GetRightVector()
				* IK->GetTraceOffset() * (bLeft ? -1. : 1.);
			const FVector Ankle = Mesh->GetSocketLocation(bLeft ? TEXT("foot_l") : TEXT("foot_r"));
			const FVector Hip = Mesh->GetSocketLocation(bLeft ? TEXT("thigh_l") : TEXT("thigh_r"));
			const FVector Calf = Mesh->GetSocketLocation(bLeft ? TEXT("calf_l") : TEXT("calf_r"));
			const FRigElementKey Control(bLeft ? TEXT("C_LeftFoot") : TEXT("C_RightFoot"), ERigElementType::Control);
			const FTransform Target = Rig->GetHierarchy()->GetGlobalTransform(Control) * Mesh->GetComponentTransform();
			const double ReachFraction = IK->MaximumLegIKReachPercent / 100.;
			const double MaxReach = (FVector::Dist(Hip, Calf) + FVector::Dist(Calf, Ankle)) * ReachFraction;
			const FVector ReachableTarget = BodyRigSupport::LimitEffectorReach(Target, Hip, MaxReach).GetLocation();
			TestTrue(TEXT("A measured centering correction moves the ground query"),
				FVector::Dist2D(Sample.AnimatedAnkle, Sample.AnkleTarget) > 15.);
			TestTrue(TEXT("The actual sweep uses the authored footprint offset"),
				FVector::Dist2D(Sample.Start, Sample.AnkleTarget + ShapeOffset) < 0.1);
			TestTrue(TEXT("The foot control keeps the centered sweep target XY"),
				FVector::Dist2D(Target.GetLocation(), Sample.AnkleTarget) < 0.1);
			TestTrue(*FString::Printf(TEXT("The %s rendered ankle reaches the limited target XY (error %.3f cm)"),
				bLeft ? TEXT("left") : TEXT("right"), FVector::Dist2D(Ankle, ReachableTarget)),
				FVector::Dist2D(Ankle, ReachableTarget) < 0.1);
		}
		TestTrue(TEXT("The camera matches the final view socket"),
			Scene.Camera->GetComponentLocation().Equals(Scene.Player->GetVRViewPoint().SocketTransform.GetLocation(), 0.02));
	};
	CheckCenteredPose();

	const FLegSweep Ground = IK->GetLastSweep(true);
	UPrimitiveComponent* Floor = Ground.Hit.GetComponent();
	if (!TestNotNull(TEXT("The first sweep hit the floor"), Floor))
		return false;

	// A visibility-only step affects the existing Legs IK query while leaving the movement floor intact.
	AActor* Step = Scene.AddBox(FVector(Ground.Start.X, Ground.Start.Y, 4.), FVector(2., 2., 4.));
	auto* StepBox = CastChecked<UBoxComponent>(Step->GetRootComponent());
	StepBox->SetCollisionResponseToAllChannels(ECR_Ignore);
	StepBox->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
	const double FlatAnkleZ = Mesh->GetSocketLocation(TEXT("foot_l")).Z;
	const int32 SolveCount = IK->GetLegSolveCount();
	Tick();
	TestEqual(TEXT("Torso preparation does not advance the leg solve twice"), IK->GetLegSolveCount(), SolveCount + 1);
	for (int32 Frame = 0; Frame < 40; ++Frame)
		Tick();
	const FLegSweep Supported = IK->GetLastSweep(true);
	TestTrue(TEXT("The centered box hits the upper step"), Supported.Hit.GetActor() == Step
		&& FMath::IsNearlyEqual(Supported.Hit.ImpactPoint.Z, 8., 0.1));
	FHitResult UncenteredHit;
	const FVector UncenteredDelta = FVector(FVector2D(Supported.AnimatedAnkle - Supported.AnkleTarget), 0.);
	FCollisionQueryParams Query;
	Query.AddIgnoredActor(Scene.Player);
	TestTrue(TEXT("The original box path misses the step and hits the lower floor"),
		Scene.World->SweepSingleByChannel(UncenteredHit, Supported.Start + UncenteredDelta,
			Supported.End + UncenteredDelta, Supported.Rotation, ECC_Visibility,
			FCollisionShape::MakeBox(Supported.Extent), Query) && UncenteredHit.GetComponent() == Floor);
	TestTrue(TEXT("The rendered ankle rises on the selected support"),
		Mesh->GetSocketLocation(TEXT("foot_l")).Z > FlatAnkleZ + 3.);
	CheckCenteredPose();

	StepBox->SetCollisionResponseToChannel(ECC_Visibility, ECR_Ignore);
	Floor->SetCollisionResponseToChannel(ECC_Visibility, ECR_Ignore);
	Tick();
	TestTrue(TEXT("Sweeps report loss of support"), !IK->GetLastSweep(true).Hit.IsValidBlockingHit()
		&& !IK->GetLastSweep(false).Hit.IsValidBlockingHit());
	Floor->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
	Tick();
	TestTrue(TEXT("The next frame reacquires ground support"), IK->GetLastSweep(true).Hit.GetComponent() == Floor);

	Scene.Camera->SetFollowVRViewPoint(false);
	Tick();
	TestTrue(TEXT("Disabling view following restores the original query position"),
		FVector::Dist2D(IK->GetLastSweep(true).AnimatedAnkle, IK->GetLastSweep(true).AnkleTarget) < 0.1);
	Scene.Camera->SetFollowVRViewPoint(true);
	Tick();
	CheckCenteredPose();

	bool bHasEmbeddedBody = false;
	for (const UControlRig* Rig : UControlRig::FindControlRigs(Mesh, UBodyControlRig::StaticClass()))
		bHasEmbeddedBody |= Rig != Mesh->GetMeshBodyRig() && Rig->GetOuter() == Mesh;

	const int32 SolvesBeforeFallback = IK->GetLegSolveCount();
	Mesh->SetHandsRigClass(nullptr);
	Tick();
	TestEqual(TEXT("Only an embedded Body rig solves after disabling the mesh stage"),
		IK->GetLegSolveCount(), SolvesBeforeFallback + (bHasEmbeddedBody ? 1 : 0));
	if (bHasEmbeddedBody)
		TestTrue(TEXT("The legacy mesh path uses the original query position"),
			FVector::Dist2D(IK->GetLastSweep(true).AnimatedAnkle, IK->GetLastSweep(true).AnkleTarget) < 0.1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBodyMeshIKTest, "VRShooter.Movement.BodyMesh.IKFrame",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FBodyMeshIKTest::RunTest(const FString& Parameters)
{
	FRoomScaleWorld Scene;
	auto* IK = Scene.Player->FindComponentByClass<ULegsIKComponent>();
	if (!TestNotNull(TEXT("Legs IK"), IK))
		return false;
	FIKParams Params;
	Params.MeshTransform.SetLocation(FVector(600., 0., 20.));
	Params.AnimatedRootZ = 20.;
	const auto Place = [&](FSocketParams& Leg, double Y)
	{
		Leg.FootLocalTransform.SetLocation(FVector(0., Y, 8.));
		Leg.FootWorldTransform = Leg.FootLocalTransform * Params.MeshTransform;
		Leg.Geometry = FLegIKGeometry{FVector(600., Y, 95.), FVector(0., 0., -8.), 42., 42., 84.};
	};
	Place(Params.LeftFoot, -40.);
	Place(Params.RightFoot, 40.);
	auto* Step = BodySupportFixture::AddBox(*Scene.Player, FVector(600., 0., 12.5), FVector(70., 90., 12.5),
		FRotator::ZeroRotator, ECC_Pawn);
	Step->SetMobility(EComponentMobility::Movable);
	const auto Response = [&](float BodySpeed, float FootSpeed)
	{
		TGuardValue<float> Body(IK->PelvisInterpolationSpeed, BodySpeed);
		TGuardValue<float> Foot(IK->FeetInterpolationSpeed, FootSpeed);
		Step->SetCollisionResponseToChannel(ECC_Visibility, ECR_Ignore);
		Params.bResetLegInterpolation = true;
		IK->CalculateLegsIK(Params);
		Params.bResetLegInterpolation = false;
		// Settle on the old surface before measuring the next frame.
		for (int32 Frame = 0; Frame < 180; ++Frame)
			IK->CalculateLegsIK(Params);
		Step->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
		const auto Legs = IK->CalculateLegsIK(Params);
		const auto& FootSample = IK->GetLastSweep(true);
		const double BaseZ = Params.MeshTransform.GetLocation().Z;
		const double Limit = BaseZ + FootSample.SmoothedZ + 8. + 84. * IK->MaximumLegIKReachPercent / 100. - 95.;
		const double Target = FMath::Min(Legs.RequestedSupportZ, Limit);
		TestTrue(TEXT("The root filters the reachable target while the view follows the full step"),
			FMath::IsNearlyEqual(FootSample.TargetWorldZ, Target, 0.02)
			&& FMath::IsNearlyEqual(BaseZ + Legs.RootTransform.GetLocation().Z, Target * BodySpeed * Scene.World->DeltaTimeSeconds, 0.02)
			&& FMath::IsNearlyEqual(Legs.ViewSupportZ.Get(-1.), IK->GetLastBodySupportZ(), 0.02));
		return FVector2D(Legs.ViewSupportZ.Get(-1.), FootSample.SmoothedZ);
	};
	for (int32 Rate : {60, 90})
	{
		TGuardValue<float> TimeStep(Scene.World->DeltaTimeSeconds, 1.f / Rate);
		const auto Both = Response(20.f, 15.f);
		const auto SlowFoot = Response(20.f, 7.5f);
		const auto SlowBody = Response(10.f, 15.f);
		TestTrue(FString::Printf(TEXT("Independent world response rates at %d Hz"), Rate),
			Both.Equals(FVector2D(25. * 20. / Rate, 25. * 15. / Rate), 0.02)
			&& SlowFoot.Equals(FVector2D(Both.X, Both.Y / 2.), 0.02)
			&& SlowBody.Equals(FVector2D(Both.X / 2., Both.Y), 0.02));
		Step->SetWorldLocation(FVector(600., 0., 23.5));
		const auto Saved = Response(IK->PelvisInterpolationSpeed, IK->FeetInterpolationSpeed);
		TestTrue(TEXT("A 36 cm step moves the filtered target 8 or 12 cm and the VR reference at speed 17"),
			FMath::IsNearlyEqual(Saved.Y, Rate == 90 ? 8. : 12., 0.01)
			&& FMath::IsNearlyEqual(Saved.X, 36. * 17. / Rate, 0.01));
		Step->SetWorldLocation(FVector(600., 0., 12.5));
	}

	TGuardValue<float> FrameDelta(Scene.World->DeltaTimeSeconds, BodyTestDeltaSeconds());
	Params.bResetLegInterpolation = true;
	IK->CalculateLegsIK(Params);
	Params.bResetLegInterpolation = false;
	for (int32 Frame = 0; Frame < 60; ++Frame)
		IK->CalculateLegsIK(Params);
	const FLegsIKData Before = IK->CalculateLegsIK(Params);
	Scene.Player->SetActorLocation(Scene.Player->GetActorLocation() + FVector(0., 0., 100.));
	const FLegsIKData After = IK->CalculateLegsIK(Params);
	TestTrue(TEXT("Capsule correction does not change feet in the held visual frame"), After.Support.LeftAnkle.IsSet()
		&& Before.LeftFootTransform.Equals(After.LeftFootTransform, 0.01)
		&& Before.RightFootTransform.Equals(After.RightFootTransform, 0.01));
	TestTrue(TEXT("Pelvis height is computed in the smoothed mesh frame"),
		FMath::IsNearlyEqual(Before.RootTransform.GetLocation().Z, After.RootTransform.GetLocation().Z, 0.01));
	Params.MeshTransform.AddToTranslation(FVector::UpVector * 25.);
	*Params.AnimatedRootZ += 25.;
	for (auto* Leg : {&Params.LeftFoot, &Params.RightFoot})
	{
		Leg->FootWorldTransform.AddToTranslation(FVector::UpVector * 25.);
		Leg->Geometry->Hip.Z += 25.;
	}
	const auto Raised = IK->CalculateLegsIK(Params);
	TestTrue(TEXT("Changing mesh base preserves settled world sole and root"),
		FMath::IsNearlyEqual(IK->GetLastSweep(true).SmoothedZ, 25., 0.1)
		&& FMath::IsNearlyEqual(Params.MeshTransform.GetLocation().Z + Raised.RootTransform.GetLocation().Z, 25., 0.02));
	{
		TGuardValue<float> Down(IK->LegSweepDownPercent, 20.f);
		IK->CalculateLegsIK(Params);
		TestFalse(TEXT("Short downward sweep excludes the surface"), IK->GetLastSweep(true).Bottom.IsSet());
	}
	auto* Overlap = BodySupportFixture::AddBox(*Scene.Player, FVector(600., 0., 114.), FVector(70., 90., 4.),
		FRotator::ZeroRotator, ECC_Pawn);
	IK->CalculateLegsIK(Params);
	TestTrue(TEXT("Initial overlap is not support"), IK->GetLastSweep(true).Hit.bStartPenetrating && !IK->GetLastSweep(true).Bottom.IsSet());
	Overlap->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Step->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Scene.Player->SetActorLocation(Scene.Player->GetActorLocation() - FVector::UpVector * 100.);
	TestTrue(TEXT("Short teleport succeeds"), Scene.Player->TeleportTo(Scene.Player->GetActorLocation() + FVector::ForwardVector,
		FRotator::ZeroRotator, false, true));
	const auto Settled = IK->CalculateLegsIK(Params);
	TestTrue(FString::Printf(TEXT("Short teleport forgets stale hits (grounded %d, sole %.3f, support %.3f)"),
		Scene.Movement->IsMovingOnGround(), IK->GetLastSweep(true).SmoothedZ, Settled.RequestedSupportZ),
		Settled.Support.LeftAnkle.IsSet() && FMath::IsNearlyEqual(IK->GetLastSweep(true).SmoothedZ,
			45. * (1. - IK->GetLastSweep(true).FootAlpha), 0.1));

	const auto* ReplicatedMode = FindFProperty<FByteProperty>(ACharacter::StaticClass(), TEXT("ReplicatedMovementMode"));
	if (!TestNotNull(TEXT("Packed network mode"), ReplicatedMode))
		return false;
	const uint8 Walking = Scene.Movement->PackNetworkMovementMode();
	Scene.Movement->SetMovementMode(MOVE_Falling);
	const uint8 Falling = Scene.Movement->PackNetworkMovementMode();
	Scene.Player->GetController()->UnPossess();
	Scene.Player->SetRole(ROLE_SimulatedProxy);
	ReplicatedMode->SetPropertyValue_InContainer(Scene.Player, Walking);
	Scene.Movement->Velocity = FVector(150., 0., 0.);
	Scene.Locomotion->RefreshAnimationState();
	TestTrue(TEXT("Proxy gait samples the ground in replicated walking"), Scene.Locomotion->GetTravelSlope().Degrees.IsSet());
	const auto Ground = IK->CalculateLegsIK(Params);
	TestTrue(TEXT("Replicated walking overrides a locally falling proxy"),
		Scene.Movement->IsFalling() && Ground.Support.LeftAnkle.IsSet() && Ground.Support.RightAnkle.IsSet());
	Scene.Movement->SetMovementMode(MOVE_Walking);
	ReplicatedMode->SetPropertyValue_InContainer(Scene.Player, Falling);
	Scene.Locomotion->RefreshAnimationState();
	TestFalse(TEXT("Proxy gait ignores the ground in replicated fall"), Scene.Locomotion->GetTravelSlope().Degrees.IsSet());
	const auto Air = IK->CalculateLegsIK(Params);
	TestTrue(TEXT("Replicated falling releases both locally grounded feet"),
		Scene.Movement->IsMovingOnGround() && !Air.Support.LeftAnkle.IsSet() && !Air.Support.RightAnkle.IsSet());
	Scene.Player->SetRole(ROLE_Authority);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVRViewCameraTest, "VRShooter.Movement.RoomScale.CameraAnchor",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FVRViewCameraTest::RunTest(const FString& Parameters)
{
	FRoomScaleWorld Scene;
	TestTrue(TEXT("Rotation-only view extension is registered"), FVRViewCameraTestAccess::HasLateUpdate(Scene.Camera));
	Scene.Player->ViewOffset = FVector(12., -7., 150.);
	Scene.Player->ViewRotation = FRotator(-40.f, 170.f, 20.f).Quaternion();
	Scene.Player->TrackingPose = FTransform(FRotator(25.f, 40.f, 10.f), FVector(500., 600., 1000.));
	Scene.Player->GetVROrigin()->SetWorldRotation(FRotator(0.f, 35.f, 0.f));
	const FTransform Origin = Scene.Player->GetVROrigin()->GetComponentTransform();
	Scene.Camera->bLockToHmd = true;
	Scene.Camera->bUsePawnControlRotation = true;
	FMinimalViewInfo View;
	Scene.Camera->GetCameraView(0.1f, View);
	const FQuat Rotation = Origin.TransformRotation(Scene.Player->TrackingPose.GetRotation());
	TestTrue(TEXT("Camera takes XY from the capsule and Z from the offset socket"), View.Location.Equals(Scene.GetExpectedCameraLocation(), 0.01));
	TestTrue(TEXT("Camera keeps full HMD pitch/yaw/roll in tracking-origin space"), View.Rotation.Quaternion().Equals(Rotation, 0.001));
	TestFalse(TEXT("Serialized Blueprint LockToHmd cannot add XR position"), Scene.Camera->bLockToHmd);
	TestFalse(TEXT("Pawn control rotation cannot overwrite the HMD rotation"), Scene.Camera->bUsePawnControlRotation);
	TestTrue(TEXT("View calculation never moves the tracking origin"), Scene.Player->GetVROrigin()->GetComponentTransform().Equals(Origin));
	Scene.Player->ViewOffset += FVector(4., 5., -20.);
	Scene.Camera->GetCameraView(0.1f, View);
	TestTrue(TEXT("View samples the latest animated height without following socket XY"), View.Location.Equals(Scene.GetExpectedCameraLocation(), 0.01));
	FPositionInjectingXRCamera XR;
	const FVector BeforeXR = Scene.Camera->GetComponentLocation();
	FVRViewCameraTestAccess::Configure(Scene.Camera, XR);
	TestEqual(TEXT("XR camera pose pipeline is still called"), XR.CameraUpdates, 1);
	TestTrue(TEXT("XR positional pose is ignored"), Scene.Camera->GetComponentLocation().Equals(BeforeXR, 0.01));
	TestTrue(TEXT("XR camera orientation is retained"), Scene.Camera->GetComponentQuat().Equals(Origin.TransformRotation(XR.Orientation), 0.001));
	TestTrue(TEXT("Late update uses the orientation actually applied by the XR camera"), Scene.Camera->GetViewHMDOrientation().Equals(XR.Orientation, 0.001));
	TestTrue(TEXT("Stereo does not append the raw HMD position"), XR.bImplicitPosition);
	TestTrue(TEXT("Late update cannot translate the view past capsule collision"), XR.bSkipLateUpdate);
	Scene.Camera->SetFollowVRViewPoint(false);
	const FTransform Disabled = Scene.Camera->GetComponentTransform();
	Scene.Player->ViewOffset.X += 100.;
	Scene.Camera->GetCameraView(0.1f, View);
	TestTrue(TEXT("Desktop camera mode remains independent of the socket"), Scene.Camera->GetComponentTransform().Equals(Disabled));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVRViewCameraCollisionTest, "VRShooter.Movement.RoomScale.CameraCollision",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FVRViewCameraCollisionTest::RunTest(const FString& Parameters)
{
	FRoomScaleWorld Scene;
	FMinimalViewInfo View;
	Scene.MoveTracking(FVector(10., 0., 0.));
	Scene.Camera->GetCameraView(0.1f, View);
	TestTrue(TEXT("Free tracking moves the camera once through capsule sweep"), FMath::IsNearlyEqual(View.Location.X, 10., 0.02));
	Scene.AddBox(FVector(110., 0., 200.), FVector(10., 1000., 200.));
	for (int32 Index = 0; Index < 10; ++Index)
		Scene.MoveTracking(FVector(20., 0., 0.));
	Scene.Camera->GetCameraView(0.1f, View);
	const FVector AtWall = View.Location;
	const double Gap = 100. - AtWall.X - Scene.Player->GetCapsuleComponent()->GetScaledCapsuleRadius();
	TestTrue(TEXT("Capsule and camera stop at the wall with sweep pullback"), Gap >= 0. && Gap < 5.);
	Scene.MoveTracking(FVector(40., 0., 0.));
	Scene.Camera->GetCameraView(0.1f, View);
	TestTrue(TEXT("More physical HMD movement cannot push the camera through the wall"), FMath::IsNearlyEqual(View.Location.X, AtWall.X, 0.05));
	Scene.MoveTracking(FVector(20., 15., 0.));
	Scene.Camera->GetCameraView(0.1f, View);
	TestTrue(TEXT("Sliding remains unrestricted along the wall"), FMath::IsNearlyEqual(View.Location.Y - AtWall.Y, 15., 0.1));
	const FVector BeforeBack = View.Location;
	Scene.MoveTracking(FVector(-10., 0., 0.));
	Scene.Camera->GetCameraView(0.1f, View);
	TestTrue(TEXT("Stepping away works immediately without blocked tracking debt"), FMath::IsNearlyEqual(View.Location.X - BeforeBack.X, -10., 0.1));
	Scene.Player->TrackingPose.SetRotation(FRotator(25.f, 40.f, -15.f).Quaternion());
	Scene.Tick();
	Scene.Camera->GetCameraView(0.1f, View);
	TestTrue(TEXT("Head orientation remains free after collision"), View.Rotation.Quaternion().Equals(Scene.Player->TrackingPose.GetRotation(), 0.001));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVRTrackingLossTest, "VRShooter.Movement.RoomScale.TrackingLoss",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FVRTrackingLossTest::RunTest(const FString& Parameters)
{
	FRoomScaleWorld Scene;
	Scene.Player->TrackingPose.SetRotation(FRotator(20.f, 35.f, -7.f).Quaternion());
	Scene.Tick();
	auto* Controller = Scene.Player->FindComponentByClass<UVRControllerComponent>();
	Controller->TickComponent(0.1f, LEVELTICK_All, &Controller->PrimaryComponentTick);
	const FTransform Origin = Scene.Player->GetVROrigin()->GetComponentTransform();
	const float Height = Scene.Player->GetHeightValue().Height;
	const FQuat Orientation = Scene.Player->TrackingPose.GetRotation();
	Scene.Player->bTrackingValid = false;
	Scene.Player->TrackingPose.SetLocation(FVector(900., 800., 0.));
	Scene.Player->TrackingPose.SetRotation(FQuat::Identity);
	Scene.Tick();
	Controller->TickComponent(0.1f, LEVELTICK_All, &Controller->PrimaryComponentTick);
	TestTrue(TEXT("Lost tracking retains the last valid height"), FMath::IsNearlyEqual(Scene.Player->GetHeightValue().Height, Height));
	TestTrue(TEXT("Lost tracking does not jump tracking origin"), Scene.Player->GetVROrigin()->GetComponentTransform().Equals(Origin, 0.01));
	TestTrue(TEXT("Lost tracking does not generate physical displacement"), Scene.Movement->GetRoomScaleVelocity().IsNearlyZero());
	TestTrue(TEXT("Late update retains the held HMD orientation during loss"), Scene.Camera->GetViewHMDOrientation().Equals(Orientation, 0.001));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVRTrackingOwnerTest, "VRShooter.Movement.RoomScale.TrackingOwner",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FVRTrackingOwnerTest::RunTest(const FString& Parameters)
{
	FRoomScaleWorld Scene;
	FRoomScaleNetworkMoveData Data;
	Data.RoomScale.bEnabled = true;
	Data.RoomScale.Generation = Scene.Movement->GetTrackingGeneration();
	const uint32 OldGeneration = Data.RoomScale.Generation;
	Data.RoomScale.AccumulatedDelta = FVector(100., 0., 0.);
	FRoomScaleMovementTestAccess::Receive(Scene.Movement, Data, 0.1f);
	Scene.Movement->GetPredictionData_Server_Character()->CurrentClientTimeStamp = 37.f;
	APlayerController* NewController = Scene.World->SpawnActor<APlayerController>();
	NewController->SetAsLocalPlayerController();
	NewController->Possess(Scene.Player);
	NewController->AcknowledgedPawn = Scene.Player;
	const double Before = Scene.Player->GetActorLocation().X;
	TestTrue(TEXT("New owner gets a fresh stream generation"), Scene.Movement->GetTrackingGeneration() != OldGeneration);
	Data.RoomScale.AccumulatedDelta = FVector(500., 0., 0.);
	FRoomScaleMovementTestAccess::Receive(Scene.Movement, Data, 0.1f);
	TestTrue(TEXT("Late old-generation input cannot move the pawn"), FMath::IsNearlyEqual(Scene.Player->GetActorLocation().X, Before, 0.01));
	Data.TimeStamp = 999.f;
	Scene.Movement->ServerMove_PerformMovement(Data);
	TestEqual(TEXT("Old generation cannot advance the server timestamp"), Scene.Movement->GetPredictionData_Server_Character()->CurrentClientTimeStamp, 0.f);
	Data.RoomScale.Generation = Scene.Movement->GetTrackingGeneration();
	Data.RoomScale.AccumulatedDelta = FVector(1., 0., 0.);
	Data.TimeStamp = 0.1f;
	FRoomScaleMovementTestAccess::Receive(Scene.Movement, Data, 0.1f, true);
	TestEqual(TEXT("New generation accepts the new owner's timestamp from zero"), Scene.Movement->GetPredictionData_Server_Character()->CurrentClientTimeStamp, 0.1f);
	TestTrue(TEXT("New owner's +1 input moves +1 rather than subtracting old counter"), FMath::IsNearlyEqual(Scene.Player->GetActorLocation().X - Before, 1., 0.01));
	auto* Prediction = Scene.Movement->GetPredictionData_Client_Character();
	FSavedMovePtr Saved = Prediction->AllocateNewMove();
	Saved->TimeStamp = 0.1f;
	Prediction->SavedMoves.Add(Saved);
	FRoomScaleMoveResponseDataContainer Response;
	Response.Generation = OldGeneration;
	Response.ClientAdjustment.TimeStamp = Saved->TimeStamp;
	Response.ClientAdjustment.bAckGoodMove = true;
	Scene.Movement->ClientHandleMoveResponse(Response);
	TestEqual(TEXT("Old-generation ack cannot remove a new move with the same timestamp"), Prediction->SavedMoves.Num(), 1);
	Response.Generation = Scene.Movement->GetTrackingGeneration();
	FBitWriter Writer(0, true);
	TestTrue(TEXT("Response with generation serializes"), Response.Serialize(*Scene.Movement, Writer, nullptr));
	FBitReader Reader(Writer.GetData(), Writer.GetNumBits());
	FRoomScaleMoveResponseDataContainer Incoming;
	TestTrue(TEXT("Response with generation deserializes"), Incoming.Serialize(*Scene.Movement, Reader, nullptr));
	TestEqual(TEXT("Response generation survives transport"), Incoming.Generation, Response.Generation);
	Scene.Movement->ClientHandleMoveResponse(Incoming);
	TestEqual(TEXT("Current-generation ack removes its move"), Prediction->SavedMoves.Num(), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FRoomScaleIdlePresentationTest, "VRShooter.Movement.RoomScale.IdlePresentation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FRoomScaleIdlePresentationTest::RunTest(const FString& Parameters)
{
	FRoomScaleWorld Scene;
	if (!Scene.SetUpTrackedWrists(*this))
		return false;

	TGuardValue<uint64> FrameGuard(GFrameCounter, GFrameCounter);
	constexpr float Step = 1.f / 90.f;
	const auto TickView = [&]
	{
		++GFrameCounter;
		Scene.World->Tick(LEVELTICK_All, Step);
		FMinimalViewInfo View;
		Scene.Camera->GetCameraView(Step, View);
		return View.Location.Z;
	};

	for (const double Height : {170., 120.})
	{
		Scene.Player->TrackingPose.SetLocation(FVector(0., 0., Height));
		for (int32 Frame = 0; Frame < 180; ++Frame)
			TickView();
		double MinZ = TNumericLimits<double>::Max();
		double MaxZ = TNumericLimits<double>::Lowest();
		double MaxPhysicalSpeed = 0.;
		double MaxAnimationSpeed = 0.;
		for (int32 Frame = 0; Frame < 270; ++Frame)
		{
			const double Time = Frame * Step;
			Scene.Player->TrackingPose.SetLocation(FVector(0.2 * FMath::Sin(2. * UE_DOUBLE_PI * 11. * Time),
				0.2 * FMath::Sin(2. * UE_DOUBLE_PI * 13. * Time), Height));
			const double Z = TickView();
			MinZ = FMath::Min(MinZ, Z);
			MaxZ = FMath::Max(MaxZ, Z);
			MaxPhysicalSpeed = FMath::Max(MaxPhysicalSpeed, Scene.Movement->GetRoomScaleVelocity().Size2D());
			MaxAnimationSpeed = FMath::Max(MaxAnimationSpeed, double(Scene.Locomotion->GetSpeed()));
		}
		AddInfo(FString::Printf(TEXT("Fixed-height tracking noise at %.0f cm: physical speed %.3f cm/s, animation speed %.3f cm/s, camera Z range %.5f cm"),
			Height, MaxPhysicalSpeed, MaxAnimationSpeed, MaxZ - MinZ));
		TestTrue(TEXT("The real capsule still responds to room-scale samples"), MaxPhysicalSpeed > 10.);
		TestTrue(TEXT("Horizontal noise leaves local animation idle"), MaxAnimationSpeed < 0.01);
		TestTrue(TEXT("The camera stays within a 2 mm vertical range"), MaxZ - MinZ <= 0.2);
	}

	double ForwardSpeed = 0.;
	for (int32 Frame = 0; Frame < 54; ++Frame)
	{
		Scene.Player->TrackingPose.AddToTranslation(FVector(8. * Step, 0., 0.));
		TickView();
		ForwardSpeed = FMath::Max(ForwardSpeed, Scene.Player->GetLocomotionVelocity().X);
	}
	TestTrue(TEXT("A slow directional physical step reaches local animation"), ForwardSpeed > 6.);
	Scene.Player->bTrackingValid = false;
	TickView();
	TestTrue(TEXT("Tracking loss resets local presentation velocity"), Scene.Player->GetLocomotionVelocity().IsNearlyZero());
	Scene.Player->bTrackingValid = true;
	Scene.Player->TrackingPose.AddToTranslation(FVector(0.2, 0., 0.));
	TickView();
	TestTrue(TEXT("Resumed tracking does not reuse accumulated movement"), Scene.Player->GetLocomotionVelocity().IsNearlyZero());

	Scene.Movement->SetRoomScaleEnabled(false);
	const double CrouchedZ = TickView();
	Scene.Movement->SetRoomScaleEnabled(true);
	Scene.Player->TrackingPose.SetLocation(FVector(Scene.Player->TrackingPose.GetLocation().X, 0., 170.));
	double StandingZ = CrouchedZ;
	for (int32 Frame = 0; Frame < 135; ++Frame)
		StandingZ = TickView();
	TestTrue(TEXT("Tracked crouch and standing still affect camera height"), StandingZ > CrouchedZ + 20.);

	const FVector Start = Scene.Player->GetActorLocation();
	Scene.AddBox(FVector(Start.X + 145., Start.Y, 6.), FVector(80., 200., 6.));
	double HighestCapsule = Start.Z;
	double HighestCamera = StandingZ;
	for (int32 Frame = 0; Frame < 90; ++Frame)
	{
		Scene.Player->AddMovementInput(FVector::ForwardVector);
		HighestCamera = FMath::Max(HighestCamera, TickView());
		HighestCapsule = FMath::Max(HighestCapsule, Scene.Player->GetActorLocation().Z);
	}
	TestTrue(TEXT("Stick input drives locomotion"), Scene.Locomotion->GetSpeed() > 30.f);
	TestTrue(TEXT("Collision moves the capsule onto the step"), HighestCapsule > Start.Z + 10.);
	TestTrue(TEXT("The body camera rises as the player traverses the step"), HighestCamera > StandingZ + 5.);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVRLateRotationTest, "VRShooter.Movement.RoomScale.LateRotation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FVRLateRotationTest::RunTest(const FString& Parameters)
{
	const FQuat Origin = FRotator(0.f, 75.f, 0.f).Quaternion();
	const FQuat Base = FRotator(10.f, 20.f, -5.f).Quaternion();
	const FQuat Latest = FRotator(15.f, 35.f, 10.f).Quaternion();
	const FQuat Updated = FVRRotationViewExtension::LateRotation(Origin * Base, Base, Latest);
	TestTrue(TEXT("Late orientation replaces the sampled HMD rotation in world space"), Updated.Equals(Origin * Latest, 0.001));
	TestTrue(TEXT("No change in HMD orientation leaves the view unchanged"), FVRRotationViewExtension::LateRotation(Origin * Base, Base, Base).Equals(Origin * Base, 0.001));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FXRRecenterTimelineTest, "VRShooter.XR.Recenter.Timeline",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FXRRecenterTimelineTest::RunTest(const FString& Parameters)
{
	FXRRecenterTimeline Timeline;
	Timeline.Reset(true);
	const FTransform Base(FRotator(0., 35., 0.), FVector(0.8, -0.3, 0.));
	const FTransform Change(FRotator(0., 80., 0.), FVector(1.2, -0.7, 0.25));
	Timeline.Advance(100, XR_REFERENCE_SPACE_TYPE_STAGE, Base);
	const uint64 InitialRevision = Timeline.GetSnapshot().Revision;
	Timeline.Enqueue(200, XR_REFERENCE_SPACE_TYPE_STAGE, Change, true);
	Timeline.Advance(199, XR_REFERENCE_SPACE_TYPE_STAGE, Base);
	TestEqual(TEXT("Pending event does not change the current pose frame"), Timeline.GetSnapshot().Revision, InitialRevision);
	TestTrue(TEXT("Late update before the boundary is safe"), Timeline.CanLateUpdate(InitialRevision, 199));
	TestFalse(TEXT("Render pose across the pending boundary is rejected"), Timeline.CanLateUpdate(InitialRevision, 200));
	Timeline.Advance(200, XR_REFERENCE_SPACE_TYPE_STAGE, Base);
	const FXRRecenterSnapshot First = Timeline.GetSnapshot();
	const FTransform OldPose(FRotator(20., 10., -5.), FVector(0.2, 0.4, 1.7));
	const FTransform NewPose = OldPose * Base * Change.Inverse() * Base.Inverse();
	TestTrue(TEXT("Base offsets are conjugated in the correct direction"), (NewPose * First.TrackingToStable).Equals(OldPose, 0.00001));
	TestFalse(TEXT("A view captured before recenter cannot late-update afterward"), Timeline.CanLateUpdate(InitialRevision, 200));
	TestFalse(TEXT("An older render snapshot cannot be mixed with the new game pose"), Timeline.CanLateUpdate(First.Revision, 199));
	TestTrue(TEXT("New-frame late update resumes"), Timeline.CanLateUpdate(First.Revision, 200));
	Timeline.Advance(210, XR_REFERENCE_SPACE_TYPE_STAGE, Base);
	TestEqual(TEXT("An event applies once"), Timeline.GetSnapshot().Revision, First.Revision);
	Timeline.Enqueue(230, XR_REFERENCE_SPACE_TYPE_STAGE, Change.Inverse(), true);
	Timeline.Enqueue(220, XR_REFERENCE_SPACE_TYPE_LOCAL, Change, true);
	Timeline.Advance(250, XR_REFERENCE_SPACE_TYPE_STAGE, Base);
	TestTrue(TEXT("Repeated recenter composes and unrelated reference spaces are ignored"), Timeline.GetSnapshot().TrackingToStable.Equals(FTransform::Identity, 0.00001));
	Timeline.Enqueue(260, XR_REFERENCE_SPACE_TYPE_STAGE, FTransform::Identity, false);
	Timeline.Advance(260, XR_REFERENCE_SPACE_TYPE_STAGE, Base);
	TestEqual(TEXT("Missing runtime transform marks a discontinuity"), Timeline.GetSnapshot().Discontinuity, uint64(1));
	const uint64 OldSession = Timeline.GetSnapshot().Session;
	Timeline.Reset(false);
	TestTrue(TEXT("Session teardown invalidates old views"), Timeline.GetSnapshot().Session != OldSession);
	TestFalse(TEXT("Stopped session cannot late-update"), Timeline.CanLateUpdate(Timeline.GetSnapshot().Revision, 300));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVRCapsuleItemTest, "VRShooter.XR.Height.CapsuleItemContact",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FVRCapsuleItemTest::RunTest(const FString& Parameters)
{
	FRoomScaleWorld Scene(true, true);
	auto* Player = Scene.Player;
	const FVector Center = Player->GetActorLocation();
	const FTransform Spawn(FQuat::Identity, Center + FVector(50., 0., 0.), FVector(0.2));
	auto* Item = Scene.World->SpawnActorDeferred<AItemCube>(AItemCube::StaticClass(), Spawn, nullptr, nullptr,
		ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
	auto* Body = CastChecked<UStaticMeshComponent>(Item->GetRootComponent());
	Body->SetStaticMesh(LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube")));
	Body->SetEnableGravity(false);
	Body->SetSimulatePhysics(true);
	Item->FinishSpawning(Spawn);
	if (!Item->HasActorBegunPlay())
		Item->DispatchBeginPlay();
	TGuardValue<uint64> FrameGuard(GFrameCounter, GFrameCounter);
	const auto Step = [&]
	{
		++GFrameCounter;
		Scene.World->Tick(LEVELTICK_All, 1.f / 60.f);
	};
	Body->SetPhysicsLinearVelocity(FVector(-120., 0., 0.));
	for (int32 Frame = 0; Frame < 15; ++Frame)
		Step();
	TestEqual(TEXT("Incoming body leaves the player's horizontal position unchanged"), Player->GetActorLocation().X, Center.X, 0.1);
	TestEqual(TEXT("Incoming body leaves the player's horizontal velocity unchanged"), Player->GetVelocity().X, 0., 0.1);
	Body->SetWorldLocation(Center + FVector(50., 0., 0.), false, nullptr, ETeleportType::TeleportPhysics);
	Body->SetPhysicsLinearVelocity(FVector::ZeroVector);
	for (int32 Frame = 0; Frame < 20; ++Frame)
	{
		Player->TrackingPose.AddToTranslation(FVector(1., 0., 0.));
		Step();
	}
	TestTrue(TEXT("Player motion pushes a free body"), Body->GetComponentLocation().X > Center.X + 55.);
	const FVector BodyVelocity = Body->GetPhysicsLinearVelocity();
	const FVector BodyLocation = Body->GetComponentLocation();
	const FVector CorrectionStart = Player->GetActorLocation();
	Player->TrackingPose.AddToTranslation(FVector::ForwardVector);
	FRoomScaleMovementTestAccess::Prepare(Scene.Movement);
	auto* Prediction = static_cast<FNetworkPredictionData_Client_Character*>(Scene.Movement->GetPredictionData_Client());
	const FSavedMovePtr Saved = Prediction->AllocateNewMove();
	Saved->SetMoveFor(Player, 1.f / 60.f, FVector::ZeroVector, *Prediction);
	for (int32 Replay = 0; Replay < 2; ++Replay)
	{
		Player->SetActorLocation(CorrectionStart, false, nullptr, ETeleportType::TeleportPhysics);
		Saved->PrepMoveFor(Player);
		FRoomScaleMovementTestAccess::Replay(Scene.Movement, 1.f / 60.f);
	}
	TestEqual(TEXT("Replaying contact twice reaches the same capsule position"), Player->GetActorLocation().X, CorrectionStart.X + 1., 0.02);
	TestTrue(TEXT("Movement replay leaves the item's physics state to the solver"),
		Body->GetPhysicsLinearVelocity().Equals(BodyVelocity, 0.01) && Body->GetComponentLocation().Equals(BodyLocation, 0.01));
	Scene.AddBox(Center + FVector(97., 0., 0.), FVector(2., 80., 100.));
	for (int32 Frame = 0; Frame < 80; ++Frame)
	{
		Player->TrackingPose.AddToTranslation(FVector(1., 0., 0.));
		Step();
	}
	TestEqual(TEXT("Only the wall limits travel through the wedged item"), Player->GetActorLocation().X,
		Center.X + 95. - Player->GetCapsuleComponent()->GetScaledCapsuleRadius(), 0.5);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVRCapsulePostureTest, "VRShooter.XR.Height.CapsulePosture",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FVRCapsulePostureTest::RunTest(const FString& Parameters)
{
	FRoomScaleWorld Scene(true, true);
	auto* Player = Scene.Player;
	auto* Capsule = Player->GetCapsuleComponent();
	const float Standing = Capsule->GetScaledCapsuleHalfHeight();
	const double Base = Player->GetActorLocation().Z - Standing;
	const double Origin = Player->GetVROrigin()->GetComponentLocation().Z;
	const double MeshZ = Player->GetMesh()->GetComponentLocation().Z;
	const FVector Scale = Player->GetMesh()->GetRelativeScale3D();
	Player->TrackingPose.AddToTranslation(FVector::DownVector * 30.);
	Scene.Tick();
	TestEqual(TEXT("Default radius in cm"), Capsule->GetUnscaledCapsuleRadius(), 35.f);
	TestEqual(TEXT("Thirty cm of eye travel lowers the center by fifteen"), Capsule->GetScaledCapsuleHalfHeight(), Standing - 15.f, 0.02f);
	TestEqual(TEXT("Capsule base remains grounded"), Player->GetActorLocation().Z - Capsule->GetScaledCapsuleHalfHeight(), Base, 0.02);
	TestEqual(TEXT("Stage origin remains at the floor"), Player->GetVROrigin()->GetComponentLocation().Z, Origin, 0.02);
	TestEqual(TEXT("Mesh pivot remains anchored"), Player->GetMesh()->GetComponentLocation().Z, MeshZ, 0.02);
	TestTrue(TEXT("Body scale remains calibrated"), Player->GetMesh()->GetRelativeScale3D().Equals(Scale));
	AActor* Ceiling = Scene.AddBox(FVector(0., 0., Base + 2. * Standing - 10.), FVector(60., 60., 2.));
	Player->TrackingPose.AddToTranslation(FVector::UpVector * 30.);
	Scene.Tick();
	const float Limited = Capsule->GetScaledCapsuleHalfHeight();
	TestEqual(TEXT("Partial extension reaches the ceiling"), Limited, Standing - 6.f, 0.2f);
	auto* Recenter = CastChecked<UXRRecenterTestComponent>(Player->GetXRRecenterComponent());
	Recenter->bTestHMDPositionTracked = false;
	Ceiling->Destroy();
	Scene.Tick();
	TestEqual(TEXT("Loss freezes actual clearance"), Capsule->GetScaledCapsuleHalfHeight(), Limited);
	Recenter->bTestHMDPositionTracked = true;
	Scene.Tick();
	TestEqual(TEXT("Fresh standing input restores clearance"), Capsule->GetScaledCapsuleHalfHeight(), Standing, 0.02f);
	Player->TrackingPose.SetLocation(FVector::ZeroVector);
	Scene.Tick();
	TestEqual(TEXT("Deep crouch stops at the capsule diameter"), Capsule->GetScaledCapsuleHalfHeight(), Capsule->GetScaledCapsuleRadius());
	Player->TrackingPose.SetLocation(FVector(0., 0., 250.));
	Scene.Tick();
	TestEqual(TEXT("Standing calibration caps extension above eye height"), Capsule->GetScaledCapsuleHalfHeight(), Standing, 0.02f);
	FRoomScaleWorld Custom(true, true, 100.f, 42.f);
	Custom.MoveTracking(FVector::DownVector * 30.);
	TestEqual(TEXT("Explicit radius survives startup calibration and crouch"), Custom.Player->GetCapsuleComponent()->GetUnscaledCapsuleRadius(), 42.f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLegViewClearanceTest, "VRShooter.Movement.RoomScale.LegViewClearance",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FLegViewClearanceTest::RunTest(const FString& Parameters)
{
	TGuardValue<uint64> FrameGuard(GFrameCounter, GFrameCounter);
	for (int32 Hz : {60, 90})
	{
		FRoomScaleWorld Scene(true, true);
		auto* Player = Scene.Player;
		auto* Capsule = Player->GetCapsuleComponent();
		const double StandingEye = Player->TrackingPose.GetLocation().Z;
		const auto Advance = [&](int32 Frames)
		{
			for (int32 Index = 0; Index < Frames; ++Index)
			{
				++GFrameCounter;
				Scene.World->Tick(LEVELTICK_All, 1.f / Hz);
				const FVector Eye = Scene.Camera->GetComponentLocation();
				if (!TestTrue(TEXT("Final socket agrees in XYZ"), Scene.HasCurrentRigPose()
					&& Eye.Equals(Player->GetVRViewPoint().SocketTransform.GetLocation(), 0.02)))
					return false;
			}
			return true;
		};
		if (!Advance(Hz))
			return false;
		const double StandingHalf = Capsule->GetScaledCapsuleHalfHeight();
		const double StandingTop = Capsule->GetComponentLocation().Z + StandingHalf;
		Player->TrackingPose.AddToTranslation(FVector::DownVector * 30.);
		if (!Advance(Hz / 2))
			return false;
		TestEqual(TEXT("Crouching follows the HMD"), Scene.Camera->GetComponentLocation().Z, StandingEye - 30., 0.02);
		AActor* Beam = Scene.AddBox(FVector(0., 0., StandingTop - 10.), FVector(60., 60., 2.));
		Player->TrackingPose.SetLocation(FVector::UpVector * (StandingEye + 20.));
		if (!Advance(Hz / 2))
			return false;
		TestEqual(TEXT("Beam blocks the last 12 cm of capsule growth"), double(Capsule->GetScaledCapsuleHalfHeight()), StandingHalf - 6., 0.2);
		TestEqual(TEXT("Eye follows accepted height even under a beam"), Scene.Camera->GetComponentLocation().Z, StandingEye, 0.02);
		Beam->Destroy();
		if (!Advance(Hz / 2))
			return false;
		TestEqual(TEXT("Removing the beam restores full capsule height"), double(Capsule->GetScaledCapsuleHalfHeight()), StandingHalf, 0.05);
		TestEqual(TEXT("Capsule expansion leaves the eye in place"), Scene.Camera->GetComponentLocation().Z, StandingEye, 0.02);

		// Isolate support from capsule motion at a nonzero world elevation.
		Player->TrackingPose.SetLocation(FVector::UpVector * StandingEye);
		Scene.Movement->SetComponentTickEnabled(false);
		constexpr double Ground = 200.;
		Scene.AddBox(FVector(0., 0., Ground - 10.), FVector(200., 200., 10.));
		for (double Clearance : {0., 3., 8.})
		{
			const double Base = Ground + Capsule->GetScaledCapsuleHalfHeight();
			Player->SetActorLocation(FVector(0., 0., Base + Clearance));
			if (!Advance(Hz))
				return false;
			const double Before = Scene.Camera->GetComponentLocation().Z;
			TestEqual(TEXT("Tracking adds the elevated floor once"), Before, Ground + StandingEye, 0.1);
			auto* Step = BodySupportFixture::AddBox(*Player, FVector(0., 0., Ground + 4.), FVector(100., 100., 4.),
				FRotator::ZeroRotator, ECC_Pawn);
			if (!Advance(Hz))
				return false;
			const double Rise = Scene.Camera->GetComponentLocation().Z - Before;
			AddInfo(FString::Printf(TEXT("%d Hz, former clearance %.0f cm, support rise 8 cm, eye rise %.4f cm"), Hz, Clearance, Rise));
			TestEqual(TEXT("Support raises the eye before capsule travel"), Rise, 8., 0.1);
			Player->SetActorLocation(FVector(0., 0., Base + 8.));
			if (!Advance(Hz))
				return false;
			TestEqual(TEXT("The total eye rise stays at eight cm"), Scene.Camera->GetComponentLocation().Z - Before, 8., 0.1);
			Step->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		}

		Player->SetActorLocation(FVector(0., 0., Ground + StandingHalf));
		if (!Advance(Hz))
			return false;
		for (double Height : {144., 173.9, 174., 174.1, 194.})
		{
			Player->TrackingPose.SetLocation(FVector::UpVector * Height);
			if (!Advance(1))
				return false;
			TestEqual(TEXT("Tracking is limited above the elevated floor on the same frame"),
				Scene.Camera->GetComponentLocation().Z, Ground + FMath::Min(Height, 174.), 0.02);
		}

		auto* Recenter = CastChecked<UXRRecenterTestComponent>(Player->GetXRRecenterComponent());
		FXRRecenterTimeline Timeline;
		Timeline.Reset(true);
		Timeline.Advance(100, XR_REFERENCE_SPACE_TYPE_STAGE, FTransform::Identity);
		Recenter->Snapshot = Timeline.GetSnapshot();
		Player->TrackingPose.SetLocation(FVector::UpVector * 160.);
		if (!Advance(1))
			return false;
		Timeline.Enqueue(200, XR_REFERENCE_SPACE_TYPE_LOCAL, FTransform::Identity, true);
		Timeline.Advance(200, XR_REFERENCE_SPACE_TYPE_STAGE, FTransform::Identity);
		Recenter->Snapshot = Timeline.GetSnapshot();
		if (!Advance(1))
			return false;
		Player->TrackingPose.SetLocation(FVector::UpVector * 194.);
		if (!Advance(1))
			return false;
		TestEqual(TEXT("Accepted recenter replaces the standing limit immediately"),
			Scene.Camera->GetComponentLocation().Z, Ground + 160., 0.02);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLegStepTraversalTest, "VRShooter.Movement.BodyMesh.StepTraversal",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FLegStepTraversalTest::RunTest(const FString& Parameters)
{
	TGuardValue<uint64> FrameGuard(GFrameCounter, GFrameCounter);
	FRoomScaleWorld Scene(true, true);
	auto* FlatClass = LoadClass<AFlatScreenPlayer>(nullptr, TEXT("/Game/Player/BP_FlatScreenPlayer.BP_FlatScreenPlayer_C"));
	if (!TestNotNull(TEXT("Desktop player asset"), FlatClass))
		return false;
	auto* Flat = Scene.World->SpawnActor<AFlatScreenPlayer>(FlatClass, FVector(0., 500., 98.), FRotator::ZeroRotator);
	if (!TestNotNull(TEXT("Desktop player"), Flat))
		return false;
	auto* Controller = Scene.World->SpawnActor<APlayerController>();
	Controller->SetAsLocalPlayerController();
	Controller->Possess(Flat);
	if (!Flat->HasActorBegunPlay())
		Flat->DispatchBeginPlay();
	auto* XR = CastChecked<UXRRecenterTestComponent>(Scene.Player->GetXRRecenterComponent());
	FXRRecenterTimeline Timeline;
	Timeline.Reset(true);
	int64 Time = 100;
	const auto Recenter = [&]
	{
		Timeline.Advance(Time, XR_REFERENCE_SPACE_TYPE_STAGE, FTransform::Identity);
		XR->Snapshot = Timeline.GetSnapshot();
		XR->TickComponent(1.f / 90.f, LEVELTICK_All, &XR->PrimaryComponentTick);
	};
	Recenter();
	const auto Traverse = [&](ACharacter& Pawn, double Y)
	{
		auto* Movement = Pawn.GetCharacterMovement();
		for (double Height : {40., 50.})
		{
			auto* Step = Scene.AddBox(FVector(300., Y, Height / 2.), FVector(200., 100., Height / 2.));
			Movement->StopMovementImmediately();
			Pawn.SetActorLocation(FVector(0., Y, Pawn.GetCapsuleComponent()->GetScaledCapsuleHalfHeight() + 2.),
				false, nullptr, ETeleportType::TeleportPhysics);
			Movement->SetMovementMode(MOVE_Walking);
			for (int32 Frame = 0; Frame < 90; ++Frame)
			{
				Pawn.AddMovementInput(FVector::ForwardVector);
				++GFrameCounter;
				Scene.World->Tick(LEVELTICK_All, 1.f / 90.f);
			}
			const double FootZ = Pawn.GetActorLocation().Z - Pawn.GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
			AddInfo(FString::Printf(TEXT("Step %.0f cm, %s, final X %.2f and base %.2f"), Height, *Pawn.GetName(), Pawn.GetActorLocation().X, FootZ));
			TestEqual(TEXT("Step height is a shared world distance"), Movement->MaxStepHeight, 45.f);
			TestTrue(TEXT("40 cm passes and 50 cm blocks"), Height == 40.
				? Pawn.GetActorLocation().X > 120. && FootZ >= Height
				: Pawn.GetActorLocation().X < 100. && FootZ < 5.);
			Step->Destroy();
		}
	};
	Traverse(*Flat, 500.);
	Traverse(*Scene.Player, 0.);
	for (float Scale : {0.75f, 1.f, 1.5f, 0.75f})
	{
		Scene.Player->TrackingPose.SetLocation(FVector::UpVector * (Scene.Movement->GetAuthoredStandingViewHeight() * Scale));
		Time += 100;
		Timeline.Enqueue(Time, XR_REFERENCE_SPACE_TYPE_LOCAL, FTransform::Identity, true);
		Recenter();
		TestEqual(TEXT("Requested standing scale accepted"), Scene.Player->GetScaleRatio(), Scale, 0.001f);
		Traverse(*Scene.Player, 0.);
	}
	return true;
}

namespace
{
struct FSlopeStrideProbe
{
	ULocomotionAnimation* Anim = nullptr;
	ULocomotionComponent* Locomotion = nullptr;
	const FObjectProperty* Property = nullptr;
	const FFloatProperty* Gait = FindFProperty<FFloatProperty>(ULocomotionAnimation::StaticClass(), TEXT("Walkrun"));
	const FFloatProperty* Rate = FindFProperty<FFloatProperty>(ULocomotionAnimation::StaticClass(), TEXT("PlayRate"));
	UCurveFloat* Active = nullptr;
	UBlendSpace* ForwardSpace = nullptr;

	bool ConfigureStrideFilter(bool bDisable)
	{
		Anim->GetOwningComponent()->HandleExistingParallelEvaluationTask(true, true);
		// The graph reads its Blend Spaces from the animation instance on every update.
		for (TFieldIterator<FObjectProperty> Field(ULocomotionAnimation::StaticClass()); Field; ++Field)
		{
			if (!Field->PropertyClass->IsChildOf(UBlendSpace::StaticClass()))
				continue;
			auto* Space = Cast<UBlendSpace>(Field->GetObjectPropertyValue_InContainer(Anim));
			if (!Space || Space->GetBlendParameter(0).DisplayName != TEXT("Stride"))
				continue;
			const float Time = bDisable ? 0.f : Field->GetName().EndsWith(TEXT("Standing")) ? 0.58f : 0.5f;
			if (bDisable || Space->InterpolationParam[0].InterpolationTime != Time)
			{
				const auto* Source = Space;
				Space = DuplicateObject<UBlendSpace>(Space, GetTransientPackage());
				if (!Space)
					return false;
				// PostLoad clears marker selection on transient objects. The archived filtered
				// panel ran on saved assets, while its unfiltered peer used markerless copies.
				if (!bDisable)
				{
					const auto* Markers = FindFProperty<FIntProperty>(UBlendSpace::StaticClass(), TEXT("SampleIndexWithMarkers"));
					if (!Markers)
						return false;
					Markers->CopyCompleteValue_InContainer(Space, Source);
				}
				Space->InterpolationParam[0].InterpolationTime = Time;
				Field->SetObjectPropertyValue_InContainer(Anim, Space);
			}
			if (Field->GetFName() == TEXT("BSForwardStanding"))
				ForwardSpace = Space;
		}
		return ForwardSpace != nullptr;
	}

	bool Configure(ACharacter& Player, int32 Variant, int32 Shorten)
	{
		Anim = Cast<ULocomotionAnimation>(Player.GetMesh()->GetAnimInstance());
		Locomotion = Player.FindComponentByClass<ULocomotionComponent>();
		Property = FindFProperty<FObjectProperty>(ULocomotionAnimation::StaticClass(), TEXT("SlopeStrideCurve"));
		const auto* HalfLife = FindFProperty<FFloatProperty>(ULocomotionAnimation::StaticClass(), TEXT("StrideHalfLife"));
		Active = LoadObject<UCurveFloat>(nullptr, TEXT("/Game/PlayerAnimation/Curves/C_StrideScaleBySlope.C_StrideScaleBySlope"));
		if (!Anim
			|| !Locomotion
			|| !Rate
			|| !Gait
			|| !Property
			|| !HalfLife
			|| !Active
			|| Property->GetObjectPropertyValue_InContainer(Anim) != Active
			|| !FMath::IsNearlyEqual(HalfLife->GetPropertyValue_InContainer(Anim), 0.06f))
			return false;

		// Keep archived curves independent of gameplay, including the original A.
		constexpr float Factors[][4] = {
			{1.f, 0.95f, 0.80f, 0.70f}, {1.f, 0.90f, 0.80f, 0.70f},
			{1.f, 0.90f, 0.75f, 0.65f}, {1.f, 0.95f, 0.75f, 0.65f}};
		{
			Active = NewObject<UCurveFloat>(Anim, NAME_None, RF_Transient);
			for (int32 Key = 0; Key < 4; ++Key)
			{
				const auto Handle = Active->FloatCurve.AddKey(15.f * Key, Factors[Variant][Key]);
				Active->FloatCurve.SetKeyInterpMode(Handle, RCIM_Linear);
			}
			Property->SetObjectPropertyValue_InContainer(Anim, Active);
		}
		const auto& Keys = Active->FloatCurve.GetConstRefOfKeys();
		if (Keys.Num() != 4)
			return false;
		for (int32 Key = 0; Key < 4; ++Key)
			if (!FMath::IsNearlyEqual(Keys[Key].Time, 15.f * Key)
				|| !FMath::IsNearlyEqual(Keys[Key].Value, Factors[Variant][Key])
				|| (Key < 3 && Keys[Key].InterpMode != RCIM_Linear))
				return false;
		if (Shorten)
		{
			// Scale the saved keys from zero correction on level ground to Shorten percent at 45 degrees.
			auto* Curve = NewObject<UCurveFloat>(Anim, NAME_None, RF_Transient);
			for (int32 Key = 0; Key < Keys.Num(); ++Key)
			{
				const float Value = Keys[Key].Value * (1.f - Shorten * Key / 300.f);
				const auto Handle = Curve->FloatCurve.AddKey(Keys[Key].Time, Value);
				Curve->FloatCurve.SetKeyInterpMode(Handle, RCIM_Linear);
			}
			Property->SetObjectPropertyValue_InContainer(Anim, Curve);
			Active = Curve;
		}
		return true;
	}

	bool Sample(const UPlayerMovementComponent& Movement, const UBoxComponent* Ramp, int32 Angle, int32 Hz, FString& Values) const
	{
		const auto& Floor = Movement.CurrentFloor;
		const FHitResult& Hit = Floor.HitResult;
		const auto Grade = Locomotion->GetTravelSlope().Degrees;
		const FVector Normal = Hit.ImpactNormal;
		const double Pitch = FMath::RadiansToDegrees(FMath::Atan2(-Normal.X, Normal.Z));
		if (!Movement.IsMovingOnGround()
			|| !Floor.IsWalkableFloor()
			|| (Ramp && Hit.GetComponent() != Ramp)
			|| !FMath::IsNearlyEqual(Pitch, double(Angle), 0.02)
			|| !Grade.IsSet()
			|| !FMath::IsNearlyEqual(*Grade, float(FMath::Abs(Angle)), 0.02f)
			|| Property->GetObjectPropertyValue_InContainer(Anim) != Active)
			return false;

		const double FloorZ = Hit.ImpactPoint.Z + (Normal.X / Normal.Z) * (Hit.ImpactPoint.X - Movement.GetOwner()->GetActorLocation().X);
		Values = FString::Printf(TEXT(",%d,%.6f,%.6f,%.6f,%.8f,%.8f,%.8f,%.6f"), Hz, Pitch, *Grade,
			FloorZ, Active->GetFloatValue(*Grade), Anim->GetStride(), Rate->GetPropertyValue_InContainer(Anim),
			Gait->GetPropertyValue_InContainer(Anim));
		return true;
	}
};

enum class ESupportCourse { Transfer, Stride, SlopeIK, Anchored, Weighted };

// The archived slope marks describe the original stride. Measure a separate cycle for the shorter pose.
struct FSlopeMarkProbe
{
	struct FSample
	{
		double Phase;
		double Lift[2];
	};
	TArray<FSample> Samples;

	static double MedianPhase(TArray<double>& Events)
	{
		const double First = Events[0];
		for (double& Event : Events)
			Event = First + FMath::Fmod(Event - First + 1.5, 1.) - 0.5;
		Events.Sort();
		const int32 N = Events.Num();
		return FMath::Fmod(1. + (Events[(N - 1) / 2] + Events[N / 2]) * 0.5, 1.);
	}

	bool Freeze(double Band, FStepMarks& Marks) const
	{
		if (Samples.IsEmpty())
			return false;
		const auto PhaseAt = [this](int32 I, double Alpha)
		{
			const double Start = Samples[I - 1].Phase;
			const double Delta = FMath::Fmod(1. + Samples[I].Phase - Start, 1.);
			return FMath::Fmod(Start + Alpha * Delta, 1.);
		};
		for (int32 Side = 0; Side < 2; ++Side)
		{
			// Start cycles at peak swing so a stance can extend across phase zero.
			int32 Peak = 0;
			for (int32 I = 1; I < Samples.Num(); ++I)
				if (Samples[I].Lift[Side] > Samples[Peak].Lift[Side])
					Peak = I;

			TArray<double> Landings, Releases;
			int32 Boundary = INDEX_NONE;
			for (int32 I = 1; I < Samples.Num(); ++I)
			{
				if (!FAnchoredSlopeTrial::Crossed(Samples[I - 1].Phase, Samples[I].Phase, Samples[Peak].Phase))
					continue;
				const int32 Start = Boundary;
				Boundary = I;
				if (Start == INDEX_NONE)
					continue;

				int32 Land, Rise;
				const auto Height = [&](int32 J) { return Samples[J].Lift[Side]; };
				if (!FStepMarks::MainContact(Start, I, Height, [&](int32 J) { return Height(J) <= Band; }, Land, Rise))
					continue;
				const double Previous = Samples[Land - 1].Lift[Side];
				const double Current = Samples[Land].Lift[Side];
				Landings.Add(PhaseAt(Land, (Previous - Band) / (Previous - Current)));
				Releases.Add(PhaseAt(Rise, 0.5));
			}
			if (Releases.Num() < 2)
				return false;
			Marks.Land[Side] = MedianPhase(Landings);
			Marks.Lift[Side] = MedianPhase(Releases);
			if (Marks.Land[Side] == Marks.Lift[Side])
				return false;
		}
		return true;
	}
};

struct FSlopeIKProbe
{
	enum : int32 { BypassFeet = 1, BypassPelvis = 2, BypassSplit = 4 };
	bool bWarmupSplit = false;

	static bool ExceedsSavedSplit(const ULegsIKComponent& IK, float Percent)
	{
		const auto& Left = IK.GetLastSweep(true);
		const auto& Right = IK.GetLastSweep(false);
		return Left.Bottom.IsSet() && Right.Bottom.IsSet()
			&& ULegsIKComponent::ExceedsHeightLimit(*Left.Bottom, *Right.Bottom, Left.ShorterLeg, Percent);
	}

	bool Sample(const ULegsIKComponent& IK, const ULegsIKComponent& Saved, int32 Mask, double Delta, FString& Values,
		int32 FootRate) const
	{
		const auto& Left = IK.GetLastSweep(true);
		const bool bApplied = IK.SlopeTrial && IK.SlopeTrial->bApplied;
		const bool bSplit = ExceedsSavedSplit(IK, Saved.MaximumFootHeightDifferencePercent);
		const double Feet = (Mask & BypassFeet) ? 1. : FMath::Min(1., Delta * (FootRate ? FootRate : Saved.FeetInterpolationSpeed));
		const double Pelvis = (Mask & BypassPelvis) ? 1. : FMath::Min(1., Delta * Saved.PelvisInterpolationSpeed);
		if (Left.ShorterLeg <= 0.
			|| !FMath::IsNearlyEqual(Left.FootAlpha, Feet, 1.e-6)
			|| !FMath::IsNearlyEqual(Left.BodyAlpha, Pelvis, 1.e-6)
			|| Left.bTerrainSuspended != (bSplit && !(Mask & BypassSplit) && !bApplied))
			return false;
		for (bool bLeft : {true, false})
		{
			const auto& Leg = IK.GetLastSweep(bLeft);
			const bool bSupport = bApplied ? IK.SlopeTrial->Feet[bLeft ? 0 : 1].Anchor.IsSet()
				: Leg.bAnimatedContact && Leg.Bottom.IsSet() && !Left.bTerrainSuspended;
			if (Leg.SupportAnkle.IsSet() != bSupport
				|| ((Mask & BypassFeet) && !FMath::IsNearlyEqual(Leg.RequestedZ, Leg.SmoothedZ, 1.e-6)))
				return false;
		}
		Values += FString::Printf(TEXT(",%.9f,%.9f,%.9f,%d,%d,%d,%.6f,%.6f,%.6f,%.6f"),
			Left.FootAlpha, Left.BodyAlpha, Left.ShorterLeg * Saved.MaximumFootHeightDifferencePercent / 100.,
			int32(bSplit), int32(Left.bTerrainSuspended), int32(bWarmupSplit), Left.RequestedBodyZ,
			IK.GetLastBodySupportZ(), Left.RequestedViewZ, IK.GetLastViewSupportZ());
		return true;
	}
};

static FString FootprintSample(const FAnchoredSlopeTrial& Trial, const ULegsIKComponent& IK,
	int32 Side, const FTransform& Ankle, const FVector& Ball)
{
	const auto& Foot = IK.GetLastSweep(Side == 0);
	const auto& Hit = Foot.Hit;
	const FVector Center = Hit.bBlockingHit ? Hit.Location : Foot.End;
	const FVector Extent = Foot.SweepCount ? Foot.Extent : IK.GetTraceExtent();
	const FQuat Q = Foot.SweepCount ? Foot.Rotation : Trial.Feet[Side].Rotation;
	const double Offset = IK.GetTraceOffset() * (Side ? 1. : -1.);
	const FQuat FinalQ = Ankle.GetRotation();
	FVector Final = Ankle.GetLocation() + FinalQ.GetAxisY() * Offset;
	// Use the same bottom datum as the ankle sweep, with the solved ball at the lowest Z.
	Final.Z = Ball.Z + (FinalQ.UnrotateVector(FVector::UpVector).GetAbs() | Extent);
	FString Values;
	if (!Trial.Terrain)
	{
		const int32 State = Foot.Bottom.IsSet() ? 0 : !Hit.bBlockingHit ? 1 : Hit.bStartPenetrating ? 2 : 4;
		Values = FString::Printf(TEXT(",%d,%.9f,%d,-1,%.9f"), State, Hit.ImpactNormal.Z,
			Hit.GetComponent() == Trial.Surface ? 0 : -1, Foot.Bottom.Get(0.));
	}
	return Values + FString::Printf(TEXT(",%d,%d,%d,%.9f,%.9f,%.9f,%.12f,%.12f,%.12f,%.12f,%.9f,%.9f,%.9f,")
		TEXT("%.9f,%.9f,%.9f,%.12f,%.12f,%.12f,%.12f,%.9f,%.9f,%.9f,%.12f,%.12f,%.12f,%.9f"),
		int32(Trial.TraceMode), Foot.SweepCount, Trial.RayCount[Side], Center.X, Center.Y, Center.Z,
		Q.X, Q.Y, Q.Z, Q.W, Extent.X, Extent.Y, Extent.Z, Final.X, Final.Y, Final.Z, FinalQ.X, FinalQ.Y, FinalQ.Z, FinalQ.W,
		Hit.ImpactPoint.X, Hit.ImpactPoint.Y, Hit.ImpactPoint.Z, Hit.ImpactNormal.X, Hit.ImpactNormal.Y, Hit.ImpactNormal.Z, Offset);
}

static double SupportAngle(const ULegsIKComponent& IK, const FVector& Velocity)
{
	// At a seam the box can still touch the preceding face. Extending its plane
	// under the whole sole can reverse the apparent grade as the feet cross.
	const auto& Left = IK.GetLastSweep(true);
	const auto& Right = IK.GetLastSweep(false);
	if (!Left.Bottom.IsSet() || !Right.Bottom.IsSet())
		return 0.;
	return FootSupport::TravelAngle(Left.Hit.ImpactPoint, Right.Hit.ImpactPoint, Velocity);
}

static double SupportKneeBend(FVector Hip, FVector Knee, FVector Ankle)
{
	return FMath::RadiansToDegrees(FMath::Acos((Knee - Hip).GetSafeNormal() | (Ankle - Knee).GetSafeNormal()));
}

static bool RunFootPivots(FAutomationTestBase& Test, const FString& Folder)
{
	const bool bCompareLock = FParse::Param(FCommandLine::Get(), TEXT("CompareFootLock"));
	FPivotFootTrial::FSettings Settings;
	const float Delta = BodyTestDeltaSeconds();
	const int32 Hz = FMath::RoundToInt(1.f / Delta);
	auto* FlatClass = LoadClass<AFlatScreenPlayer>(nullptr, TEXT("/Game/Player/BP_FlatScreenPlayer.BP_FlatScreenPlayer_C"));
	if (!Test.TestTrue(TEXT("Pivot setup"), FlatClass && (Hz == 90 || Hz == 60) && Settings.Load(Folder / TEXT("settings.csv"))))
		return false;
	TGuardValue<uint64> FrameGuard(GFrameCounter, GFrameCounter);
	TArray<FString> Rows;
	Rows.Add(TEXT("mode,hz,scenario,take,panel,frame,side,command,input,vx,x,base,phase,direct,valid,applied,scale,alpha,pelx,pelz,")
		TEXT("hit,hold,land,rise,weight,lift,cx,cy,cz,aimx,aimy,aimz,desiredz,previousz,offx,offy,hipx,hipz,kneex,kneez,")
		TEXT("anklex,anklez,ballx,bally,ballz,post,pre,reach"));
	struct FCase { const TCHAR* Name; int32 Before, After, Takes; };
	const FCase Cases[] = {{TEXT("run"), 300, -300, 4}, {TEXT("walk"), 150, -150, 1},
		{TEXT("stop"), 300, 0, 1}, {TEXT("walkrun"), 150, 300, 1}, {TEXT("runwalk"), 300, 150, 1}};
	for (const auto& Scenario : Cases)
	for (bool bVR : {true, false})
	for (int32 Take = 0; Take < Scenario.Takes; ++Take)
	for (int32 Panel : {0, 1})
	{
		FRoomScaleWorld Scene(bVR, bVR);
		ACharacter* Player = Scene.Player;
		if (!bVR)
		{
			Player = Scene.World->SpawnActor<AFlatScreenPlayer>(FlatClass, FVector(0., 600., 98.), FRotator::ZeroRotator);
			if (!Test.TestNotNull(TEXT("Pivot Flat pawn"), Player))
				return false;
			auto* Controller = Scene.World->SpawnActor<APlayerController>();
			Controller->SetAsLocalPlayerController();
			Controller->Possess(Player);
			if (!Player->HasActorBegunPlay())
				Player->DispatchBeginPlay();
		}
		auto* Movement = CastChecked<UPlayerMovementComponent>(Player->GetCharacterMovement());
		if (!bVR && FMath::Max(Scenario.Before, Scenario.After) > Movement->MaxWalkSpeed)
			Movement->UpdateSprintInput(FVector2D(0., 1.), FVector2D(0., 1.), true);
		auto* IK = Player->FindComponentByClass<ULegsIKComponent>();
		auto* Mesh = Player->GetMesh();
		FSlopeStrideProbe Probe;
		FPivotFootTrial Pivot;
		auto& Trial = Pivot.Trial;
		if (!Test.TestTrue(TEXT("Probe live gait"), IK && Probe.Configure(*Player, 0, Settings.Shorten)
			&& Probe.ConfigureStrideFilter(true) && Pivot.Balance.Bind(*Probe.Anim)))
			return false;
		Trial.Surface = Scene.Ground;
		Trial.Mode = FAnchoredSlopeTrial::ESolve::Weighted;
		Trial.TraceMode = FAnchoredSlopeTrial::ETrace::BoxMax;
		Trial.bSmoothTransfer = Trial.bDirectXY = Trial.bFilterZ = true;
		Trial.bFollowPose = bCompareLock && Panel == 1;
		Trial.FilterRate = Settings.Rate;
		Trial.PrepareContacts = [&](const FIKParams& Params, double Phase, bool bReset)
		{
			Pivot.Locate(Params, Phase, bReset, Settings, IK->AnimatedSoleContactTolerance * Mesh->GetComponentScale().Z,
				Hz, Panel == 1 && !bCompareLock);
		};
		Trial.ReadBalance = [&](double) { return Pivot.Balance.Direct; };
		TGuardValue<FAnchoredSlopeTrial*> Guard(IK->SlopeTrial, &Trial);
		TGuardValue<float> Rate(IK->FeetInterpolationSpeed, Settings.Rate);
		FXRRecenterTimeline Timeline;
		Timeline.Reset(true);
		Timeline.Advance(100, XR_REFERENCE_SPACE_TYPE_STAGE, FTransform::Identity);
		CastChecked<UXRRecenterTestComponent>(Scene.Player->GetXRRecenterComponent())->Snapshot = Timeline.GetSnapshot();
		for (int32 Frame = -2 * Hz - Take * Hz / 5; Frame < 3 * Hz; ++Frame)
		{
			Trial.Frame = Frame;
			const int32 Input = Frame < Hz ? Scenario.Before : Scenario.After;
			if (Frame >= -4 * Hz / 3 - Take * Hz / 5)
				Player->AddMovementInput(FVector::ForwardVector * (Input / Movement->GetMaxSpeed()));
			const int32 Solves = IK->GetLegSolveCount();
			++GFrameCounter;
			Scene.World->Tick(LEVELTICK_All, Delta);
			if (Frame >= 0 && (IK->GetLegSolveCount() != Solves + 1 || !Movement->IsMovingOnGround()
				|| !Pivot.Balance.Error.IsEmpty() || (Trial.Phase >= 0. && !Trial.bApplied)))
			{
				Test.AddError(FString::Printf(TEXT("Pivot %s VR=%d take=%d frame=%d phase=%g active=%d %s"),
					Scenario.Name, int32(bVR), Take, Frame, Trial.Phase, int32(Trial.bApplied), *Pivot.Balance.Error));
				return false;
			}
			const FVector Pelvis = Mesh->GetSocketLocation(TEXT("pelvis"));
			for (int32 Side = 0; Side < 2; ++Side)
			{
				const FVector Ball = Mesh->GetSocketLocation(Side ? TEXT("ball_r") : TEXT("ball_l"));
				auto& Foot = Trial.Feet[Side];
				Foot.LastBall = Ball;
				if (Frame < 0)
					continue;
				const auto& Sample = IK->GetLastSweep(Side == 0);
				if (Sample.SweepCount != 1 || !Sample.Bottom.IsSet())
				{
					Test.AddError(TEXT("Expected one valid pivot box per leg"));
					return false;
				}
				const FVector Hip = Mesh->GetSocketLocation(Side ? TEXT("thigh_r") : TEXT("thigh_l"));
				const FVector Knee = Mesh->GetSocketLocation(Side ? TEXT("calf_r") : TEXT("calf_l"));
				const FVector Ankle = Mesh->GetSocketLocation(Side ? TEXT("foot_r") : TEXT("foot_l"));
				const double Reach = FVector::Dist(Hip, Ankle) / (FVector::Dist(Hip, Knee) + FVector::Dist(Knee, Ankle));
				const FVector Offset = Pivot.Contact[Side].Offset;
				Rows.Add(FString::Printf(TEXT("%s,%d,%s,%d,%d,%d,%d,%d,%d,%.9f,%.9f,%.9f,%.9f,%.9f,%d,%d,%.9f,%.9f,%.9f,%.9f,")
					TEXT("%d,%d,%d,%d,%.9f,%.9f,%.9f,%.9f,%.9f,%.9f,%.9f,%.9f,%.9f,%.9f,%.9f,%.9f,")
					TEXT("%.9f,%.9f,%.9f,%.9f,%.9f,%.9f,%.9f,%.9f,%.9f,%.9f,%.9f,%.9f"),
					bVR ? TEXT("VR") : TEXT("Flat"), Hz, Scenario.Name, Take, Panel, Frame, Side, Hz, Input,
					Player->GetVelocity().X, Player->GetActorLocation().X, Trial.BaseZ, Trial.Phase, Pivot.Balance.Direct,
					int32(Pivot.Balance.bValidCurve), int32(Trial.bApplied), Mesh->GetComponentScale().Z, Sample.FootAlpha, Pelvis.X, Pelvis.Z,
					int32(Sample.Bottom.IsSet()), int32(Foot.bStance), int32(Foot.bLand), int32(Foot.bLift),
					Foot.Weight, Sample.Lift, Foot.Ball.X, Foot.Ball.Y, Foot.Ball.Z, Foot.ControlBall.X, Foot.ControlBall.Y,
					Foot.ControlBall.Z, Foot.DesiredZ, Foot.PreviousZ, Offset.X, Offset.Y, Hip.X, Hip.Z, Knee.X, Knee.Z, Ankle.X, Ankle.Z,
					Ball.X, Ball.Y, Ball.Z, SupportKneeBend(Hip, Knee, Ankle),
					SupportKneeBend(Sample.AnimatedHip, Sample.AnimatedKnee, Sample.AnimatedAnkle), Reach));
			}
		}
	}
	return Test.TestTrue(TEXT("Saved pivot rows"), FFileHelper::SaveStringArrayToFile(Rows, *(Folder / TEXT("pivot.csv")),
		FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM));
}

bool RunSupportCourses(FAutomationTestBase& Test, ESupportCourse Mode, FFullFootCapture* Full = nullptr)
{
	const bool bCompareSlopes = Mode != ESupportCourse::Transfer;
	const bool bDynamic = Full && Full->bDynamic;
	const bool bFinalZ = Full && Full->ComparesFinalZ();
	const bool bLead = Full && Full->ComparesLead();
	const bool bRecordStride = Full && Full->RecordsStride();
	const bool bWeighted = Mode == ESupportCourse::Weighted;
	const bool bAnchored = Mode == ESupportCourse::Anchored || bWeighted;
	const bool bCompareIK = Mode == ESupportCourse::SlopeIK || bAnchored;
	TGuardValue<uint64> FrameGuard(GFrameCounter, GFrameCounter);
	const float PlaybackDelta = BodyTestDeltaSeconds();
	const auto* VRClass = LoadClass<AVRPlayer>(nullptr, TEXT("/Game/Player/BP_VRPlayer.BP_VRPlayer_C"));
	auto* FlatClass = LoadClass<AFlatScreenPlayer>(nullptr, TEXT("/Game/Player/BP_FlatScreenPlayer.BP_FlatScreenPlayer_C"));
	if (!Test.TestTrue(TEXT("Saved player classes"), VRClass && FlatClass))
		return false;

	FString TracePath;
	const TCHAR* SlopeOption = bAnchored ? TEXT("AnchorTrace=") : bCompareIK ? TEXT("SlopeIKTrace=") : TEXT("SlopeStrideTrace=");
	const TCHAR* TraceOption = bWeighted ? TEXT("WeightedPelvisTrace=") : bCompareSlopes ? SlopeOption : TEXT("TransferTrace=");
	FParse::Value(FCommandLine::Get(), TraceOption, TracePath);
	FString MarkPath;
	TMap<FString, FStepMarks> Marks;
	if (Full)
	{
		TracePath = Full->Destination + TEXT(".csv");
		MarkPath = FPaths::ProjectDir() / TEXT("Out/AnchoredSlopeIK/marks.csv");
	}
	const bool bPaired = Full || (bAnchored && FParse::Value(FCommandLine::Get(), TEXT("AnchorMarks="), MarkPath));
	if (bWeighted && !Test.TestTrue(TEXT("Weighted capture requires AnchorMarks and a fresh trace path"),
		bPaired && !TracePath.IsEmpty() && !IFileManager::Get().FileExists(*TracePath)))
		return false;
	if (bPaired && !Test.TestTrue(TEXT("Independent phase annotations"), FStepMarks::Read(MarkPath, Marks)))
		return false;
	TArray<FString> Rows;
	Rows.Add(TEXT("trial,frame,side,cmps,scale,phase,x,load,planted,hit,lift,request,smooth,limit,pre,post,reach,")
		TEXT("pelx,pelz,hipx,hipz,kneex,kneez,footx,footz,ballx,bally,ballz,viewz,eyeerror"));
	if (bCompareSlopes)
		Rows[0] += TEXT(",hz,pitch,grade,floorz,factor,stride,rate,run");
	if (bCompareIK)
		Rows[0] += TEXT(",feetalpha,bodyalpha,cutoff,split,suspended,warmup,bodyrequest,body,viewrequest,viewsupport,contact,bottom,ax,ay,az");
	if (bAnchored)
		Rows[0] += FAnchoredSlopeTrial::Columns();
	if (bWeighted)
		Rows[0] += TEXT(",balance,weight,strideoffset,prevground,ground,free,offset,hasrange,controlshift,appliedtorso,aimx,aimy,aimz");
	if (Full)
	{
		Rows[0] += TEXT(",used,direct,rebuilt,notifies,validcurve");
		if (bDynamic)
			Rows[0] += Full->Terrain.Columns();
		if (Full->ComparesBoxes())
		{
			if (!bDynamic)
				Rows[0] += TEXT(",sweepstate,sweepnz,sweepid,edgeid,surfacez");
			Rows[0] += TEXT(",boxmode,sweeps,rays,boxx,boxy,boxz,boxqx,boxqy,boxqz,boxqw,ex,ey,ez,")
				TEXT("finalx,finaly,finalz,finalqx,finalqy,finalqz,finalqw,impactx,impacty,impactz,nx,ny,nz,traceoffset");
			if (Full->ComparesTransfer())
				Rows[0] += TEXT(",pelvisadjust,releasez,pelvisrequest,releasebase");
			if (bFinalZ)
				Rows[0] += TEXT(",desiredz,previousz,filterz");
			if (bLead)
				Rows[0] += TEXT(",leadangle,leadoffset");
			if (bRecordStride)
				Rows[0] += TEXT(",blendstride");
		}
	}
	TUniquePtr<FArchive> SlopeTrace;
	if (bCompareSlopes && !TracePath.IsEmpty())
	{
		SlopeTrace.Reset(IFileManager::Get().CreateFileWriter(*TracePath, bWeighted ? FILEWRITE_NoReplaceExisting : FILEWRITE_None));
		if (!Test.TestNotNull(TEXT("Slope trace is writable"), SlopeTrace.Get()))
			return false;
	}
	struct FCourse
	{
		int32 Speed;
		int32 Angle = 0;
		int32 Step = 0;
		int32 Height = 174;
		int32 Variant = 0;
		int32 Bypass = 0;
		FAnchoredSlopeTrial::ESolve Solve = FAnchoredSlopeTrial::ESolve::Saved;
		int32 Read = 0;
		int32 Shorten = 0;
		bool bNoStrideFilter = false;
	};
	TArray<FCourse> Courses;
	FStepMarks ShortMarks;
	if (Full)
	{
		// Freeze contacts again only when a panel changes the stride.
		for (int32 Read = bDynamic && !bFinalZ ? -1 : 0; Read < 29; ++Read)
		{
			if (Read >= 0 && !(Full->Mask & (1 << Read)))
				continue;
			const int32 Shorten = bLead && !bRecordStride && Read != 24 ? Full->Baseline
				: bFinalZ || Read == 12 || Read == 15 ? Full->Shorten : 0;
			const bool bDisable = Read == 26 || Full->ComparesFootLock();
			const bool bNeedsMarks = Full->Mask == FFullFootCapture::ClipStrideAB || Courses.IsEmpty() || Courses.Last().Shorten != Shorten;
			if (Shorten && (bDynamic || Full->Angle) && bNeedsMarks)
				Courses.Add({Full->Speed, Full->Angle, 0, 174, 0, 0, FAnchoredSlopeTrial::ESolve::Saved, -2, Shorten, bDisable});
			Courses.Add({Full->Speed, Full->Angle, 0, 174, 0, 0, FAnchoredSlopeTrial::ESolve::Weighted, Read, Shorten, bDisable});
		}
	}
	else if (bCompareSlopes)
	{
		// The full matrix is opt-in. Only the IK comparison changes the player profile.
		const int32 Variants = bWeighted ? 3 : bPaired ? 2 : bAnchored ? 1 : bCompareIK ? 8 : 4;
		for (int32 Speed : {150, 300})
		for (int32 Angle : {0, 15, -15, 25, -25, 30, -30, 35, -35})
		for (int32 Index = 0; Index < Variants; ++Index)
			if ((!TracePath.IsEmpty() && !(Mode == ESupportCourse::Anchored && FParse::Param(FCommandLine::Get(), TEXT("AnchorSmoke"))))
				|| (bCompareIK ? Speed == 300 && Angle == 35 : Speed == 150 && Angle == 25))
				Courses.Add({Speed, Angle, 0, 174, bCompareIK ? 0 : Index, Mode == ESupportCourse::SlopeIK ? Index : 0,
					bPaired ? static_cast<FAnchoredSlopeTrial::ESolve>(Index) : FAnchoredSlopeTrial::ESolve::Saved});
	}
	else
		Courses = {{120}, {150}, {155}, {156}, {180}, {300}, {300, 0, 0, 165},
			{150, 15}, {150, 25}, {150, 30}, {150, -30}, {150, 0, 20}, {150, 0, 40}};
	for (bool bVR : {true, false})
	for (const FCourse& Course : Courses)
	{
		if ((Full && bVR != Full->bVR) || (!bVR && Course.Height != 174))
			continue;

		FString Label = FString::Printf(TEXT("%s_%d_%d_%d_%d"), bVR ? TEXT("VR") : TEXT("Flat"),
			bVR ? Course.Height : 0, Course.Speed, Course.Angle, Course.Step);
		FAnchoredSlopeTrial Trial;
		Trial.Mode = Course.Solve;
		if (Course.Read >= 10)
		{
			const int32 Panel = (Course.Read - 10) % 3;
			Trial.TraceMode = FAnchoredSlopeTrial::ETrace::BoxMax;
			Trial.bSmoothTransfer = bFinalZ || Panel != 0;
			Trial.bDirectXY = bLead || (bFinalZ && Panel != 0);
			Trial.bFollowPose = Course.Read == 28;
			Trial.bFilterZ = bLead || (bFinalZ && Panel == 2);
		}
		else if (Course.Read >= 4)
			Trial.TraceMode = static_cast<FAnchoredSlopeTrial::ETrace>((Course.Read - 4) % 3);
		const bool bMeasureMarks = !bDynamic && Course.Read < 0;
		// Match the independent 270 Hz source of Out/AnchoredSlopeIK/marks.csv.
		const float Delta = bMeasureMarks ? 1.f / 270.f : PlaybackDelta;
		const int32 Hz = FMath::RoundToInt(1.f / Delta);
		if (!bDynamic && !bMeasureMarks)
			Trial.Marks = Course.Shorten && Course.Angle ? &ShortMarks : Marks.Find(Label);
		if (bDynamic)
		{
			Trial.Terrain = &Full->Terrain;
			Trial.Frame = MIN_int32;
			Trial.Terrain->bAnnotate = Course.Read < 0;
		}
		if (bPaired
			&& !bDynamic
			&& !bMeasureMarks
			&& !Test.TestNotNull(Label + TEXT(" phase marks"), Trial.Marks))
			return false;
		if (bCompareIK)
			Label += FString::Printf(TEXT("_%d"), bAnchored ? int32(Course.Solve) + Course.Read : Course.Bypass);
		else if (bCompareSlopes)
			Label += FString::Printf(TEXT("_%c"), TEXT('A') + Course.Variant);
		FRoomScaleWorld Scene(bVR, bVR);
		ACharacter* Player = Scene.Player;
		const double Y = bVR ? 0. : 600.;
		if (!bVR)
		{
			Player = Scene.World->SpawnActor<AFlatScreenPlayer>(FlatClass, FVector(0., Y, 98.), FRotator::ZeroRotator);
			if (!Test.TestNotNull(TEXT("Flat pawn"), Player))
				return false;
			auto* Controller = Scene.World->SpawnActor<APlayerController>();
			Controller->SetAsLocalPlayerController();
			Controller->Possess(Player);
			if (!Player->HasActorBegunPlay())
				Player->DispatchBeginPlay();
		}
		auto* IK = Player->FindComponentByClass<ULegsIKComponent>();
		const auto* Saved = (bVR ? VRClass : FlatClass)->GetDefaultObject<ACharacter>()->FindComponentByClass<ULegsIKComponent>();
		if (!Test.TestTrue(TEXT("Saved leg profiles"), IK && Saved))
			return false;
		Test.TestEqual(TEXT("Saved foot rate"), IK->FeetInterpolationSpeed, Saved->FeetInterpolationSpeed);
		Test.TestEqual(TEXT("Saved pelvis rate"), IK->PelvisInterpolationSpeed, Saved->PelvisInterpolationSpeed);
		Test.TestEqual(TEXT("Saved split"), IK->MaximumFootHeightDifferencePercent, Saved->MaximumFootHeightDifferencePercent);
		Test.TestEqual(TEXT("Grounded reach"), IK->MaximumLegIKReachPercent, 99.f);
		if (bCompareIK)
		{
			Test.TestEqual(TEXT("Profile feet"), Saved->FeetInterpolationSpeed, 20.f);
			Test.TestEqual(TEXT("Profile pelvis"), Saved->PelvisInterpolationSpeed, 17.f);
			Test.TestEqual(TEXT("Profile split"), Saved->MaximumFootHeightDifferencePercent, bVR ? 53.f : 65.f);
			Test.TestEqual(TEXT("Sole tolerance"), IK->AnimatedSoleContactTolerance, 1.f);
			Test.TestEqual(TEXT("Sweep up"), IK->LegSweepUpPercent, 80.f);
			Test.TestEqual(TEXT("Sweep down"), IK->LegSweepDownPercent, 80.f);
		}
		// Saturate just the selected alpha. Resetting history would also change support transfer.
		const int32 Mask = Course.Bypass;
		const int32 FootRate = bLead && Course.Read >= 24 ? Full->FootRate : bCompareSlopes ? (bVR ? 15 : 10) : 0;
		TGuardValue<float> FeetGuard(IK->FeetInterpolationSpeed, (Mask & FSlopeIKProbe::BypassFeet) ? 2.f * Hz
			: FootRate ? float(FootRate) : IK->FeetInterpolationSpeed);
		if (Trial.bFilterZ)
			Trial.FilterRate = IK->FeetInterpolationSpeed;
		TGuardValue<float> BodyGuard(IK->PelvisInterpolationSpeed, (Mask & FSlopeIKProbe::BypassPelvis) ? 2.f * Hz : IK->PelvisInterpolationSpeed);
		TGuardValue<float> SplitGuard(IK->MaximumFootHeightDifferencePercent,
			(Mask & FSlopeIKProbe::BypassSplit) ? TNumericLimits<float>::Max() : IK->MaximumFootHeightDifferencePercent);
		const auto* Mesh = Player->GetMesh();
		const auto* FlatMesh = Cast<UFlatBodyMeshComponent>(Mesh);
		if (!Test.TestTrue(Label + TEXT(" configured mesh rig"),
			bVR ? Scene.Player->GetVRBodyMesh()->UsesMeshBodyRig() : FlatMesh && FlatMesh->UsesMeshBodyRig()))
			return false;
		FSlopeStrideProbe Probe;
		if (bCompareSlopes && !Test.TestTrue(Label + TEXT(" assigned slope curve, keys and smoothing"),
			Probe.Configure(*Player, Course.Variant, Course.Shorten)))
			return false;
		if (bCompareSlopes && !Test.TestTrue(Label + TEXT(" isolated Stride axis"),
			Probe.ConfigureStrideFilter(Course.bNoStrideFilter)))
			return false;
		auto* Movement = CastChecked<UPlayerMovementComponent>(Player->GetCharacterMovement());
		if (!bVR && Course.Speed > Movement->MaxWalkSpeed)
			Movement->UpdateSprintInput(FVector2D(0., 1.), FVector2D(0., 1.), true);
		FSlopeIKProbe IKProbe;
		Trial.Surface = Scene.Ground;
		TGuardValue<FAnchoredSlopeTrial*> TrialGuard(IK->SlopeTrial, bAnchored ? &Trial : nullptr);
		FBalanceProbe Balance;
		Balance.StrideSpace = bRecordStride ? Probe.ForwardSpace : nullptr;
		double Used = 0.;
		double LeadAngle = 0.;
		double LeadOffset = Full && Course.Read >= 2 ? Full->Offset : 0.;
		if (Full && Course.Read >= 0)
		{
			if (!Balance.Bind(*Probe.Anim))
			{
				Test.AddError(Label + TEXT(" bind: ") + Balance.Error);
				return false;
			}
			Trial.ReadBalance = [&](double Raw)
			{
				if (bLead)
				{
					LeadAngle = SupportAngle(*IK, Player->GetVelocity());
					LeadOffset = Course.Read == 22 ? Full->Offset : Full->Offset - LeadAngle / Full->DegreesPerFrame;
				}
				const bool bReady = Balance.Read(LeadOffset, Full->UsesGameClock(Course.Read), Raw);
				Used = Course.Read && bReady ? (Course.Read == 1 ? Balance.Direct : Balance.Shifted) : Raw;
				return Used;
			};
		}
		bool bWarmingUp = bCompareIK;
		const auto Tick = [&]
		{
			++GFrameCounter;
			Scene.World->Tick(LEVELTICK_All, Delta);
			if (Trial.bSmoothTransfer && Trial.bApplied)
			{
				for (int32 Side = 0; Side < 2; ++Side)
					Trial.Feet[Side].LastBall = Mesh->GetSocketLocation(Side ? TEXT("ball_r") : TEXT("ball_l"));
			}
			if (bWarmingUp && FSlopeIKProbe::ExceedsSavedSplit(*IK, Saved->MaximumFootHeightDifferencePercent))
				IKProbe.bWarmupSplit = true;
		};
		FXRRecenterTimeline Timeline;
		Timeline.Reset(true);
		Timeline.Advance(100, XR_REFERENCE_SPACE_TYPE_STAGE, FTransform::Identity);
		auto* XR = CastChecked<UXRRecenterTestComponent>(Scene.Player->GetXRRecenterComponent());
		XR->Snapshot = Timeline.GetSnapshot();
		Tick();
		if (Course.Height == 165)
		{
			Scene.Player->TrackingPose.SetLocation(FVector::UpVector * 165.);
			Timeline.Enqueue(200, XR_REFERENCE_SPACE_TYPE_LOCAL, FTransform::Identity, true);
			Timeline.Advance(200, XR_REFERENCE_SPACE_TYPE_STAGE, FTransform::Identity);
			XR->Snapshot = Timeline.GetSnapshot();
		}

		if (Course.Step)
			Scene.AddBox(FVector(450., Y, Course.Step / 2.), FVector(100., 200., Course.Step / 2.));
		const UBoxComponent* Ramp = nullptr;
		if (Course.Angle)
		{
			const FVector Center(0., Y, bCompareSlopes ? 2000. : 900.);
			const FVector Extent(bCompareSlopes ? 2600. : 2000., 300., 12.);
			Ramp = BodySupportFixture::AddBox(*Player, Center, Extent, FRotator(Course.Angle, 0., 0.), ECC_Camera);
			Trial.Surface = Ramp;
			Player->SetActorLocation(Center + FVector::UpVector * 130., false, nullptr, ETeleportType::TeleportPhysics);
			for (int32 Frame = 0; Frame < Hz; ++Frame)
				Tick();
		}

		if (bDynamic)
		{
			if (!Trial.Terrain->Build(*Player, *Scene.Ground, Course.Speed, Y))
			{
				Test.AddError(TEXT("Terrain: ") + Trial.Terrain->Error);
				return false;
			}
			for (int32 Frame = 0; Frame < Hz; ++Frame)
				Tick();
		}
		struct FHistory
		{
			double Knee = 0., Change = 0.;
			bool bContact = false;
			int32 Departures = 0, Arrivals = 0;
		};
		FHistory Legs[2];
		double Peak = 0., Second = 0., ToeOff = 0., PelvisPeak = 0., LastPelvis = 0.;
		double MaxEyeError = 0., ReachError = 0., SpeedError = 0.;
		bool bCrossed = false;
		int32 Stalled = 0;
		FHitResult Block;
		double LastX = Player->GetActorLocation().X;
		FString Outcome;
		FSlopeMarkProbe MarkProbe;
		const int32 Budget = bDynamic ? FMath::CeilToInt((Trial.Terrain->EndX / Course.Speed * 3. + 5.) * Hz) : 4 * Hz;
		for (int32 Frame = -4 * Hz / 3; Frame < Budget; ++Frame)
		{
			Trial.Frame = Frame;
			bWarmingUp = bCompareIK && Frame < 0;
			const int32 Solves = IK->GetLegSolveCount();
			Player->AddMovementInput(FVector::ForwardVector * (Course.Speed / Movement->GetMaxSpeed()));
			Tick();
			if (Frame < 0)
				continue;
			const auto* Rig = bVR ? Scene.Player->GetVRBodyMesh()->GetMeshBodyRig() : FlatMesh->GetMeshBodyRig();
			if (!Rig
				|| Rig->GetLastSolveFrame() != GFrameCounter
				|| IK->GetLegSolveCount() != Solves + 1
				|| Rig->CenteredCurrentPose() != bVR
				|| (bVR && !Scene.HasCurrentRigPose()))
			{
				Test.AddError(Label + TEXT(" missing or repeated pose evaluation"));
				return false;
			}
			const double X = Player->GetActorLocation().X;
			const double Speed = Player->GetVelocity().Size2D();
			if (!Course.Step || X < 250. || X > 700.)
				SpeedError = FMath::Max(SpeedError, FMath::Abs(Speed - Course.Speed));
			const auto* Group = Mesh->GetAnimInstance()->GetSyncGroupMapRead().Find(TEXT("MovementSyncGroup"));
			if (!bDynamic && (!Group || !Group->ActivePlayers.IsValidIndex(Group->GroupLeaderIndex)))
			{
				Test.AddError(Label + TEXT(" missing movement phase"));
				return false;
			}
			FString SlopeValues;
			if (bDynamic)
			{
				const double Pitch = FMath::RadiansToDegrees(FMath::Atan2(-Trial.Normal.X, Trial.Normal.Z));
				const double Grade = Probe.Locomotion->GetTravelSlope().Degrees.Get(0.);
				SlopeValues = FString::Printf(TEXT(",%d,%.6f,%.6f,%.6f,%.8f,%.8f,%.8f,%.6f"), Hz, Pitch, Grade,
					Trial.PlaneZ, Probe.Active->GetFloatValue(Grade), Probe.Anim->GetStride(),
					Probe.Rate->GetPropertyValue_InContainer(Probe.Anim), Probe.Gait->GetPropertyValue_InContainer(Probe.Anim));
				const auto& Foot = IK->GetLastSweep(true);
				SlopeValues += FString::Printf(TEXT(",%.9f,%.9f,%.9f,%d,%d,%d,%.6f,%.6f,%.6f,%.6f"),
					Foot.FootAlpha, Foot.BodyAlpha, Foot.ShorterLeg * Saved->MaximumFootHeightDifferencePercent / 100.,
					int32(FSlopeIKProbe::ExceedsSavedSplit(*IK, Saved->MaximumFootHeightDifferencePercent)),
					int32(Foot.bTerrainSuspended), int32(IKProbe.bWarmupSplit), Foot.RequestedBodyZ,
					Trial.bApplied ? Trial.Body : IK->GetLastBodySupportZ(), Foot.RequestedViewZ, IK->GetLastViewSupportZ());
			}
			else if (bCompareSlopes && (Mesh->GetAnimInstance() != Probe.Anim || !Probe.Sample(*Movement, Ramp, Course.Angle, Hz, SlopeValues)))
			{
				Test.AddError(FString::Printf(TEXT("%s frame %d lost the intended floor, grade or curve"), *Label, Frame));
				return false;
			}
			if (!bDynamic && bCompareIK && !IKProbe.Sample(*IK, *Saved, Mask, Delta, SlopeValues, FootRate))
			{
				Test.AddError(FString::Printf(TEXT("%s frame %d invalid filters, split or support"), *Label, Frame));
				return false;
			}
			const double Phase = bDynamic ? Trial.Phase : Group->AnimLengthRatio;
			if (bMeasureMarks)
			{
				if (!Frame)
					ShortMarks.Stride = Probe.Anim->GetStride();
				if (Phase != Trial.Phase || !FMath::IsNearlyEqual(double(Probe.Anim->GetStride()), ShortMarks.Stride, 0.0001))
				{
					Test.AddError(Label + TEXT(" unstable phase or stride during annotation"));
					return false;
				}
				MarkProbe.Samples.Add(FSlopeMarkProbe::FSample{Phase, {IK->GetLastSweep(true).Lift, IK->GetLastSweep(false).Lift}});
				continue;
			}
			if (!bDynamic && bAnchored && !Test.TestTrue(Label + TEXT(" same-frame solve phase and sampled stride"),
				Phase == Trial.Phase && (!bPaired || FMath::IsNearlyEqual(double(Probe.Anim->GetStride()), Trial.Marks->Stride, 0.0001))))
				return false;
			if (Full && Course.Read >= 0)
			{
				if (!Balance.Error.IsEmpty())
				{
					Test.AddError(FString::Printf(TEXT("%s frame %d unsupported: %s"), *Label, Frame, *Balance.Error));
					return false;
				}
				// A blocked pawn can switch entirely to idle sequences without a gait player.
				if (bRecordStride && (Balance.InputStride < 0. ? Phase >= 0.
					: !FMath::IsNearlyEqual(Balance.InputStride, double(Probe.Anim->GetStride()), 1.e-5)))
				{
					Test.AddError(FString::Printf(TEXT("%s frame %d Stride input %g vs %g"), *Label, Frame,
						Balance.InputStride, Probe.Anim->GetStride()));
					return false;
				}
				Full->Samples.Add(FString::Printf(TEXT("%d,%d,%s"), Course.Read, Frame, *Balance.Sources));
			}
			const FVector Pelvis = Mesh->GetSocketLocation(TEXT("pelvis"));
			const double PelvisDelta = FMath::Abs(Pelvis.Z - LastPelvis);
			LastPelvis = Pelvis.Z;
			const double Scale = Mesh->GetComponentScale().Z;
			double ViewZ = 0., EyeError = 0.;
			if (bVR)
			{
				const FVector Eye = Scene.Camera->GetComponentLocation();
				ViewZ = Eye.Z;
				EyeError = FMath::Max((Eye - Mesh->GetSocketLocation(Scene.Player->GetVRViewSocketName())).GetAbsMax(),
					FMath::Abs(Eye.Z - IK->GetLastViewSupportZ() - Course.Height));
				MaxEyeError = FMath::Max(MaxEyeError, EyeError);
				if (!Frame)
					Test.TestEqual(TEXT("Calibrated mesh"), Scale, Course.Height / 168., 0.001);
			}
			if (Course.Step && X > 400. && X < 500. && Player->GetActorLocation().Z > 90. + Course.Step)
				bCrossed = true;
			for (int32 Side = 0; Side < 2; ++Side)
			{
				const bool bLeft = Side == 0;
				const auto& Foot = IK->GetLastSweep(bLeft);
				const FVector Hip = Mesh->GetSocketLocation(bLeft ? TEXT("thigh_l") : TEXT("thigh_r"));
				const FVector Knee = Mesh->GetSocketLocation(bLeft ? TEXT("calf_l") : TEXT("calf_r"));
				const FVector Ankle = Mesh->GetSocketLocation(bLeft ? TEXT("foot_l") : TEXT("foot_r"));
				const FVector Ball = Mesh->GetSocketLocation(bLeft ? TEXT("ball_l") : TEXT("ball_r"));
				const double Pre = SupportKneeBend(Foot.AnimatedHip, Foot.AnimatedKnee, Foot.AnimatedAnkle);
				const double Angle = SupportKneeBend(Hip, Knee, Ankle);
				const double Reach = FVector::Dist(Hip, Ankle) - 0.99 * (FVector::Dist(Hip, Knee) + FVector::Dist(Knee, Ankle));
				if (Movement->IsMovingOnGround())
					ReachError = FMath::Max(ReachError, Reach);
				const bool bContact = Foot.SupportAnkle.IsSet();
				const bool bEventContact = bCompareIK ? Foot.bAnimatedContact : bContact;
				FHistory& Last = Legs[Side];
				const double Change = Angle - Last.Knee;
				if (Frame)
				{
					Peak = FMath::Max(Peak, FMath::Abs(Change));
					if (Frame > 1)
						Second = FMath::Max(Second, FMath::Abs(Change - Last.Change));
					if (Last.bContact != bEventContact)
					{
						PelvisPeak = FMath::Max(PelvisPeak, PelvisDelta);
						if (bEventContact)
							++Last.Arrivals;
						else
						{
							++Last.Departures;
							ToeOff = FMath::Max(ToeOff, FMath::Abs(Change));
						}
					}
				}
				Last.bContact = bEventContact;
				Last.Knee = Angle;
				Last.Change = Change;
				if (!TracePath.IsEmpty() && Course.Read >= 0)
				{
					Rows.Add(FString::Printf(TEXT("%s,%d,%d,%.5f,%.6f,%.6f,%.6f,%.6f,%d,%d,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,")
						TEXT("%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f"), *Label, Frame, Side, Speed,
						Scale, Phase, X, (bLeft ? -1 : 1) * IK->GetLastBodyBalance(), int32(bContact), int32(Foot.Bottom.IsSet()),
						Foot.Lift, Foot.RequestedZ, Foot.SmoothedZ, Foot.LimitedZ, Pre, Angle, Reach, Pelvis.X, Pelvis.Z, Hip.X, Hip.Z,
						Knee.X, Knee.Z, Ankle.X, Ankle.Z, Ball.X, Ball.Y, Ball.Z, ViewZ, EyeError) + SlopeValues);
					if (bCompareIK)
						Rows.Last() += FString::Printf(TEXT(",%d,%.9f,%.6f,%.6f,%.6f"), int32(Foot.bAnimatedContact),
							Foot.Bottom.Get(0.), Foot.AnimatedBall.X, Foot.AnimatedBall.Y, Foot.AnimatedBall.Z);
					if (bAnchored)
						Rows.Last() += Trial.Sample(Side, *Player, bVR ? Scene.Camera->GetComponentLocation() : FVector::ZeroVector,
							bVR ? Mesh->GetSocketLocation(Scene.Player->GetVRViewSocketName()) : FVector::ZeroVector,
							bVR ? Rig->GetBoundedViewHeight().Get(0.) - Rig->GetUncenteredViewLocation().Z : 0.,
							bVR ? Rig->GetReleasedTorsoZ() : 0.);
					if (bWeighted)
						Rows.Last() += Trial.PelvisSample(Side, IK->GetLastBodyBalance(), IK->GetLastScaledDefaultPelvisOffset(),
							bVR ? Rig->GetAppliedTorsoZ() : 0.);
					if (Full)
					{
						Rows.Last() += FString::Printf(TEXT(",%.17g,%.17g,%.17g,%u,%d"), Used, Balance.Direct,
							Balance.Rebuilt, Full->Notifications(*Probe.Anim), int32(Balance.bValidCurve));
						if (bDynamic)
							Rows.Last() += Trial.Terrain->Sample(Side);
						if (Full->ComparesBoxes())
							Rows.Last() += FootprintSample(Trial, *IK, Side, Mesh->GetSocketTransform(bLeft ? TEXT("foot_l") : TEXT("foot_r")), Ball);
						if (Full->ComparesTransfer())
							Rows.Last() += FString::Printf(TEXT(",%.12f,%.12f,%.12f,%.12f"), Trial.PelvisAdjust,
								Trial.Feet[Side].ReleaseZ, Trial.PelvisRequest, Trial.Feet[Side].ReleaseBase);
						if (bFinalZ)
							Rows.Last() += FString::Printf(TEXT(",%.12f,%.12f,%d"), Trial.Feet[Side].DesiredZ,
								Trial.Feet[Side].PreviousZ, int32(Trial.bFilterZ));
						if (bLead)
							Rows.Last() += FString::Printf(TEXT(",%.17g,%.17g"), LeadAngle, LeadOffset);
						if (bRecordStride)
							Rows.Last() += FString::Printf(TEXT(",%.17g"), Balance.BlendStride);
					}
				}
			}
			if (bDynamic)
			{
				Stalled = X <= LastX + UE_KINDA_SMALL_NUMBER ? Stalled + 1 : 0;
				LastX = X;
				if (X >= Trial.Terrain->EndX)
					Outcome = TEXT("complete");
				else if (Stalled >= Hz)
				{
					const auto* Capsule = Player->GetCapsuleComponent();
					const FVector Start = Capsule->GetComponentLocation();
					const FVector End = Start + FVector::ForwardVector * Course.Speed * Delta;
					if (Scene.World->SweepSingleByChannel(Block, Start, End, FQuat::Identity, ECC_Pawn,
						Capsule->GetCollisionShape(), FCollisionQueryParams(SCENE_QUERY_STAT(FootCourse), false, Player)))
						Outcome = TEXT("blocked");
				}
				if (!Outcome.IsEmpty())
					break;
			}
		}
		if (bDynamic && !Test.TestFalse(Label + TEXT(" course timed out"), Outcome.IsEmpty()))
			return false;
		if (Course.Read < 0)
		{
			if (bDynamic)
				Trial.Terrain->Freeze();
			else if (!Test.TestTrue(Label + TEXT(" shortened stride has repeated contacts"),
				MarkProbe.Freeze(IK->AnimatedSoleContactTolerance * Mesh->GetComponentScale().Z, ShortMarks)))
				return false;
			continue;
		}
		if (Full)
		{
			FString Layout;
			if (bDynamic)
				Layout = Trial.Terrain->Layout();
			else
			{
				const auto& Surface = *Trial.Surface;
				const auto Half = Surface.GetScaledBoxExtent();
				const FVector Top = Surface.GetComponentLocation() + Surface.GetUpVector() * Half.Z;
				const FVector Axis = Surface.GetForwardVector() * Half.X;
				Layout = FString::Printf(TEXT("[{\"id\":0,\"x0\":%.12f,\"x1\":%.12f,\"z0\":%.12f,\"z1\":%.12f}]"),
					Top.X - Axis.X, Top.X + Axis.X, Top.Z - Axis.Z, Top.Z + Axis.Z);
			}
			Full->Ends.Add(FString::Printf(TEXT("%d,%s,%.17g,%.9f,%.9f,%.9f,%s"), Course.Read,
				bDynamic ? *Outcome : TEXT("complete"), Full->Offset, bDynamic ? Trial.Terrain->EndX : 0.,
				Block.ImpactPoint.X, Block.ImpactPoint.Z, *Layout));
		}

		Test.AddInfo(FString::Printf(TEXT("%s %d Hz rates %.0f/%.0f split %.0f peak %.5f (%.1f deg/s) second %.5f toe %.5f pelvis %.5f eye %.6f reach %.6f speed error %.3f"),
			*Label, Hz, IK->FeetInterpolationSpeed, IK->PelvisInterpolationSpeed, IK->MaximumFootHeightDifferencePercent,
			Peak, Peak * Hz, Second, ToeOff, PelvisPeak, MaxEyeError, ReachError, SpeedError));
		if (!bDynamic)
			Test.TestTrue(Label + TEXT(" steady speed"), SpeedError < 0.1);
		if (!bCompareIK)
			Test.TestTrue(Label + TEXT(" current eye"), MaxEyeError <= 0.02);
		if (!bAnchored)
			Test.TestTrue(Label + TEXT(" grounded reach"), ReachError <= 0.01);
		if (!bDynamic)
			for (const FHistory& Leg : Legs)
				Test.TestTrue(Label + TEXT(" repeated contacts"), Leg.Departures >= 2 && Leg.Arrivals >= 2);
		if (Course.Step)
			Test.TestTrue(Label + TEXT(" complete crossing"), bCrossed && Player->GetActorLocation().X > 650.);

		if (bCompareSlopes)
		{
			if (SlopeTrace)
			{
				const FString Batch = FString::Join(Rows, LINE_TERMINATOR) + LINE_TERMINATOR;
				FUtf8String Bytes(*Batch);
				SlopeTrace->Serialize(Bytes.GetCharArray().GetData(), Bytes.Len());
				if (SlopeTrace->IsError())
				{
					Test.AddError(Label + TEXT(" failed to save trace"));
					return false;
				}
				Rows.Reset();
			}
			continue;
		}

		// Matched four-second windows on the original solver, rounded down for strict improvement.
		if (Hz != 60 && Hz != 90)
			continue;
		if (!bVR && Course.Angle == 15)
			Test.TestTrue(Label + TEXT(" smaller uphill toe-off"), ToeOff < (Hz == 90 ? 22.897 : 24.230));
		if (!bVR || Course.Angle || Course.Step)
			continue;
		const auto CheckTransfer = [&](double Knee90, double Second90, double Knee60, double Second60)
		{
			Test.TestTrue(Label + TEXT(" smaller whole-step knee peak"), Peak <= (Hz == 90 ? Knee90 * 0.75 : Knee60));
			Test.TestTrue(Label + TEXT(" smaller second difference"), Second < (Hz == 90 ? Second90 : Second60));
		};
		if (Course.Speed == 120)
			CheckTransfer(7.940, 5.589, 10.333, 6.680);
		if (Course.Speed == 180)
			CheckTransfer(8.085, 8.079, 10.986, 10.975);
		if (Course.Speed == 300)
		{
			if (Course.Height == 174)
				CheckTransfer(13.587, 13.587, 17.617, 17.617);
			else
				CheckTransfer(19.474, 17.587, 16.808, 16.808);
			Test.TestTrue(Label + TEXT(" smaller vertical pelvis change at transfer"),
				PelvisPeak < (Course.Height == 174 ? (Hz == 90 ? 1.503 : 1.522) : 2.166));

			// Trigger each interruption while the production feet are releasing.
			const auto* Rig = Scene.Player->GetVRBodyMesh()->GetMeshBodyRig();
			int32 Interruptions = 0;
			for (int32 Frame = 0; Frame < 3 * Hz && Interruptions < 3; ++Frame)
			{
				const bool bInterrupt = IK->GetLastSweep(true).bReleased || IK->GetLastSweep(false).bReleased;
				if (bInterrupt && Interruptions == 0)
					XR->bTestHMDPositionTracked = false;
				if (bInterrupt && Interruptions == 1)
					Test.TestTrue(TEXT("Short teleport in transfer"), Player->TeleportTo(Player->GetActorLocation() + FVector::ForwardVector,
						FRotator::ZeroRotator, false, true));
				if (bInterrupt && Interruptions == 2)
					IK->ResetLegInterpolation();
				const double Height = Course.Height + FMath::Sin(Frame * 0.2);
				Scene.Player->TrackingPose.SetLocation(FVector::UpVector * Height);
				Player->AddMovementInput(FVector::ForwardVector);
				Tick();
				if (XR->bTestHMDPositionTracked)
				{
					const FVector Eye = Scene.Camera->GetComponentLocation();
					if (!Test.TestTrue(Label + TEXT(" live HMD is applied in the current pose"), Scene.HasCurrentRigPose()
						&& Eye.Equals(Mesh->GetSocketLocation(Scene.Player->GetVRViewSocketName()), 0.02)
						&& FMath::IsNearlyEqual(Eye.Z, IK->GetLastViewSupportZ() + FMath::Min(Height, double(Course.Height)), 0.02)))
						return false;
				}
				else
					Test.TestFalse(TEXT("Tracking loss cancels alignment"), Rig->GetBoundedViewHeight().IsSet());
				if (bInterrupt)
				{
					Test.TestTrue(TEXT("No released correction after interruption"), FMath::IsNearlyZero(Rig->GetReleasedTorsoZ(), 0.02));
					if (Interruptions > 0)
						Test.TestTrue(TEXT("Reset clears sole release"), IK->GetLastSweep(true).ReleaseZ == 0.
							&& IK->GetLastSweep(false).ReleaseZ == 0.);
					XR->bTestHMDPositionTracked = true;
					++Interruptions;
				}
			}
			Test.TestEqual(Label + TEXT(" interrupted tracking, teleport and reset during release"), Interruptions, 3);
		}
	}

	if (SlopeTrace)
		return Test.TestTrue(TEXT("Slope trace saved"), SlopeTrace->Close() && !SlopeTrace->IsError());
	return TracePath.IsEmpty() || FFileHelper::SaveStringArrayToFile(Rows, *TracePath, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFullFootTest, "VRShooter.Movement.BodyMesh.FullRangeFootSupport",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFullFootTest::RunTest(const FString& Parameters)
{
	FString Job;
	if (!FParse::Value(FCommandLine::Get(), TEXT("FootRun="), Job))
	{
		FBalanceProbe::Check(*this);
		const auto* Timing = GetDefault<UVRLocomotionSettings>();
		TestEqual(TEXT("Release confirmation seconds"), Timing->SupportReleaseSeconds, 0.020f);
		TestEqual(TEXT("Default clip offset"), Timing->SupportOffsetFrames, 0.f);
		TestEqual(TEXT("Degrees per source frame"), Timing->SupportDegreesPerFrame, 10.f);
		TestEqual(TEXT("Uphill delay"), FootSupport::FrameOffset(30., 0.f, 10.f), -3.f);
		TestEqual(TEXT("Downhill lead"), FootSupport::FrameOffset(-30., 0.f, 10.f), 3.f);
		TestEqual(TEXT("Fractional offset"), FootSupport::FrameOffset(15., 0.f, 10.f), -1.5f);
		TestEqual(TEXT("Manual offset with invalid divisor"), FootSupport::FrameOffset(15., 0.25f, 0.f), 0.25f);
		TestEqual(TEXT("Invalid manual offset"), FootSupport::FrameOffset(15., std::numeric_limits<float>::quiet_NaN(), 10.f), -1.5f);
		FSupportTerrain::Check(*this);
		const FVector Low = FVector::ZeroVector;
		const FVector High(0., 20., 20.);
		TestTrue(TEXT("Sideways uphill"), FMath::IsNearlyEqual(FootSupport::TravelAngle(Low, High, FVector::RightVector), 45.));
		TestTrue(TEXT("Swapping feet preserves uphill"), FMath::IsNearlyEqual(FootSupport::TravelAngle(High, Low, FVector::RightVector), 45.));
		TestTrue(TEXT("Reversing travel reverses lead"), FMath::IsNearlyEqual(FootSupport::TravelAngle(Low, High, -FVector::RightVector), -45.));
		TestEqual(TEXT("No leading foot at equal progress"), FootSupport::TravelAngle(Low, High, FVector::ForwardVector), 0.);
		TestEqual(TEXT("No lead without horizontal motion"), FootSupport::TravelAngle(Low, High, FVector::UpVector), 0.);
		TGuardValue<uint64> FrameGuard(GFrameCounter, GFrameCounter);
		TArray<FString> Passive;
		const float Delta = BodyTestDeltaSeconds();
		for (bool bInstrument : {false, true})
		{
			FRoomScaleWorld Scene(true, true);
			auto* Mesh = Scene.Player->GetMesh();
			auto* Anim = CastChecked<ULocomotionAnimation>(Mesh->GetAnimInstance());
			auto* IK = Scene.Player->FindComponentByClass<ULegsIKComponent>();
			int32 Verified = 0;
			for (int32 I = 0; I < 320; ++I)
			{
				const double T = FMath::Clamp((I - 130.) / 90., 0., 1.);
				Scene.Player->TrackingPose.SetLocation(FVector::UpVector * (174. - 38. * T));
				const FVector Input = FRotator(0., 75. * T, 0.).Vector();
				Scene.Player->AddMovementInput(Input * ((I < 95 ? 150. : 300.) / Scene.Movement->GetMaxSpeed()));
				++GFrameCounter;
				Scene.World->Tick(LEVELTICK_All, Delta);
				const double Raw = IK->GetLastBodyBalance();
				FString Row = FString::Printf(TEXT("%.12f,%u"), Raw, FFullFootCapture::Notifications(*Anim));
				if (const auto* Group = Anim->GetSyncGroupMapRead().Find(TEXT("MovementSyncGroup")))
					Row += FString::Printf(TEXT(",%.12f"), Group->AnimLengthRatio);
				for (const TCHAR* Bone : {TEXT("pelvis"), TEXT("ball_l"), TEXT("ball_r")})
					Row += Mesh->GetSocketTransform(Bone).ToString();
				if (!bInstrument)
					Passive.Add(Row);
				else
				{
					if (!TestTrue(TEXT("Probe preserves pose, phase and notifications"), Passive[I] == Row))
						return false;
					if (I < 45)
						continue;
					const auto& Balance = Anim->GetSupportSources();
					if (!Anim->HasCurrentSupportSources() || FMath::Abs(Balance.Rebuilt - Raw) > 0.001)
					{
						AddError(FString::Printf(TEXT("Mixed frame %d raw %.8f rebuilt %.8f coverage %.8f"), I, Raw,
							Balance.Rebuilt, Balance.Coverage));
						return false;
					}
					Verified += Balance.Samples.ContainsByPredicate([](const auto& Sample) { return !Sample.Curve.IsNone(); });
				}
			}
			if (bInstrument)
			{
				TestTrue(TEXT("Moving sources observed through gait, direction and stance changes"), Verified > 200);
				FSlopeStrideProbe Probe;
				Probe.Anim = Anim;
				TestTrue(TEXT("Historical filtered space keeps its sync markers"), Probe.ConfigureStrideFilter(false)
					&& Probe.ForwardSpace->GetUniqueMarkerNames() && !Probe.ForwardSpace->GetUniqueMarkerNames()->IsEmpty()
					&& FMath::IsNearlyEqual(Probe.ForwardSpace->InterpolationParam[0].InterpolationTime, 0.58f));
				TestTrue(TEXT("Historical transient space uses length-based sync"), Probe.ConfigureStrideFilter(true)
					&& !Probe.ForwardSpace->GetUniqueMarkerNames() && Probe.ForwardSpace->InterpolationParam[0].InterpolationTime == 0.f);
			}
		}
		return !HasAnyErrors();
	}

	if (!TestTrue(TEXT("Local capture ID"), Job.Len() == 32 && Algo::AllOf(Job, [](TCHAR C) { return FChar::IsHexDigit(C); })))
		return false;
	const FString Folder = FPaths::ProjectDir() / TEXT("Out/FullRangeFootSupport/jobs") / Job;
	if (FParse::Param(FCommandLine::Get(), TEXT("PivotRun")))
		return RunFootPivots(*this, Folder);
	TArray<FString> Requests;
	if (!TestTrue(TEXT("New capture request"), FFileHelper::LoadFileToStringArray(Requests, *(Folder / TEXT("request.csv")))
		&& !Requests.IsEmpty() && Requests.Num() <= 128))
		return false;
	for (int32 I = 0; I < Requests.Num(); ++I)
	{
		FFullFootCapture Run;
		Run.Destination = Folder / FString::FromInt(I);
		if (!TestTrue(TEXT("Capture options"), Run.Parse(Requests[I]))
			|| !RunSupportCourses(*this, ESupportCourse::Weighted, &Run)
			|| !TestTrue(TEXT("Saved sources and duration"), Run.Save()))
			return false;
	}
	return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSupportTransferTest, "VRShooter.Movement.BodyMesh.SupportTransfer",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FSupportTransferTest::RunTest(const FString& Parameters)
{
	return RunSupportCourses(*this, ESupportCourse::Transfer);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSlopeStrideComparisonTest, "VRShooter.Movement.BodyMesh.SlopeStrideComparison",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FSlopeStrideComparisonTest::RunTest(const FString& Parameters)
{
	return RunSupportCourses(*this, ESupportCourse::Stride);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSlopeIKComparisonTest, "VRShooter.Movement.BodyMesh.SlopeIKComparison",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FSlopeIKComparisonTest::RunTest(const FString& Parameters)
{
	return RunSupportCourses(*this, ESupportCourse::SlopeIK);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWeightedPelvisTest, "VRShooter.Movement.BodyMesh.WeightedPelvis",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FWeightedPelvisTest::RunTest(const FString& Parameters)
{
	FAnchoredSlopeTrial Trial;
	Trial.Mode = FAnchoredSlopeTrial::ESolve::Weighted;
	FStepMarks Marks;
	Marks.Land[0] = Marks.Land[1] = 0.9;
	Trial.Marks = &Marks;
	Trial.Phase = 0.5;
	FIKParams Input;
	FLegSweep Sweeps[2];
	FLegsIKData Result;
	Result.GroundedReachFraction = 0.99;
	for (int32 Side = 0; Side < 2; ++Side)
	{
		auto& Foot = Trial.Feet[Side];
		Foot.Geometry.UpperLength = Foot.Geometry.LowerLength = 50.;
		Foot.Geometry.Hip.Z = 107.;
		Foot.Anchor = FVector::ZeroVector;
		Sweeps[Side].Bottom = 0.;
		Sweeps[Side].FootAlpha = Sweeps[Side].BodyAlpha = 0.25;
	}
	const auto Check = [&](float Balance, double Expected)
	{
		Input.BodyBalance = Balance;
		Trial.Solve(Input, Sweeps, Result, 0.);
		TestTrue(FString::Printf(TEXT("Balance %.4f, expected %.6f cm, got %.6f"), Balance, Expected, Trial.Shift),
			FMath::IsNearlyEqual(Trial.Shift, Expected, 1.e-6));
		TestTrue(TEXT("Both eye directions preserve the pelvis"), Result.PelvisTravel.IsSet()
			&& Result.PelvisTravel->Constrain(12.) == 0.
			&& Result.PelvisTravel->Constrain(-12.) == 0.
			&& Result.ReleaseFraction == 0.);
	};
	Check(0.f, -8.);
	for (int32 Side = 0; Side < 2; ++Side)
	{
		auto& Other = Trial.Feet[1 - Side];
		Other.Geometry.Hip.Z = 99.;
		for (int32 Index = -3; Index <= 3; ++Index)
			Check((Side ? -0.5f : 0.5f) * Index, FMath::Clamp(-4. + 2. * Index, -8., 0.));
		Check(std::numeric_limits<float>::quiet_NaN(), -4.);
		TestEqual(TEXT("Other target does not alter this solution"), Trial.Feet[Side].Offset, -8.);
		Other.Geometry.Hip.Z = 107.;
	}
	auto& Left = Trial.Feet[0];
	auto& Right = Trial.Feet[1];
	Right.Anchor = FVector(100., 0., 0.);
	Check(0.f, -4.);
	TestTrue(TEXT("Unreachable span keeps the original target and weight"),
		!Right.bHasRange && Right.Target.X == 100. && Right.Weight == 0.5);
	Right.Anchor = FVector(99., 0., 0.);
	Check(1.f, -107.);
	TestTrue(TEXT("Horizontal equality is feasible"), Right.bHasRange);
	Right.Anchor = FVector::ZeroVector;
	Check(1.f, -8.);
	Right.Anchor.Reset();
	Sweeps[1].Lift = 8.;
	Check(0.f, -4.);
	Left.Anchor.Reset();
	Sweeps[0].Lift = 2.;
	Check(0.f, -3.);
	TestTrue(TEXT("Both swing targets influence the solve without a plant"),
		!Sweeps[0].SupportAnkle.IsSet() && !Sweeps[1].SupportAnkle.IsSet());
	Trial.bApplied = true;
	Sweeps[0].Bottom = -40.;
	Check(0.f, -5.);
	TestEqual(TEXT("Independent filter"), Left.Ground, -10.);
	Trial.bApplied = false;
	Check(0.f, -20.);
	TestEqual(TEXT("Reseed on reset"), Left.Ground, -40.);
	FString ParametersForTrace;
	if (HasAnyErrors() || !FParse::Value(FCommandLine::Get(), TEXT("WeightedPelvisTrace="), ParametersForTrace))
		return !HasAnyErrors();
	return RunSupportCourses(*this, ESupportCourse::Weighted);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAnchoredSlopeIKTest, "VRShooter.Movement.BodyMesh.AnchoredSlopeIK",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAnchoredSlopeIKTest::RunTest(const FString& Parameters)
{
	// Exercise the phase boundaries and geometry independently of the generated traces.
	FStepMarks Marks;
	Marks.Land[0] = 0.9;
	Marks.Lift[0] = 0.2;
	FAnchoredSlopeTrial Trial;
	Trial.Marks = &Marks;
	Trial.bContinuous = true;
	auto& Left = Trial.Feet[0];
	Left.Ball = FVector(10., -4., 1.);
	const auto Advance = [&](double Last, double Current)
	{
		Trial.PreviousPhase = Last;
		Trial.Phase = Current;
		Trial.Step(0);
	};
	TestFalse(TEXT("No crossing on reset"), FAnchoredSlopeTrial::Crossed(-1., 0.3, 0.2));
	TestTrue(TEXT("Land at phase zero"), FAnchoredSlopeTrial::Crossed(0.98, 0., 0.));
	TestTrue(TEXT("Mark before wrap"), FAnchoredSlopeTrial::Crossed(0.98, 0.01, 0.99));
	TestFalse(TEXT("No repeat after wrap"), FAnchoredSlopeTrial::Crossed(0., 0.01, 0.));
	Advance(0.89, 0.9);
	TestTrue(TEXT("Landing on equality"), Left.bLand && Left.Anchor.IsSet());
	Left.Ball.X += 30.;
	Advance(0.9, 0.9);
	TestFalse(TEXT("Repeated sample"), Left.bLand);
	Trial.bContinuous = false;
	Advance(0.99, 0.01);
	TestTrue(TEXT("Fixed anchor through wrap and lost support"), Left.Anchor.Get(FVector::ZeroVector).Equals(FVector(10., -4., 0.)));
	Advance(0.19, 0.2);
	TestTrue(TEXT("First release"), Left.bLift && !Left.Anchor.IsSet());
	Advance(0.87, 0.91);
	TestFalse(TEXT("No fabricated landing from miss"), Left.Anchor.IsSet());

	FLegSweep Hit;
	auto* Surface = NewObject<UBoxComponent>();
	Trial.Surface = Surface;
	Hit.Hit.Component = Surface;
	Hit.Hit.ImpactNormal = FVector::UpVector;
	TestFalse(TEXT("A missed sweep cannot approve the face"), Trial.OnSurface(Hit));
	Hit.Bottom = 0.;
	TestTrue(TEXT("Hit on this plane"), Trial.OnSurface(Hit));
	Hit.Hit.Component = NewObject<UBoxComponent>();
	TestFalse(TEXT("A separate coplanar box preserves the guard"), Trial.OnSurface(Hit));
	Hit.Hit.Component = Surface;
	Hit.Hit.ImpactNormal = FVector::RightVector;
	TestFalse(TEXT("Another face preserves the guard"), Trial.OnSurface(Hit));

	FIKParams Input;
	FLegIKGeometry Leg;
	Leg.UpperLength = Leg.LowerLength = 50.;
	Leg.Hip = FVector(0., 0., 100.);
	Input.LeftFoot.Geometry = Input.RightFoot.Geometry = Leg;
	FLegSweep Sweeps[2];
	for (auto& Sweep : Sweeps)
	{
		Sweep.Bottom = 0.;
		Sweep.FootAlpha = Sweep.BodyAlpha = 0.25;
	}
	FLegsIKData Result;
	Result.GroundedReachFraction = 0.99;
	auto& Right = Trial.Feet[1];
	Left.Geometry = Right.Geometry = Leg;
	Left.Anchor = FVector::ZeroVector;
	Trial.Solve(Input, Sweeps, Result, 0.);
	TestEqual(TEXT("One contact needs one cm"), Trial.Shift, -1.);
	Right.Anchor = FVector(0., 0., 99.);
	Trial.Solve(Input, Sweeps, Result, 0.);
	TestEqual(TEXT("Touching ranges"), Trial.Shift, -1.);
	Trial.bApplied = true;
	Left.Anchor.Reset();
	Trial.Solve(Input, Sweeps, Result, 0.);
	TestEqual(TEXT("Recover inside the remaining range"), Trial.Shift, -0.75);
	FPelvisTravel Travel{-10., 10., 1.};
	Travel.RetainedTorsoZ = 4.;
	TestEqual(TEXT("Eye alignment preserves recovery"), Travel.Constrain(1.), -3.);
	TestEqual(TEXT("Remaining anchor still constrains recovery"), Travel.Constrain(20.), 10.);
	Trial.bApplied = false;
	Left.Anchor = FVector::ZeroVector;
	Right.Anchor = FVector(0., 0., 100.);
	Input.BodyBalance = 1.f;
	Trial.Solve(Input, Sweeps, Result, 0.);
	TestEqual(TEXT("Incompatible ranges favor the right"), Trial.Shift, 0.);
	Input.BodyBalance = 0.f;
	Trial.Solve(Input, Sweeps, Result, 0.);
	TestFalse(TEXT("Tie keeps right"), Trial.bLeftPrimary);
	Input.BodyBalance = -1.f;
	Trial.Solve(Input, Sweeps, Result, 0.);
	TestEqual(TEXT("Priority follows load"), Trial.Shift, -1.);
	Left.Anchor = FVector(100., 0., 0.);
	Trial.Solve(Input, Sweeps, Result, 0.);
	TestTrue(TEXT("Outside horizontal reach retains the request"), Trial.Shift == 0. && Left.Target.X == 100.);
	for (int32 Difference : {52, 53, 54})
		TestEqual(TEXT("Strict split"), ULegsIKComponent::ExceedsHeightLimit(0., Difference, 100., 53.), Difference > 53);

	Left.Anchor = FVector(10., 0., 0.);
	Right.Anchor.Reset();
	Left.Geometry.AnkleToSole = FVector(5., 0., -5.);
	Trial.Solve(Input, Sweeps, Result, 0.);
	TestEqual(TEXT("Rotation changes the ankle, preserving the ball"), Left.Target.X, 5.);
	Left.Anchor.Reset();
	Trial.Phase = Marks.Lift[0];
	Sweeps[0].Lift = 4.;
	Trial.Solve(Input, Sweeps, Result, 0.);
	const FVector Released = Left.Target + Left.Geometry.AnkleToSole;
	TestTrue(TEXT("Carry correction into swing"), Released.X > 10. && Released.X < Left.Ball.X && Released.Z >= 4.);
	Trial.bContinuous = true;
	Advance(0.89, 0.9);
	TestTrue(TEXT("Next landing uses the new point"), Left.Anchor.IsSet() && Left.Anchor->X == Left.Ball.X);
	const auto* Defaults = GetDefault<ULegsIKComponent>();
	ULegsIKComponent* Probe = NewObject<ULegsIKComponent>();
	const auto ExitTrial = [&]
	{
		TGuardValue<FAnchoredSlopeTrial*> Guard(Probe->SlopeTrial, &Trial);
		return Probe->SlopeTrial == &Trial;
	};
	TestTrue(TEXT("Scoped early exit leaves the control clean"), ExitTrial() && !Probe->SlopeTrial && !Defaults->SlopeTrial);
	return RunSupportCourses(*this, ESupportCourse::Anchored);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVRStartupHeightTest, "VRShooter.XR.Height.Startup",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FVRStartupHeightTest::RunTest(const FString& Parameters)
{
	const auto* Height = FindFieldChecked<FFloatProperty>(AVRPlayer::StaticClass(), TEXT("StandingEyeHeightCm"));
	TestTrue(TEXT("Standing height belongs to class defaults"), Height->HasAllPropertyFlags(CPF_Edit | CPF_DisableEditOnInstance)
		&& !Height->HasAnyPropertyFlags(CPF_Config));
	for (bool bTracked : {true, false})
	{
		FRoomScaleWorld Scene(true, true, 100.f, 0.f, [bTracked](ARoomScaleTestPlayer& Player)
		{
			Player.TrackingPose.SetLocation(FVector::UpVector * 80.);
			Player.bTrackingValid = bTracked;
			CastChecked<UXRRecenterTestComponent>(Player.GetXRRecenterComponent())->bTestHMDPositionTracked = bTracked;
		});
		auto* Player = Scene.Player;
		TestEqual(TEXT("Shelf height or missing tracking does not set standing height"), Player->GetStandingEyeHeight(), 174., 0.02);
		const float Scale = Player->GetScaleRatio();
		Player->bTrackingValid = true;
		CastChecked<UXRRecenterTestComponent>(Player->GetXRRecenterComponent())->bTestHMDPositionTracked = true;
		Player->TrackingPose.SetLocation(FVector::UpVector * 165.);
		Scene.World->Tick(LEVELTICK_All, 1.f / 90.f);
		TestEqual(TEXT("A new sample without Recenter preserves scale"), Player->GetScaleRatio(), Scale);
		TestEqual(TEXT("The current pose follows the new sample"), Scene.Movement->GetStandingFraction(),
			Scene.Movement->CalculateStandingFraction(165.f), 0.001f);
	}
	for (bool bMissingPose : {true, false})
	{
		FRoomScaleWorld Scene(true, true, 100.f, 0.f, [&](ARoomScaleTestPlayer& Player)
		{
			if (bMissingPose)
			{
				FindFieldChecked<FObjectProperty>(URoomScaleMovementComponent::StaticClass(), TEXT("StandingIdlePose"))
					->SetObjectPropertyValue_InContainer(Player.GetCharacterMovement(), nullptr);
			}
			else
				Height->SetPropertyValue_InContainer(&Player, 0.f);
		});
		TestEqual(TEXT("Invalid input keeps the authored scale"), Scene.Player->GetScaleRatio(), 1.f);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVRStandingViewpointTest, "VRShooter.XR.Height.StandingViewpoint",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FVRStandingViewpointTest::RunTest(const FString& Parameters)
{
	FRoomScaleWorld Scene(true, true);
	auto* Player = Scene.Player;
	const auto* Mesh = Player->GetVRBodyMesh();
	const auto* Legs = Player->FindComponentByClass<ULegsIKComponent>();
	auto* XR = CastChecked<UXRRecenterTestComponent>(Player->GetXRRecenterComponent());
	const double Standing = Scene.Movement->GetAuthoredStandingViewHeight();
	if (!TestNotNull(TEXT("Legs IK is configured"), Legs) || !TestEqual(TEXT("Unscaled standing viewpoint"), Standing, 168., 0.02))
		return false;

	// Final component pose, with zero flexion at full extension.
	const auto Flexion = [Mesh](FName Hip, FName Knee, FName Ankle)
	{
		const FVector Joint = Mesh->GetSocketLocation(Knee);
		const FVector Thigh = (Joint - Mesh->GetSocketLocation(Hip)).GetSafeNormal();
		const FVector Calf = (Mesh->GetSocketLocation(Ankle) - Joint).GetSafeNormal();
		return FMath::RadiansToDegrees(FMath::Acos(Thigh | Calf));
	};
	TGuardValue<uint64> FrameGuard(GFrameCounter, GFrameCounter);
	FXRRecenterTimeline Timeline;
	Timeline.Reset(true);
	Timeline.Advance(100, XR_REFERENCE_SPACE_TYPE_STAGE, FTransform::Identity);
	XR->Snapshot = Timeline.GetSnapshot();
	const auto Measure = [&](double Height, double CalibratedHeight)
	{
		Player->TrackingPose.SetLocation(FVector::UpVector * Height);
		for (bool bWalk : {false, true})
		{
			FVector2D KneeSum = FVector2D::ZeroVector;
			double PelvisSum = 0.;
			double MinStanding = 1.;
			double MaxError = 0.;
			double StartX = 0.;
			constexpr int32 Samples = 180;
			for (int32 Frame = -90; Frame < Samples; ++Frame)
			{
				if (Frame == 0)
					StartX = Player->GetActorLocation().X;
				if (bWalk)
					Player->AddMovementInput(FVector::ForwardVector);
				++GFrameCounter;
				Scene.World->Tick(LEVELTICK_All, 1.f / 90.f);
				if (Frame < 0)
					continue;
				if (!TestTrue(TEXT("Both rigs solved this frame"), Scene.HasCurrentRigPose()))
					return false;
				const double Support = Legs->GetLastViewSupportZ();
				const double Camera = Scene.Camera->GetComponentLocation().Z;
				const double Socket = Mesh->GetSocketLocation(Player->GetVRViewSocketName()).Z;
				MaxError = FMath::Max(MaxError, FMath::Max3(FMath::Abs(Camera - Socket),
					FMath::Abs(Camera - Support - Height), FMath::Abs(Socket - Support - Height)));
				MinStanding = FMath::Min(MinStanding, double(Scene.Movement->GetStandingFraction()));
				PelvisSum += Mesh->GetSocketLocation(TEXT("pelvis")).Z - Support;
				KneeSum.X += Flexion(TEXT("thigh_l"), TEXT("calf_l"), TEXT("foot_l"));
				KneeSum.Y += Flexion(TEXT("thigh_r"), TEXT("calf_r"), TEXT("foot_r"));
			}
			const double Travel = Player->GetActorLocation().X - StartX;
			AddInfo(FString::Printf(TEXT("Standing pose sample %s HMD %.1f cm, calibration %.1f cm, scale %.6f, min standing %.5f, ")
				TEXT("mean pelvis %.3f cm, mean knees L/R %.2f/%.2f deg, travel %.2f cm, peak eye error %.5f cm"),
				bWalk ? TEXT("walk") : TEXT("idle"), Height, CalibratedHeight, Player->GetScaleRatio(), MinStanding,
				PelvisSum / Samples, KneeSum.X / Samples, KneeSum.Y / Samples, Travel, MaxError));
			TestTrue(TEXT("Expected forward travel"), bWalk ? Travel > 100. : FMath::Abs(Travel) < 0.02);
			TestEqual(TEXT("Scale matches the accepted eye height"), double(Player->GetScaleRatio()), CalibratedHeight / Standing, 0.001);
			if (Height == CalibratedHeight)
				TestTrue(TEXT("No crouch blend at calibrated height"), MinStanding >= 0.999);
			else
				TestTrue(TEXT("Lower tracking affects posture before Recenter"), MinStanding < 0.999);
			TestTrue(TEXT("Socket and camera match the tracked height above support"), MaxError <= 0.02);
		}
		return true;
	};
	if (!Measure(174., 174.) || !Measure(165., 174.))
		return false;

	// Keep the headset at the same height across the Recenter boundary.
	Timeline.Enqueue(200, XR_REFERENCE_SPACE_TYPE_LOCAL, FTransform::Identity, true);
	Timeline.Advance(200, XR_REFERENCE_SPACE_TYPE_STAGE, FTransform::Identity);
	XR->Snapshot = Timeline.GetSnapshot();
	return Measure(165., 165.);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVRStandingHeightCalibrationTest, "VRShooter.XR.Height.StandingCalibration",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FVRStandingHeightCalibrationTest::RunTest(const FString& Parameters)
{
	constexpr float UnitsPerMeter = 125.f;
	FRoomScaleWorld Scene(true, true, UnitsPerMeter);
	auto* Player = Scene.Player;
	auto* Capsule = Player->GetCapsuleComponent();
	auto* Mesh = Player->GetVRBodyMesh();
	auto* Recenter = CastChecked<UXRRecenterTestComponent>(Player->GetXRRecenterComponent());
	const double Standing = Scene.Movement->GetAuthoredStandingViewHeight();
	if (!TestTrue(TEXT("The real Standing animation supplies an authored view height"), Standing > 0.))
		return false;
	const double DefaultHeight = 174. * UnitsPerMeter / 100.;
	TestTrue(TEXT("BeginPlay uses the 174 cm class default at the active world scale"),
		FMath::IsNearlyEqual(Player->GetScaleRatio(), DefaultHeight / Standing, 0.001));
	const float InitialScale = Player->GetScaleRatio();
	const float AuthoredRadius = Capsule->GetUnscaledCapsuleRadius();
	const float AuthoredHalfHeight = Capsule->GetUnscaledCapsuleHalfHeight() / InitialScale;
	const FVector AuthoredMeshScale = Mesh->GetRelativeScale3D() / InitialScale;
	const FVector AuthoredOffset = Mesh->GetRelativeLocation() / InitialScale;
	const double BaseZ = Player->GetActorLocation().Z - Capsule->GetScaledCapsuleHalfHeight();
	const auto CheckHeight = [&](double Height)
	{
		const double Ratio = Height / Standing;
		TestTrue(TEXT("Ratio uses the original Standing measurement"), FMath::IsNearlyEqual(Player->GetScaleRatio(), Ratio, 0.001));
		TestTrue(TEXT("Capsule radius stays fixed while standing height scales"),
			FMath::IsNearlyEqual(Capsule->GetUnscaledCapsuleRadius(), AuthoredRadius, 0.001)
			&& FMath::IsNearlyEqual(Capsule->GetUnscaledCapsuleHalfHeight(), AuthoredHalfHeight * Ratio, 0.001));
		TestTrue(FString::Printf(TEXT("Matching mesh scale and capsule-relative offset are published (scale %s expected %s, location %s expected %s, base %s)"),
			*Mesh->GetRelativeScale3D().ToString(), *(AuthoredMeshScale * Ratio).ToString(),
			*Mesh->GetRelativeLocation().ToString(), *(AuthoredOffset * Ratio).ToString(), *Player->GetBaseTranslationOffset().ToString()),
			Mesh->GetRelativeScale3D().Equals(AuthoredMeshScale * Ratio, 0.001)
			&& Mesh->GetRelativeLocation().Equals(AuthoredOffset * Ratio, 0.001)
			&& Player->GetBaseTranslationOffset().Equals(Mesh->GetRelativeLocation(), 0.001));
		TestTrue(TEXT("The resize preserves the capsule base"),
			FMath::IsNearlyEqual(Player->GetActorLocation().Z - Capsule->GetScaledCapsuleHalfHeight(), BaseZ, 0.001));
		TestTrue(TEXT("Standing calibration also updates the stance threshold"),
			FMath::IsNearlyEqual(Scene.Movement->CalculateStandingFraction(Height), 1.f, 0.001f));
	};
	FXRRecenterTimeline Timeline;
	Timeline.Reset(true);
	Timeline.Advance(100, XR_REFERENCE_SPACE_TYPE_STAGE, FTransform::Identity);
	Recenter->bTestHMDPositionTracked = true;
	const auto TickRecenter = [&]
	{
		Recenter->Snapshot = Timeline.GetSnapshot();
		Recenter->TickComponent(1.f / 90.f, LEVELTICK_All, &Recenter->PrimaryComponentTick);
	};
	TickRecenter();
	const FTransform Step(FRotator(0., 44., 0.), FVector(0.1, -0.2, 0.16));
	Player->TrackingPose.SetLocation(FVector(0., 0., Standing));
	const auto WorldHead = [&] { return Player->TrackingPose * Player->GetVROrigin()->GetComponentTransform(); };
	const FTransform HeadBefore = WorldHead();
	const uint32 Generation = Scene.Movement->GetTrackingGeneration();
	FTransform StepInUnits = Step;
	StepInUnits.ScaleTranslation(UnitsPerMeter);
	Player->TrackingPose = Player->TrackingPose * StepInUnits.Inverse();
	Timeline.Enqueue(200, XR_REFERENCE_SPACE_TYPE_LOCAL, Step, true);
	Timeline.Enqueue(200, XR_REFERENCE_SPACE_TYPE_STAGE, Step, true);
	Timeline.Advance(200, XR_REFERENCE_SPACE_TYPE_STAGE, FTransform::Identity);
	TickRecenter();
	CheckHeight(Standing);
	TestTrue(FString::Printf(TEXT("Recenter and resize preserve the tracked world head pose (before %s, after %s)"),
		*HeadBefore.ToString(), *WorldHead().ToString()), WorldHead().Equals(HeadBefore, 0.001));
	TestEqual(TEXT("Paired runtime events start one tracking generation"), Scene.Movement->GetTrackingGeneration(), Generation + 1);
	TickRecenter();
	TestEqual(TEXT("The same snapshot cannot recalibrate again"), Scene.Movement->GetTrackingGeneration(), Generation + 1);

	Player->TrackingPose.AddToTranslation(FVector::UpVector * 15.);
	Timeline.Enqueue(300, XR_REFERENCE_SPACE_TYPE_LOCAL, FTransform::Identity, true);
	Timeline.Advance(300, XR_REFERENCE_SPACE_TYPE_STAGE, FTransform::Identity);
	TickRecenter();
	CheckHeight(Standing + 15.);
	const uint32 AfterLocal = Scene.Movement->GetTrackingGeneration();
	Timeline.Enqueue(400, XR_REFERENCE_SPACE_TYPE_LOCAL, FTransform::Identity, true);
	Timeline.Advance(400, XR_REFERENCE_SPACE_TYPE_STAGE, FTransform::Identity);
	TickRecenter();
	TestEqual(TEXT("Repeated recenter at the same height keeps the same size and generation"), Scene.Movement->GetTrackingGeneration(), AfterLocal);

	Player->TrackingPose.AddToTranslation(FVector::UpVector * 30.);
	Timeline.Enqueue(500, XR_REFERENCE_SPACE_TYPE_LOCAL, FTransform::Identity, true);
	Timeline.Advance(500, XR_REFERENCE_SPACE_TYPE_STAGE, FTransform::Identity);
	Recenter->bTestHMDPositionTracked = false;
	TickRecenter();
	CheckHeight(Standing + 15.);
	Scene.AddBox(FVector(Player->GetActorLocation().X, Player->GetActorLocation().Y, BaseZ + 2. * Capsule->GetScaledCapsuleHalfHeight() + 10.),
		FVector(100., 100., 5.));
	Timeline.Enqueue(600, XR_REFERENCE_SPACE_TYPE_LOCAL, FTransform::Identity, true);
	Timeline.Advance(600, XR_REFERENCE_SPACE_TYPE_STAGE, FTransform::Identity);
	Recenter->bTestHMDPositionTracked = true;
	TickRecenter();
	CheckHeight(Standing + 15.);
	TestEqual(TEXT("Untracked samples and obstructed growth preserve the generation"), Scene.Movement->GetTrackingGeneration(), AfterLocal);
	TGuardValue<uint64> FrameGuard(GFrameCounter, GFrameCounter);
	++GFrameCounter;
	Scene.World->Tick(LEVELTICK_All, 1.f / 90.f);
	TestTrue(TEXT("The calibrated non-unit avatar applies the Body displacement once in world units"),
		FMath::IsNearlyEqual(Scene.Camera->GetComponentLocation().Z, Scene.ExpectedBodyViewZ(), 0.02));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FXRRecenterContinuityTest, "VRShooter.XR.Recenter.Continuity",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FXRRecenterContinuityTest::RunTest(const FString& Parameters)
{
	FRoomScaleWorld Scene;
	auto* Recenter = CastChecked<UXRRecenterTestComponent>(Scene.Player->GetXRRecenterComponent());
	Recenter->Snapshot.bActive = true;
	Recenter->Snapshot.Session = 1;
	Recenter->Snapshot.Revision = 1;
	Scene.Tick();
	Scene.MoveTracking(FVector(12., 8., -15.));
	Scene.Tick();
	const FTransform ActorBefore = Scene.Player->GetActorTransform();
	const FTransform WorldHeadBefore = Scene.Player->TrackingPose * Scene.Player->GetVROrigin()->GetComponentTransform();
	const float HeightBefore = Scene.Locomotion->GetHeightValue().Height;
	const uint32 Generation = Scene.Movement->GetTrackingGeneration();
	auto* Prediction = Scene.Movement->GetPredictionData_Client_Character();
	Prediction->SavedMoves.Add(Prediction->AllocateNewMove());
	TInlineComponentArray<UMotionControllerComponent*> Controllers(Scene.Player);
	Controllers[0]->SetRelativeTransform(FTransform(FRotator(10., 20., 30.), FVector(35., -20., 140.)));
	const FTransform HandBefore = Controllers[0]->GetComponentTransform();
	FTransform Cumulative = FTransform::Identity;
	for (int32 Index = 0; Index < 2; ++Index)
	{
		const FTransform Step(FRotator(0., Index == 0 ? 85. : -40., 0.), FVector(150., -90., 35.));
		Scene.Player->TrackingPose = Scene.Player->TrackingPose * Step.Inverse();
		Controllers[0]->SetRelativeTransform(Controllers[0]->GetRelativeTransform() * Step.Inverse());
		FTransform MetreStep = Step;
		MetreStep.ScaleTranslation(0.01f);
		Cumulative = MetreStep * Cumulative;
		Recenter->Snapshot.TrackingToStable = Cumulative;
		++Recenter->Snapshot.Revision;
		FMinimalViewInfo ImmediateView;
		Scene.Camera->GetCameraView(0.1f, ImmediateView);
		TestTrue(TEXT("A camera read before movement keeps capsule XY and socket height during origin compensation"),
			ImmediateView.Location.Equals(Scene.GetExpectedCameraLocation(), 0.001));
		Scene.Tick();
		TestTrue(TEXT("Recenter preserves capsule position and yaw"), Scene.Player->GetActorTransform().Equals(ActorBefore, 0.02));
		TestTrue(TEXT("Recenter preserves the world-space HMD pose"), (Scene.Player->TrackingPose * Scene.Player->GetVROrigin()->GetComponentTransform()).Equals(WorldHeadBefore, 0.02));
		TestTrue(TEXT("The same origin compensation preserves hand targets"), Controllers[0]->GetComponentTransform().Equals(HandBefore, 0.02));
		TestTrue(TEXT("Vertical origin changes do not change body height"), FMath::IsNearlyEqual(Scene.Locomotion->GetHeightValue().Height, HeightBefore, 0.001f));
		TestTrue(TEXT("Recenter does not create physical movement velocity"), Scene.Movement->GetRoomScaleVelocity().IsNearlyZero(0.01));
		TestEqual(TEXT("The network stream generation stays unchanged"), Scene.Movement->GetTrackingGeneration(), Generation);
		TestEqual(TEXT("Saved prediction moves survive recenter"), Prediction->SavedMoves.Num(), 1);
		FMinimalViewInfo View;
		Scene.Camera->GetCameraView(0.1f, View);
		TestTrue(TEXT("Camera retains its world heading"), View.Rotation.Quaternion().Equals(WorldHeadBefore.GetRotation(), 0.001));
	}
	const FVector PhysicalDelta(4., -6., -10.);
	FTransform CmCumulative = Cumulative;
	CmCumulative.ScaleTranslation(100.f);
	Scene.MoveTracking(CmCumulative.InverseTransformVector(PhysicalDelta));
	TestTrue(TEXT("Real movement after recenter still reaches the capsule"), (Scene.Player->GetActorLocation() - ActorBefore.GetLocation()).Equals(FVector(4., -6., 0.), 0.03));
	TestTrue(TEXT("Real crouching after recenter changes animation height"), FMath::IsNearlyEqual(Scene.Locomotion->GetHeightValue().Height, HeightBefore - 10.f, 0.01f));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FXRRecenterLossTest, "VRShooter.XR.Recenter.TrackingLoss",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FXRRecenterLossTest::RunTest(const FString& Parameters)
{
	FRoomScaleWorld Scene;
	auto* Recenter = CastChecked<UXRRecenterTestComponent>(Scene.Player->GetXRRecenterComponent());
	Recenter->Snapshot.bActive = true;
	Recenter->Snapshot.Revision = 1;
	Scene.Tick();
	const FTransform OriginBefore = Scene.Player->GetVROrigin()->GetComponentTransform();
	const FTransform HeadBefore = Scene.Player->TrackingPose * OriginBefore;
	const FTransform ActorBefore = Scene.Player->GetActorTransform();
	Scene.Player->bTrackingValid = false;
	const FTransform Step(FRotator(0., 70., 0.), FVector(120., -40., 30.));
	Scene.Player->TrackingPose = Scene.Player->TrackingPose * Step.Inverse();
	Recenter->Snapshot.TrackingToStable = Step;
	Recenter->Snapshot.TrackingToStable.ScaleTranslation(0.01f);
	++Recenter->Snapshot.Revision;
	Scene.Tick();
	TestTrue(TEXT("Held HMD pose is rebased even while raw tracking is invalid"), (Scene.Player->GetHMDTransform() * Scene.Player->GetVROrigin()->GetComponentTransform()).Equals(HeadBefore, 0.001));
	TestTrue(TEXT("Held crouch height survives a valid recenter during tracking loss"), FMath::IsNearlyEqual(Scene.Locomotion->GetHeightValue().Height, 170.f, 0.001f));
	TestFalse(TEXT("Tracking loss disables render late update"), Recenter->GetRenderState()->bSafe.Load());
	Scene.Player->bTrackingValid = true;
	Scene.Tick();
	TestTrue(TEXT("Tracking recovery does not move the capsule"), Scene.Player->GetActorTransform().Equals(ActorBefore, 0.02));
	TestTrue(TEXT("Render late update resumes on valid tracking"), Recenter->GetRenderState()->bSafe.Load());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FXRRecenterFallbackTest, "VRShooter.XR.Recenter.Fallback",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FXRRecenterFallbackTest::RunTest(const FString& Parameters)
{
	FRoomScaleWorld Scene;
	auto* Recenter = CastChecked<UXRRecenterTestComponent>(Scene.Player->GetXRRecenterComponent());
	Recenter->Snapshot.bActive = true;
	Recenter->Snapshot.Revision = 1;
	Scene.Tick();
	const FTransform ActorBefore = Scene.Player->GetActorTransform();
	const FTransform HeadBefore = Scene.Player->GetHMDTransform() * Scene.Player->GetVROrigin()->GetComponentTransform();
	TInlineComponentArray<UMotionControllerComponent*> Controllers(Scene.Player);
	const bool bPreviousTick = Controllers[0]->IsComponentTickEnabled();
	const bool bPreviousLowLatency = Controllers[0]->bDisableLowLatencyUpdate;
	++Recenter->Snapshot.Revision;
	++Recenter->Snapshot.Discontinuity;
	Scene.Player->bTrackingValid = false;
	Scene.Player->TrackingPose = FTransform(FRotator(0., -95., 0.), FVector(350., 600., 25.));
	Scene.Tick();
	TestTrue(TEXT("Unknown space change enters explicit recovery"), Recenter->IsWaitingForTracking());
	TestFalse(TEXT("Unknown hand targets are not fed into physics"), Controllers[0]->IsComponentTickEnabled());
	TestTrue(TEXT("Motion-controller late update is held during recovery"), Controllers[0]->bDisableLowLatencyUpdate != 0);
	TestTrue(TEXT("Recovery holds the previous world head pose"), (Scene.Player->GetHMDTransform() * Scene.Player->GetVROrigin()->GetComponentTransform()).Equals(HeadBefore, 0.001));
	Scene.Player->bTrackingValid = true;
	Scene.Tick();
	TestFalse(TEXT("A valid HMD pose completes reanchoring"), Recenter->IsWaitingForTracking());
	TestTrue(TEXT("Fallback preserves capsule position and yaw"), Scene.Player->GetActorTransform().Equals(ActorBefore, 0.02));
	TestTrue(TEXT("Fallback preserves head position and heading"), (Scene.Player->TrackingPose * Scene.Player->GetVROrigin()->GetComponentTransform()).Equals(HeadBefore, 0.01));
	TestTrue(TEXT("Fallback preserves calibrated body height"), FMath::IsNearlyEqual(Scene.Player->GetHeightValue().Height, 170.f, 0.01f));
	TestEqual(TEXT("Controller tick setting is restored"), Controllers[0]->IsComponentTickEnabled(), bPreviousTick);
	TestEqual(TEXT("Controller late-update setting is restored"), Controllers[0]->bDisableLowLatencyUpdate != 0, bPreviousLowLatency);
	TestTrue(TEXT("Unknown coordinate jump creates no room-scale speed"), Scene.Movement->GetRoomScaleVelocity().IsNearlyZero(0.01));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FXRRecenterMotionTest, "VRShooter.XR.Recenter.MotionAcrossBoundary",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FXRRecenterMotionTest::RunTest(const FString& Parameters)
{
	FRoomScaleWorld Scene;
	Scene.World->GetWorldSettings()->WorldToMeters = 200.f;
	auto* Recenter = CastChecked<UXRRecenterTestComponent>(Scene.Player->GetXRRecenterComponent());
	Recenter->Snapshot.bActive = true;
	Recenter->Snapshot.Revision = 1;
	Scene.Tick();
	const FVector Start = Scene.Player->GetActorLocation();
	FTransform Step(FRotator(0., -110., 0.), FVector(1.2, 0.3, 0.2));
	Recenter->Snapshot.TrackingToStable = Step;
	++Recenter->Snapshot.Revision;
	Step.ScaleTranslation(200.f);
	Scene.Player->TrackingPose.AddToTranslation(FVector(10., -5., -12.));
	Scene.Player->TrackingPose = Scene.Player->TrackingPose * Step.Inverse();
	Scene.Tick();
	TestTrue(TEXT("Only genuine physical movement crosses the recenter boundary at nondefault world scale"),
		(Scene.Player->GetActorLocation() - Start).Equals(FVector(10., -5., 0.), 0.03));
	TestTrue(TEXT("Only genuine crouching changes height"), FMath::IsNearlyEqual(Scene.Player->GetHeightValue().Height, 158.f, 0.01f));
	TestTrue(TEXT("Velocity excludes the coordinate-system jump"), Scene.Movement->GetRoomScaleVelocity().Equals(FVector(100., -50., 0.), 0.3));
	return true;
}

#include "Tests/ProductionGait.inl"
#include "Tests/CPlusJumpTest.inl"

#endif
