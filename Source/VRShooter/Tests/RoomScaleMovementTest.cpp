#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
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
#include "Animation/UE5Skeleton/ControlRig/BodyRigSupport.h"
#include "Player/Component/Locomotion/RoomScaleMovementComponent.h"
#include "Player/Component/Locomotion/LocomotionComponent.h"
#include "Player/Component/Locomotion/VRLocomotionSettings.h"
#include "Animation/UE5Skeleton/Locomotion/LocomotionAnimation.h"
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
#include "Player/Component/IK/HandsIKHelper.h"
#include "Player/Component/IK/VRBodyMeshComponent.h"
#include "Animation/UE5Skeleton/ControlRig/FullBodyCRStructs.h"
#include "Animation/UE5Skeleton/ControlRig/BodyControlRig.h"
#include "Animation/UE5Skeleton/ControlRig/HandsControlRig.h"
#include "PhysicsEngine/BodyInstance.h"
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

	explicit FRoomScaleWorld(bool bUseConfiguredBody = false, bool bCalibrateHeight = false, float WorldToMeters = 100.f, float RadiusOverride = 0.f)
	{
		const FName Name = MakeUniqueObjectName(GetTransientPackage(), UWorld::StaticClass());
		const auto Settings = UWorld::InitializationValues().CreatePhysicsScene(true).CreateNavigation(false).CreateAISystem(false);
		World = UWorld::CreateWorld(EWorldType::Game, false, Name, nullptr, true, ERHIFeatureLevel::Num, &Settings);
		GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
		World->GetWorldSettings()->WorldToMeters = WorldToMeters;
		World->InitializeActorsForPlay(FURL());
		AddBox(FVector(0., 0., -50.), FVector(5000., 5000., 50.));
		Player = World->SpawnActor<ARoomScaleTestPlayer>(FVector(0., 0., 98.), FRotator::ZeroRotator);
		if (RadiusOverride > 0.f)
			Player->GetCapsuleComponent()->SetCapsuleRadius(RadiusOverride);
		Player->bTestHeightCalibration = bCalibrateHeight;
		CastChecked<UXRRecenterTestComponent>(Player->GetXRRecenterComponent())->bTestHMDPositionTracked = bUseConfiguredBody || bCalibrateHeight;
		if (bCalibrateHeight)
			Player->TrackingPose.SetLocation(FVector::UpVector * (174. * WorldToMeters / 100.));
		if (bUseConfiguredBody)
			Player->ConfigureFromSavedVRPlayer(true);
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

	bool SetUpTrackedWrists(FAutomationTestBase& Test, bool bUseAuthoredHandTargets = false)
	{
		const UClass* PlayerClass = LoadClass<AVRPlayer>(nullptr, TEXT("/Game/Player/BP_VRPlayer.BP_VRPlayer_C"));
		if (!Test.TestNotNull(TEXT("The player Blueprint loads"), PlayerClass))
			return false;
		const auto* Defaults = PlayerClass->GetDefaultObject<AVRPlayer>();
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
		&& Sloped.Support.RightAnkle.IsSet() && FMath::IsNearlyEqual(Sloped.Support.RightAnkle->Z - 8., Lowest, 0.001));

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
	Check(0., 8., -1., 0.);
	TestTrue(TEXT("Toe-off clears the low step immediately"), FMath::IsNearlyEqual(Sample.RequestedZ, 8., 0.02)
		&& FMath::IsNearlyEqual(Sample.SmoothedZ, 8., 0.02));
	Box->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Box = Step(20.);
	Check(0., 8., -1., 0.);
	TestTrue(TEXT("An obstacle raises a swing target independently of its share"),
		FMath::IsNearlyEqual(Sample.RequestedZ, 20., 0.1) && !Sample.SupportAnkle.IsSet());
	Box->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Box = Step(30.);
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
				Previous += (Target - Previous) * Speed / Rate;
				TestTrue(FString::Printf(TEXT("%d Hz, rate %.1f, target %.2f cm, expected %.3f, got %.3f"),
					Rate, Speed, Target, Previous, IK->GetLastBodySupportZ()),
					FMath::IsNearlyEqual(IK->GetLastBodySupportZ(), Previous, 0.02));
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
		TGuardValue<float> Pelvis(IK->PelvisInterpolationSpeed, 20.f);
		TGuardValue<float> Feet(IK->FeetInterpolationSpeed, 15.f);
		const double Limit = 84. * IK->MaximumLegIKReachPercent / 100.;
		const auto& Lower = IK->GetLastSweep(true);
		Params.bResetLegInterpolation = true;
		const auto Weighted = Check(0., 0., 0.5, 22.5);
		const double ReleasedZ = Lower.LimitedZ;
		const double ReachOnlyZ = 72. + 22.5 - Limit;
		TestTrue(TEXT("A lighter foot can release even when both feet could reach from a lower pelvis"),
			FMath::IsNearlyEqual(Weighted.RootTransform.GetLocation().Z, 22.5, 0.02)
			&& FMath::IsNearlyEqual(ReleasedZ, (ReachOnlyZ + 22.5) * 0.5, 0.01)
			&& FMath::IsNearlyEqual(Sample.LimitedZ, 30., 0.02)
			&& Weighted.PelvisTravel.IsSet()
			&& FMath::IsNearlyEqual(Weighted.PelvisTravel->MaxZ, Limit - 72. + 30. - 22.5, 0.02));
		Check(0., 0., -1., 0.);
		TestTrue(TEXT("The returning sole interpolates from the reach-limited height"),
			FMath::IsNearlyEqual(Lower.SmoothedZ, ReleasedZ * (1. - 15. / Rate), 0.02)
			&& FMath::IsNearlyEqual(Lower.LimitedZ, Lower.SmoothedZ, 0.02));
		Params.bResetLegInterpolation = true;
		const auto Swing = Check(0., 8., 0.5, 22.5);
		TestTrue(TEXT("Primary swing does not let the light foot constrain body or VR travel"),
			FMath::IsNearlyEqual(Swing.RootTransform.GetLocation().Z, 22.5, 0.02)
			&& !Swing.PelvisTravel.IsSet() && !Swing.Support.RightAnkle.IsSet());
		Params.bResetLegInterpolation = true;
		const auto Equal = Check(0., 0., 0., 15.);
		TestTrue(TEXT("Equal weights in motion release pelvis and view travel"),
			FMath::IsNearlyEqual(Equal.RootTransform.GetLocation().Z, 15., 0.02) && !Equal.PelvisTravel.IsSet()
			&& FMath::IsNearlyEqual(Lower.LimitedZ, 72. + 15. - Limit, 0.01));
		Params.bResetLegInterpolation = true;
		Check(0., 0., std::numeric_limits<float>::quiet_NaN(), 15.);
		TestTrue(TEXT("Invalid balance adds no early lift"), FMath::IsNearlyEqual(Lower.LimitedZ, 72. + 15. - Limit, 0.01));

		// Hold a 10 cm gap between reach at the box and body support, on either side.
		for (bool bLeft : {true, false})
			for (FVector2D Case : {FVector2D(0.25, 1.5625), FVector2D(0.5, 5.), FVector2D(0.75, 8.4375), FVector2D(1., 10.)})
			{
				Prepare(Lane, 0., 0.);
				if (!bLeft)
					Swap(Params.LeftFoot, Params.RightFoot);
				auto& Light = bLeft ? Params.LeftFoot : Params.RightFoot;
				Light.Geometry->Hip.Z = 8. + Limit - 10.;
				Params.BodyBalance = bLeft ? Case.X : -Case.X;
				Params.bResetLegInterpolation = true;
				const double Expected = 15. * (1. + Case.X) - 10. + Case.Y;
				for (int32 Frame = 0; Frame < 3; ++Frame)
				{
					const auto Result = IK->CalculateLegsIK(Params);
					Params.bResetLegInterpolation = false;
					const auto& Control = bLeft ? Result.LeftFootTransform : Result.RightFootTransform;
					const double SoleZ = Control.GetLocation().Z + Result.RootTransform.GetLocation().Z - 8.;
					const auto& Probe = IK->GetLastSweep(bLeft);
					TestTrue(FString::Printf(TEXT("Balance %.2f frame %d, sole %.3f expected %.3f"), Params.BodyBalance, Frame, SoleZ, Expected),
						FMath::IsNearlyEqual(SoleZ, Expected, 0.01) && FMath::IsNearlyEqual(Probe.LimitedZ, Expected, 0.01)
						&& Probe.SupportAnkle.IsSet() && FMath::IsNearlyZero(Probe.RequestedZ, 0.02));
				}
			}

		Params.bResetLegInterpolation = true;
		Check(0., 0., 0.5, 22.5);
		Params.LeftFoot.Geometry->Hip.X += 24.;
		const double DiagonalZ = 94.5 * (1. - Limit / FMath::Sqrt(94.5 * 94.5 + 24. * 24.));
		const auto Diagonal = IK->CalculateLegsIK(Params);
		TestTrue(TEXT("Reach uses the ankle XY at the box without moving the control sideways"),
			FMath::IsNearlyEqual(Lower.LimitedZ, (DiagonalZ + 22.5) * 0.5, 0.01)
			&& FMath::IsNearlyEqual(Diagonal.LeftFootTransform.GetLocation().X, -20., 0.01));
		Params.LeftFoot.Geometry->Hip = Params.LeftFoot.FootWorldTransform.GetLocation() + FVector::UpVector * 45.;
		const double PreviousZ = Lower.LimitedZ;
		IK->CalculateLegsIK(Params);
		TestTrue(TEXT("Regaining reach while still unloaded permits normal descent"),
			FMath::IsNearlyEqual(Lower.LimitedZ, PreviousZ * (1. - 15. / Rate), 0.01));
		IK->ResetLegInterpolation();
		Params.BodyBalance = 1.f;
		IK->CalculateLegsIK(Params);
		TestTrue(TEXT("Reset discards old lift on a reachable box even at zero load"), FMath::IsNearlyZero(Lower.LimitedZ, 0.01));
		Params.bResetLegInterpolation = true;
		Check(0., 0., 1., 30.);
		Check(0., 0., 0.5, 22.5);
		TestTrue(TEXT("Fading release preserves a higher interpolated sole"), FMath::IsNearlyEqual(Lower.LimitedZ, 30. * (1. - 15. / Rate), 0.01));
		const double BeforeStop = Lower.LimitedZ;
		TGuardValue<FVector> Stop(Movement->Velocity, FVector::ZeroVector);
		Check(0., 0., 1., 0.);
		TestTrue(TEXT("Stopping releases the early minimum on the first frame"),
			FMath::IsNearlyEqual(Lower.LimitedZ, BeforeStop * (1. - 15. / Rate), 0.01));
	}
	Box->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	{
		TGuardValue<float> ReachPercent(IK->MaximumLegIKReachPercent, 99.f);
		const double Limit = 84. * IK->MaximumLegIKReachPercent / 100.;
		Prepare(Lane, 0., 0.);
		for (auto* Foot : {&Params.LeftFoot, &Params.RightFoot})
			Foot->Geometry->Hip.Z = Foot->FootWorldTransform.GetLocation().Z + Limit + 8.;
		Params.bResetLegInterpolation = true;
		for (double Sign : {-1., 1.})
			for (FVector2D Case : {FVector2D(0., 0.), FVector2D(0.01, 0.002384), FVector2D(0.25, 1.25),
				FVector2D(0.5, 4.), FVector2D(0.75, 6.75), FVector2D(1., 8.)})
			{
				Params.BodyBalance = Sign * Case.X;
				const auto Result = IK->CalculateLegsIK(Params);
				const double Shift = Result.RootTransform.GetLocation().Z;
				TestTrue(FString::Printf(TEXT("Pelvis correction at %.2f equals %.3f cm"), Params.BodyBalance, Case.Y),
					FMath::IsNearlyEqual(Shift, -Case.Y, 0.01));
				for (bool bLeft : {true, false})
					TestTrue(TEXT("Final leg reach is independent of the partial pelvis release"),
						FMath::IsNearlyEqual(IK->GetLastSweep(bLeft).LimitedZ, 8. + Shift, 0.01));
				const auto& Travel = Result.PelvisTravel;
				TestTrue(TEXT("Local VR preserves the solved pelvis at zero and weights only additional travel"),
					Case.X == 0. ? !Travel.IsSet() : Travel.IsSet() && Travel->Constrain(0.) == 0.
					&& FMath::IsNearlyEqual(Travel->Constrain(8.), 8. - Case.Y, 0.01));
			}
	}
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
			Check(0., 0., 1., 25.);
			const double Height = IK->GetLastBodySupportZ();
			TestTrue(TEXT("Body advances from its previous world height"),
				FMath::IsNearlyEqual(Height, Previous + (25. - Previous) * 20. / Rate, 0.02));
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
		for (float Balance : {-0.5f, 0.f, 1.f, -1.f})
		{
			Params.BodyBalance = Balance;
			for (auto* Solver : {IK, VRIK})
			{
				const double Body = Solver->GetLastBodySupportZ();
				const double Foot = Solver->GetLastSweep(false).LimitedZ;
				const double Target = 15. * (1. + Balance);
				const double BodyStep = FMath::Min(1.f, Solver->PelvisInterpolationSpeed / Rate);
				const double FootStep = FMath::Min(1.f, Solver->FeetInterpolationSpeed / Rate);
				const auto Result = Solver->CalculateLegsIK(Params);
				TestTrue(TEXT("Both roles request the same support and planted targets"),
					FMath::IsNearlyEqual(Result.RequestedSupportZ, Target, 0.02)
					&& FMath::IsNearlyZero(Solver->GetLastSweep(true).RequestedZ, 0.02)
					&& FMath::IsNearlyEqual(Solver->GetLastSweep(false).RequestedZ, 30., 0.02));
				TestTrue(TEXT("Each component follows its own rates"),
					FMath::IsNearlyEqual(Solver->GetLastBodySupportZ(), Body + (Target - Body) * BodyStep, 0.02)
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
	const auto CheckRelease = [&](ULegsIKComponent& Solver, const TCHAR* Role)
	{
		const auto Legs = Solver.CalculateLegsIK(Params);
		const double SoleZ = Legs.LeftFootTransform.GetLocation().Z + Legs.RootTransform.GetLocation().Z - 8.;
		TestTrue(FString::Printf(TEXT("%s releases the same lower sole before alignment (%.3f cm)"), Role, SoleZ),
			FMath::IsNearlyEqual(SoleZ, 16.92, 0.02));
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
		const auto Gait = [&](float Speed, FVector Expected)
		{
			Evaluate(FVector(Speed, 0., 0.));
			TestTrue(TEXT("Locomotion samples the supplied velocity"), FMath::IsNearlyEqual(Locomotion->GetSpeed(), Speed));
			const FVector Actual(Read(TEXT("Stride")), Read(TEXT("Walkrun")), Read(TEXT("PlayRate")));
			TestTrue(FString::Printf(TEXT("%s gait at %.1f is %s, expected %s"), *PlayerClass->GetName(), Speed, *Actual.ToString(), *Expected.ToString()),
				Actual.Equals(Expected, 0.002));
		};

		TestEqual(TEXT("Authored walk reference"), Read(TEXT("AnimWalkingSpeed")), 150.f);
		TestEqual(TEXT("Authored run reference"), Read(TEXT("AnimRunningSpeed")), 350.f);
		auto* AuthoredCurve = Cast<UCurveFloat>(CurveProperty->GetObjectPropertyValue_InContainer(Anim));
		auto* AuthoredRunCurve = Cast<UCurveFloat>(RunCurveProperty->GetObjectPropertyValue_InContainer(Anim));
		if (!TestNotNull(TEXT("Walking stride curve is assigned on the AnimBP"), AuthoredCurve)
			|| !TestNotNull(TEXT("Running stride curve is assigned on the AnimBP"), AuthoredRunCurve))
			return false;
		Gait(0.f, FVector::ZeroVector);
		Gait(37.5f, FVector(0.5, 0., 0.5));
		Gait(149.f, FVector(AuthoredCurve->GetFloatValue(149.f / 150.f), 0.,
			(149.f / 150.f) / AuthoredCurve->GetFloatValue(149.f / 150.f)));
		Gait(150.f, FVector(1., 0., 1.));
		Gait(151.f, FVector(151. / 350., 1., 1.));
		Gait(250.f, FVector(250. / 350., 1., 1.));
		Gait(300.f, FVector(300. / 350., 1., 1.));
		Gait(350.f, FVector(1., 1., 1.));
		Gait(420.f, FVector(1., 1., 1.2));
		auto* FullRunStride = NewObject<UCurveFloat>(Anim);
		FullRunStride->FloatCurve.AddKey(0.f, 1.f);
		RunCurveProperty->SetObjectPropertyValue_InContainer(Anim, FullRunStride);
		Gait(250.f, FVector(1., 1., 250. / 350.));
		RunCurveProperty->SetObjectPropertyValue_InContainer(Anim, nullptr);
		Gait(250.f, FVector(250. / 350., 1., 1.));
		RunCurveProperty->SetObjectPropertyValue_InContainer(Anim, AuthoredRunCurve);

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

		const auto CheckRates = [&](float Speed, float ExpectedRate)
		{
			Evaluate(FVector(Speed, 0., 0.));
			TestTrue(TEXT("Standing forward player reads the shared PlayRate"),
				FMath::IsNearlyEqual(StandingPlayer->GetPlayRate(), ExpectedRate));
			TestTrue(TEXT("Crouching forward player reads the shared PlayRate"),
				FMath::IsNearlyEqual(CrouchingPlayer->GetPlayRate(), ExpectedRate));
			TestTrue(TEXT("Both active nodes receive the same stride"),
				FMath::IsNearlyEqual(StandingPlayer->GetPosition().X, CrouchingPlayer->GetPosition().X));
			TestEqual(TEXT("Crouch remains on its single gait row"), CrouchingPlayer->GetPosition().Y, 0.);
		};
		CheckRates(300.f, 1.f);
		CheckRates(420.f, 1.2f);
		CheckRates(0.f, 0.f);

		for (int32 Frame = 0; Frame < 90; ++Frame)
			Evaluate(FVector(150., 0., 0.));
		for (const float Speed : {151.f, 150.f, 151.f, 150.f})
		{
			bool bMixed = false;
			const float ExpectedWalkrun = Speed > 150.f ? 1.f : 0.f;
			for (int32 Frame = 0; Frame < 90; ++Frame)
			{
				Evaluate(FVector(Speed, 0., 0.));
				const double FilteredGait = StandingPlayer->GetFilteredPosition().Y;
				bMixed |= FilteredGait > 0.01 && FilteredGait < 0.99;
			}
			TestEqual(TEXT("Raw gait stays binary"), Read(TEXT("Walkrun")), ExpectedWalkrun);
			TestTrue(TEXT("The Standing Blend Space travels through intermediate weights"), bMixed);
			TestTrue(TEXT("The smoothed gait settles at the endpoint"),
				FMath::IsNearlyEqual(StandingPlayer->GetFilteredPosition().Y, double(ExpectedWalkrun), 0.01));
		}

		if (auto* RoomScale = Cast<URoomScaleMovementComponent>(Movement))
		{
			float MinCrouch = 1.f;
			float MaxCrouch = 0.f;
			for (const float Height : {162.f, 147.f, 102.f, 162.f})
			{
				FRoomScaleMovementTestAccess::ReceiveTrackingState(RoomScale, 1, Height);
				CheckRates(150.f, 1.f);
				if (Height == 147.f)
					CheckRates(250.f, 1.f);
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
		Gait(250.f, FVector::ZeroVector);
		Scale->SetPropertyValue_InContainer(Player, 2.f);
		Gait(500.f, FVector(250. / 350., 1., 1.));
		Scale->SetPropertyValue_InContainer(Player, 1.f);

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
		Gait(250.f, FVector(250. / 350., 1., 1.));
		Movement->StopSprint();
		Gait(250.f, FVector(250. / 350., 1., 1.));

		const auto* SlopeProperty = FindFProperty<FObjectProperty>(Anim->GetClass(), TEXT("SlopeStrideCurve"));
		const auto* HalfLife = FindFProperty<FFloatProperty>(Anim->GetClass(), TEXT("SlopeHalfLife"));
		auto* SlopeCurve = LoadObject<UCurveFloat>(nullptr, TEXT("/Game/PlayerAnimation/Curves/C_StrideScaleBySlope.C_StrideScaleBySlope"));
		if (!TestTrue(TEXT("Both graphs use the shared slope curve"), SlopeCurve
			&& HalfLife
			&& SlopeProperty
			&& SlopeProperty->GetObjectPropertyValue_InContainer(Anim) == SlopeCurve))
			return false;
		TestEqual(TEXT("Slope smoothing half-life in seconds"), Read(TEXT("SlopeHalfLife")), 0.06f);
		for (FVector2D Key : {FVector2D(0., 1.), FVector2D(15., 0.95), FVector2D(22.5, 0.875),
			FVector2D(30., 0.8), FVector2D(45., 0.7), FVector2D(60., 0.7)})
			TestTrue(TEXT("Slope scale uses linear keys and holds beyond 45 degrees"),
				FMath::IsNearlyEqual(SlopeCurve->GetFloatValue(Key.X), Key.Y, 0.0001));

		const FVector RampCenter(Origin.X, Origin.Y, 20.);
		auto* Ramp = BodySupportFixture::AddBox(*Player, RampCenter, FVector(100., 100., 4.), FRotator(30., 0., 0.), ECC_Visibility);
		for (int32 Hz : {60, 90})
		{
			Gait(0.f, FVector::ZeroVector);
			float Previous = 1.f;
			for (int32 Index = 1; Index <= Hz / 2; ++Index)
			{
				Evaluate(FVector(150., 0., 0.), 1.f / Hz);
				const float Expected = 0.8f + 0.2f * FMath::Exp2(-Index / (Hz * 0.06f));
				TestTrue(TEXT("Only slope eases monotonically in animation time"),
					Read(TEXT("Stride")) <= Previous && FMath::IsNearlyEqual(Read(TEXT("Stride")), Expected, 0.0001f));
				Previous = Read(TEXT("Stride"));
			}
			Evaluate(FVector(250., 0., 0.), 0.f);
			TestTrue(TEXT("The base gait changes without smoothing or an extra filter step"),
				FMath::IsNearlyEqual(Read(TEXT("Stride")), Previous * 250.f / 350.f, 0.002f));
			Evaluate(FVector(0., 150., 0.), 0.06f);
			TestTrue(TEXT("Returning to a contour eases toward one"), FMath::IsNearlyEqual(Read(TEXT("Stride")), 0.9f, 0.002f));
		}
		Gait(0.f, FVector::ZeroVector);
		Evaluate(FVector(150., 0., 0.), 0.06f);
		TestTrue(TEXT("One half-life after a stop starts from neutral"), FMath::IsNearlyEqual(Anim->GetStride(), 0.9f, 0.002f));
		Locomotion->ResetTravelSlope();
		Evaluate(FVector(150., 0., 0.), 0.06f);
		TestTrue(TEXT("Reset between animation updates clears history"), FMath::IsNearlyEqual(Anim->GetStride(), 0.9f, 0.002f));
		Anim->NativeInitializeAnimation();
		Evaluate(FVector(150., 0., 0.), 0.06f);
		TestTrue(TEXT("Animation reinitialization clears grade history"), FMath::IsNearlyEqual(Anim->GetStride(), 0.9f, 0.002f));

		HalfLife->SetPropertyValue_InContainer(Anim, 0.f);
		Gait(150.f, FVector(0.8, 0., 1.25));
		Gait(250.f, FVector(0.8 * 250. / 350., 1., 1.25));
		Gait(420.f, FVector(0.8, 1., 1.5));
		CheckRates(150.f, 1.25f);
		CheckRates(250.f, 1.25f);
		Scale->SetPropertyValue_InContainer(Player, 2.f);
		Gait(300.f, FVector(0.8, 0., 1.25));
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
		Gait(150.f, FVector(1., 0., 1.));
		auto* Override = NewObject<UCurveFloat>(Anim);
		SlopeProperty->SetObjectPropertyValue_InContainer(Anim, Override);
		for (float Value : {0.f, -1.f, 2.f, UE_SMALL_NUMBER, std::numeric_limits<float>::quiet_NaN()})
		{
			Override->FloatCurve.Reset();
			Override->FloatCurve.AddKey(30.f, Value);
			Gait(150.f, FVector(1., 0., 1.));
			Gait(250.f, FVector(250. / 350., 1., 1.));
			TestTrue(TEXT("Curve overrides are tested on a valid slope"), Locomotion->GetTravelSlope().Degrees.IsSet());
		}
		Override->FloatCurve.Reset();
		Override->FloatCurve.AddKey(30.f, 0.5f);
		Gait(150.f, FVector(0.5, 0., 2.));
		Gait(250.f, FVector(0.5 * 250. / 350., 1., 2.));
		SlopeProperty->SetObjectPropertyValue_InContainer(Anim, SlopeCurve);
		Gait(150.f, FVector(0.8, 0., 1.25));
		if (auto* RoomScale = Cast<URoomScaleMovementComponent>(Movement))
			for (float Height : {147.f, 102.f, 162.f})
			{
				FRoomScaleMovementTestAccess::ReceiveTrackingState(RoomScale, 1, Height);
				CheckRates(150.f, 1.25f);
				CheckRates(250.f, 1.25f);
			}
		Movement->SetMovementMode(MOVE_Falling);
		Gait(150.f, FVector(1., 0., 1.));
		HalfLife->SetPropertyValue_InContainer(Anim, 0.06f);
		Ramp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Movement->SetMovementMode(MOVE_Walking);
		Gait(0.f, FVector::ZeroVector);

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
	UAnimSequence* Source = LoadObject<UAnimSequence>(nullptr, TEXT("/Game/PlayerAnimation/Locomotion/Loop/ALS_N_Walk_F.ALS_N_Walk_F"));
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
	const auto Response = [&](float BodySpeed, float FootSpeed)
	{
		TGuardValue<float> Body(IK->PelvisInterpolationSpeed, BodySpeed);
		TGuardValue<float> Foot(IK->FeetInterpolationSpeed, FootSpeed);
		Step->SetCollisionResponseToChannel(ECC_Visibility, ECR_Ignore);
		Params.bResetLegInterpolation = true;
		IK->CalculateLegsIK(Params);
		Step->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
		Params.bResetLegInterpolation = false;
		const auto Legs = IK->CalculateLegsIK(Params);
		TestTrue(TEXT("VR terrain follows the pelvis rate on a level step"),
			FMath::IsNearlyEqual(Legs.ViewSupportZ.Get(-1.), IK->GetLastBodySupportZ(), 0.02));
		return FVector2D(IK->GetLastBodySupportZ(), IK->GetLastSweep(true).SmoothedZ);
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
	}

	TGuardValue<float> FrameDelta(Scene.World->DeltaTimeSeconds, BodyTestDeltaSeconds());
	Params.bResetLegInterpolation = true;
	const FLegsIKData Before = IK->CalculateLegsIK(Params);
	Params.bResetLegInterpolation = false;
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
	IK->CalculateLegsIK(Params);
	TestTrue(TEXT("Changing mesh base preserves a settled world sole"), FMath::IsNearlyEqual(IK->GetLastSweep(true).SmoothedZ, 25., 0.1));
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
		Settled.Support.LeftAnkle.IsSet() && FMath::IsNearlyZero(IK->GetLastSweep(true).SmoothedZ, 0.1));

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

#endif
