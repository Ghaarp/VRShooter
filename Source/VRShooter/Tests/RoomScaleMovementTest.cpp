#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "AssetCompilingManager.h"
#include "Tests/RoomScaleTestTypes.h"
#include "Tests/BodySupportFixture.h"
#include "Animation/UE5Skeleton/ControlRig/BodyRigSupport.h"
#include "Player/Component/Locomotion/RoomScaleMovementComponent.h"
#include "Player/Component/Locomotion/LocomotionComponent.h"
#include "Player/Component/Locomotion/VRLocomotionSettings.h"
#include "Animation/UE5Skeleton/Locomotion/LocomotionAnimation.h"
#include "Curves/CurveFloat.h"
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
#include "Player/Component/IK/BodyIKHelper.h"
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

	explicit FRoomScaleWorld(bool bUseConfiguredBody = false)
	{
		const FName Name = MakeUniqueObjectName(GetTransientPackage(), UWorld::StaticClass());
		const auto Settings = UWorld::InitializationValues().CreatePhysicsScene(true).CreateNavigation(false).CreateAISystem(false);
		World = UWorld::CreateWorld(EWorldType::Game, false, Name, nullptr, true, ERHIFeatureLevel::Num, &Settings);
		GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
		World->InitializeActorsForPlay(FURL());
		AddBox(FVector(0., 0., -50.), FVector(5000., 5000., 50.));
		Player = World->SpawnActor<ARoomScaleTestPlayer>(FVector(0., 0., 98.), FRotator::ZeroRotator);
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

	bool SetUpTrackedWrists(FAutomationTestBase& Test)
	{
		const UClass* PlayerClass = LoadClass<AVRPlayer>(nullptr, TEXT("/Game/Player/BP_VRPlayer.BP_VRPlayer_C"));
		if (!Test.TestNotNull(TEXT("The player Blueprint loads"), PlayerClass))
			return false;
		auto* Template = PlayerClass->GetDefaultObject<AVRPlayer>()->GetVRBodyMesh();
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
	const auto* DesktopIK = Desktop->FindComponentByClass<UBodyIKHelper>();
	const auto* VRIK = Scene.Player->FindComponentByClass<UBodyIKHelper>();
	if (!TestTrue(TEXT("Body IK is configured on both playable pawns"), DesktopIK && VRIK))
		return false;

	TGuardValue<uint64> FrameGuard(GFrameCounter, GFrameCounter);
	const auto Tick = [&]
	{
		++GFrameCounter;
		Scene.World->Tick(LEVELTICK_All, 1.f / 90.f);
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
	double BriefSupportDelta = 0.;
	Cover->SetCollisionResponseToChannel(ECC_Visibility, ECR_Ignore);
	for (int32 Frame = 0; Frame < 4; ++Frame)
	{
		Tick();
		BriefSupportDelta = FMath::Max(BriefSupportDelta, FMath::Abs(Scene.Camera->GetComponentLocation().Z - ViewBefore));
	}
	Cover->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
	for (int32 Frame = 0; Frame < 30; ++Frame)
	{
		Tick();
		BriefSupportDelta = FMath::Max(BriefSupportDelta, FMath::Abs(Scene.Camera->GetComponentLocation().Z - ViewBefore));
	}
	TestTrue(TEXT("A brief change of contact does not start a camera correction"), BriefSupportDelta < 0.02);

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
	const double TotalDrop = ViewBefore - Previous;
	AddInfo(FString::Printf(TEXT("VR split support view: %.3f cm total drop, %.3f cm maximum frame drop, %.3f cm maximum reversal, %.5f cm socket error"),
		TotalDrop, LargestDrop, LargestRise, LargestSocketError));
	for (const bool bLeft : {true, false})
	{
		const auto& Probe = VRIK->GetLastTerrainProbe(bLeft);
		AddInfo(FString::Printf(TEXT("VR %s terrain probe: %s to %s, hit=%d, surface Z=%.3f cm"),
			bLeft ? TEXT("left") : TEXT("right"), *Probe.Start.ToCompactString(), *Probe.End.ToCompactString(),
			Probe.Hit.IsValidBlockingHit(), Probe.Hit.ImpactPoint.Z));
	}
	TestTrue(TEXT("The capsule remains at its original height"), FMath::IsNearlyEqual(Scene.Player->GetActorLocation().Z, CapsuleBefore, 0.1));
	TestTrue(TEXT("Stationary VR makes a smooth, monotonic correction"), TotalDrop > 10. && LargestDrop < 1. && LargestRise < 0.02);
	TestTrue(TEXT("Local VR uses the same-frame solved socket throughout the transition"), LargestSocketError < 0.02);
	return true;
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
	auto* IK = Desktop->FindComponentByClass<UBodyIKHelper>();
	if (!TestNotNull(TEXT("Desktop Body IK helper"), IK))
		return false;

	TGuardValue<uint64> FrameGuard(GFrameCounter, GFrameCounter);
	for (int32 Frame = 0; Frame < 60; ++Frame)
	{
		++GFrameCounter;
		Scene.World->Tick(LEVELTICK_All, 1.f / 90.f);
	}
	auto* Movement = Desktop->GetCharacterMovement();
	if (!TestTrue(TEXT("The capsule is supported by the ramp"), Movement->IsMovingOnGround()
		&& Movement->CurrentFloor.HitResult.GetComponent() == Ramp))
		return false;
	Movement->Velocity = FVector(-150., 0., 0.);

	FIKParams Params;
	Params.MeshTransform = Desktop->GetMesh()->GetComponentTransform();
	const FVector Base = Params.MeshTransform.GetLocation();
	Params.AnimatedRootZ = Base.Z;
	const FVector Top = Center + Rotation.RotateVector(FVector(0., 0., 12.));
	const auto PlaneZ = [&Top, &Rotation](double X)
	{
		return Top.Z + (X - Top.X) * FMath::Tan(FMath::DegreesToRadians(Rotation.Pitch));
	};
	const double LeftZ = PlaneZ(Base.X - 12.);
	const double RightZ = PlaneZ(Base.X + 28.);
	const auto PrepareFoot = [&Base](FSocketParams& Foot, double Side, double SurfaceZ)
	{
		const FVector Ankle(Base.X + Side * 20., Base.Y + Side * 16., SurfaceZ + 8.);
		Foot.FootWorldTransform.SetLocation(Ankle);
		Foot.FootLocalTransform.SetLocation(Ankle - Base);
		Foot.Geometry = FLegIKGeometry{Ankle + FVector(0., 0., 72.), FVector(8., 0., -8.), 42., 42.};
	};
	PrepareFoot(Params.LeftFoot, -1., LeftZ);
	PrepareFoot(Params.RightFoot, 1., RightZ);
	const auto* Pelvis = FindFProperty<FStructProperty>(UBodyIKHelper::StaticClass(), TEXT("Pelvis"))->ContainerPtrToValuePtr<FIKData>(IK);
	const double Offset = FindFProperty<FFloatProperty>(UBodyIKHelper::StaticClass(), TEXT("DefaultPelvisOffset"))->GetPropertyValue_InContainer(IK);
	const auto PreferredHeight = [&]() { return Base.Z + Pelvis->TargetOffset - Offset; };
	for (const float Balance : {-0.75f, 0.f, 0.75f})
	{
		Params.BodyBalance = Balance;
		const auto Legs = IK->CalculateLegsIK(Params);
		TestTrue(TEXT("Preferred height uses the curve weight and the two sole samples"),
			FMath::IsNearlyEqual(PreferredHeight(), FMath::Lerp(LeftZ, RightZ, (1. + Balance) / 2.), 0.01));
		const auto& Contact = Balance <= 0.f ? Legs.Support.LeftAnkle : Legs.Support.RightAnkle;
		TestTrue(TEXT("Dominant contact puts the sole on its sampled plane"), Contact.IsSet()
			&& FMath::IsNearlyEqual(Contact->Z - 8., Balance <= 0.f ? LeftZ : RightZ, 0.01));
	}
	const FVector PreviousHit = IK->GetLastSweep(true).Hit.ImpactPoint;
	const double PreviousPreferred = PreferredHeight();
	Params.LeftFoot.FootWorldTransform.SetRotation(FRotator(0., 90., 0.).Quaternion());
	IK->CalculateLegsIK(Params);
	TestTrue(TEXT("Changing box yaw moved the sweep impact"), FVector::Dist2D(PreviousHit, IK->GetLastSweep(true).Hit.ImpactPoint) > 0.1);
	TestTrue(TEXT("A different impact on the plane preserves the height under the sole"), FMath::IsNearlyEqual(PreferredHeight(), PreviousPreferred, 0.01));

	Params.RightFoot.FootWorldTransform.AddToTranslation(FVector(0., 0., 30.));
	const auto DuringSwing = IK->CalculateLegsIK(Params);
	TestTrue(TEXT("A raised foot remains free while the other can be planted"), DuringSwing.Support.LeftAnkle.IsSet()
		&& !DuringSwing.Support.RightAnkle.IsSet());
	PrepareFoot(Params.RightFoot, 1., RightZ);
	Params.BodyBalance = -0.75f;
	Params.LeftFoot.Geometry->Hip.X += 100.;
	const auto OneValidSupport = IK->CalculateLegsIK(Params);
	TestTrue(TEXT("A single reachable contact gets the full weight"), OneValidSupport.Support.RightAnkle.IsSet()
		&& FMath::IsNearlyEqual(PreferredHeight(), RightZ, 0.01));
	PrepareFoot(Params.LeftFoot, -1., LeftZ);
	Params.BodyBalance = 0.75f;
	const auto WithBothContacts = IK->CalculateLegsIK(Params);

	Ramp->SetCollisionResponseToChannel(ECC_Visibility, ECR_Ignore);
	const auto WithoutSupport = IK->CalculateLegsIK(Params);
	TestTrue(TEXT("Missing hits fall back to the movement floor"), !WithoutSupport.Support.LeftAnkle.IsSet()
		&& !WithoutSupport.Support.RightAnkle.IsSet() && FMath::IsNearlyEqual(PreferredHeight(), PlaneZ(Base.X), 0.01));
	TestTrue(TEXT("Loss of contact preserves continuity"),
		FMath::Abs(WithoutSupport.RootTransform.GetLocation().Z - WithBothContacts.RootTransform.GetLocation().Z) <= 1.);
	Ramp->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
	const auto Recovered = IK->CalculateLegsIK(Params);
	TestTrue(TEXT("Recovered contact resumes the curve and eases the root"), Recovered.Support.RightAnkle.IsSet()
		&& FMath::IsNearlyEqual(PreferredHeight(), PreviousPreferred, 0.01)
		&& FMath::Abs(Recovered.RootTransform.GetLocation().Z - WithoutSupport.RootTransform.GetLocation().Z) <= 1.);

	const auto* Left = FindFProperty<FStructProperty>(UBodyIKHelper::StaticClass(), TEXT("Left"))->ContainerPtrToValuePtr<FIKData>(IK);
	const auto* Right = FindFProperty<FStructProperty>(UBodyIKHelper::StaticClass(), TEXT("Right"))->ContainerPtrToValuePtr<FIKData>(IK);
	for (int32 Frame = 0; Frame < 90; ++Frame)
		IK->CalculateLegsIK(Params);
	const double PlantedRightZ = Right->OffsetInterpolated;
	TestTrue(TEXT("The right ankle settles on the ramp before the capsule moves"), FMath::IsNearlyEqual(PlantedRightZ, RightZ + 8., 0.02));
	Params.MeshTransform.AddToTranslation(FVector(0., 0., 4.));
	Params.AnimatedRootZ = Base.Z + 4.;
	const auto Continued = IK->CalculateLegsIK(Params);
	TestTrue(TEXT("A continuing contact preserves the settled world ankle height"), Continued.Support.RightAnkle.IsSet()
		&& FMath::IsNearlyEqual(double(Right->OffsetInterpolated), PlantedRightZ, 0.02));
	const double PreviousLeftZ = Left->OffsetInterpolated;
	Params.MeshTransform.AddToTranslation(FVector(0., 0., 4.));
	Params.AnimatedRootZ = Base.Z + 8.;
	Params.BodyBalance = -0.75f;
	const auto Handoff = IK->CalculateLegsIK(Params);
	TestTrue(TEXT("A handoff during the capsule step starts at the previous world ankle height"), Handoff.Support.LeftAnkle.IsSet()
		&& FMath::IsNearlyEqual(double(Left->OffsetInterpolated), PreviousLeftZ, 0.02));

	// Hold the pose and move the reported floor between two levels to measure the authored response.
	Ramp->SetCollisionResponseToChannel(ECC_Visibility, ECR_Ignore);
	Desktop->GetMesh()->SetComponentTickEnabled(false);
	Movement->SetComponentTickEnabled(false);
	Movement->StopMovementImmediately();
	auto& FloorHit = Movement->CurrentFloor.HitResult;
	FloorHit.ImpactNormal = FVector::UpVector;
	for (const int32 Rate : {60, 90})
	{
		FloorHit.ImpactPoint.Z = Base.Z;
		Params.bResetLegInterpolation = true;
		IK->CalculateLegsIK(Params);
		Params.bResetLegInterpolation = false;
		for (const double Rise : {25., -25.})
		{
			const double Target = FloorHit.ImpactPoint.Z + Rise + Offset;
			FloorHit.ImpactPoint.Z += Rise;
			bool bOvershot = false;
			double PreviousZ = Pelvis->Offset;
			for (int32 Frame = 0; Frame < Rate / 5; ++Frame)
			{
				++GFrameCounter;
				Scene.World->Tick(LEVELTICK_All, 1.f / Rate);
				IK->CalculateLegsIK(Params);
				bOvershot |= (Target - PreviousZ) * (Target - Pelvis->Offset) < -0.001;
				PreviousZ = Pelvis->Offset;
			}
			const double Remaining = FMath::Abs(Target - Pelvis->Offset);
			AddInfo(FString::Printf(TEXT("Desktop terrain response at %d Hz, %.0f cm: %.3f cm remaining after 0.20 s"), Rate, Rise, Remaining));
			TestTrue(TEXT("The authored pelvis response closes 90 percent of the step without overshoot"), Remaining <= 2.5 && !bOvershot);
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
	FRoomScaleWorld Scene(true);
	auto* Mesh = Scene.Player->GetVRBodyMesh();
	const FVector2D Heights = FRoomScaleMovementTestAccess::GetIdleViewHeights(Scene.Movement);
	AddInfo(FString::Printf(TEXT("Calibrated VR view heights crouch=%.3f stand=%.3f cm"), Heights.X, Heights.Y));
	if (!TestTrue(TEXT("VR defaults configure mesh-owned Body IK"), Mesh->UsesMeshBodyRig())
		|| !TestTrue(TEXT("Both saved idle poses were sampled"), Heights.X > 0. && Heights.Y > Heights.X)
		|| !Scene.SetUpTrackedWrists(*this))
		return false;
	TestTrue(TEXT("Physical midpoint gives a half standing blend"),
		FMath::IsNearlyEqual(Scene.Movement->CalculateStandingFraction((Heights.X + Heights.Y) * 0.5), 0.5f, 0.00001f));

	TGuardValue<uint64> FrameGuard(GFrameCounter, GFrameCounter);
	const auto* Body = Scene.Player->FindComponentByClass<UBodyIKHelper>();
	const auto Tick = [&](float MoveInput = 0.f)
	{
		if (MoveInput > 0.f)
			Scene.Player->AddMovementInput(FVector::ForwardVector * MoveInput);
		++GFrameCounter;
		Scene.World->Tick(LEVELTICK_All, 1.f / 90.f);
	};
	const auto ViewHeight = [&]
	{
		const auto* Capsule = Scene.Player->GetCapsuleComponent();
		return Scene.Camera->GetComponentLocation().Z - Capsule->GetComponentLocation().Z + Capsule->GetScaledCapsuleHalfHeight();
	};

	const double StandingHeight = FMath::Lerp(Heights.X, Heights.Y, 0.85);
	Scene.Player->TrackingPose.SetLocation(FVector(0., 0., StandingHeight));
	double MaxSocketError = 0.;
	double MinHeight = TNumericLimits<double>::Max();
	double MaxHeight = TNumericLimits<double>::Lowest();
	double WalkSpeed = 0.;
	double SprintSpeed = 0.;
	int32 IncorrectFrames = 0;
	for (int32 Frame = 0; Frame < 300; ++Frame)
	{
		const int32 PreviousLegSolves = Body->GetLegSolveCount();
		if (Frame == 150)
			TestTrue(TEXT("The calibrated standing posture permits sprint"), Scene.Movement->UpdateSprintInput(FVector2D(0., 1.), FVector2D(0., 1.), true));
		Tick(Frame < 150 ? 0.5f : 1.f);
		double& PeakSpeed = Frame < 150 ? WalkSpeed : SprintSpeed;
		PeakSpeed = FMath::Max(PeakSpeed, Scene.Movement->Velocity.Size2D());
		if (Frame < 50)
			continue;
		MinHeight = FMath::Min(MinHeight, ViewHeight());
		MaxHeight = FMath::Max(MaxHeight, ViewHeight());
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
	TestTrue(TEXT("Camera uses the current solved socket"), MaxSocketError < 0.02);
	TestTrue(TEXT("Gait cycles do not move the camera vertically"), MaxHeight - MinHeight < 0.1);
	TestTrue(TEXT("Standing camera follows the physical height"), FMath::Abs(MaxHeight - StandingHeight) < 0.1);

	Scene.Movement->StopMovementImmediately();
	const double CrouchingHeight = FMath::Lerp(Heights.X, Heights.Y, 0.2);
	Scene.Player->TrackingPose.SetLocation(FVector(0., 0., CrouchingHeight));
	for (int32 Frame = 0; Frame < 30; ++Frame)
		Tick();
	TestTrue(TEXT("Physical crouch still moves the camera to the new height"), FMath::Abs(ViewHeight() - CrouchingHeight) < 0.1);

	const FVector BeforeStep = Scene.Player->GetActorLocation();
	const double BaseViewZ = Scene.Camera->GetComponentLocation().Z;
	constexpr double StepHeight = 8.;
	auto* Step = CastChecked<UBoxComponent>(Scene.AddBox(
		FVector(BeforeStep.X, BeforeStep.Y, StepHeight * 0.5), FVector(70., 70., StepHeight * 0.5))->GetRootComponent());
	Step->SetCollisionResponseToChannel(ECC_Pawn, ECR_Ignore);
	for (int32 Frame = 0; Frame < 60; ++Frame)
		Tick();
	TestTrue(TEXT("The support under both feet raises the view with the capsule held in place"),
		FMath::IsNearlyEqual(Scene.Camera->GetComponentLocation().Z - BaseViewZ, StepHeight, 0.1)
		&& FMath::IsNearlyEqual(Scene.Player->GetActorLocation().Z, BeforeStep.Z, 0.1));

	Step->SetCollisionResponseToChannel(ECC_Pawn, ECR_Block);
	Scene.Player->SetActorLocation(BeforeStep + FVector(0., 0., StepHeight));
	Tick();
	TestTrue(TEXT("Moving the capsule onto the same support avoids a second vertical step"),
		FMath::IsNearlyEqual(Scene.Camera->GetComponentLocation().Z - BaseViewZ, StepHeight, 0.2));

	Scene.Player->Jump();
	bool bJumped = false;
	for (int32 Frame = 0; Frame < 36; ++Frame)
	{
		Tick();
		bJumped |= Scene.Movement->IsFalling();
	}
	Scene.Player->StopJumping();
	TestTrue(TEXT("The capsule actually left the support"), bJumped);
	TestTrue(TEXT("During the jump the camera keeps the tracked height relative to the capsule"),
		FMath::IsNearlyEqual(ViewHeight(), CrouchingHeight, 0.1));

	UClass* Alternative = CreatePoseOnlyAnimationClass(Mesh->GetSkeletalMeshAsset()->GetSkeleton());
	if (!TestNotNull(TEXT("Independent Animation Blueprint"), Alternative))
		return false;
	Mesh->SetAnimInstanceClass(Alternative);
	const int32 PreviousLegSolves = Body->GetLegSolveCount();
	Tick();
	TestEqual(TEXT("Replacement graph keeps the component-owned Body solve"), Body->GetLegSolveCount(), PreviousLegSolves + 1);
	TestTrue(TEXT("Replacement graph keeps the current Hands solve"),
		Mesh->GetHandsRig() && Mesh->GetHandsRig()->GetLastSolveFrame() == GFrameCounter);
	TestTrue(TEXT("Replacement graph preserves the socket camera handoff"),
		FMath::IsNearlyEqual(Scene.Camera->GetComponentLocation().Z, Mesh->GetSocketLocation(Scene.Player->GetVRViewSocketName()).Z, 0.02));
	const double UnreachableHeight = Heights.Y + (Heights.Y - Heights.X);
	Scene.Player->TrackingPose.SetLocation(FVector(0., 0., UnreachableHeight));
	for (int32 Frame = 0; Frame < 90; ++Frame)
		Tick();
	TestTrue(TEXT("Planted legs constrain a head target above their reach"), ViewHeight() < UnreachableHeight - 1.);
	TestTrue(TEXT("The camera follows the reachable socket when legs constrain the pelvis"),
		FMath::IsNearlyEqual(Scene.Camera->GetComponentLocation().Z, Mesh->GetSocketLocation(Scene.Player->GetVRViewSocketName()).Z, 0.02));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVRViewPoseIndependenceTest, "VRShooter.Movement.RoomScale.ViewPoseIndependence",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FVRViewPoseIndependenceTest::RunTest(const FString& Parameters)
{
	FRoomScaleWorld Animated(true);
	FRoomScaleWorld Reference(true);
	UVRBodyMeshComponent* OtherMesh = Reference.Player->GetVRBodyMesh();
	UClass* Alternative = CreatePoseOnlyAnimationClass(OtherMesh->GetSkeletalMeshAsset()->GetSkeleton());
	if (!TestNotNull(TEXT("Pose-only Animation Blueprint"), Alternative))
		return false;
	OtherMesh->SetAnimInstanceClass(Alternative);

	for (FRoomScaleWorld* Scene : {&Animated, &Reference})
		Scene->Player->TrackingPose.SetLocation(FVector(0., 0., 150.));

	TGuardValue<uint64> FrameGuard(GFrameCounter, GFrameCounter);
	double LargestPoseDifference = 0.;
	double LargestCapsuleDifference = 0.;
	double LargestViewDifference = 0.;
	double LargestSocketError = 0.;
	const auto Advance = [&](double Input)
	{
		for (FRoomScaleWorld* Scene : {&Animated, &Reference})
		{
			if (Input != 0.)
				Scene->Player->AddMovementInput(FVector::ForwardVector * Input);
			++GFrameCounter;
			Scene->World->Tick(LEVELTICK_All, 1.f / 90.f);
			const double SocketZ = Scene->Player->GetVRBodyMesh()->GetSocketLocation(Scene->Player->GetVRViewSocketName()).Z;
			LargestSocketError = FMath::Max(LargestSocketError, FMath::Abs(Scene->Camera->GetComponentLocation().Z - SocketZ));
		}
		LargestCapsuleDifference = FMath::Max(LargestCapsuleDifference,
			FVector::Dist(Animated.Player->GetActorLocation(), Reference.Player->GetActorLocation()));
		LargestPoseDifference = FMath::Max(LargestPoseDifference, FMath::Abs(
			Animated.Player->GetVRBodyMesh()->GetUncenteredBodyViewLocation().Z - OtherMesh->GetUncenteredBodyViewLocation().Z));
		LargestViewDifference = FMath::Max(LargestViewDifference,
			FMath::Abs(Animated.Camera->GetComponentLocation().Z - Reference.Camera->GetComponentLocation().Z));
	};

	for (const double Input : {0.5, -0.5})
	{
		double Min = TNumericLimits<double>::Max();
		double Max = TNumericLimits<double>::Lowest();
		for (int32 Frame = 0; Frame < 240; ++Frame)
		{
			Advance(Input);
			if (Frame >= 60)
			{
				const double Height = Animated.Camera->GetComponentLocation().Z - Animated.Player->GetActorLocation().Z;
				Min = FMath::Min(Min, Height);
				Max = FMath::Max(Max, Height);
			}
		}
		TestTrue(TEXT("The view stays level across steady gait cycles"), Max - Min <= 0.1);
	}

	for (FRoomScaleWorld* Scene : {&Animated, &Reference})
		Scene->Movement->StopMovementImmediately();
	for (int32 Frame = 0; Frame < 30; ++Frame)
		Advance(0.);

	const auto* GroundIK = Animated.Player->FindComponentByClass<UBodyIKHelper>();
	const FBodyIKSweepSample Left = GroundIK->GetLastSweep(true);
	const FBodyIKSweepSample Right = GroundIK->GetLastSweep(false);
	auto* AnimatedCover = BodySupportFixture::AddStep(*Animated.Player, Left, Right, 0., true);
	auto* ReferenceCover = BodySupportFixture::AddStep(*Reference.Player, Left, Right, 0., true);
	for (int32 Frame = 0; Frame < 90; ++Frame)
		Advance(0.);

	const double CoveredViewZ = Animated.Camera->GetComponentLocation().Z;
	for (UBoxComponent* Cover : {AnimatedCover, ReferenceCover})
		Cover->SetCollisionResponseToChannel(ECC_Visibility, ECR_Ignore);

	float& Percent = GetMutableDefault<UVRLocomotionSettings>()->MaximumLegIKReachPercent;
	const float DefaultPercent = Percent;
	TGuardValue<float> ReachGuard(Percent, DefaultPercent);
	for (const float Value : {98.f, 99.f, 100.f})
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
		TestTrue(TEXT("The VR obstacle fixture exercises a capped ankle"), bLimitedAnkle);
	}
	Percent = DefaultPercent;
	for (int32 Frame = 0; Frame < 120; ++Frame)
		Advance(0.);

	const double ObstacleDrop = CoveredViewZ - Animated.Camera->GetComponentLocation().Z;
	AddInfo(FString::Printf(TEXT("Pose comparison: %.3f cm input pose difference, %.5f cm capsule error, %.5f cm view error, %.5f cm socket error, %.3f cm obstacle drop"),
		LargestPoseDifference, LargestCapsuleDifference, LargestViewDifference, LargestSocketError, ObstacleDrop));
	TestTrue(TEXT("The input poses actually differ"), LargestPoseDifference > 0.1);
	TestTrue(TEXT("The physical capsule traces match"), LargestCapsuleDifference < 0.01);
	TestTrue(TEXT("The camera trajectories agree across the two animation graphs"), LargestViewDifference <= 0.02);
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
	LargestPoseDifference = LargestCapsuleDifference = LargestViewDifference = LargestSocketError = 0.;
	for (int32 Frame = 0; Frame < 240; ++Frame)
		Advance(-0.5);
	const double Descent = BeforeDescent - Animated.Player->GetActorLocation().Z;
	AddInfo(FString::Printf(TEXT("VR ramp comparison: %.3f cm descent, %.3f cm pose difference, %.5f cm capsule error, %.5f cm view error, %.5f cm socket error"),
		Descent, LargestPoseDifference, LargestCapsuleDifference, LargestViewDifference, LargestSocketError));
	TestTrue(TEXT("The VR pawn descends the ramp with distinct base poses"), Descent > 30. && LargestPoseDifference > 0.1);
	TestTrue(TEXT("The physical capsule traces match on the ramp"), LargestCapsuleDifference < 0.01);
	TestTrue(TEXT("Camera Z on the ramp follows physical motion across both base poses"), LargestViewDifference <= 0.02);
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
	FRoomScaleWorld Scene;
	if (!Scene.SetUpTrackedWrists(*this))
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
		MaxBodyHeightError = FMath::Max(MaxBodyHeightError, FMath::Abs(CameraPosition.Z - Mesh->GetUncenteredBodyViewLocation().Z));
		MissingBodyFrames += Mesh->GetBodyPoseFrame() != GFrameCounter;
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
			const FVector Expected = Controller->GetRelativeLocation() - Scene.Player->TrackingPose.GetLocation();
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
	auto* Body = Scene.Player->FindComponentByClass<UBodyIKHelper>();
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
	FRoomScaleWorld Scene;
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
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FRoomScaleVerticalWristsTest, "VRShooter.Movement.RoomScale.VerticalWrists",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FRoomScaleVerticalWristsTest::RunTest(const FString& Parameters)
{
	FRoomScaleWorld Scene;
	if (!Scene.SetUpTrackedWrists(*this))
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
			PeakRise = FMath::Max(PeakRise, Scene.Player->GetActorLocation().Z - StartZ);
			MinIK = FMath::Min(MinIK, double(Scene.Player->GetIKOffset()));
			MaxIK = FMath::Max(MaxIK, double(Scene.Player->GetIKOffset()));
			for (bool bLeft : {true, false})
			{
				const auto* Hand = bLeft ? Scene.Player->GetLeftMotionController() : Scene.Player->GetRightMotionController();
				const double ExpectedZ = Scene.Camera->GetComponentLocation().Z + Hand->GetRelativeLocation().Z - Scene.Player->TrackingPose.GetLocation().Z;
				const double WristZ = Mesh->GetSocketLocation(bLeft ? TEXT("hand_l") : TEXT("hand_r")).Z;
				const double BodyZ = FindObjectChecked<UStaticMeshComponent>(Scene.Player, bLeft ? TEXT("LeftHandSimulated") : TEXT("RightHandSimulated"))->GetComponentLocation().Z;
				const double PhysicsTargetZ = Mesh->GetHandTargetZ(bLeft);
				MaxPrePhysicsTargetError = FMath::Max(MaxPrePhysicsTargetError, FMath::Abs(PhysicsTargetZ - ExpectedZ));
				MaxBodyTargetError = FMath::Max(MaxBodyTargetError, FMath::Abs(BodyZ - PhysicsTargetZ));
				MaxWristBodyError = FMath::Max(MaxWristBodyError, FMath::Abs(BodyZ - WristZ));
				const double WristError = WristZ - ExpectedZ;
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
	TestTrue(TEXT("Room-scale capsule sweep stops at the wall"), Scene.Player->GetActorLocation().X < 46.);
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
		const auto Evaluate = [&](FVector Velocity)
		{
			++GFrameCounter;
			Movement->Velocity = Velocity;
			Locomotion->RefreshAnimationState();
			Mesh->TickAnimation(Step, false);
			Mesh->RefreshBoneTransforms();
		};
		const auto Gait = [&](float Speed, FVector Expected)
		{
			Evaluate(FVector(Speed, 0., 0.));
			TestTrue(TEXT("Locomotion samples the supplied velocity"), FMath::IsNearlyEqual(Locomotion->GetSpeed(), Speed));
			const FVector Actual(Read(TEXT("Stride")), Read(TEXT("Walkrun")), Read(TEXT("PlayRate")));
			TestTrue(FString::Printf(TEXT("%s gait at %.1f is %s"), *PlayerClass->GetName(), Speed, *Actual.ToString()),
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
	TestTrue(TEXT("Model offset survives migration"), Mesh->GetRelativeLocation().Equals(FVector(0., 0., -96.), 0.01));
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
	FRoomScaleWorld Scene;
	if (!Scene.SetUpTrackedWrists(*this))
		return false;

	auto* Mesh = Scene.Player->GetVRBodyMesh();
	auto* IK = Scene.Player->FindComponentByClass<UBodyIKHelper>();
	Mesh->AddRelativeLocation(FVector(45., 0., 0.));
	FindFProperty<FBoolProperty>(IK->GetClass(), TEXT("bInterpolate"))->SetPropertyValue_InContainer(IK, false);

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
		for (bool bLeft : {true, false})
		{
			const FBodyIKSweepSample& Sample = IK->GetLastSweep(bLeft);
			const FVector ShapeOffset = Sample.Rotation.GetRightVector()
				* IK->GetScaledProperty(TEXT("TraceOffset")) * (bLeft ? -1. : 1.);
			const FVector Ankle = Mesh->GetSocketLocation(bLeft ? TEXT("foot_l") : TEXT("foot_r"));
			TestTrue(TEXT("A measured centering correction moves the ground query"),
				FVector::Dist2D(Sample.AnimatedAnkle, Sample.AnkleTarget) > 15.);
			TestTrue(TEXT("The actual sweep uses the authored footprint offset"),
				FVector::Dist2D(Sample.Start, Sample.AnkleTarget + ShapeOffset) < 0.1);
			TestTrue(*FString::Printf(TEXT("The %s rendered ankle reaches the sampled target XY (error %.3f cm)"),
				bLeft ? TEXT("left") : TEXT("right"), FVector::Dist2D(Ankle, Sample.AnkleTarget)),
				FVector::Dist2D(Ankle, Sample.AnkleTarget) < 0.1);
		}
		TestTrue(TEXT("The camera matches the final view socket"),
			Scene.Camera->GetComponentLocation().Equals(Scene.Player->GetVRViewPoint().SocketTransform.GetLocation(), 0.02));
	};
	CheckCenteredPose();

	const FBodyIKSweepSample Ground = IK->GetLastSweep(true);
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
	const FBodyIKSweepSample Supported = IK->GetLastSweep(true);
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

	Mesh->SetHandsRigClass(nullptr);
	Tick();
	TestTrue(TEXT("The legacy mesh path uses the original query position"),
		FVector::Dist2D(IK->GetLastSweep(true).AnimatedAnkle, IK->GetLastSweep(true).AnkleTarget) < 0.1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBodyMeshIKTest, "VRShooter.Movement.BodyMesh.IKFrame",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FBodyMeshIKTest::RunTest(const FString& Parameters)
{
	FRoomScaleWorld Scene;
	auto* IK = Scene.Player->FindComponentByClass<UBodyIKHelper>();
	FBoolProperty* Interpolation = FindFProperty<FBoolProperty>(IK->GetClass(), TEXT("bInterpolate"));
	if (!TestNotNull(TEXT("IK interpolation setting exists"), Interpolation))
		return false;
	Interpolation->SetPropertyValue_InContainer(IK, false);
	FIKParams Params;
	Params.MeshTransform = FTransform(FVector(0., 0., 20.));
	Params.LeftFoot.FootLocalTransform.SetLocation(FVector(0., -10., 15.));
	Params.RightFoot.FootLocalTransform.SetLocation(FVector(0., 10., 15.));
	Params.LeftFoot.FootWorldTransform = Params.LeftFoot.FootLocalTransform * Params.MeshTransform;
	Params.RightFoot.FootWorldTransform = Params.RightFoot.FootLocalTransform * Params.MeshTransform;
	const FLegsIKData Before = IK->CalculateLegsIK(Params);
	Scene.Player->SetActorLocation(Scene.Player->GetActorLocation() + FVector(0., 0., 100.));
	// A correction can move the capsule while smoothing holds the visible mesh in place.
	const FLegsIKData After = IK->CalculateLegsIK(Params);
	TestTrue(TEXT("Capsule correction does not change feet in the held visual frame"),
		Before.LeftFootTransform.Equals(After.LeftFootTransform, 0.01) && Before.RightFootTransform.Equals(After.RightFootTransform, 0.01));
	TestTrue(TEXT("Pelvis height is computed in the smoothed mesh frame"),
		FMath::IsNearlyEqual(Before.RootTransform.GetLocation().Z, After.RootTransform.GetLocation().Z, 0.01));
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
	TestTrue(TEXT("Capsule and camera stop at the wall"), AtWall.X < 46. && AtWall.X > 40.);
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
