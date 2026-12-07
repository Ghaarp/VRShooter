#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "Player/FlatScreenPlayer.h"
#include "Player/VRPlayer.h"
#include "Player/Component/Locomotion/LocomotionComponent.h"
#include "Player/Component/IK/HandsIKHelper.h"
#include "Player/Component/IK/BodyIKHelper.h"
#include "Animation/UE5Skeleton/ControlRig/FullBodyControlRig.h"
#include "Animation/UE5Skeleton/Locomotion/LocomotionAnimation.h"
#include "Camera/CameraComponent.h"
#include "Components/BoxComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/SpringArmComponent.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "UObject/UnrealType.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLocomotionVRModeTest, "VRShooter.Player.Locomotion.VRMode",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FLocomotionVRModeTest::RunTest(const FString& Parameters)
{
	UClass* AnimClass = LoadClass<ULocomotionAnimation>(nullptr, TEXT("/Game/PlayerAnimation/ABP_Locomotion.ABP_Locomotion_C"));
	UClass* FlatClass = LoadClass<AFlatScreenPlayer>(nullptr, TEXT("/Game/Player/BP_FlatScreenPlayer.BP_FlatScreenPlayer_C"));
	UClass* VRClass = LoadClass<AVRPlayer>(nullptr, TEXT("/Game/Player/BP_VRPlayer.BP_VRPlayer_C"));
	if (!TestNotNull(TEXT("Locomotion AnimBP loads"), AnimClass)
		|| !TestNotNull(TEXT("Desktop Blueprint loads"), FlatClass)
		|| !TestNotNull(TEXT("VR Blueprint loads"), VRClass))
		return false;

	const FName ModeName(TEXT("bIsInVRMode"));
	const FBoolProperty* Mode = FindFProperty<FBoolProperty>(AnimClass, ModeName);
	const UBlueprint* AnimBlueprint = Cast<UBlueprint>(AnimClass->ClassGeneratedBy);
	if (!TestNotNull(TEXT("AnimBP inherits the Boolean mode"), Mode)
		|| !TestNotNull(TEXT("Locomotion Blueprint asset is available"), AnimBlueprint))
		return false;

	TSet<FName> VisibleVariables;
	FBlueprintEditorUtils::GetClassVariableList(AnimBlueprint, VisibleVariables);
	TestTrue(TEXT("Mode is visible to animation graph authors"), VisibleVariables.Contains(ModeName));
	TestTrue(TEXT("Blueprint mode is read-only"), Mode->HasAnyPropertyFlags(CPF_BlueprintReadOnly));

	const auto Settings = UWorld::InitializationValues().CreateNavigation(false).CreateAISystem(false);
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, MakeUniqueObjectName(GetTransientPackage(), UWorld::StaticClass()),
		nullptr, true, ERHIFeatureLevel::Num, &Settings);
	GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
	World->InitializeActorsForPlay(FURL());

	const auto CheckMode = [&](UClass* PlayerClass, const FVector& Location, bool bExpected)
	{
		ABasicPlayer* Player = World->SpawnActor<ABasicPlayer>(PlayerClass, Location, FRotator::ZeroRotator);
		if (!TestNotNull(TEXT("Player spawned"), Player))
			return;

		TestFalse(TEXT("Player has yet to begin play"), Player->HasActorBegunPlay());
		const UAnimInstance* Animation = Player->GetMesh()->GetAnimInstance();
		if (TestNotNull(TEXT("Spawn initialized an AnimInstance"), Animation) && TestTrue(TEXT("Player uses the shared AnimBP"), Animation->IsA(AnimClass)))
			TestEqual(TEXT("Unpossessed player's mode is set at initialization"), Mode->GetPropertyValue_InContainer(Animation), bExpected);
	};
	CheckMode(FlatClass, FVector::ZeroVector, false);
	CheckMode(VRClass, FVector(500.f, 0.f, 0.f), true);

	USkeletalMeshComponent* OwnerlessMesh = NewObject<USkeletalMeshComponent>();
	ULocomotionAnimation* OwnerlessAnimation = NewObject<ULocomotionAnimation>(OwnerlessMesh, AnimClass);
	TestFalse(TEXT("Mode defaults to false"), Mode->GetPropertyValue_InContainer(OwnerlessAnimation));
	Mode->SetPropertyValue_InContainer(OwnerlessAnimation, true);
	OwnerlessAnimation->NativeInitializeAnimation();
	TestFalse(TEXT("Initialization without an owner clears the previous mode"), Mode->GetPropertyValue_InContainer(OwnerlessAnimation));

	World->DestroyWorld(false);
	GEngine->DestroyWorldContext(World);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFlatScreenPlayerRuntimeTest, "VRShooter.Player.FlatScreen.Runtime",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFlatScreenPlayerRuntimeTest::RunTest(const FString& Parameters)
{
	UClass* FlatClass = LoadClass<AFlatScreenPlayer>(nullptr, TEXT("/Game/Player/BP_FlatScreenPlayer.BP_FlatScreenPlayer_C"));
	UClass* VRClass = LoadClass<AVRPlayer>(nullptr, TEXT("/Game/Player/BP_VRPlayer.BP_VRPlayer_C"));
	if (!TestNotNull(TEXT("Desktop Blueprint loads"), FlatClass) || !TestNotNull(TEXT("VR Blueprint loads"), VRClass))
		return false;
	const auto* FlatDefaults = FlatClass->GetDefaultObject<AFlatScreenPlayer>();
	const auto* VRDefaults = VRClass->GetDefaultObject<AVRPlayer>();
	TestTrue(TEXT("Desktop inherits BasicPlayer directly"), AFlatScreenPlayer::StaticClass()->GetSuperClass() == ABasicPlayer::StaticClass());
	TestTrue(TEXT("Shared locomotion mesh"), FlatDefaults->GetMesh()->GetSkeletalMeshAsset() == VRDefaults->GetMesh()->GetSkeletalMeshAsset());
	TestTrue(TEXT("Shared animation Blueprint"), FlatDefaults->GetMesh()->GetAnimClass() == VRDefaults->GetMesh()->GetAnimClass());
	for (const FName Name : {FName("WalkAction"), FName("JumpAction"), FName("LandPredictionCurve")})
	{
		const FObjectPropertyBase* Property = FindFProperty<FObjectPropertyBase>(ULocomotionComponent::StaticClass(), Name);
		TestTrue(*FString::Printf(TEXT("Shared locomotion setting %s"), *Name.ToString()),
			Property->GetObjectPropertyValue_InContainer(FlatDefaults->FindComponentByClass<ULocomotionComponent>())
			== Property->GetObjectPropertyValue_InContainer(VRDefaults->FindComponentByClass<ULocomotionComponent>()));
	}
	TestFalse(TEXT("Desktop opts out of tracked IK"), FlatDefaults->IsTrackedIKEnabled());
	TestTrue(TEXT("VR retains tracked IK"), VRDefaults->IsTrackedIKEnabled());
	TestFalse(TEXT("Desktop camera ignores HMD"), FlatDefaults->GetCamera()->bLockToHmd);
	TestFalse(TEXT("Desktop height is not VR"), FlatDefaults->GetHeightValue().bIsVR);
	TestEqual(TEXT("Desktop starts standing"), FlatDefaults->GetHeightValue().CrouchDelta, 0.f);

	const auto Settings = UWorld::InitializationValues().CreatePhysicsScene(true).CreateNavigation(false).CreateAISystem(false);
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, MakeUniqueObjectName(GetTransientPackage(), UWorld::StaticClass()),
		nullptr, true, ERHIFeatureLevel::Num, &Settings);
	GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
	World->InitializeActorsForPlay(FURL());
	AActor* Floor = World->SpawnActor<AActor>();
	UBoxComponent* Box = NewObject<UBoxComponent>(Floor);
	Floor->AddInstanceComponent(Box);
	Floor->SetRootComponent(Box);
	Box->SetBoxExtent(FVector(2000., 2000., 50.));
	Box->SetCollisionProfileName(TEXT("BlockAll"));
	Box->SetWorldLocation(FVector(0., 0., -50.));
	Box->RegisterComponent();
	AFlatScreenPlayer* Player = World->SpawnActor<AFlatScreenPlayer>(FlatClass, FVector(0., 0., 98.), FRotator::ZeroRotator);
	APlayerController* Controller = World->SpawnActor<APlayerController>();
	Controller->SetAsLocalPlayerController();
	Controller->Possess(Player);
	World->BeginPlay();
	if (!Player->HasActorBegunPlay())
		Player->DispatchBeginPlay();
	Controller->SetControlRotation(FRotator(-20., 90., 0.));
	Player->FaceRotation(Controller->GetControlRotation(), 0.016f);
	USpringArmComponent* Boom = Player->FindComponentByClass<USpringArmComponent>();
	Boom->TickComponent(0.016f, LEVELTICK_All, &Boom->PrimaryComponentTick);
	TestTrue(TEXT("Capsule follows camera yaw without pitch/roll"), Player->GetActorRotation().Equals(FRotator(0., 90., 0.), 0.01f));
	TestTrue(TEXT("Camera orbits with controller pitch/yaw"), Player->GetCamera()->GetComponentRotation().Equals(Controller->GetControlRotation(), 0.01f));
	TestTrue(TEXT("Camera remains behind the character"),
		FVector::DotProduct(Player->GetCamera()->GetComponentLocation() - Boom->GetComponentLocation(), Player->GetActorForwardVector()) < -200.);
	TestFalse(TEXT("Hands helper stays inactive"), Player->FindComponentByClass<UHandsIKHelper>()->IsActive());

	ULocomotionComponent* Locomotion = Player->FindComponentByClass<ULocomotionComponent>();
	Player->GetCharacterMovement()->Velocity = FVector(0., 100., 0.);
	Locomotion->RefreshAnimationState();
	TestEqual(TEXT("Inherited locomotion reports movement speed"), Locomotion->GetSpeed(), 100.f);
	TestTrue(TEXT("Inherited locomotion reports forward movement"), Locomotion->GetForwardSpeed() > 0.99f);

	World->Tick(LEVELTICK_All, 1.f / 60.f);
	auto* IK = Player->FindComponentByClass<UBodyIKHelper>();
	if (TestTrue(TEXT("Desktop evaluates the shared Legs IK"), IK && IK->GetLegSolveCount() > 0))
		for (bool bLeft : {true, false})
		{
			const FBodyIKSweepSample& Sample = IK->GetLastSweep(bLeft);
			TestTrue(TEXT("Desktop sweeps use their uncentered animated ankles"),
				FVector::Dist2D(Sample.AnimatedAnkle, Sample.AnkleTarget) < 0.1);
		}

	// Execute the real authored rig and inspect its gates while the VM evaluates.
	UClass* RigClass = LoadClass<UFullBodyControlRig>(nullptr, TEXT("/Game/PlayerAnimation/BPCR_FullBody.BPCR_FullBody_C"));
	if (TestNotNull(TEXT("Authored ControlRig loads"), RigClass))
	{
		UFullBodyControlRig* Rig = NewObject<UFullBodyControlRig>(Player->GetMesh(), RigClass);
		Rig->Initialize();
		bool bObservedSolve = false;
		Rig->OnPreForwardsSolve_AnyThread().AddLambda([this, &bObservedSolve](UControlRig* ExecutingRig, const FName&)
		{
			bObservedSolve = true;
			for (const FName Name : {FName("bUseHandsIK"), FName("bUseClavicleIK"), FName("bUseSpineIK"), FName("bUseHeadIK")})
			{
				const FBoolProperty* Property = FindFProperty<FBoolProperty>(UFullBodyControlRig::StaticClass(), Name);
				TestFalse(*FString::Printf(TEXT("Tracked IK gate %s is off during solve"), *Name.ToString()), Property->GetPropertyValue_InContainer(ExecutingRig));
			}
			const FBoolProperty* Legs = FindFProperty<FBoolProperty>(UFullBodyControlRig::StaticClass(), TEXT("bUseLegsIK"));
			TestTrue(TEXT("Leg IK remains enabled during solve"), Legs->GetPropertyValue_InContainer(ExecutingRig));
		});
		Rig->Evaluate_AnyThread();
		TestTrue(TEXT("Real rig evaluated its forward solve"), bObservedSolve);
		const FBoolProperty* Hands = FindFProperty<FBoolProperty>(UFullBodyControlRig::StaticClass(), TEXT("bUseHandsIK"));
		TestTrue(TEXT("Authored tracked IK settings are restored after solve"), Hands->GetPropertyValue_InContainer(Rig));
		Rig->OnPreForwardsSolve_AnyThread().Clear();
	}

	if (IK)
	{
		TGuardValue<uint64> FrameGuard(GFrameCounter, GFrameCounter);
		auto Tick = [World]
		{
			++GFrameCounter;
			World->Tick(LEVELTICK_All, 1.f / 60.f);
		};
		const auto* PelvisOffset = FindFProperty<FFloatProperty>(UBodyIKHelper::StaticClass(), TEXT("DefaultPelvisOffset"));
		if (TestNotNull(TEXT("The desktop rig has an authored pelvis offset"), PelvisOffset))
		{
			const float AuthoredOffset = PelvisOffset->GetPropertyValue_InContainer(IK);
			PelvisOffset->SetPropertyValue_InContainer(IK, -2.f);
			double MinRoot = TNumericLimits<double>::Max();
			double MaxRoot = TNumericLimits<double>::Lowest();
			for (int32 Frame = 0; Frame < 180; ++Frame)
			{
				Player->AddMovementInput(-Player->GetActorForwardVector());
				Tick();
				if (Frame >= 60)
				{
					const double RootZ = Player->GetMesh()->GetSocketLocation(TEXT("root")).Z - Player->GetActorLocation().Z;
					MinRoot = FMath::Min(MinRoot, RootZ);
					MaxRoot = FMath::Max(MaxRoot, RootZ);
				}
			}
			TestTrue(TEXT("The desktop pawn walked backward"),
				FVector::DotProduct(Player->GetVelocity(), Player->GetActorForwardVector()) < -100.);
			TestTrue(TEXT("Body IK keeps the root steady on level ground throughout backward gait"), MaxRoot - MinRoot <= 0.1);
			PelvisOffset->SetPropertyValue_InContainer(IK, AuthoredOffset);
		}

		Player->GetCharacterMovement()->StopMovementImmediately();
		for (int32 Frame = 0; Frame < 20; ++Frame)
			Tick();

		TestTrue(TEXT("Desktop feet query the floor before jumping"),
			IK->GetLastSweep(true).Hit.IsValidBlockingHit() && IK->GetLastSweep(false).Hit.IsValidBlockingHit());
		const double RootZ = Player->GetMesh()->GetSocketLocation(TEXT("root")).Z;
		Player->Jump();
		Tick();
		TestTrue(TEXT("Desktop jump enters falling"), Player->GetCharacterMovement()->IsFalling());
		TestTrue(TEXT("Rig root rises on the first airborne frame"), Player->GetMesh()->GetSocketLocation(TEXT("root")).Z > RootZ);
		TestFalse(TEXT("Airborne IK stops using the floor below the feet"),
			IK->GetLastSweep(true).Hit.IsValidBlockingHit() || IK->GetLastSweep(false).Hit.IsValidBlockingHit());
	}

	World->DestroyWorld(false);
	GEngine->DestroyWorldContext(World);
	return true;
}

#endif
