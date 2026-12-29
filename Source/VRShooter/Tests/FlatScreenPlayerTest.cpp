#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "Tests/BodySupportFixture.h"
#include "Player/FlatScreenPlayer.h"
#include "Player/VRPlayer.h"
#include "Player/Component/Locomotion/LocomotionComponent.h"
#include "Player/Component/IK/HandsIKHelper.h"
#include "Player/Component/IK/LegsIKComponent.h"
#include "Animation/UE5Skeleton/Locomotion/FootSupportBalance.h"
#include "Player/Component/IK/FlatBodyMeshComponent.h"
#include "Animation/UE5Skeleton/ControlRig/BodyControlRig.h"
#include "Animation/UE5Skeleton/ControlRig/FullBodyControlRig.h"
#include "Animation/UE5Skeleton/Locomotion/LocomotionAnimation.h"
#include "Animation/AnimSequence.h"
#include "Animation/Palms/PalmAnimInstance.h"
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
	UClass* AnimClass = LoadClass<ULocomotionAnimation>(nullptr, TEXT("/Game/PlayerAnimation/ABP_LocomotionReworked.ABP_LocomotionReworked_C"));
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
		if (!TestNotNull(TEXT("Spawn initialized an AnimInstance"), Animation)
			|| !TestTrue(TEXT("Player uses the shared graph"), Animation->GetClass() == AnimClass))
			return;
		TestEqual(TEXT("Unpossessed player's mode is set at initialization"), Mode->GetPropertyValue_InContainer(Animation), bExpected);
		for (FName Tag : {FName("LeftPalm"), FName("RightPalm")})
		{
			const auto* Linked = Cast<UPalmAnimInstance>(Animation->GetLinkedAnimGraphInstanceByTag(Tag));
			if (!TestNotNull(TEXT("Linked palm instance"), Linked))
				continue;
			bool bLeft = false;
			TestEqual(TEXT("Only VR drives finger animation"), Linked->ResolvePalm(bLeft) != nullptr, bExpected);
		}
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
	const auto* BodyProperty = FindFProperty<FObjectPropertyBase>(ABasicPlayer::StaticClass(), TEXT("BodyIKHelper"));
	if (!TestNotNull(TEXT("Reflected body property is available"), BodyProperty))
		return false;
	for (FName Name : {GET_MEMBER_NAME_CHECKED(ULegsIKComponent, FeetInterpolationSpeed),
		GET_MEMBER_NAME_CHECKED(ULegsIKComponent, PelvisInterpolationSpeed)})
	{
		const auto* Field = FindFProperty<FFloatProperty>(ULegsIKComponent::StaticClass(), Name);
		TestTrue(TEXT("Interpolation speeds are editable on component templates"), Field
			&& Field->HasAllPropertyFlags(CPF_Edit | CPF_DisableEditOnInstance)
			&& Field->GetMetaData(TEXT("Category")) == TEXT("Interpolation"));
	}
	const auto CheckLegs = [&](const ABasicPlayer* Pawn)
	{
		if (!TestNotNull(TEXT("Body IK pawn"), Pawn))
			return;
		const auto Calculators = Pawn->GetComponentsByInterface(UBodyIKCalculator::StaticClass());
		TestTrue(TEXT("BodyIKHelper references the only calculator"), Calculators.Num() == 1
			&& Calculators[0]->IsA<ULegsIKComponent>()
			&& BodyProperty->GetObjectPropertyValue_InContainer(Pawn) == Calculators[0]);
		if (!Pawn->IsTemplate())
		{
			TestTrue(TEXT("Spawned player uses its saved interpolation rates"), BodySupportFixture::UsesTemplateRates(*Pawn));
			TestTrue(TEXT("Spawned player uses its saved graph"),
				Pawn->GetMesh()->GetAnimClass() == Pawn->GetClass()->GetDefaultObject<ABasicPlayer>()->GetMesh()->GetAnimClass());
		}
	};
	CheckLegs(FlatDefaults);
	CheckLegs(VRDefaults);
	TestTrue(TEXT("Shared locomotion mesh"), FlatDefaults->GetMesh()->GetSkeletalMeshAsset() == VRDefaults->GetMesh()->GetSkeletalMeshAsset());
	TestTrue(TEXT("Desktop uses the reworked graph"), FlatDefaults->GetMesh()->GetAnimClass() ==
		LoadClass<ULocomotionAnimation>(nullptr, TEXT("/Game/PlayerAnimation/ABP_LocomotionReworked.ABP_LocomotionReworked_C")));
	TestTrue(TEXT("VR shares the desktop graph"), VRDefaults->GetMesh()->GetAnimClass() == FlatDefaults->GetMesh()->GetAnimClass());
	const auto* FlatMeshDefaults = Cast<UFlatBodyMeshComponent>(FlatDefaults->GetMesh());
	TestTrue(TEXT("The saved desktop Mesh owns Body IK"), FlatMeshDefaults && FlatMeshDefaults->UsesMeshBodyRig());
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
	CheckLegs(Player);
	CheckLegs(World->SpawnActor<AVRPlayer>(VRClass, FVector(1400., 1400., 98.), FRotator::ZeroRotator));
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
	auto* IK = Player->FindComponentByClass<ULegsIKComponent>();
	auto* Mesh = CastChecked<UFlatBodyMeshComponent>(Player->GetMesh());
	if (TestTrue(TEXT("Desktop evaluates the shared Legs IK"), IK && IK->GetLegSolveCount() > 0))
		for (bool bLeft : {true, false})
		{
			const FLegSweep& Sample = IK->GetLastSweep(bLeft);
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
			TestFalse(TEXT("The embedded rig leaves legs to the mesh"), Legs->GetPropertyValue_InContainer(ExecutingRig));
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
		const auto* PelvisOffset = FindFProperty<FFloatProperty>(ULegsIKComponent::StaticClass(), TEXT("DefaultPelvisOffset"));
		const auto CheckFreshBodyPose = [&]
		{
			const auto* Body = Mesh->GetMeshBodyRig();
			if (!Body || Body->GetLastSolveFrame() != GFrameCounter)
				return false;
			const FTransform RigRoot = Body->GetHierarchy()->GetGlobalTransform(FRigElementKey(TEXT("root"), ERigElementType::Bone));
			return Mesh->GetSocketTransform(TEXT("root"), RTS_Component).Equals(RigRoot, 0.01);
		};
		if (TestNotNull(TEXT("The desktop rig has an authored pelvis offset"), PelvisOffset))
		{
			const float AuthoredOffset = PelvisOffset->GetPropertyValue_InContainer(IK);
			PelvisOffset->SetPropertyValue_InContainer(IK, -2.f);
			double MinRoot = TNumericLimits<double>::Max();
			double MaxRoot = TNumericLimits<double>::Lowest();
			bool bFreshPoseEachFrame = true;
			bool bCurveMatchesEachFrame = true;
			bool bSawNonzeroCurve = false;
			bool bStrideMatchesEachFrame = true;
			bool bSawMovingStride = false;
			for (int32 Frame = 0; Frame < 180; ++Frame)
			{
				const int32 PreviousSolves = IK->GetLegSolveCount();
				Player->AddMovementInput(-Player->GetActorForwardVector());
				Tick();
				if (Frame >= 60)
				{
					bFreshPoseEachFrame &= IK->GetLegSolveCount() == PreviousSolves + 1 && CheckFreshBodyPose();
					const float BodyPosition = FootSupport::ReadBalance([Mesh](FName Name, float& Value)
					{
						return Mesh->GetCurveValue(Name, 0.f, Value);
					});
					bCurveMatchesEachFrame &= FMath::IsNearlyEqual(IK->GetLastBodyBalance(), BodyPosition);
					bSawNonzeroCurve |= !FMath::IsNearlyZero(BodyPosition);
					const auto* Anim = Cast<ULocomotionAnimation>(Mesh->GetAnimInstance());
					bStrideMatchesEachFrame &= Anim && FMath::IsNearlyEqual(
						IK->GetLastScaledDefaultPelvisOffset(), -2.f * Player->GetScaleRatio() * Anim->GetStride());
					bSawMovingStride |= Anim && Anim->GetStride() > 0.f;
					const double RootZ = Mesh->GetSocketLocation(TEXT("root")).Z - Player->GetActorLocation().Z;
					MinRoot = FMath::Min(MinRoot, RootZ);
					MaxRoot = FMath::Max(MaxRoot, RootZ);
				}
			}
			TestTrue(TEXT("The desktop pawn walked backward"),
				FVector::DotProduct(Player->GetVelocity(), Player->GetActorForwardVector()) < -100.);
			AddInfo(FString::Printf(TEXT("Backward gait root range %.6f cm (%.6f to %.6f)"), MaxRoot - MinRoot, MinRoot, MaxRoot));
			TestTrue(TEXT("Body IK keeps the root steady on level ground throughout backward gait"), MaxRoot - MinRoot <= 0.1);
			TestTrue(TEXT("Desktop publishes the mesh Body socket after exactly one solve per gait frame"), bFreshPoseEachFrame);
			TestTrue(TEXT("Legs IK uses the current pose's varying support curve"), bCurveMatchesEachFrame && bSawNonzeroCurve);
			TestTrue(TEXT("Desktop Body IK uses the current locomotion stride"), bStrideMatchesEachFrame && bSawMovingStride);
			for (const UControlRig* Rig : UControlRig::FindControlRigs(Mesh, UBodyControlRig::StaticClass()))
				if (Rig != Mesh->GetMeshBodyRig() && Rig->GetOuter() == Mesh)
				{
					AddInfo(TEXT("Locomotion contains an embedded Body Rig."));
					TestEqual(TEXT("The embedded Body rig never applies its solve"),
						CastChecked<UBodyControlRig>(Rig)->GetLastSolveFrame(), MAX_uint64);
				}
			PelvisOffset->SetPropertyValue_InContainer(IK, AuthoredOffset);
		}

		Player->GetCharacterMovement()->StopMovementImmediately();
		for (int32 Frame = 0; Frame < 20; ++Frame)
			Tick();
		TestEqual(TEXT("Stopping clears the default pelvis contribution"), IK->GetLastScaledDefaultPelvisOffset(), 0.f);

		const auto CameraFromRoot = [&]
		{
			FVector Anchor = Player->GetActorLocation();
			Anchor.Z = Mesh->GetSocketLocation(TEXT("root")).Z;
			return Player->GetCamera()->GetComponentLocation() - Anchor;
		};
		const FVector Orbit = CameraFromRoot();
		const double FloorRootZ = Mesh->GetSocketLocation(TEXT("root")).Z;
		auto* Cover = BodySupportFixture::AddStep(*Player, *IK, 0., true);
		double MaxOrbitError = 0.;
		const auto TrackStep = [&]
		{
			for (int32 Frame = 0; Frame < 30; ++Frame)
			{
				Tick();
				MaxOrbitError = FMath::Max(MaxOrbitError, FVector::Dist(CameraFromRoot(), Orbit));
			}
			return Mesh->GetSocketLocation(TEXT("root")).Z - FloorRootZ;
		};
		TestTrue(TEXT("The mesh climbed the step"), FMath::IsNearlyEqual(TrackStep(), BodySupportFixture::StepHeight, 1.));
		Cover->SetCollisionResponseToChannel(ECC_Visibility, ECR_Ignore);
		TestTrue(TEXT("The mesh settled back to the lower foot"), FMath::IsNearlyZero(TrackStep(), 1.));
		TestTrue(FString::Printf(TEXT("Camera follows current mesh Z and capsule XY through both directions (max error %.3f cm)"),
			MaxOrbitError), MaxOrbitError < 0.02);

		TestTrue(TEXT("Desktop feet query the floor before jumping"),
			IK->GetLastSweep(true).Hit.IsValidBlockingHit() && IK->GetLastSweep(false).Hit.IsValidBlockingHit());
		const double RootZ = Player->GetMesh()->GetSocketLocation(TEXT("root")).Z;
		Player->Jump();
		Tick();
		TestTrue(TEXT("Desktop jump enters falling"), Player->GetCharacterMovement()->IsFalling());
		TestTrue(TEXT("Rig root rises on the first airborne frame"), Player->GetMesh()->GetSocketLocation(TEXT("root")).Z > RootZ);
		TestTrue(TEXT("The camera follows the first airborne pose"), CameraFromRoot().Equals(Orbit, 0.02));
		TestFalse(TEXT("Airborne IK stops using the floor below the feet"),
			IK->GetLastSweep(true).Hit.IsValidBlockingHit() || IK->GetLastSweep(false).Hit.IsValidBlockingHit());

		Mesh->AddWorldOffset(FVector(15., -10., 8.));
		Tick();
		TestTrue(TEXT("Only the vertical mesh displacement changes the camera orbit"), CameraFromRoot().Equals(Orbit, 0.02));

		auto* Walk = LoadObject<UAnimSequence>(nullptr, TEXT("/Game/PlayerAnimation/LocomotionReworked/Loop/AS_Neutral_Walk_B.AS_Neutral_Walk_B"));
		if (TestNotNull(TEXT("A standalone base animation loads"), Walk))
		{
			Mesh->PlayAnimation(Walk, true);
			const int32 PreviousSolves = IK->GetLegSolveCount();
			Tick();
			TestTrue(TEXT("Replacing the AnimBP with a pose-only clip still publishes a single Body solve"),
				IK->GetLegSolveCount() == PreviousSolves + 1 && CheckFreshBodyPose());
		}
	}

	World->DestroyWorld(false);
	GEngine->DestroyWorldContext(World);
	return true;
}

#endif
