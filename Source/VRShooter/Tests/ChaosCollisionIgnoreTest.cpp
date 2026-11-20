#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "Chaos/Collision/CollisionConstraintFlags.h"
#include "Chaos/PBDRigidsEvolutionGBF.h"
#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "InteractiveSystem/Physics/ChaosCollisionIgnoreSubsystem.h"
#include "PBDRigidsSolver.h"
#include "Physics/PhysicsInterfaceCore.h"
#include "PhysicsEngine/PhysicsAsset.h"
#include "PhysicsEngine/SkeletalBodySetup.h"
#include "PhysicsProxy/SingleParticlePhysicsProxy.h"
#include "Player/VRPlayer.h"
#include "PhysicsEngine/PhysicsConstraintComponent.h"
#include "Engine/Blueprint.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Kismet2/CompilerResultsLog.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "UObject/UnrealType.h"

namespace
{
struct FCollisionIgnoreWorld
{
	UWorld* World;
	UChaosCollisionIgnoreSubsystem* Registry;
	AActor* Player;
	AActor* Item;
	UCapsuleComponent* Capsule;
	UStaticMeshComponent* Cube;

	FCollisionIgnoreWorld()
	{
		const UWorld::InitializationValues Settings = UWorld::InitializationValues()
			.CreatePhysicsScene(true).ShouldSimulatePhysics(true).EnableTraceCollision(true).CreateNavigation(false).CreateAISystem(false);
		World = UWorld::CreateWorld(EWorldType::Game, false, MakeUniqueObjectName(GetTransientPackage(), UWorld::StaticClass()),
			nullptr, true, ERHIFeatureLevel::Num, &Settings);
		GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
		World->InitializeActorsForPlay(FURL());
		Registry = World->GetSubsystem<UChaosCollisionIgnoreSubsystem>();
		Player = World->SpawnActor<AActor>();
		Capsule = NewObject<UCapsuleComponent>(Player);
		Player->AddInstanceComponent(Capsule);
		Player->SetRootComponent(Capsule);
		Capsule->InitCapsuleSize(20.f, 40.f);
		Capsule->SetCollisionProfileName(TEXT("PhysicsActor"));
		Capsule->RegisterComponent();
		Capsule->SetWorldLocation(FVector(0., 0., 100.));
		Item = World->SpawnActor<AActor>();
		Cube = NewObject<UStaticMeshComponent>(Item);
		Item->AddInstanceComponent(Cube);
		Item->SetRootComponent(Cube);
		Cube->SetStaticMesh(LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube")));
		Cube->SetWorldScale3D(FVector(0.1));
		Cube->SetCollisionProfileName(TEXT("PhysicsActor"));
		Cube->SetEnableGravity(false);
		Cube->RegisterComponent();
		Cube->SetWorldLocation(FVector(-100., 0., 100.));
		Cube->SetSimulatePhysics(true);
		World->BeginPlay();
		Step();
	}

	~FCollisionIgnoreWorld()
	{
		World->DestroyWorld(false);
		GEngine->DestroyWorldContext(World);
	}

	void Step(int32 Count = 2)
	{
		TGuardValue<uint64> FrameCounterGuard(GFrameCounter, GFrameCounter);
		for (int32 Index = 0; Index < Count; ++Index)
		{
			World->Tick(LEVELTICK_All, 1.f / 60.f);
			++GFrameCounter;
		}
	}

	bool IsIgnored(FBodyInstance* A, FBodyInstance* B) const
	{
		if (!A || !B || !A->IsValidBodyInstance() || !B->IsValidBodyInstance())
			return false;
		bool bIgnored = false;
		FPhysicsCommand::ExecuteRead(A->GetPhysicsActor(), B->GetPhysicsActor(),
			[&](const FPhysicsActorHandle& ActorA, const FPhysicsActorHandle& ActorB)
			{
				Chaos::FPhysicsSolver* Solver = ActorA->GetSolver<Chaos::FPhysicsSolver>();
				if (Solver && Solver == ActorB->GetSolver<Chaos::FPhysicsSolver>())
					bIgnored = Solver->GetEvolution()->GetBroadPhase().GetIgnoreCollisionManager().IgnoresCollision(
						ActorA->GetGameThreadAPI().UniqueIdx(), ActorB->GetGameThreadAPI().UniqueIdx());
			});
		return bIgnored;
	}

	bool SurvivorIgnores(FBodyInstance* Body, Chaos::FUniqueIdx DepartedId) const
	{
		bool bIgnored = false;
		FPhysicsCommand::ExecuteRead(Body->GetPhysicsActor(), [&](const FPhysicsActorHandle& Actor)
		{
			Chaos::FPhysicsSolver* Solver = Actor->GetSolver<Chaos::FPhysicsSolver>();
			bIgnored = Solver->GetEvolution()->GetBroadPhase().GetIgnoreCollisionManager().IgnoresCollision(
				Actor->GetGameThreadAPI().UniqueIdx(), DepartedId);
		});
		return bIgnored;
	}
};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVRHandCapsuleRegistryTest, "VRShooter.Interaction.CollisionIgnore.PlayerHands",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FVRHandCapsuleRegistryTest::RunTest(const FString& Parameters)
{
	UBlueprint* Blueprint = LoadObject<UBlueprint>(nullptr, TEXT("/Game/Player/BP_VRPlayer.BP_VRPlayer"));
	if (!TestNotNull(TEXT("Saved VR player Blueprint loads"), Blueprint))
		return false;
	// Check the on-disk generated defaults before compilation can rebuild any templates.
	AVRPlayer* SavedDefaults = CastChecked<AVRPlayer>(Blueprint->GeneratedClass->GetDefaultObject());
	for (UClass* Class : {AVRPlayer::StaticClass(), Blueprint->GeneratedClass.Get()})
	{
		for (FName Name : {FName(TEXT("LeftDisableCapsuleCollision")), FName(TEXT("RightDisableCapsuleCollision"))})
		{
			TestNull(TEXT("Saved Blueprint CDO has no obsolete collision template"), FindObject<UPhysicsConstraintComponent>(SavedDefaults, *Name.ToString()));
			TestNull(TEXT("Deprecated actor property is removed"), FindFProperty<FProperty>(Class, Name));
		}
		for (FName Name : {FName(TEXT("LeftHand")), FName(TEXT("RightHand"))})
		{
			FStructProperty* Hand = FindFProperty<FStructProperty>(Class, Name);
			if (!TestNotNull(TEXT("Hand defaults remain reflected"), Hand))
				return false;
			TestNull(TEXT("Deprecated hand member is removed"), FindFProperty<FProperty>(Hand->Struct, TEXT("DisableCapsuleCollision")));
		}
	}
	FCompilerResultsLog CompilerLog;
	FKismetEditorUtilities::CompileBlueprint(Blueprint, EBlueprintCompileOptions::SkipGarbageCollection, &CompilerLog);
	TestEqual(TEXT("Existing Blueprint compiles without errors after removing native collision constraints"), CompilerLog.NumErrors, 0);
	if (!TestNotNull(TEXT("VR player generated class exists"), Blueprint->GeneratedClass.Get()))
		return false;
	for (UClass* PlayerClass : {AVRPlayer::StaticClass(), Blueprint->GeneratedClass.Get()})
	{
		FCollisionIgnoreWorld Scene;
		const FTransform SpawnTransform(FVector(1000., 0., 100.));
		AVRPlayer* Pawn = Scene.World->SpawnActorDeferred<AVRPlayer>(PlayerClass, SpawnTransform, nullptr, nullptr,
			ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
		if (!TestNotNull(TEXT("Player spawns before BeginPlay"), Pawn))
			return false;
		UCapsuleComponent* Capsule = Pawn->GetCapsuleComponent();
		UStaticMeshComponent* Hands[2];
		UPhysicsConstraintComponent* Drives[2];
		const TCHAR* HandNames[] = {TEXT("LeftHandSimulated"), TEXT("RightHandSimulated")};
		const TCHAR* TargetNames[] = {TEXT("LeftControllerPhysicsPoint"), TEXT("RightControllerPhysicsPoint")};
		const TCHAR* DriveNames[] = {TEXT("LeftControllerPhysicsConstraint"), TEXT("RightControllerPhysicsConstraint")};
		const TCHAR* LegacyNames[] = {TEXT("LeftDisableCapsuleCollision"), TEXT("RightDisableCapsuleCollision")};
		for (int32 Index = 0; Index < 2; ++Index)
		{
			TestNull(TEXT("Neither native nor saved Blueprint creates a collision-only template before BeginPlay"), FindObject<UPhysicsConstraintComponent>(Pawn, LegacyNames[Index]));
			Hands[Index] = FindObject<UStaticMeshComponent>(Pawn, HandNames[Index]);
			Drives[Index] = FindObject<UPhysicsConstraintComponent>(Pawn, DriveNames[Index]);
			UStaticMeshComponent* Target = FindObject<UStaticMeshComponent>(Pawn, TargetNames[Index]);
			if (!TestTrue(TEXT("Physical hand, drive and target exist"), Hands[Index] && Drives[Index] && Target))
				return false;
			Hands[Index]->SetStaticMesh(Scene.Cube->GetStaticMesh());
			Hands[Index]->SetWorldScale3D(FVector(0.1));
			Hands[Index]->SetCollisionEnabled(ECollisionEnabled::PhysicsOnly);
			Hands[Index]->SetCollisionResponseToAllChannels(ECR_Block);
			Target->SetStaticMesh(Scene.Cube->GetStaticMesh());
			Target->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
			Target->SetCollisionResponseToAllChannels(ECR_Ignore);
			Target->SetWorldLocation(SpawnTransform.GetLocation() + FVector(0., Index == 0 ? -100. : 100., 0.));
		}
		Pawn->GetMesh()->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Pawn->FinishSpawning(SpawnTransform);
		if (!Pawn->HasActorBegunPlay())
			Pawn->DispatchBeginPlay();
		TestTrue(TEXT("Player BeginPlay ran"), Pawn->HasActorBegunPlay());
		Pawn->SetActorTickEnabled(false);
		Pawn->GetCharacterMovement()->DisableMovement();
		Scene.Step();
		for (int32 Index = 0; Index < 2; ++Index)
		{
			TestNull(TEXT("No collision-only template exists after BeginPlay"), FindObject<UPhysicsConstraintComponent>(Pawn, LegacyNames[Index]));
			TestEqual(TEXT("Player owns one persistent hand/capsule exclusion"), Scene.Registry->GetRequestCount(Capsule, Hands[Index]), 1);
			TestTrue(TEXT("Chaos excludes the player hand/capsule pair"), Scene.IsIgnored(Capsule->GetBodyInstance(), Hands[Index]->GetBodyInstance()));
			TestTrue(TEXT("The real hand drive is still active"), Drives[Index]->ConstraintInstance.IsValidConstraintInstance());
			TestTrue(TEXT("Linear position drive remains enabled"), Drives[Index]->ConstraintInstance.ProfileInstance.LinearDrive.IsPositionDriveEnabled());
			TestFalse(TEXT("Registry does not change capsule sweep filtering"), Capsule->GetMoveIgnoreComponents().Contains(Hands[Index]));
			Hands[Index]->RecreatePhysicsState();
			Scene.Step();
			TestTrue(TEXT("Hand body recreation retains the Chaos exclusion"), Scene.IsIgnored(Capsule->GetBodyInstance(), Hands[Index]->GetBodyInstance()));
			// Disable the drive only in this fixture to test actual free motion through the capsule.
			Drives[Index]->BreakConstraint();
			Hands[Index]->SetEnableGravity(false);
			Hands[Index]->SetLinearDamping(0.f);
			Hands[Index]->SetPhysicsLinearVelocity(FVector::ZeroVector);
		}
		// Blueprint construction can restore collision on controller targets/body meshes.
		// After validating the real drives, isolate the three endpoints for the free-flight check.
		TInlineComponentArray<UPrimitiveComponent*> Primitives(Pawn);
		for (UPrimitiveComponent* Primitive : Primitives)
			if (Primitive != Capsule && Primitive != Hands[0] && Primitive != Hands[1])
				Primitive->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Capsule->RecreatePhysicsState();
		Scene.Step();
		for (UStaticMeshComponent* Hand : Hands)
			TestTrue(TEXT("Capsule recreation retains both hand exclusions"), Scene.IsIgnored(Capsule->GetBodyInstance(), Hand->GetBodyInstance()));
		Hands[1]->SetWorldLocation(Capsule->GetComponentLocation() + FVector(0., 1000., 0.), false, nullptr, ETeleportType::TeleportPhysics);
		Hands[0]->SetWorldLocation(Capsule->GetComponentLocation() + FVector(-100., 0., 0.), false, nullptr, ETeleportType::TeleportPhysics);
		Hands[0]->SetPhysicsLinearVelocity(FVector(400., 0., 0.));
		Scene.Step(30);
		TestTrue(FString::Printf(TEXT("An actual simulated hand passes through its own blocking capsule (%s, delta=%s velocity=%s simulated=%d)"), *PlayerClass->GetName(), *(Hands[0]->GetComponentLocation() - Capsule->GetComponentLocation()).ToString(), *Hands[0]->GetPhysicsLinearVelocity().ToString(), Hands[0]->IsSimulatingPhysics()),
			Hands[0]->GetComponentLocation().X > Capsule->GetComponentLocation().X + 50.);
		TestEqual(TEXT("Ordinary motion does not release the permanent player exclusion"), Scene.Registry->GetRequestCount(Capsule, Hands[0]), 1);
		Scene.Registry->SetIgnored(Scene.Item, Capsule, Hands[0], true);
		Pawn->RouteEndPlay(EEndPlayReason::RemovedFromWorld);
		TestEqual(TEXT("EndPlay removes only the player's left request"), Scene.Registry->GetRequestCount(Capsule, Hands[0]), 1);
		TestEqual(TEXT("EndPlay removes the player's right request"), Scene.Registry->GetRequestCount(Capsule, Hands[1]), 0);
		Scene.Step();
		TestTrue(TEXT("An independent owner keeps its Chaos exclusion after player EndPlay"), Scene.IsIgnored(Capsule->GetBodyInstance(), Hands[0]->GetBodyInstance()));
		TestFalse(TEXT("The unshared right Chaos exclusion is removed after EndPlay"), Scene.IsIgnored(Capsule->GetBodyInstance(), Hands[1]->GetBodyInstance()));
		Scene.Registry->RemoveOwner(Scene.Item);
		Scene.Step();
		TestFalse(TEXT("The final owner can restore the left Chaos pair"), Scene.IsIgnored(Capsule->GetBodyInstance(), Hands[0]->GetBodyInstance()));
		Pawn->Destroy();
	}
	return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FChaosCollisionIgnoreRegistryTest, "VRShooter.Interaction.CollisionIgnore.Registry",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FChaosCollisionIgnoreRegistryTest::RunTest(const FString& Parameters)
{
	FCollisionIgnoreWorld Scene;
	if (!TestNotNull(TEXT("A game-world collision registry exists"), Scene.Registry))
		return false;
	AActor* FirstHand = Scene.World->SpawnActor<AActor>();
	AActor* SecondHand = Scene.World->SpawnActor<AActor>();
	TestFalse(TEXT("An ordinary blocking physics pair starts enabled"), Scene.IsIgnored(Scene.Capsule->GetBodyInstance(), Scene.Cube->GetBodyInstance()));
	Scene.Registry->SetIgnored(FirstHand, Scene.Capsule, Scene.Cube, true);
	Scene.Registry->SetIgnored(FirstHand, Scene.Capsule, Scene.Cube, true);
	Scene.Registry->SetIgnored(SecondHand, Scene.Cube, Scene.Capsule, true);
	Scene.Step();
	TestEqual(TEXT("Repeated requests are idempotent and reverse component order shares a pair"), Scene.Registry->GetRequestCount(Scene.Capsule, Scene.Cube), 2);
	TestTrue(TEXT("Chaos excludes the requested pair"), Scene.IsIgnored(Scene.Capsule->GetBodyInstance(), Scene.Cube->GetBodyInstance()));
	Scene.Registry->RemoveOwner(FirstHand);
	Scene.Step();
	TestTrue(TEXT("One hand releasing preserves the other hand's physics exclusion"), Scene.IsIgnored(Scene.Capsule->GetBodyInstance(), Scene.Cube->GetBodyInstance()));

	const Chaos::FUniqueIdx OldCubeId = Scene.Cube->GetBodyInstance()->GetPhysicsActor()->GetGameThreadAPI().UniqueIdx();
	Scene.Cube->RecreatePhysicsState();
	Scene.Step();
	TestTrue(TEXT("The recreated item body is excluded automatically"), Scene.IsIgnored(Scene.Capsule->GetBodyInstance(), Scene.Cube->GetBodyInstance()));
	TestFalse(TEXT("Item recreation removes the departed ID from the surviving capsule"), Scene.SurvivorIgnores(Scene.Capsule->GetBodyInstance(), OldCubeId));
	const Chaos::FUniqueIdx OldCapsuleId = Scene.Capsule->GetBodyInstance()->GetPhysicsActor()->GetGameThreadAPI().UniqueIdx();
	Scene.Capsule->RecreatePhysicsState();
	Scene.Step();
	TestTrue(TEXT("The recreated capsule body is excluded automatically"), Scene.IsIgnored(Scene.Capsule->GetBodyInstance(), Scene.Cube->GetBodyInstance()));
	TestFalse(TEXT("Capsule recreation removes the departed ID from the surviving item"), Scene.SurvivorIgnores(Scene.Cube->GetBodyInstance(), OldCapsuleId));
	Scene.Registry->SetIgnored(SecondHand, Scene.Capsule, Scene.Cube, false);
	Scene.Step();
	TestFalse(TEXT("Last release restores physical contacts"), Scene.IsIgnored(Scene.Capsule->GetBodyInstance(), Scene.Cube->GetBodyInstance()));

	Scene.Registry->SetIgnored(FirstHand, Scene.Capsule, Scene.Cube, true);
	Scene.Step();
	FirstHand->Destroy();
	Scene.Step();
	TestFalse(TEXT("Destroyed owners cannot leak physical exclusions"), Scene.IsIgnored(Scene.Capsule->GetBodyInstance(), Scene.Cube->GetBodyInstance()));
	Scene.Registry->SetIgnored(SecondHand, Scene.Capsule, Scene.Cube, true);
	Scene.Step();
	const Chaos::FUniqueIdx DestroyedCubeId = Scene.Cube->GetBodyInstance()->GetPhysicsActor()->GetGameThreadAPI().UniqueIdx();
	Scene.Cube->DestroyComponent();
	Scene.Step();
	TestEqual(TEXT("Destroyed endpoints discard their registered requests"), Scene.Registry->GetRequestCount(Scene.Capsule, Scene.Cube), 0);
	TestFalse(TEXT("Component destruction leaves no departed ID in the surviving capsule"), Scene.SurvivorIgnores(Scene.Capsule->GetBodyInstance(), DestroyedCubeId));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FChaosCollisionIgnoreSimulationTest, "VRShooter.Interaction.CollisionIgnore.Simulation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FChaosCollisionIgnoreSimulationTest::RunTest(const FString& Parameters)
{
	FCollisionIgnoreWorld Scene;
	if (!TestNotNull(TEXT("A game-world collision registry exists"), Scene.Registry))
		return false;
	auto Launch = [&]()
	{
		Scene.Cube->SetWorldLocation(FVector(-100., 0., 100.), false, nullptr, ETeleportType::TeleportPhysics);
		Scene.Cube->SetPhysicsLinearVelocity(FVector(120., 0., 0.));
		Scene.Cube->SetPhysicsAngularVelocityInRadians(FVector::ZeroVector);
		Scene.Step(120);
		return Scene.Cube->GetComponentLocation().X;
	};
	TestTrue(TEXT("A physical cube collides with the capsule before exclusion"), Launch() < 0.);
	Scene.Registry->SetIgnored(Scene.Item, Scene.Capsule, Scene.Cube, true);
	Scene.Step();
	TestTrue(TEXT("The same cube passes through the same capsule with pair exclusion"), Launch() > 80.);
	Scene.Registry->RemoveOwner(Scene.Item);
	Scene.Step();
	TestTrue(TEXT("Removing the exclusion restores an actual blocking collision"), Launch() < 0.);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FChaosCollisionIgnoreSkeletalTest, "VRShooter.Interaction.CollisionIgnore.SkeletalBodies",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FChaosCollisionIgnoreSkeletalTest::RunTest(const FString& Parameters)
{
	FCollisionIgnoreWorld Scene;
	if (!TestNotNull(TEXT("A game-world collision registry exists"), Scene.Registry))
		return false;
	USkeletalMesh* Mesh = LoadObject<USkeletalMesh>(nullptr, TEXT("/Game/XRMannequins/Meshes/SKM_MannyXR_left.SKM_MannyXR_left"));
	if (!TestTrue(TEXT("A skeletal fixture with two reference bones loads"), Mesh && Mesh->GetRefSkeleton().GetNum() >= 2))
		return false;
	UPhysicsAsset* Asset = NewObject<UPhysicsAsset>();
	for (int32 Index = 0; Index < 2; ++Index)
	{
		USkeletalBodySetup* Body = NewObject<USkeletalBodySetup>(Asset);
		Body->BoneName = Mesh->GetRefSkeleton().GetBoneName(Index);
		Body->PhysicsType = Index == 0 ? PhysType_Default : PhysType_Kinematic;
		Body->AggGeom.BoxElems.Add(FKBoxElem(10.f, 10.f, 10.f));
		Asset->SkeletalBodySetups.Add(Body);
	}
	Asset->UpdateBodySetupIndexMap();
	Asset->UpdateBoundsBodiesArray();
	Asset->DisableCollision(0, 1);
	AActor* SkeletalActor = Scene.World->SpawnActor<AActor>();
	USkeletalMeshComponent* Skeletal = NewObject<USkeletalMeshComponent>(SkeletalActor);
	SkeletalActor->AddInstanceComponent(Skeletal);
	SkeletalActor->SetRootComponent(Skeletal);
	Skeletal->SetSkeletalMeshAsset(Mesh);
	Skeletal->SetPhysicsAsset(Asset);
	Skeletal->SetCollisionProfileName(TEXT("PhysicsActor"));
	Skeletal->SetEnableGravity(false);
	Skeletal->RegisterComponent();
	Skeletal->SetWorldLocation(FVector(500., 0., 100.));
	Skeletal->SetSimulatePhysics(true);
	Scene.Step();
	auto RootBody = [&]() { return Skeletal->GetBodyInstance(Asset->SkeletalBodySetups[0]->BoneName); };
	auto OtherBody = [&]() { return Skeletal->GetBodyInstance(Asset->SkeletalBodySetups[1]->BoneName); };
	if (!TestTrue(TEXT("Both skeletal bodies have independent Chaos particles"), RootBody() && OtherBody() && RootBody()->IsValidBodyInstance() && OtherBody()->IsValidBodyInstance()))
		return false;
	TestTrue(TEXT("Authored skeletal self-collision exclusion is active"), Scene.IsIgnored(RootBody(), OtherBody()));
	Scene.Registry->SetIgnored(Scene.Item, Scene.Capsule, Skeletal, true);
	Scene.Step();
	TestTrue(TEXT("The component pair excludes the root skeletal body"), Scene.IsIgnored(Scene.Capsule->GetBodyInstance(), RootBody()));
	TestTrue(TEXT("The component pair excludes the other skeletal body"), Scene.IsIgnored(Scene.Capsule->GetBodyInstance(), OtherBody()));
	TestTrue(TEXT("Adding external exclusions preserves skeletal self filtering"), Scene.IsIgnored(RootBody(), OtherBody()));
	Skeletal->RecreatePhysicsState();
	Scene.Step();
	TestTrue(TEXT("Recreation refreshes the root skeletal body exclusion"), Scene.IsIgnored(Scene.Capsule->GetBodyInstance(), RootBody()));
	TestTrue(TEXT("Recreation refreshes every child skeletal body exclusion"), Scene.IsIgnored(Scene.Capsule->GetBodyInstance(), OtherBody()));
	Scene.Registry->RemoveOwner(Scene.Item);
	Scene.Step();
	TestFalse(TEXT("Release restores capsule/root skeletal collision"), Scene.IsIgnored(Scene.Capsule->GetBodyInstance(), RootBody()));
	TestFalse(TEXT("Release restores capsule/child skeletal collision"), Scene.IsIgnored(Scene.Capsule->GetBodyInstance(), OtherBody()));
	TestTrue(TEXT("Release preserves the original skeletal self-collision exclusion"), Scene.IsIgnored(RootBody(), OtherBody()));
	return true;
}

#endif
