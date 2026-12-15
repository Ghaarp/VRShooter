#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "Components/StaticMeshComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/StaticMesh.h"
#include "Engine/SkeletalMesh.h"
#include "EnhancedInputComponent.h"
#include "InputAction.h"
#include "InputMappingContext.h"
#include "PhysicsEngine/PhysicsAsset.h"
#include "PhysicsEngine/SkeletalBodySetup.h"
#include "Engine/World.h"
#include "InteractiveSystem/Physics/CollisionSeparation.h"
#include "InteractiveSystem/Physics/ChaosCollisionIgnoreSubsystem.h"
#include "GameFramework/Pawn.h"
#include "InteractiveSystem/Component/InteractionPoint.h"
#include "InteractiveSystem/Component/ItemActionComponent.h"
#include "InteractiveSystem/Component/InteractionPointSocket.h"
#include "Items/ItemCube.h"
#include "Items/Revolver/BasicRevolver.h"
#include "Items/Rifle/Rifle.h"
#include "EngineUtils.h"
#include "VFX/NiagaraBulletTracer.h"
#include "Items/Rifle/RifleMagazine.h"
#include "Items/Rifle/MagazineWell.h"
#include "InteractiveSystem/Player/Component/HandSlot.h"
#include "InteractiveSystem/Player/Component/GrabManager.h"
#include "PhysicsEngine/PhysicsConstraintComponent.h"
#include "PhysicsEngine/BodyInstance.h"
#include "Chaos/Collision/CollisionConstraintFlags.h"
#include "Chaos/PBDRigidsEvolutionGBF.h"
#include "PBDRigidsSolver.h"
#include "Physics/PhysicsInterfaceCore.h"
#include "PhysicsProxy/SingleParticlePhysicsProxy.h"
#include "Tests/AttachmentTestTypes.h"
#include "Animation/Palms/PalmAnimator.h"
#include "Tests/PalmPoseFixture.h"
#include "Animation/AnimSequence.h"
#include "Player/VRPlayer.h"
#include "Player/Component/IK/HandsIKHelper.h"
#include "Player/Component/VRController/VRControllerComponent.h"
#include "Animation/UE5Skeleton/ControlRig/FullBodyCRStructs.h"
#include "UObject/UnrealType.h"

namespace
{
struct FAttachmentWorld
{
	UWorld* World;
	AItemCube* Item;
	AActor* Player;
	UInteractionPoint* Point;
	UAttachmentTestSlot* Slot;
	UStaticMeshComponent* Body;

	FAttachmentWorld(bool bUseUncontrolledPawn = false, TSubclassOf<AItemCube> ItemClass = AItemCube::StaticClass())
	{
		const FName Name = MakeUniqueObjectName(GetTransientPackage(), UWorld::StaticClass());
		const UWorld::InitializationValues Settings = UWorld::InitializationValues()
			.CreatePhysicsScene(true).ShouldSimulatePhysics(true).EnableTraceCollision(true).CreateNavigation(false).CreateAISystem(false);
		World = UWorld::CreateWorld(EWorldType::Game, false, Name, nullptr, true, ERHIFeatureLevel::Num, &Settings);
		GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
		World->InitializeActorsForPlay(FURL());
		Item = World->SpawnActor<AItemCube>(ItemClass);
		Body = CastChecked<UStaticMeshComponent>(Item->GetRootComponent());
		Body->SetStaticMesh(LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube")));
		Point = AddPoint();
		Player = bUseUncontrolledPawn ? World->SpawnActor<APawn>() : World->SpawnActor<AActor>();
		USceneComponent* Root = NewObject<USceneComponent>(Player);
		Player->AddInstanceComponent(Root);
		Player->SetRootComponent(Root);
		Root->RegisterComponent();
		Slot = NewObject<UAttachmentTestSlot>(Player);
		Player->AddInstanceComponent(Slot);
		Slot->SetupAttachment(Root);
		Slot->RegisterComponent();
	}

	~FAttachmentWorld()
	{
		Item->Destroy();
		Player->Destroy();
		World->DestroyWorld(false);
		GEngine->DestroyWorldContext(World);
	}

	UInteractionPoint* AddPoint()
	{
		UInteractionPoint* Result = NewObject<UInteractionPoint>(Item);
		Item->AddInstanceComponent(Result);
		Result->SetupAttachment(Item->GetRootComponent());
		Result->RegisterComponent();
		return Result;
	}

	template<typename THand = UHandSlot>
	THand* AddHand(UStaticMeshComponent*& PhysicalHand)
	{
		if (!Player->FindComponentByClass<UGrabManager>())
		{
			UGrabManager* Manager = NewObject<UGrabManager>(Player);
			Player->AddInstanceComponent(Manager);
			Manager->RegisterComponent();
		}
		PhysicalHand = NewObject<UStaticMeshComponent>(Player);
		Player->AddInstanceComponent(PhysicalHand);
		PhysicalHand->SetupAttachment(Player->GetRootComponent());
		PhysicalHand->SetStaticMesh(Body->GetStaticMesh());
		PhysicalHand->SetRelativeScale3D(FVector(0.1));
		PhysicalHand->SetCollisionEnabled(ECollisionEnabled::PhysicsOnly);
		PhysicalHand->SetEnableGravity(false);
		PhysicalHand->RegisterComponent();
		PhysicalHand->SetSimulatePhysics(true);
		THand* Hand = NewObject<THand>(Player);
		Player->AddInstanceComponent(Hand);
		Hand->SetupAttachment(Player->GetRootComponent());
		Hand->SetPhysicalHand(PhysicalHand);
		Hand->RegisterComponent();
		if (!Player->HasActorBegunPlay())
		{
			Item->DispatchBeginPlay();
			Player->DispatchBeginPlay();
		}
		return Hand;
	}
};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAttachmentCollisionTest, "VRShooter.Interaction.Attachment.CollisionPolicy",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAttachmentCollisionTest::RunTest(const FString& Parameters)
{
	for (bool bInstant : {false, true})
	{
		FAttachmentWorld Scene;
		UCapsuleComponent* Capsule = NewObject<UCapsuleComponent>(Scene.Player);
		Scene.Player->AddInstanceComponent(Capsule);
		Capsule->SetupAttachment(Scene.Player->GetRootComponent());
		Capsule->InitCapsuleSize(20.f, 40.f);
		Capsule->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
		Capsule->SetCollisionResponseToAllChannels(ECR_Block);
		Capsule->RegisterComponent();
		UStaticMeshComponent* PhysicalHand;
		UHandSlot* Hand = Scene.AddHand(PhysicalHand);
		PhysicalHand->SetCollisionResponseToAllChannels(ECR_Ignore);
		Scene.Body->SetSimulatePhysics(false);
		Scene.Body->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
		Scene.Body->SetCollisionResponseToAllChannels(ECR_Block);
		Scene.Item->SetActorLocation(FVector(200., 0., 0.));
		FHitResult Hit;
		Capsule->MoveComponent(FVector(400., 0., 0.), FQuat::Identity, true, &Hit);
		TestTrue(TEXT("An unheld item blocks a real capsule sweep"), Hit.bBlockingHit && Hit.GetComponent() == Scene.Body);
		Capsule->SetWorldLocation(FVector::ZeroVector);
		// Keep the instantaneous destination away from the capsule's start position.
		Hand->SetWorldLocation(FVector(200., 0., 0.));
		Scene.Point->Attach(Hand, bInstant);
		TestTrue(TEXT("Capsule excludes the item at attachment start"), Capsule->GetMoveIgnoreComponents().Contains(Scene.Body));
		Capsule->MoveComponent(FVector(400., 0., 0.), FQuat::Identity, true, &Hit);
		TestFalse(TEXT("A real capsule sweep passes through the grabbed item"), Hit.bBlockingHit);
		TestEqual(TEXT("Hand mode preserves world collision"), Scene.Body->GetCollisionEnabled(), ECollisionEnabled::QueryAndPhysics);
		FCollisionQueryParams Query;
		Query.AddIgnoredActor(Scene.Player);
		Scene.World->LineTraceSingleByChannel(Hit, FVector(100., 0., 0.), FVector(300., 0., 0.), ECC_Visibility, Query);
		TestTrue(TEXT("Held item still blocks world queries"), Hit.bBlockingHit && Hit.GetComponent() == Scene.Body);
		Scene.Item->Tick(3.f);
		UStaticMeshComponent* OtherHandBody;
		UHandSlot* OtherHand = Scene.AddHand(OtherHandBody);
		UInteractionPoint* OtherPoint = Scene.AddPoint();
		OtherPoint->Attach(OtherHand, true);
		Scene.Point->Detach();
		PhysicalHand->SetWorldLocation(Scene.Body->GetComponentLocation(), false, nullptr, ETeleportType::TeleportPhysics);
		TestTrue(TEXT("Second hand retains capsule exclusion"), Capsule->GetMoveIgnoreComponents().Contains(Scene.Body));
		UChaosCollisionIgnoreSubsystem* Registry = Scene.World->GetSubsystem<UChaosCollisionIgnoreSubsystem>();
		Scene.Item->Tick(10.f);
		TestEqual(TEXT("Released hand stays excluded while overlapping beyond former timeout"), Registry->GetRequestCount(PhysicalHand, Scene.Body), 1);
		PhysicalHand->SetWorldLocation(Scene.Body->GetComponentLocation() + FVector(1000., 0., 0.), false, nullptr, ETeleportType::TeleportPhysics);
		Scene.Item->Tick(0.f);
		TestEqual(TEXT("Released hand collision returns on separation while second hand holds"), Registry->GetRequestCount(PhysicalHand, Scene.Body), 0);
		TestEqual(TEXT("Holding hand still excludes all item bodies"), Registry->GetRequestCount(OtherHandBody, Scene.Body), 1);
		TestTrue(TEXT("Capsule stays excluded even when clear if another hand holds"), Capsule->GetMoveIgnoreComponents().Contains(Scene.Body));
		OtherPoint->Detach();
		Capsule->SetWorldLocation(Scene.Body->GetComponentLocation());
		OtherHandBody->SetWorldLocation(Scene.Body->GetComponentLocation(), false, nullptr, ETeleportType::TeleportPhysics);
		Scene.Item->Tick(10.f);
		TestTrue(TEXT("Last release retains capsule sweeps for as long as overlap persists"), Capsule->GetMoveIgnoreComponents().Contains(Scene.Body));
		OtherPoint->Attach(OtherHand, true);
		Capsule->SetWorldLocation(Scene.Body->GetComponentLocation() + FVector(1000., 0., 0.));
		OtherHandBody->SetWorldLocation(Scene.Body->GetComponentLocation() + FVector(1000., 0., 0.), false, nullptr, ETeleportType::TeleportPhysics);
		Scene.Item->Tick(0.f);
		TestTrue(TEXT("Regrab cancels pending capsule restoration even when separated"), Capsule->GetMoveIgnoreComponents().Contains(Scene.Body));
		TestEqual(TEXT("Regrab cancels pending hand restoration even when separated"), Registry->GetRequestCount(OtherHandBody, Scene.Body), 1);
		OtherPoint->Detach();
		OtherHandBody->SetWorldLocation(Scene.Body->GetComponentLocation(), false, nullptr, ETeleportType::TeleportPhysics);
		Scene.Item->Tick(0.f);
		TestFalse(TEXT("Separated capsule restores immediately after final release"), Capsule->GetMoveIgnoreComponents().Contains(Scene.Body));
		TestEqual(TEXT("Hand still overlapping stays excluded independently of capsule"), Registry->GetRequestCount(OtherHandBody, Scene.Body), 1);
		OtherHandBody->SetWorldLocation(Scene.Body->GetComponentLocation() + FVector(1000., 0., 0.), false, nullptr, ETeleportType::TeleportPhysics);
		Scene.Item->Tick(0.f);
		TestEqual(TEXT("Last hand simulation collision restored on separation"), Registry->GetRequestCount(OtherHandBody, Scene.Body), 0);
		UInventorySlot* Inventory = NewObject<UInventorySlot>(Scene.Player);
		Scene.Player->AddInstanceComponent(Inventory);
		Inventory->SetupAttachment(Scene.Player->GetRootComponent());
		Inventory->SetPointType(InteractablePointType::None);
		Inventory->RegisterComponent();
		UStaticMeshComponent* Child = NewObject<UStaticMeshComponent>(Scene.Item);
		Scene.Item->AddInstanceComponent(Child);
		Child->SetupAttachment(Scene.Body);
		Child->SetStaticMesh(Scene.Body->GetStaticMesh());
		Child->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
		Child->RegisterComponent();
		Scene.Point->Attach(Inventory, bInstant);
		TestEqual(TEXT("Inventory immediately removes root collision"), Scene.Body->GetCollisionEnabled(), ECollisionEnabled::NoCollision);
		TestEqual(TEXT("Inventory immediately removes child collision"), Child->GetCollisionEnabled(), ECollisionEnabled::NoCollision);
		Scene.Item->Tick(3.f);
		TestTrue(TEXT("Collisionless inventory item remains attached"), Scene.Item->IsAttached());
		const FVector StoredLocation = Scene.Item->GetActorLocation();
		Scene.World->LineTraceSingleByChannel(Hit, StoredLocation - FVector(100., 0., 0.), StoredLocation + FVector(100., 0., 0.), ECC_Visibility, Query);
		TestFalse(TEXT("Inventory root and child disappear from world queries"), Hit.bBlockingHit);
		Scene.Point->Detach();
		TestEqual(TEXT("Inventory release restores root mode"), Scene.Body->GetCollisionEnabled(), ECollisionEnabled::QueryAndPhysics);
		TestEqual(TEXT("Inventory release restores distinct child mode"), Child->GetCollisionEnabled(), ECollisionEnabled::QueryOnly);
		Scene.Point->Attach(Inventory);
		Scene.Item->Tick(Scene.Item->GetAttachmentTime() * 0.5f);
		Scene.Point->Detach();
		TestEqual(TEXT("Cancelled inventory transition restores collision"), Scene.Body->GetCollisionEnabled(), ECollisionEnabled::QueryAndPhysics);
		// Cancellation must preserve exclusions that existed before the grab.
		Capsule->IgnoreComponentWhenMoving(Scene.Body, true);
		Scene.Point->Attach(Hand);
		Scene.Point->Detach();
		TestTrue(TEXT("Cancellation preserves pre-existing sweep ignores"), Capsule->GetMoveIgnoreComponents().Contains(Scene.Body));
		Capsule->SetWorldLocation(Scene.Body->GetComponentLocation() + FVector(1000., 0., 0.));
		Scene.Item->Tick(0.f);
		TestFalse(TEXT("Cancellation removes only its reverse ignore"), Scene.Body->GetMoveIgnoreComponents().Contains(Capsule));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FReleaseCollisionMotionTest, "VRShooter.Interaction.Attachment.ReleaseCollisionMotion",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FReleaseCollisionMotionTest::RunTest(const FString& Parameters)
{
	FAttachmentWorld Scene;
	UCapsuleComponent* Capsule = NewObject<UCapsuleComponent>(Scene.Player);
	Scene.Player->AddInstanceComponent(Capsule);
	Capsule->SetupAttachment(Scene.Player->GetRootComponent());
	Capsule->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
	Capsule->SetCollisionResponseToAllChannels(ECR_Block);
	Capsule->RegisterComponent();
	UStaticMeshComponent* PhysicalHand;
	UHandSlot* Hand = Scene.AddHand(PhysicalHand);
	PhysicalHand->SetCollisionResponseToAllChannels(ECR_Block);
	Scene.Body->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
	Scene.Body->SetCollisionResponseToAllChannels(ECR_Block);
	Scene.Body->SetEnableGravity(false);
	Scene.Body->SetLinearDamping(0.f);
	Scene.Body->SetAngularDamping(0.f);
	Scene.Body->SetSimulatePhysics(true);
	Scene.Point->Attach(Hand, true);
	Scene.World->BeginPlay();
	TGuardValue<uint64> FrameCounterGuard(GFrameCounter, GFrameCounter);
	auto Step = [&]()
	{
		++GFrameCounter;
		Scene.World->Tick(LEVELTICK_All, 1.f / 60.f);
	};
	Step();
	const FVector Velocity(120., 0., 0.);
	Scene.Body->SetPhysicsLinearVelocity(Velocity);
	Scene.Body->SetPhysicsAngularVelocityInRadians(FVector::ZeroVector);
	Scene.Point->Detach();
	const FVector Start = Scene.Body->GetComponentLocation();
	TestTrue(TEXT("Release preserves existing linear velocity"), Scene.Body->GetPhysicsLinearVelocity().Equals(Velocity, 0.01));
	for (int32 Index = 0; Index < 36; ++Index)
		Step();
	TestTrue(TEXT("Overlapping hand and capsule do not launch the released item"),
		Scene.Body->GetPhysicsLinearVelocity().Equals(Velocity, 0.1));
	TestTrue(TEXT("Released item follows its existing motion until separation"),
		Scene.Body->GetComponentLocation().Equals(Start + Velocity * 0.6, 0.5));
	TestTrue(TEXT("World collision stays enabled until separation"),
		Scene.Body->GetCollisionEnabled() == ECollisionEnabled::QueryAndPhysics);
	TestTrue(TEXT("Capsule overlap remains excluded beyond former half-second timeout"), Capsule->GetMoveIgnoreComponents().Contains(Scene.Body));
	Capsule->SetWorldLocation(Scene.Body->GetComponentLocation() + FVector(1000., 0., 0.));
	Scene.Item->Tick(0.f);
	TestFalse(TEXT("Actual moving item restores capsule collision once clear"), Capsule->GetMoveIgnoreComponents().Contains(Scene.Body));
	Scene.Point->Attach(Hand, true);
	Scene.Point->Detach();
	Scene.Item->Destroy();
	TestFalse(TEXT("Destroying item clears pending capsule sweep ignore"), Capsule->GetMoveIgnoreComponents().Contains(Scene.Body));
	Scene.Item->Tick(0.f);
	return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FReleaseCollisionRegrabTransferTest, "VRShooter.Interaction.Attachment.ReleaseCollisionRegrabTransfer",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FReleaseCollisionRegrabTransferTest::RunTest(const FString& Parameters)
{
	for (bool bInstant : {false, true})
		for (bool bReverseHands : {false, true})
		{
			FAttachmentWorld Scene;
			UCapsuleComponent* Capsule = NewObject<UCapsuleComponent>(Scene.Player);
			Scene.Player->AddInstanceComponent(Capsule);
			Capsule->SetupAttachment(Scene.Player->GetRootComponent());
			Capsule->InitCapsuleSize(20.f, 40.f);
			Capsule->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
			Capsule->SetCollisionResponseToAllChannels(ECR_Block);
			Capsule->RegisterComponent();
			UStaticMeshComponent* Hands[2];
			UHandSlot* Slots[2] = {Scene.AddHand(Hands[0]), Scene.AddHand(Hands[1])};
			UHandSlot* First = Slots[bReverseHands ? 1 : 0];
			UHandSlot* Second = Slots[bReverseHands ? 0 : 1];
			UStaticMeshComponent* FirstBody = CastChecked<UStaticMeshComponent>(First->GetPhysicalHand());
			UStaticMeshComponent* SecondBody = CastChecked<UStaticMeshComponent>(Second->GetPhysicalHand());
			for (UStaticMeshComponent* HandBody : Hands)
				HandBody->SetCollisionResponseToAllChannels(ECR_Block);
			SecondBody->SetWorldLocation(FVector(1000., 0., 0.), false, nullptr, ETeleportType::TeleportPhysics);
			Scene.Body->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
			Scene.Body->SetCollisionResponseToAllChannels(ECR_Block);
			Scene.Body->SetEnableGravity(false);
			Scene.Body->SetSimulatePhysics(true);
			UInteractionPoint* OtherPoint = Scene.AddPoint();
			UChaosCollisionIgnoreSubsystem* Registry = Scene.World->GetSubsystem<UChaosCollisionIgnoreSubsystem>();
			if (!TestNotNull(TEXT("Collision registry exists"), Registry))
				return false;
			// Isolate item filtering from fixture hand/hand and hand/capsule self contacts.
			// Keep every hand/item response blocking so only the item lifecycle controls those pairs.
			Registry->SetIgnored(Scene.Player, FirstBody, SecondBody, true);
			Registry->SetIgnored(Scene.Player, Capsule, FirstBody, true);
			Registry->SetIgnored(Scene.Player, Capsule, SecondBody, true);
			Scene.World->BeginPlay();
			TGuardValue<uint64> FrameCounterGuard(GFrameCounter, GFrameCounter);
			auto Step = [&](int32 Count)
			{
				for (int32 Index = 0; Index < Count; ++Index)
				{
					++GFrameCounter;
					Scene.World->Tick(LEVELTICK_All, 1.f / 60.f);
				}
			};
			auto IsIgnoredInSolver = [&](UPrimitiveComponent* Other)
			{
				bool bIgnored = false;
				FPhysicsCommand::ExecuteRead(Other->GetBodyInstance()->GetPhysicsActor(), Scene.Body->GetBodyInstance()->GetPhysicsActor(),
					[&](const FPhysicsActorHandle& A, const FPhysicsActorHandle& B)
					{
						Chaos::FPhysicsSolver* Solver = A->GetSolver<Chaos::FPhysicsSolver>();
						if (Solver && Solver == B->GetSolver<Chaos::FPhysicsSolver>())
							bIgnored = Solver->GetEvolution()->GetBroadPhase().GetIgnoreCollisionManager().IgnoresCollision(
								A->GetGameThreadAPI().UniqueIdx(), B->GetGameThreadAPI().UniqueIdx());
					});
				return bIgnored;
			};
			auto CheckState = [&](const TCHAR* Stage, bool bFirst, bool bSecond, bool bCapsule)
			{
				Step(2); // Consume registry changes in Chaos, not just the game-thread owner list.
				UPrimitiveComponent* Endpoints[] = {FirstBody, SecondBody, Capsule};
				const bool Expected[] = {bFirst, bSecond, bCapsule};
				for (int32 Index = 0; Index < 3; ++Index)
				{
					const FString Label = FString::Printf(TEXT("Instant=%d Reverse=%d %s pair=%d"), bInstant, bReverseHands, Stage, Index);
					TestEqual(Label + TEXT(" registry owners"), Registry->GetRequestCount(Endpoints[Index], Scene.Body), Expected[Index] ? 1 : 0);
					TestEqual(Label + TEXT(" Chaos filter"), IsIgnoredInSolver(Endpoints[Index]), Expected[Index]);
					TestEqual(Label + TEXT(" endpoint sweep"), Endpoints[Index]->GetMoveIgnoreComponents().Contains(Scene.Body), Expected[Index]);
					TestEqual(Label + TEXT(" item sweep"), Scene.Body->GetMoveIgnoreComponents().Contains(Endpoints[Index]), Expected[Index]);
				}
			};
			auto MoveAway = [&](UPrimitiveComponent* Component, const FVector& Offset)
			{
				Component->SetWorldLocation(Scene.Body->GetComponentLocation() + Offset, false, nullptr, ETeleportType::TeleportPhysics);
			};

			Scene.Point->Attach(First, bInstant);
			Scene.Item->Tick(3.f);
			TestTrue(TEXT("First grip completes"), First->IsWeldedTo(Scene.Point));
			CheckState(TEXT("first grip"), true, false, true);
			Scene.Point->Detach();
			Step(40); // Stay inside longer than the removed fixed timeout.
			TestFalse(TEXT("First release really overlaps the hand"), InteractionCollision::AreComponentsSeparated(FirstBody, Scene.Body));
			TestFalse(TEXT("First release really overlaps the capsule"), InteractionCollision::AreComponentsSeparated(Capsule, Scene.Body));
			CheckState(TEXT("released inside first hand"), true, false, true);

			Scene.Point->Attach(First, bInstant);
			Scene.Item->Tick(3.f);
			TestTrue(TEXT("Same hand regrabs before separation"), First->IsWeldedTo(Scene.Point));
			// Prove regrab cancelled pending restoration even if the hand briefly clears.
			const FTransform HandPose = FirstBody->GetComponentTransform();
			MoveAway(FirstBody, FVector(1000., 0., 0.));
			Scene.Item->Tick(0.f);
			TestEqual(TEXT("Regrabbed hand cannot restore from a stale pending release"), Registry->GetRequestCount(FirstBody, Scene.Body), 1);
			FirstBody->SetWorldTransform(HandPose, false, nullptr, ETeleportType::TeleportPhysics);
			MoveAway(Capsule, FVector(0., 1000., 0.));
			CheckState(TEXT("regrab retains clear capsule while held"), true, false, true);
			Capsule->SetWorldLocation(Scene.Body->GetComponentLocation());
			OtherPoint->Attach(Second, true);
			TestTrue(TEXT("Second hand joins the regrabbed item"), Second->IsWeldedTo(OtherPoint));
			CheckState(TEXT("both hands after regrab"), true, true, true);
			Scene.Point->Detach();
			CheckState(TEXT("transferred to second hand with first still overlapping"), true, true, true);
			OtherPoint->Detach();
			Step(40);
			TestFalse(TEXT("Final release still overlaps first hand"), InteractionCollision::AreComponentsSeparated(FirstBody, Scene.Body));
			TestFalse(TEXT("Final release still overlaps second hand"), InteractionCollision::AreComponentsSeparated(SecondBody, Scene.Body));
			TestFalse(TEXT("Final release still overlaps capsule"), InteractionCollision::AreComponentsSeparated(Capsule, Scene.Body));
			CheckState(TEXT("other hand released last inside all endpoints"), true, true, true);

			MoveAway(FirstBody, FVector(1000., 0., 0.));
			CheckState(TEXT("first hand cleared"), false, true, true);
			MoveAway(Capsule, FVector(0., 1000., 0.));
			CheckState(TEXT("capsule cleared"), false, true, false);
			MoveAway(SecondBody, FVector(-1000., 0., 0.));
			CheckState(TEXT("every endpoint cleared"), false, false, false);
			Step(40);
			CheckState(TEXT("no stale exclusion returns"), false, false, false);
			FHitResult Hit;
			Capsule->MoveComponent(FVector(0., -2000., 0.), FQuat::Identity, true, &Hit);
			TestTrue(TEXT("Restored capsule performs a real blocking sweep against the item"), Hit.bBlockingHit && Hit.GetComponent() == Scene.Body);
		}
	return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FReleaseCollisionGeometryTest, "VRShooter.Interaction.Attachment.ReleaseCollisionGeometry",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FReleaseCollisionGeometryTest::RunTest(const FString& Parameters)
{
	FAttachmentWorld Scene;
	USkeletalMesh* Mesh = LoadObject<USkeletalMesh>(nullptr, TEXT("/Game/XRMannequins/Meshes/SKM_MannyXR_left.SKM_MannyXR_left"));
	if (!TestTrue(TEXT("Two-bone skeletal fixture loads"), Mesh && Mesh->GetRefSkeleton().GetNum() >= 2))
		return false;
	UPhysicsAsset* Asset = NewObject<UPhysicsAsset>();
	for (int32 Index = 0; Index < 2; ++Index)
	{
		USkeletalBodySetup* Setup = NewObject<USkeletalBodySetup>(Asset);
		Setup->BoneName = Mesh->GetRefSkeleton().GetBoneName(Index);
		Setup->PhysicsType = PhysType_Kinematic;
		FKBoxElem Box(10.f, 10.f, 10.f);
		Box.Center = FVector(40., 0., 0.);
		Setup->AggGeom.BoxElems.Add(Box);
		Asset->SkeletalBodySetups.Add(Setup);
	}
	Asset->UpdateBodySetupIndexMap();
	Asset->UpdateBoundsBodiesArray();
	auto AddSkeletal = [&](AActor* Owner)
	{
		USkeletalMeshComponent* Component = NewObject<USkeletalMeshComponent>(Owner);
		Owner->AddInstanceComponent(Component);
		Component->SetSkeletalMeshAsset(Mesh);
		Component->SetPhysicsAsset(Asset);
		Component->SetCollisionEnabled(ECollisionEnabled::PhysicsOnly);
		Component->SetCollisionResponseToAllChannels(ECR_Ignore);
		Component->SetGenerateOverlapEvents(false);
		Component->RegisterComponent();
		return Component;
	};
	USkeletalMeshComponent* First = AddSkeletal(Scene.Item);
	USkeletalMeshComponent* Second = AddSkeletal(Scene.Player);
	auto PlaceBody = [&](USkeletalMeshComponent* Component, int32 Index, const FVector& Location)
	{
		FBodyInstance* Body = Component->GetBodyInstance(Asset->SkeletalBodySetups[Index]->BoneName);
		if (!Body || !Body->IsValidBodyInstance())
			return false;
		Body->SetBodyTransform(FTransform(Location), ETeleportType::TeleportPhysics);
		return true;
	};
	if (!TestTrue(TEXT("All kinematic skeletal bodies exist"),
		PlaceBody(First, 0, FVector::ZeroVector) && PlaceBody(First, 1, FVector(300., 0., 0.))
		&& PlaceBody(Second, 0, FVector(1000., 0., 0.)) && PlaceBody(Second, 1, FVector(300., 0., 0.))))
		return false;
	TestFalse(TEXT("Child-only skeletal/skeletal intersection is detected without queries or events"),
		InteractionCollision::AreComponentsSeparated(First, Second));
	PlaceBody(Second, 1, FVector(500., 0., 0.));
	TestTrue(TEXT("Skeletal components separate only when every body pair clears"),
		InteractionCollision::AreComponentsSeparated(First, Second));
	Scene.Body->SetWorldScale3D(FVector(0.1));
	Scene.Body->SetCollisionEnabled(ECollisionEnabled::PhysicsOnly);
	Scene.Body->SetGenerateOverlapEvents(false);
	Scene.Body->SetCollisionResponseToAllChannels(ECR_Ignore);
	Scene.Body->SetWorldLocation(FVector(340., 0., 0.));
	TestFalse(TEXT("Authored local shape offset is included for a child skeletal body"),
		InteractionCollision::AreComponentsSeparated(First, Scene.Body));
	Scene.Body->SetWorldLocation(FVector(300., 0., 0.));
	TestTrue(TEXT("Empty space at the bone origin is not treated as shape overlap"),
		InteractionCollision::AreComponentsSeparated(First, Scene.Body));
	Scene.Body->DestroyPhysicsState();
	TestFalse(TEXT("Missing physics state cannot prematurely restore collision"),
		InteractionCollision::AreComponentsSeparated(First, Scene.Body));
	Scene.Body->RecreatePhysicsState();
	TestTrue(TEXT("Separated recreated body can restore collision"),
		InteractionCollision::AreComponentsSeparated(First, Scene.Body));
	return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FPhysicsRestoreTest, "VRShooter.Interaction.Attachment.PhysicsRestore",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FPhysicsRestoreTest::RunTest(const FString& Parameters)
{
	for (bool bSimulation : {false, true})
		for (bool bGravity : {false, true})
			for (bool bInstant : {false, true})
			{
				FAttachmentWorld Scene;
				UStaticMeshComponent* HandBody;
				UAttachmentTestHand* Hand = Scene.AddHand<UAttachmentTestHand>(HandBody);
				UStaticMeshComponent* SecondBody;
				UHandSlot* Second = Scene.AddHand(SecondBody);
				const FVector OriginalScale(0.75, 1.25, 1.5);
				Scene.Item->SetActorScale3D(OriginalScale);
				Hand->ScaleRatio = 0.65f;
				UInteractionPoint* SecondPoint = Scene.AddPoint();
				UInventorySlot* Inventory = NewObject<UInventorySlot>(Scene.Player);
				Scene.Player->AddInstanceComponent(Inventory);
				Inventory->SetPointType(InteractablePointType::None);
				Inventory->SetupAttachment(Scene.Player->GetRootComponent());
				Inventory->RegisterComponent();
				UStaticMeshComponent* ExtraBody = NewObject<UStaticMeshComponent>(Scene.Item);
				Scene.Item->AddInstanceComponent(ExtraBody);
				ExtraBody->SetStaticMesh(Scene.Body->GetStaticMesh());
				ExtraBody->RegisterComponent();
				auto Reset = [&]()
				{
					Scene.Body->SetSimulatePhysics(bSimulation);
					Scene.Body->SetEnableGravity(bGravity);
					ExtraBody->SetSimulatePhysics(!bSimulation);
					ExtraBody->SetEnableGravity(!bGravity);
				};
				auto Check = [&]()
				{
					TestTrue(TEXT("Original item scale restored"), Scene.Item->GetActorScale3D().Equals(OriginalScale, 0.001));
					TestEqual(TEXT("Original collision mode restored"), Scene.Body->GetCollisionEnabled(), ECollisionEnabled::QueryAndPhysics);
					TestEqual(TEXT("Original simulation restored"), Scene.Body->IsSimulatingPhysics(), bSimulation);
					TestEqual(TEXT("Original gravity restored"), Scene.Body->IsGravityEnabled(), bGravity);
					TestEqual(TEXT("Child simulation restored independently"), ExtraBody->IsSimulatingPhysics(), !bSimulation);
					TestEqual(TEXT("Child gravity restored independently"), ExtraBody->IsGravityEnabled(), !bGravity);
				};
				Reset();
				Scene.Point->Attach(Hand, bInstant);
				Scene.Item->Tick(3.f);
				TestTrue(TEXT("Real primary hand weld succeeds"), Hand->IsWeldedTo(Scene.Point));
				TestTrue(TEXT("Player ratio multiplies authored item scale"), Scene.Item->GetActorScale3D().Equals(OriginalScale * Hand->ScaleRatio, 0.001));
				SecondPoint->Attach(Second, true);
				TestTrue(TEXT("Real secondary hand weld succeeds"), Second->IsWeldedTo(SecondPoint));
				Scene.Point->Detach();
				TestTrue(TEXT("Remaining hand retains simulation"), Scene.Body->IsSimulatingPhysics());
				TestFalse(TEXT("Remaining hand retains disabled gravity"), Scene.Body->IsGravityEnabled());
				TestTrue(TEXT("Remaining hand retains scaled item"), Scene.Item->GetActorScale3D().Equals(OriginalScale * Hand->ScaleRatio, 0.001));
				SecondPoint->Detach();
				Check();
				Reset();
				Scene.Point->Attach(Inventory, bInstant);
				Scene.Item->Tick(3.f);
				TestTrue(TEXT("Inventory weld succeeds"), Inventory->IsWeldedTo(Scene.Point));
				TestFalse(TEXT("Inventory suspends simulation"), Scene.Body->IsSimulatingPhysics());
				Scene.Point->Detach();
				Check();
				Reset();
				Scene.Point->Attach(Hand);
				Scene.Item->Tick(Scene.Item->GetAttachmentTime() * 0.5f);
				Scene.Point->Detach();
				Check();
				Reset();
				Inventory->SetSocketName(TEXT("MissingSocket"));
				Scene.Point->Attach(Inventory, bInstant);
				Scene.Item->Tick(3.f);
				TestFalse(TEXT("Invalid socket rejects weld"), Scene.Item->IsAttached());
				Check();
				Reset();
				Hand->OnWeld = [&]() { Scene.Point->Detach(); };
				Scene.Point->Attach(Hand, bInstant);
				Scene.Item->Tick(3.f);
				TestFalse(TEXT("Reentrant cancellation leaves no physical binding"), Hand->IsWeldedTo(Scene.Point));
				Check();
			}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAttachmentStateTest, "VRShooter.Interaction.Attachment.State",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAttachmentStateTest::RunTest(const FString& Parameters)
{
	FAttachmentWorld Scene;
	TestTrue(TEXT("Test items support attachment ticking"), Scene.Item->PrimaryActorTick.bCanEverTick);
	TestTrue(TEXT("Interaction points expose their interactable owner"), Scene.Point->GetInteractableOwner() == Scene.Item);
	Scene.Point->Attach(nullptr);
	TestFalse(TEXT("A null master does not begin attachment"), Scene.Item->IsAttaching());
	Scene.Item->Attach(nullptr, Scene.Slot);
	TestFalse(TEXT("A null slave does not begin attachment"), Scene.Item->IsAttaching());

	Scene.Body->SetSimulatePhysics(true);
	TestTrue(TEXT("The fixture begins with a simulated body"), Scene.Body->IsSimulatingPhysics());
	Scene.Point->Attach(Scene.Slot);
	TestTrue(TEXT("Point attachment starts actor attachment"), Scene.Item->IsAttaching());
	TestFalse(TEXT("Attachment disables physics"), Scene.Body->IsSimulatingPhysics());
	Scene.Slot->DestroyComponent();
	Scene.Item->Tick(0.1f);
	TestFalse(TEXT("Losing the master clears the attachment lock"), Scene.Item->IsAttaching());
	TestTrue(TEXT("Losing the master restores previously enabled physics"), Scene.Body->IsSimulatingPhysics());
	TestEqual(TEXT("A destroyed target is never welded"), Scene.Slot->WeldCount, 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAttachmentDurationTest, "VRShooter.Interaction.Attachment.Duration",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAttachmentDurationTest::RunTest(const FString& Parameters)
{
	FAttachmentWorld Scene;
	TestEqual(TEXT("Attachment defaults to 200 ms"), Scene.Item->GetAttachmentTime(), 0.2f);
	UInteractionPoint* OtherPoint = Scene.AddPoint();
	bool bLockedDuringWeld = false;
	Scene.Slot->OnWeld = [&Scene, OtherPoint, &bLockedDuringWeld]()
	{
		bLockedDuringWeld = Scene.Item->IsAttaching();
		OtherPoint->Attach(Scene.Slot);
	};

	Scene.Point->Attach(Scene.Slot);
	Scene.Item->Tick(0.05f);
	OtherPoint->Attach(Scene.Slot);
	Scene.Item->Tick(0.05f);
	Scene.Point->Attach(Scene.Slot);
	TestEqual(TEXT("Weld is not called before the 200 ms deadline"), Scene.Slot->WeldCount, 0);
	Scene.Item->Tick(0.1f);
	TestEqual(TEXT("Repeated Attach calls do not restart the 200 ms timer"), Scene.Slot->WeldCount, 1);
	TestTrue(TEXT("The actor remains locked throughout Weld"), bLockedDuringWeld);
	TestFalse(TEXT("Attachment unlocks after Weld and rejects reentrant Attach"), Scene.Item->IsAttaching());
	Scene.Item->Tick(5.f);
	TestEqual(TEXT("Subsequent ticks do not call Weld again"), Scene.Slot->WeldCount, 1);

	Scene.Point->Attach(Scene.Slot);
	TestTrue(TEXT("Another attachment can start after completion"), Scene.Item->IsAttaching());
	Scene.Item->Tick(4.f);
	TestEqual(TEXT("A tick beyond the deadline completes attachment once"), Scene.Slot->WeldCount, 2);

	FFloatProperty* TimeProperty = FindFProperty<FFloatProperty>(AInteractableActor::StaticClass(), TEXT("AttachmentTime"));
	if (!TestNotNull(TEXT("Attachment duration is configurable"), TimeProperty))
		return false;
	TimeProperty->SetPropertyValue_InContainer(Scene.Item, 0.f);
	Scene.Point->Attach(Scene.Slot);
	Scene.Item->Tick(0.f);
	TestEqual(TEXT("A zero duration completes on the next tick without division by zero"), Scene.Slot->WeldCount, 3);
	TestFalse(TEXT("Zero-duration attachment also releases its lock"), Scene.Item->IsAttaching());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAttachmentMovingTargetTest, "VRShooter.Interaction.Attachment.MovingTarget",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAttachmentMovingTargetTest::RunTest(const FString& Parameters)
{
	FAttachmentWorld Scene;
	const float AttachmentTime = Scene.Item->GetAttachmentTime();
	Scene.Item->SetActorTransform(FTransform(FRotator(20., -35., 15.), FVector(100., -40., 60.), FVector(0.75, 1.25, 1.5)));
	Scene.Point->SetRelativeTransform(FTransform(FRotator(-20., 40., 10.), FVector(30., -15., 12.), FVector(0.8)));
	UInteractionPoint* OtherPoint = Scene.AddPoint();
	OtherPoint->SetRelativeLocation(FVector(-80., 20., 10.));
	Scene.Slot->ScaleRatio = 1.5f;
	Scene.Slot->SetWorldTransform(FTransform(FRotator(10., 45., -20.), FVector(-50., 80., 110.), FVector(4.)));
	const FTransform StartPoint = Scene.Point->GetComponentTransform();
	const FTransform StartActor = Scene.Item->GetActorTransform();
	Scene.Point->Attach(Scene.Slot);
	TestTrue(TEXT("Starting Attach preserves the initial actor transform"), Scene.Item->GetActorTransform().Equals(StartActor));
	Scene.Item->Tick(0.f);
	TestTrue(TEXT("Zero elapsed time preserves the actor transform"), Scene.Item->GetActorTransform().Equals(StartActor));

	Scene.Item->Tick(AttachmentTime / 3.f);
	TestTrue(TEXT("The point travels one third of the initial distance in one third of the attachment time"),
		Scene.Point->GetComponentLocation().Equals(FMath::Lerp(StartPoint.GetLocation(), Scene.Slot->GetComponentLocation(), 1. / 3.), 0.001));
	TestTrue(TEXT("Actor scale interpolates toward ScaleRatio rather than the slot's world scale"),
		Scene.Item->GetActorScale3D().Equals(FMath::Lerp(StartActor.GetScale3D(), StartActor.GetScale3D() * 1.5, 1. / 3.), 0.001));
	TestEqual(TEXT("The intermediate pose is not welded"), Scene.Slot->WeldCount, 0);

	Scene.Slot->SetWorldLocationAndRotation(FVector(200., -160., 90.), FRotator(-15., 130., 25.));
	Scene.Slot->ScaleRatio = 2.f;
	OtherPoint->Attach(Scene.Slot);
	Scene.Item->Tick(AttachmentTime / 3.f);
	TestTrue(TEXT("The original grip follows the moving target using total elapsed time"),
		Scene.Point->GetComponentLocation().Equals(FMath::Lerp(StartPoint.GetLocation(), Scene.Slot->GetComponentLocation(), 2. / 3.), 0.001));
	TestTrue(TEXT("The point rotation follows the current target rotation"),
		Scene.Point->GetComponentQuat().Equals(FQuat::Slerp(StartPoint.GetRotation(), Scene.Slot->GetComponentQuat(), 2. / 3.).GetNormalized(), 0.001));
	TestTrue(TEXT("Scale follows the current player ratio from the initial actor scale"),
		Scene.Item->GetActorScale3D().Equals(FMath::Lerp(StartActor.GetScale3D(), StartActor.GetScale3D() * 2., 2. / 3.), 0.001));

	Scene.Slot->SetWorldLocationAndRotation(FVector(-120., 250., 180.), FRotator(35., -80., -10.));
	bool bAlignedAtWeld = false;
	Scene.Slot->OnWeld = [&Scene, &bAlignedAtWeld, &StartActor]()
	{
		bAlignedAtWeld = Scene.Point->GetComponentLocation().Equals(Scene.Slot->GetComponentLocation(), 0.001) &&
			Scene.Point->GetComponentQuat().Equals(Scene.Slot->GetComponentQuat(), 0.001) &&
			Scene.Item->GetActorScale3D().Equals(StartActor.GetScale3D() * Scene.Slot->ScaleRatio, 0.001);
	};
	Scene.Item->Tick(AttachmentTime / 3.f);
	TestTrue(TEXT("Weld sees the grip already aligned in position, rotation, and actor scale"), bAlignedAtWeld);
	TestEqual(TEXT("A moving target still completes at the attachment deadline"), Scene.Slot->WeldCount, 1);
	TestFalse(TEXT("Completion clears the attachment lock"), Scene.Item->IsAttaching());
	TestFalse(TEXT("Physics stays disabled for the Weld implementation to manage"), Scene.Body->IsSimulatingPhysics());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHandWeldTest, "VRShooter.Interaction.Attachment.HandWeld",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FHandWeldTest::RunTest(const FString& Parameters)
{
	FAttachmentWorld Scene;
	UCapsuleComponent* Capsule = NewObject<UCapsuleComponent>(Scene.Player);
	Scene.Player->AddInstanceComponent(Capsule);
	Capsule->SetupAttachment(Scene.Player->GetRootComponent());
	Capsule->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
	Capsule->SetCollisionResponseToAllChannels(ECR_Block);
	Capsule->RegisterComponent();
	UStaticMeshComponent* PhysicalHand;
	UHandSlot* Hand = Scene.AddHand(PhysicalHand);
	Scene.Body->SetSimulatePhysics(true);
	Scene.Point->SetRelativeLocationAndRotation(FVector(25., -10., 15.), FRotator(10., 30., -20.));
	Scene.Point->Attach(Hand);
	TestFalse(TEXT("Gravity is disabled during the transition"), Scene.Body->IsGravityEnabled());
	Scene.Item->Tick(3.f);
	TestTrue(TEXT("The completed attachment has an active hand joint"), Hand->IsWeldedTo(Scene.Point));
	TestTrue(TEXT("The actor records its completed physical binding"), Scene.Item->IsAttached());
	TestTrue(TEXT("Welding restores simulation"), Scene.Body->IsSimulatingPhysics());
	TestFalse(TEXT("A held item has no gravity"), Scene.Body->IsGravityEnabled());
	TestFalse(TEXT("The actual welded hand is occupied even before Grab/RPC wiring"), Hand->IsHandFree());

	TArray<UPhysicsConstraintComponent*> Constraints;
	Scene.Player->GetComponents(Constraints);
	if (!TestEqual(TEXT("Hand only owns its grip constraint"), Constraints.Num(), 1))
		return false;
	TArray<UPhysicsConstraintComponent*> ItemConstraints;
	Scene.Item->GetComponents(ItemConstraints);
	TestEqual(TEXT("Collision filtering creates no item-owned constraints"), ItemConstraints.Num(), 0);
	UPhysicsConstraintComponent* Constraint = nullptr;
	UPrimitiveComponent* FirstBody;
	UPrimitiveComponent* SecondBody;
	FName FirstBone;
	FName SecondBone;
	for (UPhysicsConstraintComponent* Candidate : Constraints)
	{
		Candidate->GetConstrainedComponents(FirstBody, FirstBone, SecondBody, SecondBone);
		if (FirstBody == PhysicalHand)
			Constraint = Candidate;
	}
	if (!TestNotNull(TEXT("Hand joint exists"), Constraint))
		return false;
	TestTrue(TEXT("Capsule movement ignores the held item"), Capsule->GetMoveIgnoreComponents().Contains(Scene.Body));
	TestTrue(TEXT("Held item movement ignores its owning capsule"), Scene.Body->GetMoveIgnoreComponents().Contains(Capsule));
	Constraint->GetConstrainedComponents(FirstBody, FirstBone, SecondBody, SecondBone);
	TestTrue(TEXT("Constraint endpoint one is the physical hand"), FirstBody == PhysicalHand);
	TestTrue(TEXT("Constraint endpoint two is the item root body"), SecondBody == Scene.Body);
	TestEqual(TEXT("Linear X is locked"), Constraint->ConstraintInstance.GetLinearXMotion(), LCM_Locked);
	TestEqual(TEXT("Linear Y is locked"), Constraint->ConstraintInstance.GetLinearYMotion(), LCM_Locked);
	TestEqual(TEXT("Linear Z is locked"), Constraint->ConstraintInstance.GetLinearZMotion(), LCM_Locked);
	TestEqual(TEXT("Angular swing one is locked"), Constraint->ConstraintInstance.GetAngularSwing1Motion(), ACM_Locked);
	TestEqual(TEXT("Angular swing two is locked"), Constraint->ConstraintInstance.GetAngularSwing2Motion(), ACM_Locked);
	TestEqual(TEXT("Angular twist is locked"), Constraint->ConstraintInstance.GetAngularTwistMotion(), ACM_Locked);
	TestTrue(TEXT("Collision between hand and item is disabled"), Constraint->ConstraintInstance.IsCollisionDisabled());

	// Advance Chaos with motion applied only to the hand, not to the item.
	Scene.Body->SetMassOverrideInKg(NAME_None, 1.f);
	PhysicalHand->SetMassOverrideInKg(NAME_None, 1.f);
	const FTransform InitialGripInHand = Scene.Point->GetComponentTransform().GetRelativeTransform(PhysicalHand->GetComponentTransform());
	const FVector InitialItemLocation = Scene.Body->GetComponentLocation();
	PhysicalHand->SetPhysicsLinearVelocity(FVector(120., 30., 0.));
	PhysicalHand->SetPhysicsAngularVelocityInRadians(FVector(0., 0., 1.));
	Scene.World->BeginPlay();
	{
		// Tick scheduling uses the engine frame counter, even for a manually ticked test world.
		TGuardValue<uint64> FrameCounterGuard(GFrameCounter, GFrameCounter);
		for (int32 Step = 0; Step < 30; ++Step)
		{
			Scene.World->Tick(LEVELTICK_All, 1.f / 60.f);
			++GFrameCounter;
		}
	}
	const FTransform GripInHand = Scene.Point->GetComponentTransform().GetRelativeTransform(PhysicalHand->GetComponentTransform());
	TestTrue(TEXT("The solver moves the item with the physical hand"),
		FVector::DistSquared(InitialItemLocation, Scene.Body->GetComponentLocation()) > 1.);
	TestTrue(TEXT("The grip keeps its position relative to the physical hand during simulation"),
		GripInHand.GetLocation().Equals(InitialGripInHand.GetLocation(), 1.));
	TestTrue(TEXT("The grip keeps its rotation relative to the physical hand during simulation"),
		GripInHand.GetRotation().Equals(InitialGripInHand.GetRotation(), 0.01));
	TestTrue(TEXT("A repeated Weld on the same point is idempotent"), Hand->Weld(Scene.Point));
	UInteractionPoint* OtherPoint = Scene.AddPoint();
	TestFalse(TEXT("An occupied hand rejects a different point"), Hand->Weld(OtherPoint));
	OtherPoint->Detach();
	TestTrue(TEXT("Detaching a different point preserves the binding"), Hand->IsWeldedTo(Scene.Point));
	Scene.Point->Detach();
	TestFalse(TEXT("Detach clears the actor binding"), Scene.Item->IsAttached());
	TestTrue(TEXT("A released body keeps simulating"), Scene.Body->IsSimulatingPhysics());
	TestTrue(TEXT("Gravity returns after release"), Scene.Body->IsGravityEnabled());
	TestTrue(TEXT("The actual hand binding is free after release"), Hand->IsHandFree());
	TestFalse(TEXT("The constraint is terminated after release"), Constraint->ConstraintInstance.IsValidConstraintInstance());
	TestTrue(TEXT("Release retains capsule movement exclusion until separation"), Capsule->GetMoveIgnoreComponents().Contains(Scene.Body));
	Constraint->GetConstrainedComponents(FirstBody, FirstBone, SecondBody, SecondBone);
	TestNull(TEXT("Release clears the second endpoint without attaching to the world"), SecondBody);
	Scene.Point->Attach(Hand);
	Scene.Item->Tick(3.f);
	TestTrue(TEXT("The same prepared constraint supports another grab"), Hand->IsWeldedTo(Scene.Point));
	Scene.Item->GetComponents(ItemConstraints);
	if (!TestEqual(TEXT("Another grab still creates no collision-only constraints"), ItemConstraints.Num(), 0))
		return false;
	TestTrue(TEXT("Another grab restores capsule sweep filtering"), Capsule->GetMoveIgnoreComponents().Contains(Scene.Body));
	Hand->DestroyComponent();
	TestTrue(TEXT("Destroying the hand immediately restores gravity"), Scene.Body->IsGravityEnabled());
	Scene.Item->Tick(0.f);
	Capsule->SetWorldLocation(Scene.Body->GetComponentLocation() + FVector(1000., 0., 0.));
	Scene.Item->Tick(0.f);
	TestFalse(TEXT("Item validation restores destroyed hand capsule collision after separation"), Capsule->GetMoveIgnoreComponents().Contains(Scene.Body));
	TestFalse(TEXT("The actor clears a destroyed hand binding"), Scene.Item->IsAttached());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHandIKOffsetAttachmentTest, "VRShooter.Interaction.Attachment.HandIKOffset",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FHandIKOffsetAttachmentTest::RunTest(const FString& Parameters)
{
	UClass* PlayerClass = LoadClass<AVRPlayer>(nullptr, TEXT("/Game/Player/BP_VRPlayer.BP_VRPlayer_C"));
	const TCHAR* RiflePath = TEXT("/Game/Items/Weapons/BlockoutRifle/BP_Rifle.BP_Rifle_C");
	UClass* RifleClass = LoadClass<ARifle>(nullptr, RiflePath);
	if (!TestNotNull(TEXT("The saved VR player loads"), PlayerClass)
		|| !TestNotNull(TEXT("The saved rifle loads"), RifleClass))
		return false;
	for (bool bInstant : {false, true})
	{
		for (bool bLeft : {false, true})
		{
			for (bool bIdentityOffset : {false, true})
			{
				FAttachmentWorld Scene;
				Scene.Player->Destroy();
				AVRPlayer* Player = Scene.World->SpawnActor<AVRPlayer>(PlayerClass);
				Scene.Player = Player;
				if (!TestNotNull(TEXT("The saved VR player spawns"), Player))
					return false;
				Player->SetActorTransform(FTransform(FRotator(0., 37., 0.), FVector(140., -90., 220.), FVector(bLeft ? 1. : 1.5)));
				Player->DispatchBeginPlay();
				UHandsIKHelper* IK = Player->FindComponentByClass<UHandsIKHelper>();
				USkeletalMeshComponent* Mesh = Player->GetMesh();
				FStructProperty* LeftOffset = FindFProperty<FStructProperty>(IK->GetClass(), TEXT("LeftHandOffset"));
				FStructProperty* RightOffset = FindFProperty<FStructProperty>(IK->GetClass(), TEXT("RightHandOffset"));
				if (!TestNotNull(TEXT("The left IK offset setting exists"), LeftOffset)
					|| !TestNotNull(TEXT("The right IK offset setting exists"), RightOffset))
					return false;
				const FTransform LeftTargetOffset(FRotator(25., -35., 15.), FVector(9., -7., 13.));
				const FTransform RightTargetOffset(FRotator(-20., 40., -30.), FVector(-11., 6., 8.));
				*LeftOffset->ContainerPtrToValuePtr<FTransform>(IK) = bIdentityOffset ? FTransform::Identity : LeftTargetOffset;
				*RightOffset->ContainerPtrToValuePtr<FTransform>(IK) = bIdentityOffset ? FTransform::Identity : RightTargetOffset;
				UHandSlot* Hand = nullptr;
				UHandSlot* OtherHand = nullptr;
				for (UHandSlot* Candidate : TInlineComponentArray<UHandSlot*>(Player))
				{
					if (Candidate->GetInteractablePointHand() == (bLeft ? InteractablePointHand::Left : InteractablePointHand::Right))
						Hand = Candidate;
					else
						OtherHand = Candidate;
				}
				UStaticMeshComponent* Physical = FindObject<UStaticMeshComponent>(Player, bLeft ? TEXT("LeftHandSimulated") : TEXT("RightHandSimulated"));
				if (!TestNotNull(TEXT("The physical hand exists"), Physical)
					|| !TestNotNull(TEXT("The hand slot exists"), Hand)
					|| !TestNotNull(TEXT("The other hand slot exists"), OtherHand))
					return false;
				TestTrue(TEXT("The hand slot stays parented to its physical hand after BeginPlay"), Hand->GetAttachParent() == Physical);
				TestTrue(TEXT("The hand slot no longer uses a body-mesh socket"), Hand->GetAttachSocketName().IsNone());
				// Use simple collision bodies and reachable hand targets; imported editor meshes
				// and arbitrary world positions are not a reliable physics/arm-reach fixture.
				Mesh->TickAnimation(1.f / 60.f, false);
				Mesh->RefreshBoneTransforms();
				for (bool bPrepareLeft : {false, true})
				{
					UStaticMeshComponent* HandBody = FindObject<UStaticMeshComponent>(Player, bPrepareLeft ? TEXT("LeftHandSimulated") : TEXT("RightHandSimulated"));
					FTransform Bone = Mesh->GetSocketTransform(bPrepareLeft ? TEXT("hand_l") : TEXT("hand_r"));
					const FVector Shoulder = Mesh->GetSocketLocation(bPrepareLeft ? TEXT("upperarm_l") : TEXT("upperarm_r"));
					Bone.SetLocation(FMath::Lerp(Shoulder, Bone.GetLocation(), 0.7));
					const FTransform Offset = bIdentityOffset ? FTransform::Identity : (bPrepareLeft ? LeftTargetOffset : RightTargetOffset);
					const FQuat Rotation = (Bone.GetRotation() * Offset.GetRotation().Inverse()).GetNormalized();
					HandBody->SetStaticMesh(Scene.Body->GetStaticMesh());
					HandBody->SetCollisionEnabled(ECollisionEnabled::PhysicsOnly);
					HandBody->SetCollisionResponseToAllChannels(ECR_Ignore);
					HandBody->SetSimulatePhysics(true);
					HandBody->SetWorldLocationAndRotation(Bone.GetLocation() - Rotation.RotateVector(Offset.GetLocation()), Rotation, false, nullptr, ETeleportType::TeleportPhysics);
				}
				const FTransform PhysicalBefore = Physical->GetComponentTransform();
				TestTrue(TEXT("The saved player's physical hand is simulating"), Physical->IsSimulatingPhysics());
				TestTrue(TEXT("The selection origin follows the physical hand before the body pose is refreshed"), Hand->GetPointLocation().Equals(Physical->GetComponentLocation(), 0.001));
				Scene.Body->SetSimulatePhysics(true);
				Scene.Point->SetPointType(InteractablePointType::Hand);
				Scene.Point->SetRelativeLocationAndRotation(FVector(20., -12., 7.), FRotator(15., 30., -10.));
				ARifle* Rifle = Scene.World->SpawnActor<ARifle>(RifleClass);
				if (!TestNotNull(TEXT("The saved rifle spawns"), Rifle))
					return false;
				const auto AddPreview = [&](UInteractionPoint* Point, const TCHAR* TemplateName) -> UInteractionPointSocket*
				{
					const auto* Template = FindObject<UInteractionPointSocket>(Rifle, TemplateName);
					if (!TestNotNull(TEXT("The rifle grip preview exists"), Template))
						return nullptr;
					auto* Preview = NewObject<UInteractionPointSocket>(Scene.Item);
					Scene.Item->AddInstanceComponent(Preview);
					Preview->SetupAttachment(Point);
					Preview->SetHand(Template->GetHand());
					Preview->SetSkeletalMeshAsset(Template->GetSkeletalMeshAsset());
					Preview->SetRelativeTransform(Template->GetRelativeTransform());
					Preview->RegisterComponent();
					return Preview;
				};
				const UInteractionPointSocket* Socket = AddPreview(Scene.Point, bLeft ? TEXT("GripHandleLeft") : TEXT("GripHandleRight"));
				if (!Socket || !TestNotNull(TEXT("The main grip has a preview mesh"), Socket->GetSkeletalMeshAsset()))
					return false;
				Scene.Item->DispatchBeginPlay();
				FIKParams Params;
				Params.MeshTransform = Mesh->GetComponentTransform();
				const FHandsAndSpineIKData Targets = IK->CalculateHandsAndSpineIK(Params);
				const FTransform Expected = (bLeft ? Targets.LeftHandTransform : Targets.RightHandTransform) * Params.MeshTransform;
				FTransform UnscaledPhysical = Physical->GetComponentTransform();
				UnscaledPhysical.SetScale3D(FVector::OneVector);
				const FTransform Offset = bIdentityOffset ? FTransform::Identity : (bLeft ? LeftTargetOffset : RightTargetOffset);
				TestTrue(TEXT("IK applies the configured local offset once without collision-body scaling"), Expected.Equals(Offset * UnscaledPhysical, 0.001));
				TestTrue(TEXT("Attachment uses the actual IK target instead of the animated slot"), Hand->GetPointTransform().Equals(Expected, 0.001));
				Scene.Point->Attach(Hand, bInstant);
				if (!bInstant)
				{
					Scene.Item->Tick(Scene.Item->GetAttachmentTime() * 0.5f);
					TestTrue(TEXT("Interpolated attachment is still in progress halfway through"), Scene.Item->IsAttaching());
					Physical->SetWorldLocationAndRotation(Physical->GetComponentLocation() + FVector(0., 0., 2.), Physical->GetComponentQuat(), false, nullptr, ETeleportType::TeleportPhysics);
					Scene.Item->Tick(Scene.Item->GetAttachmentTime());
				}
				TestTrue(TEXT("The real hand weld completes"), Hand->IsWeldedTo(Scene.Point));
				TestTrue(TEXT("The main grip matches the current IK hand position"), Scene.Point->GetPointTransform().GetLocation().Equals(Hand->GetPointTransform().GetLocation(), 0.001));
				TestTrue(TEXT("The main grip matches the current IK hand rotation"), Scene.Point->GetPointTransform().GetRotation().Equals(Hand->GetPointTransform().GetRotation(), 0.001));
				if (bInstant)
					TestTrue(TEXT("Primary instant attach preserves the physical hand"), Physical->GetComponentTransform().Equals(PhysicalBefore));

				// A second grip must solve the physical-hand pose from its own IK offset.
				UInteractionPoint* SecondPoint = Scene.AddPoint();
				SecondPoint->SetPointType(InteractablePointType::Hand);
				SecondPoint->SetRelativeLocationAndRotation(FVector(-25., 15., 10.), FRotator(-20., 50., 25.));
				FTransform SecondTarget = OtherHand->GetPointTransform();
				SecondTarget.AddToTranslation(FVector(0., 0., 2.));
				SecondTarget.SetRotation((FQuat(FVector::UpVector, FMath::DegreesToRadians(17.)) * SecondTarget.GetRotation()).GetNormalized());
				SecondPoint->SetWorldTransform(SecondTarget);
				UInteractionPointSocket* SecondSocket = AddPreview(SecondPoint, bLeft ? TEXT("GripForeendRight") : TEXT("GripForeendLeft"));
				if (!SecondSocket || !TestNotNull(TEXT("The support grip has a preview mesh"), SecondSocket->GetSkeletalMeshAsset()))
					return false;
				// Keep the targets within reach while retaining the preview mesh and its axes.
				SecondSocket->SetRelativeLocation(FVector::ZeroVector);
				const FTransform HeldItem = Scene.Item->GetActorTransform();
				const FTransform FirstHand = Physical->GetComponentTransform();
				SecondPoint->Attach(OtherHand, true);
				TestTrue(TEXT("The second physical weld completes"), OtherHand->IsWeldedTo(SecondPoint));
				TestTrue(TEXT("The second grip preserves the held item"), Scene.Item->GetActorTransform().Equals(HeldItem, 0.001));
				TestTrue(TEXT("The second grip preserves the first physical hand"), Physical->GetComponentTransform().Equals(FirstHand, 0.001));
				TestTrue(TEXT("After second-hand snapping its IK hand position matches the grip"), OtherHand->GetPointTransform().GetLocation().Equals(SecondPoint->GetPointTransform().GetLocation(), 0.001));
				TestTrue(TEXT("After second-hand snapping its IK hand rotation matches the grip"), OtherHand->GetPointTransform().GetRotation().Equals(SecondPoint->GetPointTransform().GetRotation(), 0.001));
				Mesh->TickAnimation(1.f / 60.f, false);
				Mesh->RefreshBoneTransforms();
				const UInteractionPointSocket* Previews[] = {Socket, SecondSocket};
				for (const UInteractionPointSocket* Preview : Previews)
				{
					const bool bPreviewLeft = Preview->GetHand() == InteractablePointHand::Left;
					const FName WristName = bPreviewLeft ? TEXT("hand_l") : TEXT("hand_r");
					const FName MiddleName = bPreviewLeft ? TEXT("middle_01_l") : TEXT("middle_01_r");
					const FName IndexName = bPreviewLeft ? TEXT("index_01_l") : TEXT("index_01_r");
					const FName PinkyName = bPreviewLeft ? TEXT("pinky_01_l") : TEXT("pinky_01_r");
					const FTransform ActualWrist = Mesh->GetSocketTransform(WristName);
					const auto& RefSkeleton = Mesh->GetSkeletalMeshAsset()->GetRefSkeleton();
					const auto RefPosition = [&](FName Bone)
					{
						return RefSkeleton.GetBoneAbsoluteTransform(RefSkeleton.FindBoneIndex(Bone)).GetLocation();
					};
					const FTransform RefWrist = RefSkeleton.GetBoneAbsoluteTransform(RefSkeleton.FindBoneIndex(WristName));
					const auto ActualDirection = [&](const FVector& RefDirection)
					{
						return ActualWrist.TransformVectorNoScale(RefWrist.InverseTransformVectorNoScale(RefDirection)).GetSafeNormal();
					};
					const FVector PreviewWrist = Preview->GetSocketLocation(WristName);
					const FVector PreviewAlong = (Preview->GetSocketLocation(MiddleName) - PreviewWrist).GetSafeNormal();
					const FVector PreviewAcross = (Preview->GetSocketLocation(IndexName) - Preview->GetSocketLocation(PinkyName)).GetSafeNormal();
					TestTrue(TEXT("The evaluated wrist is at the visible preview wrist"), ActualWrist.GetLocation().Equals(PreviewWrist, 0.05));
					TestTrue(TEXT("The evaluated hand follows the preview's palm direction"),
						FVector::DotProduct(ActualDirection(RefPosition(MiddleName) - RefWrist.GetLocation()), PreviewAlong) > 0.999);
					TestTrue(TEXT("The evaluated hand matches the preview's palm roll"),
						FVector::DotProduct(ActualDirection(RefPosition(IndexName) - RefPosition(PinkyName)), PreviewAcross) > 0.999);
				}
				// Deliberately stale component/socket poses must not change attachment targets.
				const FTransform TargetBefore = Hand->GetPointTransform();
				Hand->SetRelativeLocationAndRotation(FVector(300., -200., 100.), FRotator(70., -80., 40.));
				TestTrue(TEXT("Animated slot offsets cannot apply the IK offset twice"), Hand->GetPointTransform().Equals(TargetBefore, 0.001));
			}
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHandWeldFailureTest, "VRShooter.Interaction.Attachment.HandWeldFailure",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FHandWeldFailureTest::RunTest(const FString& Parameters)
{
	FAttachmentWorld Scene;
	UStaticMeshComponent* PhysicalHand;
	UHandSlot* Hand = Scene.AddHand(PhysicalHand);
	Scene.Body->SetSimulatePhysics(true);
	PhysicalHand->SetSimulatePhysics(false);
	Scene.Point->Attach(Hand);
	Scene.Item->Tick(3.f);
	TestFalse(TEXT("A missing physical hand cannot create a binding"), Scene.Item->IsAttached());
	TestFalse(TEXT("A failed weld releases the transition lock"), Scene.Item->IsAttaching());
	TestTrue(TEXT("A failed weld restores the original simulation"), Scene.Body->IsSimulatingPhysics());
	TestTrue(TEXT("An unbound body regains gravity on failure"), Scene.Body->IsGravityEnabled());
	PhysicalHand->SetSimulatePhysics(true);
	Scene.Point->Attach(Hand);
	Scene.Item->Tick(3.f);
	TestTrue(TEXT("A valid retry creates a binding"), Hand->IsWeldedTo(Scene.Point));
	Scene.Point->DestroyComponent();
	TestTrue(TEXT("Destroying the attached point restores gravity"), Scene.Body->IsGravityEnabled());
	TestTrue(TEXT("Destroying the attached point releases the hand"), Hand->IsHandFree());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWeldedPointSelectionTest, "VRShooter.Interaction.Selection.WeldedPoint",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FWeldedPointSelectionTest::RunTest(const FString& Parameters)
{
	FAttachmentWorld Scene;
	UStaticMeshComponent* PhysicalHand;
	UHandSlot* HoldingHand = Scene.AddHand(PhysicalHand);
	HoldingHand->SetPointType(InteractablePointType::Hand);
	UStaticMeshComponent* OtherPhysicalHand;
	UHandSlot* FreeHand = Scene.AddHand(OtherPhysicalHand);
	Scene.Point->SetPointType(InteractablePointType::Hand);
	UInteractionPoint* OtherGrip = Scene.AddPoint();
	OtherGrip->SetPointType(InteractablePointType::Hand);
	OtherGrip->SetRelativeLocation(FVector(20., 0., 0.));
	Scene.Point->Attach(HoldingHand);
	Scene.Item->Tick(3.f);
	TestTrue(TEXT("The test item is physically held"), HoldingHand->IsWeldedTo(Scene.Point));
	TestNull(TEXT("The physical hold does not depend on requested occupancy"), HoldingHand->GetRequestedInteractionPoint());
	FreeHand->GetGrabManager()->RefreshNearbyInteractionPoints();
	FInteractionPointResult Result = FreeHand->FindPointForInteraction();
	TestTrue(TEXT("The free hand skips the welded point but can select another grip"), Result.Point.Get() == Cast<IInteractablePoint>(OtherGrip));
	OtherGrip->SetRelativeLocation(FVector(1000., 0., 0.));
	Result = FreeHand->FindPointForInteraction();
	TestNull(TEXT("The physically held point is excluded without a RequestedInteractionPoint"), Result.Point.Get());
	Scene.Point->Detach();
	Result = FreeHand->FindPointForInteraction();
	TestTrue(TEXT("Unwelding makes the same point selectable again"), Result.Point.Get() == Cast<IInteractablePoint>(Scene.Point));
	return true;
}


IMPLEMENT_SIMPLE_AUTOMATION_TEST(FInteractionLifecycleTest, "VRShooter.Interaction.NetworkState.Lifecycle",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FInteractionLifecycleTest::RunTest(const FString& Parameters)
{
	FAttachmentWorld Scene;
	Scene.Item->DispatchBeginPlay();
	Scene.Player->DispatchBeginPlay();
	TScriptInterface<IInteractableSlavePoint> Point;
	Point.SetObject(Scene.Point);
	Point.SetInterface(Scene.Point);
	Scene.Slot->SetRequestedInteractionPoint(Point);
	const uint32 FirstId = Scene.Point->GetAttachmentState().AttachmentId;
	TestTrue(TEXT("Reserve before animation"), Scene.Point->GetMasterPoint() == Scene.Slot);
	TestFalse(TEXT("No acknowledgement before weld"), Scene.Point->GetAttachmentState().IsWeld);
	TestNull(TEXT("Actual point empty during animation"), Scene.Slot->GetAttachedInteractionPoint());
	Scene.Slot->SetRequestedInteractionPoint(nullptr);
	TestFalse(TEXT("Release cancels interpolation"), Scene.Item->IsAttaching());
	Scene.Slot->SetRequestedInteractionPoint(Point);
	Scene.Slot->ServerConfirmWeld(Scene.Point, FirstId);
	TestFalse(TEXT("Old confirmation cannot confirm a new session"), Scene.Point->GetAttachmentState().IsWeld);
	Scene.Item->Tick(3.f);
	Scene.Point->ReconcileAttachment();
	TestTrue(TEXT("Owner completion acknowledges weld"), Scene.Point->GetAttachmentState().IsWeld);
	TestTrue(TEXT("Actual point set after success"), Scene.Slot->GetAttachedInteractionPoint() == Scene.Point);
	Scene.Item->CallDetach();
	TestNull(TEXT("Forced release clears requested point"), Scene.Slot->GetRequestedInteractionPoint());
	TestNull(TEXT("Forced release clears actual point"), Scene.Slot->GetAttachedInteractionPoint());
	TestNull(TEXT("Forced release frees reservation"), Scene.Point->GetMasterPoint());
	Scene.Slot->ServerRequestInteraction(Scene.Point, 0);
	TestNull(TEXT("A request predating forced release is ignored"), Scene.Slot->GetRequestedInteractionPoint());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FInteractionTwoHandsTest, "VRShooter.Interaction.NetworkState.TwoHands",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FInteractionTwoHandsTest::RunTest(const FString& Parameters)
{
	FAttachmentWorld Scene;
	UInteractionPoint* SecondPoint = Scene.AddPoint();
	UAttachmentTestSlot* SecondSlot = NewObject<UAttachmentTestSlot>(Scene.Player);
	Scene.Player->AddInstanceComponent(SecondSlot);
	SecondSlot->RegisterComponent();
	Scene.Item->DispatchBeginPlay();
	Scene.Player->DispatchBeginPlay();
	TScriptInterface<IInteractableSlavePoint> First;
	First.SetObject(Scene.Point); First.SetInterface(Scene.Point);
	TScriptInterface<IInteractableSlavePoint> Second;
	Second.SetObject(SecondPoint); Second.SetInterface(SecondPoint);
	Scene.Slot->SetRequestedInteractionPoint(First);
	SecondSlot->SetRequestedInteractionPoint(Second);
	TestNull(TEXT("Second grip cannot race pending first grip"), SecondSlot->GetRequestedInteractionPoint());
	Scene.Item->Tick(3.f);
	Scene.Point->ReconcileAttachment();
	const FTransform Before = Scene.Item->GetActorTransform();
	SecondSlot->SetRequestedInteractionPoint(Second);
	TestTrue(TEXT("Second grip is instant"), SecondPoint->GetAttachmentState().bIsInstant);
	TestEqual(TEXT("Instant weld completes without tick"), SecondSlot->WeldCount, 1);
	SecondPoint->Attach(SecondSlot, true);
	TestEqual(TEXT("Repeated instant attach does not create another weld"), SecondSlot->WeldCount, 1);
	TestTrue(TEXT("First grip survives"), Scene.Slot->IsWeldedTo(Scene.Point));
	TestTrue(TEXT("Instant branch preserves actor transform"), Before.Equals(Scene.Item->GetActorTransform()));
	Scene.Slot->SetRequestedInteractionPoint(nullptr);
	TestTrue(TEXT("One binding remains"), Scene.Item->IsAttached());
	TestTrue(TEXT("Second grip survives release of first"), SecondSlot->IsWeldedTo(SecondPoint));
	TestFalse(TEXT("Gravity remains disabled"), Scene.Body->IsGravityEnabled());
	Scene.Item->CallDetach();
	TestFalse(TEXT("All bindings released"), Scene.Item->IsAttached());
	TestTrue(TEXT("Last release restores gravity"), Scene.Body->IsGravityEnabled());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FInteractionTakeoverTest, "VRShooter.Interaction.NetworkState.Takeover",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FInteractionTakeoverTest::RunTest(const FString& Parameters)
{
	FAttachmentWorld Scene;
	UInteractionPoint* SecondPoint = Scene.AddPoint();
	AActor* OtherPlayer = Scene.World->SpawnActor<AActor>();
	UAttachmentTestSlot* OtherSlot = NewObject<UAttachmentTestSlot>(OtherPlayer);
	OtherPlayer->AddInstanceComponent(OtherSlot);
	OtherSlot->RegisterComponent();
	Scene.Item->DispatchBeginPlay(); Scene.Player->DispatchBeginPlay(); OtherPlayer->DispatchBeginPlay();
	TScriptInterface<IInteractableSlavePoint> First;
	First.SetObject(Scene.Point); First.SetInterface(Scene.Point);
	TScriptInterface<IInteractableSlavePoint> Second;
	Second.SetObject(SecondPoint); Second.SetInterface(SecondPoint);
	Scene.Slot->SetRequestedInteractionPoint(First);
	OtherSlot->SetRequestedInteractionPoint(Second);
	TestNull(TEXT("Free second point cannot bypass item reservation"), OtherSlot->GetRequestedInteractionPoint());
	Scene.Item->Tick(3.f);
	Scene.Point->ReconcileAttachment();
	const uint32 OldOwnership = Scene.Point->GetAttachmentState().OwnershipId;
	OtherSlot->SetRequestedInteractionPoint(Second);
	TestNull(TEXT("Takeover clears displaced slot"), Scene.Slot->GetRequestedInteractionPoint());
	TestTrue(TEXT("New player starts long attachment"), Scene.Item->IsAttaching());
	TestFalse(TEXT("New player is not an instant second hand"), SecondPoint->GetAttachmentState().bIsInstant);
	TestFalse(TEXT("Old ownership cannot be reapplied"), Scene.Item->AcceptOwnership(OldOwnership));
	OtherSlot->ForceRelease();
	TestFalse(TEXT("Forced release cancels takeover animation"), Scene.Item->IsAttaching());
	OtherPlayer->Destroy();
	return true;
}


IMPLEMENT_SIMPLE_AUTOMATION_TEST(FInteractionFailureTest, "VRShooter.Interaction.NetworkState.FailureAndTimeout",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FInteractionFailureTest::RunTest(const FString& Parameters)
{
	FAttachmentWorld Scene;
	UInventorySlot* FailingSlot = NewObject<UInventorySlot>(Scene.Player);
	Scene.Player->AddInstanceComponent(FailingSlot);
	FailingSlot->SetSocketName(TEXT("MissingSocket"));
	FailingSlot->RegisterComponent();
	Scene.Point->SetPointType(InteractablePointType::Outer);
	Scene.Slot->SetPointType(InteractablePointType::Outer);
	Scene.Item->DispatchBeginPlay(); Scene.Player->DispatchBeginPlay();
	TScriptInterface<IInteractableSlavePoint> Point(Scene.Point);
	FailingSlot->SetRequestedInteractionPoint(Point);
	Scene.Item->Tick(3.f);
	Scene.Point->ReconcileAttachment();
	TestNull(TEXT("Failed owning weld releases intent"), FailingSlot->GetRequestedInteractionPoint());
	TestNull(TEXT("Failed weld releases reservation"), Scene.Point->GetMasterPoint());
	Scene.Slot->SetRequestedInteractionPoint(Point);
	Scene.Point->TickComponent(14.f, LEVELTICK_All, nullptr);
	TestNull(TEXT("Missing completion expires reservation"), Scene.Point->GetMasterPoint());
	TestFalse(TEXT("Timeout cancels interpolation"), Scene.Item->IsAttaching());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FInteractionObserverWeldFailureTest, "VRShooter.Interaction.NetworkState.ObserverWeldFailure",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FInteractionObserverWeldFailureTest::RunTest(const FString& Parameters)
{
	// Each snapshot mode fails once for each of two attachment IDs.
	AddExpectedError(TEXT("Local attachment failed or was lost:"), EAutomationExpectedErrorFlags::Contains, 4);
	for (bool bConfirmedSnapshot : {true, false})
	{
		FAttachmentWorld Scene(true);
		UStaticMeshComponent* PhysicalHand;
		UAttachmentTestHand* Hand = Scene.AddHand<UAttachmentTestHand>(PhysicalHand);
		TestFalse(TEXT("An uncontrolled pawn exercises non-driving reconciliation"), CastChecked<APawn>(Scene.Player)->IsLocallyControlled());
		Scene.Body->SetSimulatePhysics(true);
		PhysicalHand->SetSimulatePhysics(false);
		int32 WeldAttempts = 0;
		Hand->OnWeld = [&WeldAttempts]() { ++WeldAttempts; };
		FInterfaceProperty* Request = FindFProperty<FInterfaceProperty>(UItemSlot::StaticClass(), TEXT("RequestedInteractionPoint"));
		FStructProperty* StateProperty = FindFProperty<FStructProperty>(UInteractionPoint::StaticClass(), TEXT("AttachmentState"));
		check(Request && StateProperty);
		auto& State = *StateProperty->ContainerPtrToValuePtr<FInteractionAttachmentState>(Scene.Point);
		State.MasterPoint = Hand;
		State.AttachmentId = 1;
		State.OwnershipId = 1;
		State.BindingActor = Scene.Item;
		State.IsWeld = bConfirmedSnapshot;
		auto SetRequest = [&](UInteractionPoint* Point)
		{
			*Request->ContainerPtrToValuePtr<TScriptInterface<IInteractableSlavePoint>>(Hand) = TScriptInterface<IInteractableSlavePoint>(Point);
		};
		auto FinishAttempt = [&]()
		{
			Scene.Point->ReconcileAttachment();
			if (!bConfirmedSnapshot)
				Scene.Item->Tick(3.f);
			Scene.Point->ReconcileAttachment();
		};
		auto TickCopies = [&]()
		{
			for (int32 Frame = 0; Frame < 60; ++Frame)
			{
				Scene.Point->TickComponent(1.f / 60.f, LEVELTICK_All, nullptr);
				Scene.Item->Tick(1.f / 60.f);
			}
		};

		Scene.Point->ReconcileAttachment();
		TestEqual(TEXT("An incomplete received snapshot waits without attempting Weld"), WeldAttempts, 0);
		SetRequest(Scene.Point);
		FinishAttempt();
		TickCopies();
		if (!TestEqual(TEXT("A failed observer Weld is attempted once, not every tick"), WeldAttempts, 1))
			return false;
		TestFalse(TEXT("Failed reconstruction leaves no local connection"), Scene.Item->IsAttached() || Scene.Item->IsAttaching());
		TestTrue(TEXT("Failed reconstruction restores simulation and gravity"), Scene.Body->IsSimulatingPhysics() && Scene.Body->IsGravityEnabled());
		TestNull(TEXT("Failed reconstruction leaves actual occupancy empty"), Hand->GetAttachedInteractionPoint());
		TestTrue(TEXT("Observer failure preserves the received reservation"), Scene.Point->GetMasterPoint() == Hand && Hand->GetRequestedInteractionPoint() == Scene.Point);
		TestEqual(TEXT("Observer failure preserves the owner's confirmation flag"), State.IsWeld, bConfirmedSnapshot);

		++State.AttachmentId;
		FinishAttempt();
		TickCopies();
		TestEqual(TEXT("A new attachment ID permits exactly one new attempt"), WeldAttempts, 2);
		PhysicalHand->SetSimulatePhysics(true);
		TickCopies();
		TestEqual(TEXT("Fixing the physical setup alone does not restart a completed attempt"), WeldAttempts, 2);

		SetRequest(nullptr);
		Scene.Point->ReconcileAttachment();
		SetRequest(Scene.Point);
		FinishAttempt();
		TestEqual(TEXT("Dependency loss and recovery permit another attempt for the same ID"), WeldAttempts, 3);
		TestTrue(TEXT("Recovered dependencies produce a real local joint"), Hand->IsWeldedTo(Scene.Point) && Scene.Item->IsAttached());
		TestTrue(TEXT("Recovered connection updates actual occupancy"), Hand->GetAttachedInteractionPoint() == Scene.Point);
		TestFalse(TEXT("Recovered connection disables item gravity"), Scene.Body->IsGravityEnabled());

		Hand->Unweld(Scene.Point);
		Scene.Item->Tick(0.f);
		TickCopies();
		TestEqual(TEXT("A lost completed connection is not silently reconstructed"), WeldAttempts, 3);
		TestFalse(TEXT("Lost connection cleanup clears local binding state"), Scene.Item->IsAttached());
		TestNull(TEXT("Lost connection cleanup clears actual occupancy"), Hand->GetAttachedInteractionPoint());
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FInteractionOrderTest, "VRShooter.Interaction.NetworkState.ReversedGripOrder",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FInteractionOrderTest::RunTest(const FString& Parameters)
{
	FAttachmentWorld Scene;
	UInteractionPoint* Secondary = Scene.AddPoint();
	UAttachmentTestSlot* SecondSlot = NewObject<UAttachmentTestSlot>(Scene.Player);
	Scene.Player->AddInstanceComponent(SecondSlot); SecondSlot->RegisterComponent();
	Scene.Item->DispatchBeginPlay(); Scene.Player->DispatchBeginPlay();
	// Inject received snapshots in reverse order, with the instant secondary first.
	FInterfaceProperty* Request = FindFProperty<FInterfaceProperty>(UItemSlot::StaticClass(), TEXT("RequestedInteractionPoint"));
	FStructProperty* State = FindFProperty<FStructProperty>(UInteractionPoint::StaticClass(), TEXT("AttachmentState"));
	*Request->ContainerPtrToValuePtr<TScriptInterface<IInteractableSlavePoint>>(SecondSlot) = TScriptInterface<IInteractableSlavePoint>(Secondary);
	auto* SecondState = State->ContainerPtrToValuePtr<FInteractionAttachmentState>(Secondary);
	SecondState->BindingActor = Scene.Item;
	SecondState->MasterPoint = SecondSlot; SecondState->AttachmentId = 1; SecondState->OwnershipId = 1; SecondState->bIsInstant = true;
	Secondary->ReconcileAttachment();
	*Request->ContainerPtrToValuePtr<TScriptInterface<IInteractableSlavePoint>>(Scene.Slot) = TScriptInterface<IInteractableSlavePoint>(Scene.Point);
	auto* FirstState = State->ContainerPtrToValuePtr<FInteractionAttachmentState>(Scene.Point);
	FirstState->BindingActor = Scene.Item;
	FirstState->MasterPoint = Scene.Slot; FirstState->AttachmentId = 1; FirstState->OwnershipId = 1;
	Scene.Point->ReconcileAttachment();
	TestTrue(TEXT("Earlier secondary grip survives primary arrival"), SecondSlot->IsWeldedTo(Secondary));
	TestTrue(TEXT("Primary is also welded"), Scene.Slot->IsWeldedTo(Scene.Point));
	TestFalse(TEXT("Late primary does not restart item interpolation"), Scene.Item->IsAttaching());
	return true;
}


IMPLEMENT_SIMPLE_AUTOMATION_TEST(FInteractionReentrantCancelTest, "VRShooter.Interaction.NetworkState.CancelDuringWeld",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FInteractionReentrantCancelTest::RunTest(const FString& Parameters)
{
	FAttachmentWorld Scene;
	Scene.Item->DispatchBeginPlay();
	Scene.Player->DispatchBeginPlay();
	Scene.Slot->OnWeld = [&Scene]() { Scene.Item->CallDetach(); };
	Scene.Slot->SetRequestedInteractionPoint(TScriptInterface<IInteractableSlavePoint>(Scene.Point));
	Scene.Item->Tick(3.f);
	TestFalse(TEXT("Cancelled completion cannot install a stale binding"), Scene.Item->IsAttached());
	TestFalse(TEXT("Cancelled weld is released"), Scene.Slot->IsWeldedTo(Scene.Point));
	TestNull(TEXT("Cancelled reservation stays released"), Scene.Point->GetMasterPoint());
	Scene.Point->Attach(Scene.Slot, true);
	TestFalse(TEXT("Instant callback cancellation also releases weld"), Scene.Slot->IsWeldedTo(Scene.Point));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FInteractionSlotFirstReleaseTest, "VRShooter.Interaction.NetworkState.SlotFirstRelease",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FInteractionSlotFirstReleaseTest::RunTest(const FString& Parameters)
{
	FAttachmentWorld Scene;
	Scene.Item->DispatchBeginPlay();
	Scene.Player->DispatchBeginPlay();
	FInterfaceProperty* Request = FindFProperty<FInterfaceProperty>(UItemSlot::StaticClass(), TEXT("RequestedInteractionPoint"));
	for (bool bComplete : {false, true})
	{
		Scene.Slot->SetRequestedInteractionPoint(TScriptInterface<IInteractableSlavePoint>(Scene.Point));
		if (bComplete)
		{
			Scene.Item->Tick(3.f);
			Scene.Point->ReconcileAttachment();
			TestTrue(TEXT("Fixture completes the binding"), Scene.Slot->IsWeldedTo(Scene.Point));
		}
		// The player's actor channel can deliver the release before the item's channel.
		*Request->ContainerPtrToValuePtr<TScriptInterface<IInteractableSlavePoint>>(Scene.Slot) = nullptr;
		struct FRepNotifyParameters
		{
			TScriptInterface<IInteractableSlavePoint> PreviousPoint;
		} NotifyParameters{TScriptInterface<IInteractableSlavePoint>(Scene.Point)};
		Scene.Slot->ProcessEvent(Scene.Slot->FindFunctionChecked(TEXT("OnRep_RequestedInteractionPoint")), &NotifyParameters);
		TestFalse(TEXT("Slot-first release cancels interpolation"), Scene.Item->IsAttaching());
		TestFalse(TEXT("Slot-first release removes the physical binding"), Scene.Slot->IsWeldedTo(Scene.Point));
		TestNull(TEXT("Slot-first release clears actual occupancy"), Scene.Slot->GetAttachedInteractionPoint());
		TestTrue(TEXT("Slot-first release restores gravity"), Scene.Body->IsGravityEnabled());
		Scene.Point->ReleaseReservation(Scene.Slot);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FInteractionPhysicalTwoHandsTest, "VRShooter.Interaction.NetworkState.PhysicalTwoHands",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FInteractionPhysicalTwoHandsTest::RunTest(const FString& Parameters)
{
	FAttachmentWorld Scene;
	UStaticMeshComponent* FirstBody;
	UHandSlot* First = Scene.AddHand(FirstBody);
	UStaticMeshComponent* SecondBody;
	UHandSlot* Second = Scene.AddHand(SecondBody);
	UInteractionPoint* SecondPoint = Scene.AddPoint();
	Scene.Body->SetSimulatePhysics(true);
	First->SetRequestedInteractionPoint(TScriptInterface<IInteractableSlavePoint>(Scene.Point));
	Scene.Item->Tick(3.f);
	Scene.Point->ReconcileAttachment();
	Second->SetRequestedInteractionPoint(TScriptInterface<IInteractableSlavePoint>(SecondPoint));
	TestTrue(TEXT("Both real hand constraints bind the item"), First->IsWeldedTo(Scene.Point) && Second->IsWeldedTo(SecondPoint));
	TestTrue(TEXT("Both physical grips are confirmed"), Scene.Point->GetAttachmentState().IsWeld && SecondPoint->GetAttachmentState().IsWeld);
	First->SetRequestedInteractionPoint(nullptr);
	TestTrue(TEXT("Releasing one physical grip preserves the other"), Second->IsWeldedTo(SecondPoint));
	TestFalse(TEXT("Remaining physical grip keeps gravity disabled"), Scene.Body->IsGravityEnabled());
	Second->SetRequestedInteractionPoint(nullptr);
	TestFalse(TEXT("Releasing both physical grips clears bindings"), Scene.Item->IsAttached());
	TestTrue(TEXT("Last physical release restores gravity"), Scene.Body->IsGravityEnabled());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FRiflePhysicalBoltTest, "VRShooter.Interaction.Attachment.RiflePhysicalBolt",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FRiflePhysicalBoltTest::RunTest(const FString& Parameters)
{
	UClass* RifleClass = LoadClass<ARifle>(nullptr, TEXT("/Game/Items/Weapons/BlockoutRifle/BP_Rifle.BP_Rifle_C"));
	if (!TestNotNull(TEXT("Blockout Rifle Blueprint"), RifleClass))
		return false;
	FAttachmentWorld Scene;
	UStaticMeshComponent* SupportBody;
	UStaticMeshComponent* PullBody;
	UHandSlot* Support = Scene.AddHand(SupportBody);
	UHandSlot* Pull = Scene.AddHand(PullBody);
	Support->SetPointType(InteractablePointType::Hand);
	Pull->SetPointType(InteractablePointType::Hand);
	Support->SetPointHand(InteractablePointHand::Left);
	Pull->SetPointHand(InteractablePointHand::Right);
	SupportBody->SetCollisionResponseToAllChannels(ECR_Ignore);
	PullBody->SetCollisionResponseToAllChannels(ECR_Ignore);
	SupportBody->SetMassOverrideInKg(NAME_None, 10.f);
	PullBody->SetMassOverrideInKg(NAME_None, 1.f);
	SupportBody->SetWorldLocation(FVector(0., 0., 150.), false, nullptr, ETeleportType::TeleportPhysics);
	ARifle* Rifle = Scene.World->SpawnActor<ARifle>(RifleClass, FVector(0., 0., 150.), FRotator::ZeroRotator);
	Rifle->DispatchBeginPlay();
	Scene.World->BeginPlay();
	auto* Mesh = CastChecked<USkeletalMeshComponent>(Rifle->GetRootComponent());
	auto* Handle = Cast<UInteractionPoint>(Rifle->GetMainPoint() ? Rifle->GetMainPoint()->_getUObject() : nullptr);
	auto* Grip = FindObjectFast<UInteractionPoint>(Rifle, TEXT("GripBolt"));
	if (!TestNotNull(TEXT("Main grip"), Handle) || !TestNotNull(TEXT("Bolt grip"), Grip))
		return false;
	Support->SetRequestedInteractionPoint(TScriptInterface<IInteractableSlavePoint>(Handle));
	TestTrue(TEXT("Both bodies suspend during pickup"), Rifle->IsAttaching()
		&& !Mesh->IsSimulatingPhysics(TEXT("root")) && !Mesh->IsSimulatingPhysics(TEXT("bolt")));
	Rifle->Tick(Rifle->GetAttachmentTime());
	Handle->ReconcileAttachment();
	Pull->SetRequestedInteractionPoint(TScriptInterface<IInteractableSlavePoint>(Grip));
	if (!TestTrue(TEXT("Main physical grip confirmed"), Handle->GetAttachmentState().IsWeld)
		|| !TestTrue(TEXT("Bolt physical grip confirmed"), Grip->GetAttachmentState().IsWeld))
		return false;
	auto* Joint = Mesh->FindConstraintInstance(TEXT("BoltSlide"));
	if (!TestTrue(TEXT("Live inter-bone slider"), Joint && Joint->IsValidConstraintInstance())
		|| !TestTrue(TEXT("Dynamic bolt"), Mesh->IsSimulatingPhysics(TEXT("bolt"))))
		return false;

	TGuardValue<uint64> FrameCounterGuard(GFrameCounter, GFrameCounter);
	auto Step = [&]()
	{
		++GFrameCounter;
		Scene.World->Tick(LEVELTICK_All, 1.f / 60.f);
	};
	Step();
	const FBodyInstance* Receiver = Mesh->GetBodyInstance(TEXT("root"));
	const FBodyInstance* Bolt = Mesh->GetBodyInstance(TEXT("bolt"));
	auto RelativeBoltPose = [&]()
	{
		return Bolt->GetUnrealWorldTransform().GetRelativeTransform(Receiver->GetUnrealWorldTransform());
	};
	const FTransform Home = RelativeBoltPose();
	const FVector StartAxis = Receiver->GetUnrealWorldTransform().GetUnitAxis(EAxis::X);
	TestTrue(TEXT("Starts at home"), Rifle->GetBoltTravel() < 0.1f);
	UMagazineWell* Well = Rifle->GetMagazineWell();
	TestTrue(TEXT("Rifle starts idle with an empty chamber and well"), !Rifle->HasChamberedRound()
		&& Rifle->GetLifecycleState() == EItemLifecycleState::Idle && !Well->GetSeatedMagazine());
	Support->ActionInput(true);
	Support->ActionInput(false);
	TestEqual(TEXT("Empty action does not start a stroke"), Rifle->GetVirtualShots(), 0);
	auto* MagazineClass = LoadClass<ARifleMagazine>(nullptr, TEXT("/Game/Items/Weapons/BlockoutRifle/BP_RifleMagazine.BP_RifleMagazine_C"));
	if (!TestNotNull(TEXT("Blockout Magazine Blueprint"), MagazineClass))
		return false;
	auto* Magazine = Scene.World->SpawnActor<ARifleMagazine>(MagazineClass, Well->GetComponentLocation(), Well->GetComponentRotation());
	if (!TestNotNull(TEXT("Test magazine spawned"), Magazine))
		return false;
	if (!Magazine->HasActorBegunPlay())
		Magazine->DispatchBeginPlay();
	auto* Anchor = Magazine->GetInsertionPoint();
	if (!TestNotNull(TEXT("Authored insertion point"), Anchor))
		return false;
	// Two rounds cover feeding the last cartridge and cycling an empty magazine.
	const auto* Rounds = FindFProperty<FIntProperty>(MagazineClass, TEXT("RoundsRemaining"));
	if (!TestNotNull(TEXT("Magazine round count property"), Rounds))
		return false;
	Rounds->SetPropertyValue_InContainer(Magazine, 2);
	Well->SetRequestedInteractionPoint(TScriptInterface<IInteractableSlavePoint>(Anchor), true);
	if (!TestTrue(TEXT("Test magazine seats with two virtual rounds"), Well->GetSeatedMagazine() == Magazine && Magazine->GetRoundsRemaining() == 2))
		return false;
	const FVector Side = Receiver->GetUnrealWorldTransform().GetUnitAxis(EAxis::Y);
	for (int32 Frame = 0; Frame < 4; ++Frame)
	{
		PullBody->AddForce(Side * 2400.);
		Step();
	}
	TestTrue(TEXT("Side load reaches the receiver through the bolt"), FVector::DotProduct(
		Mesh->GetPhysicsLinearVelocity(TEXT("root")), Side) > 1.);
	TestTrue(TEXT("Side load preserves bolt position on the receiver"),
		RelativeBoltPose().GetLocation().Equals(Home.GetLocation(), 0.5));
	// Exercise the hand joint and the asset constraint together. Only the hand receives the load.
	for (int32 Frame = 0; Frame < 12; ++Frame)
	{
		PullBody->AddForce(-Receiver->GetUnrealWorldTransform().GetUnitAxis(EAxis::X) * 12000.);
		Step();
	}
	const FVector Delta = RelativeBoltPose().GetLocation() - Home.GetLocation();
	AddInfo(FString::Printf(TEXT("Hand pull: travel %.3f, receiver-local delta %s"), Rifle->GetBoltTravel(), *Delta.ToString()));
	TestTrue(TEXT("Hand pulls bolt to rear stop"), Rifle->GetBoltTravel() > 0.9f);
	TestTrue(TEXT("Rear crossing transfers once while the physical hand holds the bolt"), Rifle->HasChamberedRound()
		&& Magazine->GetRoundsRemaining() == 1 && !Rifle->CanFire());
	TestTrue(TEXT("Relative travel stays on the limited axis"), FMath::IsNearlyEqual(Delta.X, -2. * Joint->GetLinearLimit(), 0.8)
		&& FMath::Abs(Delta.Y) < 0.5 && FMath::Abs(Delta.Z) < 0.5);
	TestTrue(TEXT("Bolt rotation remains locked"), RelativeBoltPose().GetRotation().AngularDistance(Home.GetRotation()) < 0.1);
	TestTrue(TEXT("Pull moves the dynamic receiver along the loading direction"),
		FVector::DotProduct(Mesh->GetPhysicsLinearVelocity(TEXT("root")), -StartAxis) > 1.);
	Pull->SetRequestedInteractionPoint(nullptr);
	int32 ReturnFrames = 0;
	while (ReturnFrames < 180 && !Rifle->CanFire())
	{
		Step();
		++ReturnFrames;
	}
	AddInfo(FString::Printf(TEXT("Manual spring return took %d simulation frames, joint target %s"),
		ReturnFrames, *Joint->GetLinearPositionTarget().ToString()));
	TestTrue(TEXT("Drive returns the released bolt"), Rifle->GetBoltTravel() < 0.1f);
	TestTrue(TEXT("Main grip survives bolt release"), Support->IsWeldedTo(Handle));
	TestTrue(TEXT("Returning home enables a chambered round"), Rifle->CanFire());
	TestTrue(TEXT("Rifle mesh has a recoil socket"), Mesh->DoesSocketExist(TEXT("Recoil")));
	const FTransform RecoilSocketTransform = Mesh->GetSocketTransform(TEXT("Recoil"));
	const FVector RecoilAxis = RecoilSocketTransform.GetUnitAxis(EAxis::X);
	const FVector RecoilLever = RecoilSocketTransform.GetLocation() - Mesh->GetCenterOfMass(TEXT("root"));
	// Chaos integrates queued impulses on its next step.
	const auto& ReceiverPhysics = Receiver->GetPhysicsActor()->GetGameThreadAPI();
	const FVector BeforeRecoil = ReceiverPhysics.LinearImpulseVelocity();
	const FVector BeforeAngularRecoil = ReceiverPhysics.AngularImpulseVelocity();
	Support->ActionInput(true);
	const FVector RecoilVelocity = ReceiverPhysics.LinearImpulseVelocity() - BeforeRecoil;
	const FVector AngularRecoil = ReceiverPhysics.AngularImpulseVelocity() - BeforeAngularRecoil;
	TestTrue(TEXT("Shot accelerates the receiver along the recoil socket X axis"),
		!RecoilVelocity.IsNearlyZero() && RecoilVelocity.GetSafeNormal().Equals(RecoilAxis, 0.01));
	TestTrue(TEXT("Off-center recoil rotates the receiver"),
		FVector::DotProduct(AngularRecoil, FVector::CrossProduct(RecoilLever, RecoilAxis)) > 0.);
	TestTrue(TEXT("One accepted shot consumes only the chamber and starts the stroke"), Rifle->GetVirtualShots() == 1
		&& !Rifle->HasChamberedRound() && Magazine->GetRoundsRemaining() == 1 && !Rifle->CanFire());
	Support->ActionInput(false);
	Support->ActionInput(true);
	Support->ActionInput(false);
	bool bObservedRear = false;
	int32 StrokeFrames = 0;
	for (; StrokeFrames < 60 && !Rifle->CanFire(); ++StrokeFrames)
	{
		Step();
		if (Rifle->GetBoltTravel() >= 0.9f)
			bObservedRear = true;
		if (Rifle->HasChamberedRound() && Well->GetSeatedMagazine())
		{
			TestTrue(TEXT("Animated bolt body has travelled back at feed"), RelativeBoltPose().GetLocation().X < Home.GetLocation().X - Joint->GetLinearLimit());
			Well->Eject();
		}
	}
	TestTrue(TEXT("Automatic rear crossing feeds the last round exactly once"), bObservedRear && Magazine->GetRoundsRemaining() == 0);
	TestTrue(TEXT("Magazine removal after feed preserves the chamber at home"), Rifle->CanFire() && !Well->GetSeatedMagazine());
	TestTrue(TEXT("The bolt cycle follows the authored RPM"), FMath::IsNearlyEqual(
		StrokeFrames / 60.f, static_cast<float>(Rifle->GetShootComponent()->GetShotInterval()), 1.f / 60.f));
	Support->ActionInput(true);
	Support->ActionInput(false);
	// A single long frame covers both marks. An empty magazine at rear cannot supply a round.
	Well->SetRequestedInteractionPoint(TScriptInterface<IInteractableSlavePoint>(Anchor), true);
	Rifle->Tick(0.75f);
	TestTrue(TEXT("Last virtual shot completes even across a hitch"), Rifle->GetVirtualShots() == 2
		&& Rifle->GetLifecycleState() == EItemLifecycleState::Idle && !Rifle->HasChamberedRound() && !Rifle->CanFire());
	TestEqual(TEXT("Empty magazine cannot underflow"), Magazine->GetRoundsRemaining(), 0);
	Well->Eject();
	Magazine->Destroy();
	Support->SetRequestedInteractionPoint(nullptr);
	TestTrue(TEXT("Both bodies simulate after the last grip releases"),
		Mesh->IsSimulatingPhysics(TEXT("root")) && Mesh->IsSimulatingPhysics(TEXT("bolt")));
	Rifle->Destroy();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FColtGripFireTest, "VRShooter.Interaction.Firearm.ColtGripFire",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FColtGripFireTest::RunTest(const FString& Parameters)
{
	auto* Class = LoadClass<ABasicRevolver>(nullptr, TEXT("/Game/Items/Weapons/Colt/BP_SemiAutoRevoler.BP_SemiAutoRevoler_C"));
	if (!TestNotNull(TEXT("Saved Colt Blueprint"), Class))
		return false;
	FAttachmentWorld Scene;
	UStaticMeshComponent* Body;
	UHandSlot* Hand = Scene.AddHand(Body);
	Hand->SetPointType(InteractablePointType::Hand);
	Hand->SetPointHand(InteractablePointHand::Right);
	auto* Colt = Scene.World->SpawnActor<ABasicRevolver>(Class);
	Colt->DispatchBeginPlay();
	Scene.World->BeginPlay();
	if (!TestTrue(TEXT("Starts empty with a main grip"), !Colt->CanFire() && Colt->GetMainPoint()))
		return false;
	auto* Grip = CastChecked<UInteractionPoint>(Colt->GetMainPoint()->_getUObject());
	Hand->SetRequestedInteractionPoint(TScriptInterface<IInteractableSlavePoint>(Grip), true);
	Grip->ReconcileAttachment();
	Hand->AnalogActionInput(0.f, 0.f, false);
	Hand->AnalogActionInput(1.f, 0.f, false);
	TestEqual(TEXT("Empty revolver only dry fires"), Colt->GetDryFireCount(), 1);
	TestEqual(TEXT("Empty revolver never fires a projectile"), Colt->GetVirtualShots(), 0);
	Hand->AnalogActionInput(1.f, 0.f, false);
	TestEqual(TEXT("Holding cannot repeat"), Colt->GetDryFireCount(), 1);
	Hand->AnalogActionInput(0.f, 0.f, false);
	Hand->AnalogActionInput(1.f, 0.f, false);
	TestEqual(TEXT("Whole release rearms the mechanism"), Colt->GetDryFireCount(), 2);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FColtPhysicalReloadTest, "VRShooter.Interaction.Firearm.ColtPhysicalReload",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FColtPhysicalReloadTest::RunTest(const FString& Parameters)
{
	UClass* Class = LoadClass<ABasicRevolver>(nullptr, TEXT("/Game/Items/Weapons/Colt/BP_SemiAutoRevoler.BP_SemiAutoRevoler_C"));
	if (!TestNotNull(TEXT("Saved Colt Blueprint"), Class))
		return false;
	for (double Scale : {1., 1.5})
	{
		FAttachmentWorld Scene;
		UStaticMeshComponent* MainBody;
		UStaticMeshComponent* PullBody;
		UAttachmentTestHand* MainHand = Scene.AddHand<UAttachmentTestHand>(MainBody);
		MainHand->ScaleRatio = Scale;
		UHandSlot* PullHand = Scene.AddHand(PullBody);
		MainHand->SetPointType(InteractablePointType::Hand);
		MainHand->SetPointHand(InteractablePointHand::Right);
		PullHand->SetPointType(InteractablePointType::Hand);
		PullHand->SetPointHand(InteractablePointHand::Left);
		MainBody->SetCollisionResponseToAllChannels(ECR_Ignore);
		PullBody->SetCollisionResponseToAllChannels(ECR_Ignore);
		MainBody->SetMassOverrideInKg(NAME_None, 10.f);
		MainBody->SetWorldLocation(FVector(0, 0, 200), false, nullptr, ETeleportType::TeleportPhysics);

		ABasicRevolver* Colt = Scene.World->SpawnActor<ABasicRevolver>(Class, MainBody->GetComponentLocation(), FRotator::ZeroRotator);
		// The test starts this actor directly. Release its widget resources before the next PIE map.
		ON_SCOPE_EXIT { Colt->Destroy(); };
		auto* Settings = FindFProperty<FStructProperty>(ABasicRevolver::StaticClass(), TEXT("RecoilSlider"))
			->ContainerPtrToValuePtr<FRevolverSliderSettings>(Colt);
		TestTrue(TEXT("Shipped Recoil travel is 0.6 cm"), FMath::IsNearlyEqual(Settings->Travel, 0.6f));
		if (Scale > 1.)
			Settings->Travel = 0.8f;
		Colt->DispatchBeginPlay();
		Scene.World->BeginPlay();
		auto* Mesh = CastChecked<USkeletalMeshComponent>(Colt->GetRootComponent());
		auto* Slider = Mesh->FindConstraintInstance(TEXT("RecoilConstraint"));
		auto* Hinge = Mesh->FindConstraintInstance(TEXT("CraneConstraint"));
		auto* Grip = Colt->FindComponentByClass<URevolverRecoilPoint>();
		if (!TestTrue(TEXT("Saved joints and socket grip are live"), Slider && Hinge && Grip && Colt->CanGripRecoil()))
			return false;
		TestEqual(TEXT("Grip uses RecoilSocket"), Grip->GetAttachSocketName(), FName(TEXT("RecoilSocket")));
		TestEqual(TEXT("Both hands have an authored grip frame"), Grip->GetSockets().Num(), 2);
		TestEqual(TEXT("Slider starts locked"), Slider->GetLinearXMotion(), LCM_Locked);
		TestEqual(TEXT("Crane starts locked"), Hinge->GetAngularTwistMotion(), ACM_Locked);
		MainHand->SetRequestedInteractionPoint(TScriptInterface<IInteractableSlavePoint>(Colt->GetMainPoint()->_getUObject()), true);
		Mesh->SetEnableGravity(false);
		TGuardValue<uint64> FrameCounterGuard(GFrameCounter, GFrameCounter);
		auto Step = [&]()
		{
			++GFrameCounter;
			Scene.World->Tick(LEVELTICK_All, 1.f / 90.f);
		};
		Step();
		TestTrue(TEXT("The player's main grip applies the expected weapon scale"), Mesh->GetComponentScale().Equals(FVector(Scale)));
		FBodyInstance* Frame = Mesh->GetBodyInstance(TEXT("Frame1"));
		FBodyInstance* Recoil = Mesh->GetBodyInstance(TEXT("Recoil"));
		FBodyInstance* Crane = Mesh->GetBodyInstance(TEXT("Crane"));
		auto SliderPose = [&]() { return Recoil->GetUnrealWorldTransform().GetRelativeTransform(Frame->GetUnrealWorldTransform()); };
		auto CranePose = [&]() { return Crane->GetUnrealWorldTransform().GetRelativeTransform(Frame->GetUnrealWorldTransform()); };
		const FTransform Home = SliderPose();
		const FTransform Closed = CranePose();
		const FVector Axis = Home.GetUnitAxis(EAxis::X);
		auto SliderTravel = [&]() { return FVector::DotProduct(SliderPose().GetLocation() - Home.GetLocation(), Axis); };
		auto CylinderAngle = [&]()
		{
			const FQuat Relative = Closed.GetRotation().Inverse() * CranePose().GetRotation();
			return FMath::RadiansToDegrees(Relative.GetTwistAngle(FVector::ForwardVector));
		};
		auto HingeAxis = [&]() { return (Closed * Frame->GetUnrealWorldTransform()).GetUnitAxis(EAxis::X); };
		auto HingeVelocity = [&]()
		{
			return FVector::DotProduct(HingeAxis(), Crane->GetUnrealWorldAngularVelocityInRadians() - Frame->GetUnrealWorldAngularVelocityInRadians());
		};
		const double Travel = Settings->Travel * Scale;

		auto GripSlider = [&]()
		{
			PullHand->SetRequestedInteractionPoint(TScriptInterface<IInteractableSlavePoint>(Grip), true);
			Colt->Tick(0.f);
		};
		GripSlider();
		TestTrue(TEXT("Secondary grip is confirmed"), Grip->GetAttachmentState().IsWeld);
		TestEqual(TEXT("Confirmed secondary grip restores the slider profile"), Slider->GetLinearXMotion(), LCM_Limited);
		TestTrue(TEXT("The return spring stays active under a confirmed grip"), Slider->ProfileInstance.LinearDrive.XDrive.bEnablePositionDrive);
		TestTrue(TEXT("Slider limit matches scaled endpoints"), FMath::IsNearlyEqual(Slider->GetLinearLimit() *
			(Slider->bScaleLinearLimits ? Slider->GetLastKnownScale() : 1.f), Travel * 0.5, 0.001));
		MainHand->ReloadAction();
		TestTrue(TEXT("Reload input does not seize a grip already in use"), Colt->CanGripRecoil());
		FTransform Partial = Home;
		Partial.AddToTranslation(Axis * (Travel * 0.5));
		Recoil->SetBodyTransform(Partial * Frame->GetUnrealWorldTransform(), ETeleportType::TeleportPhysics);
		Colt->Tick(0.f);
		PullHand->ForceRelease();
		for (int32 Index = 0; Index < 65 && Slider->GetLinearXMotion() != LCM_Locked; ++Index)
			Step();
		TestFalse(TEXT("Releasing before the endpoint leaves the crane closed"), Colt->IsCylinderOpen());
		TestEqual(TEXT("Released slider relocks"), Slider->GetLinearXMotion(), LCM_Locked);

		GripSlider();
		for (int32 Index = 0; Index < 16 && !Colt->IsCylinderOpen(); ++Index)
		{
			PullBody->AddForce(Frame->GetUnrealWorldTransform().TransformVectorNoScale(Axis) * 1200.);
			Step();
		}
		TestTrue(TEXT("Moving the physical hand opens the cylinder"), Colt->IsCylinderOpen());
		TestTrue(TEXT("Manual endpoint matches the authored stroke"), FMath::IsNearlyEqual(SliderTravel(), Travel, 0.09));
		TestEqual(TEXT("Crane profile restores a limited twist"), Hinge->GetAngularTwistMotion(), ACM_Limited);
		TestTrue(TEXT("Opening disables the recoil grip and releases the pulling hand"),
			!Grip->IsInteractionEnabled() && !PullHand->GetRequestedInteractionPoint());
		Step();
		TestTrue(TEXT("Manual reload starts the crane moving in the negative direction"), CylinderAngle() < -0.5);
		for (int32 Index = 0; Index < 65 && (CylinderAngle() > -8. || Slider->GetLinearXMotion() != LCM_Locked); ++Index)
			Step();
		TestTrue(TEXT("Opening clears the latch on the corrected side"), Colt->IsCylinderOpen() && CylinderAngle() < -8.);
		Crane->AddAngularImpulseInRadians(-HingeAxis() * 20., true);
		for (int32 Index = 0; Index < 16 && CylinderAngle() > -88.; ++Index)
			Step();
		TestTrue(TEXT("The corrected side stops at 90 degrees"), FMath::IsNearlyEqual(CylinderAngle(), -90., 2.));
		TestEqual(TEXT("Return drive brings the released slider back to its lock"), Slider->GetLinearXMotion(), LCM_Locked);

		Crane->SetBodyTransform(Closed * Frame->GetUnrealWorldTransform(), ETeleportType::TeleportPhysics);
		Colt->Tick(0.f);
		TestFalse(TEXT("Returning the crane to its closed pose relatches it"), Colt->IsCylinderOpen());
		TestEqual(TEXT("Relatched twist is locked"), Hinge->GetAngularTwistMotion(), ACM_Locked);
		TestFalse(TEXT("Relatching restores the held body's gravity policy"), Crane->bEnableGravity);
		for (int32 Index = 0; Index < 4; ++Index)
			Step();
		TestTrue(TEXT("The closed cylinder stays latched with a positive torque setting"),
			!Colt->IsCylinderOpen() && FMath::Abs(CylinderAngle()) < 0.25);

		MainHand->ReloadAction();
		MainHand->ReloadAction();
		TestFalse(TEXT("Button stroke excludes new recoil grips"), Colt->CanGripRecoil());
		Colt->Tick(1.f);
		TestTrue(TEXT("Button opens at the forward turning point"), Colt->IsCylinderOpen());
		TestTrue(TEXT("Only the open crane gains gravity while held"), Crane->bEnableGravity && !Frame->bEnableGravity && !Recoil->bEnableGravity);
		TestTrue(FString::Printf(TEXT("Button travel %.4f matches %.4f at component scale %.3f"), SliderTravel(), Travel,
			Mesh->GetComponentScale().X), FMath::IsNearlyEqual(SliderTravel(), Travel, 0.001));
		Colt->Tick(1.f);
		TestEqual(TEXT("Button completes with the slider locked home"), Slider->GetLinearXMotion(), LCM_Locked);
		TestTrue(TEXT("Slider returns to the scaled home landmark"), FMath::IsNearlyZero(SliderTravel(), 0.001));
		Step();
		TestTrue(TEXT("Button reload starts the crane moving in the same direction"), CylinderAngle() < -0.5);
		Crane->AddAngularImpulseInRadians(HingeAxis() * 12., true);
		double MaxOldSideAngle = 0.;
		for (int32 Index = 0; Index < 6; ++Index)
		{
			Step();
			MaxOldSideAngle = FMath::Max(MaxOldSideAngle, CylinderAngle());
		}
		TestTrue(TEXT("The hinge blocks travel to the old side"), MaxOldSideAngle < 2.);

		{
			FBodyInstance* Ejector = Mesh->GetBodyInstance(TEXT("Ejector"));
			FBodyInstance* Hand = MainBody->GetBodyInstance();
			const FTransform Base = Frame->GetUnrealWorldTransform();
			const FTransform GripPose = Hand->GetUnrealWorldTransform().GetRelativeTransform(Base);
			const FTransform EjectorPose = Ejector->GetUnrealWorldTransform().GetRelativeTransform(Crane->GetUnrealWorldTransform());
			const FVector CraneCOM = Crane->GetUnrealWorldTransform().InverseTransformPositionNoScale(Crane->GetCOMPosition());
			FTransform HalfOpen = Closed;
			HalfOpen.SetRotation(Closed.GetRotation() * FQuat(FVector::ForwardVector, -PI / 4.));
			const FVector NeutralGravity = Closed.GetUnitAxis(EAxis::X);
			const FVector ClosingGravity = FVector::CrossProduct(NeutralGravity, HalfOpen.TransformVectorNoScale(CraneCOM)).GetSafeNormal();
			const FVector MildClosingGravity = (NeutralGravity + ClosingGravity * 0.15).GetSafeNormal();
			float& Torque = *FindFProperty<FFloatProperty>(ABasicRevolver::StaticClass(), TEXT("CraneOpeningTorque"))
				->ContainerPtrToValuePtr<float>(Colt);
			const float ShippedTorque = Torque;
			auto SampleHingeVelocity = [&](const FVector& GravityDirection, float OpeningTorque)
			{
				TGuardValue<float> TorqueSetting(Torque, OpeningTorque);
				const FQuat Tilt = FQuat::FindBetweenNormals(GravityDirection, FVector::DownVector);
				const FTransform Pose(Tilt, Base.GetLocation());
				auto PlaceAtRest = [](FBodyInstance* Body, const FTransform& Target)
				{
					Body->SetBodyTransform(Target, ETeleportType::TeleportPhysics);
					Body->SetLinearVelocity(FVector::ZeroVector, false);
					Body->SetAngularVelocityInRadians(FVector::ZeroVector, false);
				};
				PlaceAtRest(Hand, GripPose * Pose);
				PlaceAtRest(Frame, Pose);
				PlaceAtRest(Recoil, Home * Pose);
				PlaceAtRest(Crane, HalfOpen * Pose);
				PlaceAtRest(Ejector, EjectorPose * HalfOpen * Pose);
				Frame->ClearTorques();
				Crane->ClearTorques();
				for (int32 Index = 0; Index < 4; ++Index)
					Step();
				return HingeVelocity();
			};
			const double NeutralWithBias = SampleHingeVelocity(NeutralGravity, ShippedTorque);
			const double NeutralWithZero = SampleHingeVelocity(NeutralGravity, 0.f);
			const double MildWithBias = SampleHingeVelocity(MildClosingGravity, ShippedTorque);
			const double MildWithZero = SampleHingeVelocity(MildClosingGravity, 0.f);
			const double ClosingVelocity = SampleHingeVelocity(ClosingGravity, ShippedTorque);
			const double OpeningVelocity = SampleHingeVelocity(-ClosingGravity, ShippedTorque);
			AddInfo(FString::Printf(TEXT("Scale %.1f, torque %.2f: neutral %.3f / %.3f, mildly closing %.3f / %.3f, strong %.3f / %.3f rad/s"),
				Scale, ShippedTorque, NeutralWithBias, NeutralWithZero, MildWithBias, MildWithZero, ClosingVelocity, OpeningVelocity));
			TestTrue(TEXT("The default torque opens the gravity-neutral cylinder and zero leaves it at rest"),
				ShippedTorque > 0.f && NeutralWithBias < NeutralWithZero - 0.10 && FMath::Abs(NeutralWithZero) < 0.15);
			TestTrue(TEXT("The bias reduces mild closing motion"), MildWithZero > 0.05 && MildWithBias < MildWithZero - 0.05);
			TestTrue(FString::Printf(TEXT("World gravity reverses hinge motion with pose: closing %.3f, opening %.3f rad/s"),
				ClosingVelocity, OpeningVelocity), ClosingVelocity > 0.05 && OpeningVelocity < -0.05);

			if (Scale == 1.)
			{
				MainHand->ForceRelease();
				Step();
				TestTrue(TEXT("An open crane keeps gravity when dropped"), Colt->IsCylinderOpen() && Crane->bEnableGravity && Frame->bEnableGravity);
				const double FreeWithBias = SampleHingeVelocity(NeutralGravity, ShippedTorque);
				const double FreeWithZero = SampleHingeVelocity(NeutralGravity, 0.f);
				TestTrue(FString::Printf(TEXT("The opening bias also acts on the dropped Colt: %.3f / %.3f rad/s"), FreeWithBias, FreeWithZero),
					FreeWithBias < FreeWithZero - 0.10);
				MainHand->SetRequestedInteractionPoint(TScriptInterface<IInteractableSlavePoint>(Colt->GetMainPoint()->_getUObject()), true);
				Colt->Tick(0.f);
				TestTrue(TEXT("Regripping restores open-crane gravity without enabling frame gravity"),
					MainHand->IsWeldedTo(Colt->GetMainPoint()) && Crane->bEnableGravity && !Frame->bEnableGravity);
			}
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFirearmTriggerModesTest, "VRShooter.Interaction.Firearm.TriggerModes",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFirearmTriggerModesTest::RunTest(const FString& Parameters)
{
	auto* RifleClass = LoadClass<ARifle>(nullptr, TEXT("/Game/Items/Weapons/BlockoutRifle/BP_Rifle.BP_Rifle_C"));
	auto* MagClass = LoadClass<ARifleMagazine>(nullptr, TEXT("/Game/Items/Weapons/BlockoutRifle/BP_RifleMagazine.BP_RifleMagazine_C"));
	if (!TestNotNull(TEXT("Rifle Blueprint"), RifleClass) || !TestNotNull(TEXT("Magazine Blueprint"), MagClass))
		return false;

	for (const EFireMode Mode : {EFireMode::SemiAuto, EFireMode::Single})
	{
		FAttachmentWorld Scene;
		UStaticMeshComponent* HandBody;
		UHandSlot* Hand = Scene.AddHand(HandBody);
		Hand->SetPointHand(InteractablePointHand::Right);
		HandBody->SetWorldLocation(FVector(0., 0., 200.), false, nullptr, ETeleportType::TeleportPhysics);
		Hand->SetPointType(InteractablePointType::Hand);
		auto* Rifle = Scene.World->SpawnActor<ARifle>(RifleClass, FVector(0., 0., 200.), FRotator::ZeroRotator);
		auto* Shoot = Rifle->GetShootComponent();
		if (!TestNotNull(TEXT("Blueprint has a shooting component"), Shoot))
			return false;
		Shoot->FireMode = Mode;
		Shoot->ProjectileDirections = { FRotator(0., -10., 0.), FRotator(0., 10., 0.) };
		Rifle->DispatchBeginPlay();
		auto* Mag = Scene.World->SpawnActor<ARifleMagazine>(MagClass);
		Mag->DispatchBeginPlay();
		Scene.World->BeginPlay();
		Rifle->GetMagazineWell()->SetRequestedInteractionPoint(TScriptInterface<IInteractableSlavePoint>(Mag->GetInsertionPoint()), true);
		Hand->SetRequestedInteractionPoint(TScriptInterface<IInteractableSlavePoint>(Rifle->GetMainPoint()->_getUObject()), true);
		Rifle->Tick(0.f);
		auto* Grip = CastChecked<UInteractionPoint>(Rifle->GetMainPoint()->_getUObject());
		Grip->ReconcileAttachment();
		if (!TestTrue(TEXT("Main hand owns a valid action grip"),
			Rifle->GetActionComponent()->IsPrimaryActionGrip(Grip, Grip->GetAttachmentState().AttachmentId)))
			return false;

		// Supply end-stop events directly; RiflePhysicalBolt covers their physical origin.
		Shoot->NotifyBoltEnd(true);
		Shoot->NotifyBoltEnd(false);
		if (!TestTrue(TEXT("Loaded firearm is ready"), Rifle->CanFire()))
			return false;
		const uint32 AttachmentId = Grip->GetAttachmentState().AttachmentId;
		Shoot->ServerSetTriggerHeld(Grip, AttachmentId, true);
		if (!TestTrue(TEXT("Server would accept a shot from this grip"), Rifle->CanExecuteItemAction(false)))
			return false;
		FItemActionArgs Oversized;
		Oversized.bHasEndpoint = true;
		Oversized.AdditionalEndpoints = { FVector::ZeroVector, FVector::ZeroVector };
		Rifle->GetActionComponent()->ServerExecuteAction(Grip, AttachmentId, Oversized);
		TestEqual(TEXT("The server rejects three endpoints for a two-projectile shot"), Rifle->GetVirtualShots(), 0);
		Shoot->ServerSetTriggerHeld(Grip, AttachmentId, false);
		Hand->ActionInput(true);
		TestEqual(TEXT("A multi-projectile press consumes one chambered round"), Rifle->GetVirtualShots(), 1);
		int32 Active = 0;
		for (TActorIterator<ANiagaraBulletTracer> It(Scene.World); It; ++It)
			if (It->GetOwner() == Rifle && !It->IsAvailable())
				++Active;
		TestEqual(TEXT("Two projectiles activate two different cached tracers"), Active, 2);
		Rifle->Tick(Shoot->GetShotInterval() + 0.01);
		if (Mode == EFireMode::Single)
		{
			Hand->ActionInput(false);
			Hand->ActionInput(true);
			TestEqual(TEXT("A second press before manual cocking cannot fire"), Rifle->GetVirtualShots(), 1);
			TestFalse(TEXT("Single leaves the chamber empty after the shot interval"), Rifle->HasChamberedRound());
			Shoot->NotifyBoltEnd(true);
			TestFalse(TEXT("Manual rear stop alone cannot enable a shot"), Rifle->CanFire());
			Shoot->NotifyBoltEnd(false);
		}
		TestTrue(TEXT("Completed cycle chambers the second round"), Rifle->CanFire());
		Hand->ActionInput(true);
		TestEqual(TEXT("Holding through the cycle cannot repeat the shot"), Rifle->GetVirtualShots(), 1);
		Hand->ActionInput(false);
		Hand->ActionInput(true);
		TestEqual(TEXT("Release and press fires the chambered round"), Rifle->GetVirtualShots(), 2);
		Hand->ActionInput(false);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FRifleMagazineTest, "VRShooter.Interaction.Attachment.RifleMagazine",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FRifleMagazineTest::RunTest(const FString& Parameters)
{
	FAttachmentWorld Scene;
	auto* Capsule = NewObject<UCapsuleComponent>(Scene.Player);
	Scene.Player->AddInstanceComponent(Capsule);
	Capsule->InitCapsuleSize(20.f, 40.f);
	Capsule->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
	Capsule->RegisterComponent();
	UStaticMeshComponent* LeftBody;
	UStaticMeshComponent* RightBody;
	UHandSlot* Left = Scene.AddHand(LeftBody);
	UHandSlot* Right = Scene.AddHand(RightBody);
	Left->SetPointHand(InteractablePointHand::Left);
	Right->SetPointHand(InteractablePointHand::Right);
	Left->SetPointType(InteractablePointType::Hand);
	Right->SetPointType(InteractablePointType::Hand);
	RightBody->SetWorldLocation(FVector(100., 0., 200.), false, nullptr, ETeleportType::TeleportPhysics);
	auto* RifleClass = LoadClass<ARifle>(nullptr, TEXT("/Game/Items/Weapons/BlockoutRifle/BP_Rifle.BP_Rifle_C"));
	auto* MagazineClass = LoadClass<ARifleMagazine>(nullptr, TEXT("/Game/Items/Weapons/BlockoutRifle/BP_RifleMagazine.BP_RifleMagazine_C"));
	if (!TestNotNull(TEXT("Test Rifle Blueprint"), RifleClass) || !TestNotNull(TEXT("Test Magazine Blueprint"), MagazineClass))
		return false;
	ARifle* Rifle = Scene.World->SpawnActor<ARifle>(RifleClass, FVector(100., 0., 200.), FRotator::ZeroRotator);
	auto* Magazine = Scene.World->SpawnActor<ARifleMagazine>(MagazineClass, FVector(130., 0., 200.), FRotator::ZeroRotator);
	if (!TestNotNull(TEXT("Test magazine spawned"), Magazine))
		return false;
	Rifle->DispatchBeginPlay();
	Magazine->DispatchBeginPlay();
	Scene.World->BeginPlay();
	IInteractableSlavePoint* MainPoint = Magazine->GetMainPoint();
	auto* Grip = MainPoint ? Cast<UInteractionPoint>(MainPoint->_getUObject()) : nullptr;
	auto* Handle = Cast<UInteractionPoint>(Rifle->GetMainPoint() ? Rifle->GetMainPoint()->_getUObject() : nullptr);
	auto* Bolt = FindObjectFast<UInteractionPoint>(Rifle, TEXT("GripBolt"));
	if (!TestTrue(TEXT("Authored grips available"), Grip && Handle && Bolt))
		return false;
	auto* Mesh = CastChecked<UStaticMeshComponent>(Magazine->GetRootComponent());
	auto* Receiver = CastChecked<USkeletalMeshComponent>(Rifle->GetRootComponent());
	auto* Well = Rifle->GetMagazineWell();
	auto* Registry = Scene.World->GetSubsystem<UChaosCollisionIgnoreSubsystem>();
	TestTrue(TEXT("Magazine anchor survives the mesh split"), Receiver->DoesSocketExist(TEXT("magazine"))
		&& Receiver->GetComponentTransform().InverseTransformPosition(Well->GetComponentLocation()).Equals(FVector(11., 0., 1.), 0.01));
	auto PlaceAt = [&](const FTransform& Transform)
	{
		Magazine->SetActorTransform(Transform, false, nullptr, ETeleportType::TeleportPhysics);
		Magazine->Tick(0.f);
	};
	Right->SetRequestedInteractionPoint(TScriptInterface<IInteractableSlavePoint>(Handle), true);
	TestTrue(TEXT("Loose magazine has gravity"), Mesh->IsSimulatingPhysics() && Mesh->IsGravityEnabled());
	PlaceAt(Well->GetComponentTransform());
	TestNull(TEXT("Loose magazine cannot snap itself in"), Well->GetRequestedInteractionPoint());
	Left->SetRequestedInteractionPoint(TScriptInterface<IInteractableSlavePoint>(Grip), true);
	FTransform Backwards = Well->GetComponentTransform();
	Backwards.ConcatenateRotation(FQuat(FVector::UpVector, PI));
	PlaceAt(Backwards);
	TestTrue(TEXT("Wrong orientation leaves magazine in hand"), Left->IsWeldedTo(Grip));
	PlaceAt(Well->GetComponentTransform());
	if (!TestTrue(TEXT("Capture seats the same instance and frees the hand"),
		Mesh->GetAttachParent() == Well && Left->IsHandFree() && !Mesh->IsSimulatingPhysics()))
		return false;
	TestEqual(TEXT("Inserted pair has an exclusion"), Registry->GetRequestCount(Mesh, Receiver), 1);
	TestTrue(TEXT("Seated magazine inherits the capsule sweep exclusion"),
		Capsule->GetMoveIgnoreComponents().Contains(Mesh) && Mesh->GetMoveIgnoreComponents().Contains(Capsule));
	TestEqual(TEXT("Seated magazine inherits the gripping hand exclusion"), Registry->GetRequestCount(Mesh, RightBody), 1);

	const FVector MagazineCenter = Mesh->Bounds.Origin;
	const FVector Away = MagazineCenter + FVector(0., 0., 500.);
	Capsule->SetWorldLocation(MagazineCenter, false, nullptr, ETeleportType::TeleportPhysics);
	RightBody->SetWorldLocation(MagazineCenter, false, nullptr, ETeleportType::TeleportPhysics);
	Right->ForceRelease();
	Magazine->Tick(0.f);
	TestTrue(TEXT("Released capsule remains excluded inside the seated magazine"),
		Capsule->GetMoveIgnoreComponents().Contains(Mesh));
	TestEqual(TEXT("Released hand remains excluded inside the seated magazine"), Registry->GetRequestCount(Mesh, RightBody), 1);
	RightBody->SetWorldLocation(Away, false, nullptr, ETeleportType::TeleportPhysics);
	Magazine->Tick(0.f);
	TestEqual(TEXT("Separated hand regains collision independently"), Registry->GetRequestCount(Mesh, RightBody), 0);
	TestTrue(TEXT("Overlapping capsule remains excluded when the hand separates"), Capsule->GetMoveIgnoreComponents().Contains(Mesh));
	Capsule->SetWorldLocation(Away, false, nullptr, ETeleportType::TeleportPhysics);
	Magazine->Tick(0.f);
	TestFalse(TEXT("Separated capsule regains collision with the seated magazine"), Capsule->GetMoveIgnoreComponents().Contains(Mesh));

	Right->SetRequestedInteractionPoint(TScriptInterface<IInteractableSlavePoint>(Handle), true);
	TestTrue(TEXT("Grabbing a loaded rifle excludes its already seated magazine"),
		Right->IsWeldedTo(Handle) && Capsule->GetMoveIgnoreComponents().Contains(Mesh)
		&& Registry->GetRequestCount(Mesh, RightBody) == 1);
	Left->SetRequestedInteractionPoint(TScriptInterface<IInteractableSlavePoint>(Bolt), true);
	Left->ReloadAction();
	TestTrue(TEXT("Secondary grip cannot eject"), Mesh->GetAttachParent() == Well);
	Left->ForceRelease();
	Left->SetRequestedInteractionPoint(TScriptInterface<IInteractableSlavePoint>(Grip));
	if (!TestTrue(TEXT("Seated grip holds the receiver as a secondary hand"),
		Left->IsWeldedTo(Grip) && Grip->GetPointOwner() == Rifle && !Grip->IsMainPoint()
		&& Mesh->GetAttachParent() == Well && Right->IsWeldedTo(Handle)))
		return false;
	auto* Inventory = NewObject<UInventorySlot>(Scene.Player);
	Scene.Player->AddInstanceComponent(Inventory);
	Inventory->RegisterComponent();
	TestNull(TEXT("Main hand cannot store a two-hand assembly"), Inventory->FindDepositPoint(*Right, *Handle));
	TestNull(TEXT("Magazine hand cannot store a two-hand assembly"), Inventory->FindDepositPoint(*Left, *Grip));
	Right->ForceRelease();
	UInteractionPoint* Outer = Inventory->FindDepositPoint(*Left, *Grip);
	if (!TestNotNull(TEXT("Last hand on magazine can store the rifle"), Outer))
		return false;
	TestTrue(TEXT("Releasing main grip preserves support"), Left->IsWeldedTo(Grip) && Mesh->GetAttachParent() == Well);
	Left->ServerReleaseToInventory(Inventory, Grip, Grip->GetAttachmentState().AttachmentId,
		Left->GetRequestRevision(), Inventory->GetRequestRevision());
	Rifle->Tick(Rifle->GetAttachmentTime());
	Outer->ReconcileAttachment();
	TestTrue(TEXT("Inventory receives the complete assembly from the child grip"),
		Inventory->GetStoredMainPoint() == Handle && Mesh->GetAttachParent() == Well && Left->IsHandFree());
	TestFalse(TEXT("Stored child grip cannot bypass the inventory"), Left->CanReserveInteractionPoint(Grip));
	Right->ServerGrabFromInventory(Inventory, Handle, Right->GetRequestRevision(),
		Inventory->GetRequestRevision(), Outer->GetAttachmentState().AttachmentId);
	Rifle->Tick(Rifle->GetAttachmentTime());
	Handle->ReconcileAttachment();
	TestTrue(TEXT("Retrieving the rifle preserves its magazine"), Right->IsWeldedTo(Handle) && Mesh->GetAttachParent() == Well);
	Left->SetRequestedInteractionPoint(TScriptInterface<IInteractableSlavePoint>(Grip));
	Left->ReloadAction();
	TestTrue(TEXT("Face button on magazine leaves it seated"), Mesh->GetAttachParent() == Well);
	FItemActionInput PreviousInput;
	PreviousInput.Point = Grip;
	PreviousInput.AttachmentId = Grip->GetAttachmentState().AttachmentId;
	TestTrue(TEXT("Mounted action target shares the holder's network owner"),
		Rifle->GetOwner() == Scene.Player && Magazine->GetOwner() == Scene.Player);
	Left->ForceRelease();
	TestTrue(TEXT("Releasing support leaves magazine seated"), Mesh->GetAttachParent() == Well);
	TestTrue(TEXT("Releasing support clears only the magazine's network owner"),
		Rifle->GetOwner() == Scene.Player && Magazine->GetOwner() == nullptr);
	Left->SetRequestedInteractionPoint(TScriptInterface<IInteractableSlavePoint>(Grip));
	TestFalse(TEXT("Action component rejects stale grip input"), Magazine->GetActionComponent()->ExecuteAction(PreviousInput));
	TestTrue(TEXT("An old support reservation cannot release the magazine"), Mesh->GetAttachParent() == Well);
	Left->ActionInput(true);
	TestTrue(TEXT("Trigger extracts the same magazine into the supporting hand"),
		Left->IsWeldedTo(Grip) && Grip->GetPointOwner() == Magazine && Well->IsAvailableForInteraction()
		&& Right->IsWeldedTo(Handle) && Grip->IsMainPoint());
	PlaceAt(Well->GetComponentTransform());
	TestTrue(TEXT("Extraction suppresses immediate recapture"), Left->IsWeldedTo(Grip));
	FTransform Outside = Well->GetComponentTransform();
	Outside.AddToTranslation(FVector(50., 0., 0.));
	PlaceAt(Outside);
	PlaceAt(Well->GetComponentTransform());
	TestTrue(TEXT("Returning to the well seats it again"), Mesh->GetAttachParent() == Well);
	Right->ReloadAction();
	TestTrue(TEXT("Main-hand reload drops a simulated magazine under gravity"),
		Well->IsAvailableForInteraction() && !Mesh->GetAttachParent() && Mesh->IsSimulatingPhysics() && Mesh->IsGravityEnabled());
	// Force a definite penetration and separation so restoration is independent of solver timing.
	PlaceAt(FTransform(Receiver->GetComponentQuat(), Receiver->GetComponentTransform().TransformPosition(FVector(9., 0., 9.))));
	TestEqual(TEXT("Contact keeps the pair excluded after ejection"), Registry->GetRequestCount(Mesh, Receiver), 1);
	PlaceAt(Outside);
	TestEqual(TEXT("Leaving contact restores magazine/rifle collision"), Registry->GetRequestCount(Mesh, Receiver), 0);
	TestTrue(TEXT("Eject preserves the main rifle grip"), Right->IsWeldedTo(Handle));
	const double DropHeight = Mesh->GetComponentLocation().Z;
	TGuardValue<uint64> FrameCounterGuard(GFrameCounter, GFrameCounter);
	for (int32 Frame = 0; Frame < 15; ++Frame)
	{
		++GFrameCounter;
		Scene.World->Tick(LEVELTICK_All, 1.f / 60.f);
	}
	TestTrue(TEXT("Released magazine falls under world gravity"), Mesh->GetComponentLocation().Z < DropHeight - 1.);
	Right->ForceRelease();
	Magazine->Destroy();
	Rifle->Destroy();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHeldItemActionTest, "VRShooter.Interaction.Action.HeldPointRouting",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FHeldItemActionTest::RunTest(const FString& Parameters)
{
	const UClass* PlayerClass = LoadClass<AVRPlayer>(nullptr, TEXT("/Game/Player/BP_VRPlayer.BP_VRPlayer_C"));
	const FObjectProperty* ControllerProperty = FindFProperty<FObjectProperty>(AVRPlayer::StaticClass(), TEXT("VRControllerComponent"));
	if (!TestNotNull(TEXT("VR player Blueprint"), PlayerClass) || !TestNotNull(TEXT("VR controller property"), ControllerProperty))
		return false;
	UVRControllerComponent* Controller = Cast<UVRControllerComponent>(ControllerProperty->GetObjectPropertyValue_InContainer(PlayerClass->GetDefaultObject()));
	UInputMappingContext* Context = LoadObject<UInputMappingContext>(nullptr, TEXT("/Game/Input/IMC_VR.IMC_VR"));
	if (!TestNotNull(TEXT("VR controller on the player Blueprint"), Controller) || !TestNotNull(TEXT("VR input mapping context"), Context))
		return false;
	UEnhancedInputComponent* Input = NewObject<UEnhancedInputComponent>();
	Controller->BindPlayerInput(Input);
	for (const TCHAR* Hand : {TEXT("Left"), TEXT("Right")})
	{
		const FString ReloadName = FString(TEXT("IA_ReloadAction")) + Hand;
		const FKey ReloadKey = FCString::Strcmp(Hand, TEXT("Left")) == 0 ? EKeys::OculusTouch_Left_X_Click : EKeys::OculusTouch_Right_A_Click;
		const auto* ReloadBinding = Input->GetActionEventBindings().FindByPredicate([&](const auto& Entry)
		{
			return Entry->GetAction() && Entry->GetAction()->GetName() == ReloadName && Entry->GetTriggerEvent() == ETriggerEvent::Started;
		});
		if (!TestNotNull(ReloadName + TEXT(" press binding"), ReloadBinding))
			return false;
		TestTrue(ReloadName + TEXT(" Oculus face button"), Context->GetMappings().ContainsByPredicate([&](const FEnhancedActionKeyMapping& Mapping)
		{
			return Mapping.Action == (*ReloadBinding)->GetAction() && Mapping.Key == ReloadKey;
		}));
		const FString Name = FString(TEXT("IA_Action")) + Hand;
		const auto* Binding = Input->GetActionEventBindings().FindByPredicate([&Name](const auto& Entry)
		{
			return Entry->GetAction() && Entry->GetAction()->GetName() == Name && Entry->GetTriggerEvent() == ETriggerEvent::Triggered;
		});
		if (!TestNotNull(FString::Printf(TEXT("%s Triggered binding"), *Name), Binding))
			return false;
		const UInputAction* Action = (*Binding)->GetAction();
		TestEqual(TEXT("Trigger input uses an analog axis"), Action->ValueType, EInputActionValueType::Axis1D);
		for (const TCHAR* Profile : {TEXT("OculusTouch"), TEXT("ValveIndex"), TEXT("Vive"), TEXT("MixedReality")})
		{
			const FKey Key(*FString::Printf(TEXT("%s_%s_Trigger_Axis"), Profile, Hand));
			TestTrue(FString::Printf(TEXT("%s maps to %s"), *Key.ToString(), *Name), Context->GetMappings().ContainsByPredicate(
				[Action, &Key](const FEnhancedActionKeyMapping& Mapping) { return Mapping.Action == Action && Mapping.Key == Key; }));
		}
	}

	FAttachmentWorld Scene(false, AAttachmentActionTestItem::StaticClass());
	AAttachmentActionTestItem* Item = CastChecked<AAttachmentActionTestItem>(Scene.Item);
	UStaticMeshComponent* LeftBody;
	UHandSlot* Left = Scene.AddHand(LeftBody);
	Left->SetPointHand(InteractablePointHand::Left);
	UStaticMeshComponent* RightBody;
	UHandSlot* Right = Scene.AddHand(RightBody);
	Right->SetPointHand(InteractablePointHand::Right);
	UGrabManager* Manager = Scene.Player->FindComponentByClass<UGrabManager>();
	Manager->RefreshNearbyInteractionPoints();
	UInteractionPoint* RightPoint = Scene.AddPoint();
	Scene.Point->SetPointType(InteractablePointType::Hand);
	RightPoint->SetPointType(InteractablePointType::Hand);
	Left->SetPointType(InteractablePointType::Hand);
	Right->SetPointType(InteractablePointType::Hand);
	FBoolProperty* MainFlag = FindFProperty<FBoolProperty>(UInteractionPoint::StaticClass(), TEXT("bIsMainPoint"));
	FBoolProperty* SecondaryFlag = FindFProperty<FBoolProperty>(UInteractionPoint::StaticClass(), TEXT("bUseSecondaryAction"));
	if (!TestNotNull(TEXT("Reflected main point flag"), MainFlag) || !TestNotNull(TEXT("Reflected secondary action flag"), SecondaryFlag))
		return false;
	MainFlag->SetPropertyValue_InContainer(Scene.Point, true);
	SecondaryFlag->SetPropertyValue_InContainer(Scene.Point, true);
	Scene.Body->SetSimulatePhysics(true);

	Left->SetRequestedInteractionPoint(TScriptInterface<IInteractableSlavePoint>(Scene.Point));
	Manager->ActionInput(InteractablePointHand::Left, true);
	TestEqual(TEXT("A pending grip ignores action input"), Item->Actions, 0);
	Item->Tick(3.f);
	Scene.Point->ReconcileAttachment();
	Manager->ActionInput(InteractablePointHand::Right, true);
	TestEqual(TEXT("The free hand cannot route to the other hand's point"), Item->Actions, 0);
	Right->SetRequestedInteractionPoint(TScriptInterface<IInteractableSlavePoint>(RightPoint));
	TestTrue(TEXT("Both hands grip their respective points"), Left->IsWeldedTo(Scene.Point) && Right->IsWeldedTo(RightPoint));

	Manager->ActionInput(InteractablePointHand::Left, true);
	Manager->ActionInput(InteractablePointHand::Left, true);
	Manager->ActionInput(InteractablePointHand::Right, true);
	TestEqual(TEXT("Default item executes one action while the trigger is held"), Item->Actions, 1);
	Manager->ActionInput(InteractablePointHand::Left, false);
	Manager->ActionInput(InteractablePointHand::Left, true);
	TestEqual(TEXT("The main point takes priority and the unflagged point stays silent"), Item->SecondaryActions, 0);
	SecondaryFlag->SetPropertyValue_InContainer(RightPoint, true);
	Manager->ActionInput(InteractablePointHand::Right, true);
	Manager->ActionInput(InteractablePointHand::Right, true);
	TestEqual(TEXT("The flagged non-main point executes one secondary action per press"), Item->SecondaryActions, 1);
	Right->SetRequestedInteractionPoint(nullptr);
	TestEqual(TEXT("One hand still owns the item"), Item->GetOwner(), Scene.Player);
	Left->SetRequestedInteractionPoint(nullptr);
	TestNull(TEXT("Last release clears grip ownership"), Item->GetOwner());
	Manager->ActionInput(InteractablePointHand::Left, true);
	Manager->ActionInput(InteractablePointHand::Right, true);
	TestEqual(TEXT("A released main grip stays silent"), Item->Actions, 2);
	TestEqual(TEXT("A released secondary grip stays silent"), Item->SecondaryActions, 1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FInstantPrimaryAttachmentTest, "VRShooter.Interaction.Attachment.InstantPrimary",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FInstantPrimaryAttachmentTest::RunTest(const FString& Parameters)
{
	FAttachmentWorld Scene;
	UStaticMeshComponent* PhysicalHand;
	UAttachmentTestHand* Hand = Scene.AddHand<UAttachmentTestHand>(PhysicalHand);
	Scene.Body->SetSimulatePhysics(true);
	Scene.Item->SetActorTransform(FTransform(FRotator(20., -35., 15.), FVector(100., -40., 60.), FVector(0.75, 1.25, 1.5)));
	Scene.Point->SetRelativeTransform(FTransform(FRotator(-20., 40., 10.), FVector(30., -15., 12.), FVector(0.8)));
	PhysicalHand->SetWorldLocationAndRotation(FVector(-80., 120., 30.), FRotator(25., 80., -15.));
	Hand->SetWorldTransform(FTransform(FRotator(10., 45., -20.), FVector(-50., 80., 110.), FVector(4.)));
	Hand->ScaleRatio = 1.5f;
	const FTransform InitialHand = PhysicalHand->GetComponentTransform();
	const FTransform InitialSlot = Hand->GetPointTransform();
	int32 WeldCount = 0;
	Hand->OnWeld = [&]()
	{
		++WeldCount;
		TestTrue(TEXT("Instant primary is aligned before Weld returns"),
			Scene.Point->GetPointLocation().Equals(InitialSlot.GetLocation(), 0.001)
			&& Scene.Point->GetPointTransform().GetRotation().Equals(InitialSlot.GetRotation(), 0.001));
		TestTrue(TEXT("Instant primary multiplies authored scale by player ratio"), Scene.Item->GetActorScale3D().Equals(FVector(0.75, 1.25, 1.5) * Hand->ScaleRatio, 0.001));
		TestTrue(TEXT("Instant primary never teleports the physical hand"), PhysicalHand->GetComponentTransform().Equals(InitialHand));
	};
	Scene.Point->Attach(Hand, true);
	TestFalse(TEXT("Instant primary needs no interpolation tick"), Scene.Item->IsAttaching());
	TestTrue(TEXT("Instant primary creates a real joint"), Hand->IsWeldedTo(Scene.Point));
	TestTrue(TEXT("Instant primary preserves the slot target"), Hand->GetPointTransform().Equals(InitialSlot));
	const FTransform AttachedItem = Scene.Item->GetActorTransform();
	Scene.Point->Attach(Hand, true);
	TestEqual(TEXT("Repeated instant primary does not weld again"), WeldCount, 1);
	TestTrue(TEXT("Repeated instant primary does not move the item"), Scene.Item->GetActorTransform().Equals(AttachedItem));
	TestTrue(TEXT("Repeated instant primary does not move the hand"), PhysicalHand->GetComponentTransform().Equals(InitialHand));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FInteractionLateJoinTest, "VRShooter.Interaction.NetworkState.LateJoin",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FInteractionLateJoinTest::RunTest(const FString& Parameters)
{
	for (bool bSecondaryFirst : {false, true})
	{
		FAttachmentWorld Scene;
		UStaticMeshComponent* FirstBody;
		UHandSlot* First = Scene.AddHand(FirstBody);
		UStaticMeshComponent* SecondBody;
		UHandSlot* Second = Scene.AddHand(SecondBody);
		UInteractionPoint* Secondary = Scene.AddPoint();
		Scene.Point->SetRelativeLocationAndRotation(FVector(-50., 15., 10.), FRotator(10., 20., 30.));
		Secondary->SetRelativeLocationAndRotation(FVector(50., -20., 30.), FRotator(-20., 45., 15.));
		First->SetWorldLocationAndRotation(FVector(20., 100., 80.), FRotator(10., -40., 5.));
		Second->SetWorldLocationAndRotation(FVector(60., -90., 120.), FRotator(-15., 30., 20.));
		FirstBody->SetWorldLocationAndRotation(FVector(15., 90., 75.), FRotator(5., -45., 0.));
		SecondBody->SetWorldLocationAndRotation(FVector(55., -100., 115.), FRotator(-20., 25., 15.));
		Scene.Body->SetSimulatePhysics(true);
		FInterfaceProperty* Request = FindFProperty<FInterfaceProperty>(UItemSlot::StaticClass(), TEXT("RequestedInteractionPoint"));
		FStructProperty* State = FindFProperty<FStructProperty>(UInteractionPoint::StaticClass(), TEXT("AttachmentState"));
		auto ReceiveState = [State](UInteractionPoint* Point, UHandSlot* Hand, bool bInstant)
		{
			auto* Snapshot = State->ContainerPtrToValuePtr<FInteractionAttachmentState>(Point);
			Snapshot->MasterPoint = Hand;
			Snapshot->BindingActor = CastChecked<AInteractableActor>(Point->GetOwner());
			Snapshot->AttachmentId = 1;
			Snapshot->OwnershipId = 1;
			Snapshot->IsWeld = true;
			Snapshot->bIsInstant = bInstant;
		};
		ReceiveState(Scene.Point, First, false);
		ReceiveState(Secondary, Second, true);
		UInteractionPoint* InitialPoint = bSecondaryFirst ? Secondary : Scene.Point;
		UHandSlot* InitialSlot = bSecondaryFirst ? Second : First;
		UStaticMeshComponent* InitialBody = bSecondaryFirst ? SecondBody : FirstBody;
		UInteractionPoint* NextPoint = bSecondaryFirst ? Scene.Point : Secondary;
		UHandSlot* NextSlot = bSecondaryFirst ? First : Second;
		UStaticMeshComponent* NextBody = bSecondaryFirst ? FirstBody : SecondBody;
		const FTransform InitialHand = InitialBody->GetComponentTransform();
		const FTransform OtherHand = NextBody->GetComponentTransform();
		InitialPoint->ReconcileAttachment();
		TestFalse(TEXT("Late join waits for the matching slot dependency"), Scene.Item->IsAttached() || Scene.Item->IsAttaching());
		*Request->ContainerPtrToValuePtr<TScriptInterface<IInteractableSlavePoint>>(InitialSlot) = TScriptInterface<IInteractableSlavePoint>(InitialPoint);
		InitialPoint->ReconcileAttachment();
		TestTrue(TEXT("A confirmed late-join snapshot welds without a tick"), InitialSlot->IsWeldedTo(InitialPoint));
		TestFalse(TEXT("A confirmed late-join snapshot skips interpolation"), Scene.Item->IsAttaching());
		TestTrue(TEXT("The first received grip moves the item to the slot"),
			InitialPoint->GetPointLocation().Equals(InitialSlot->GetPointLocation(), 0.001)
			&& InitialPoint->GetPointTransform().GetRotation().Equals(InitialSlot->GetPointTransform().GetRotation(), 0.001));
		TestTrue(TEXT("The first received grip preserves both hands"),
			InitialBody->GetComponentTransform().Equals(InitialHand) && NextBody->GetComponentTransform().Equals(OtherHand));
		const FTransform HeldItem = Scene.Item->GetActorTransform();
		const FTransform NextGripInHand = NextSlot->GetPointTransform().GetRelativeTransform(OtherHand);
		*Request->ContainerPtrToValuePtr<TScriptInterface<IInteractableSlavePoint>>(NextSlot) = TScriptInterface<IInteractableSlavePoint>(NextPoint);
		NextPoint->ReconcileAttachment();
		TestTrue(TEXT("Both late-join grips have real constraints"), First->IsWeldedTo(Scene.Point) && Second->IsWeldedTo(Secondary));
		TestTrue(TEXT("The next received grip preserves the held item"), Scene.Item->GetActorTransform().Equals(HeldItem));
		TestTrue(TEXT("The next received grip preserves the already bound hand"), InitialBody->GetComponentTransform().Equals(InitialHand));
		const FTransform MovedGrip = NextGripInHand * NextBody->GetComponentTransform();
		TestTrue(TEXT("The next received grip moves its hand into alignment"),
			MovedGrip.GetLocation().Equals(NextPoint->GetPointLocation(), 0.001)
			&& MovedGrip.GetRotation().Equals(NextPoint->GetPointTransform().GetRotation(), 0.001));
		InitialPoint->ReconcileAttachment();
		NextPoint->ReconcileAttachment();
		TestTrue(TEXT("Repeated reconciliation preserves the held pose"), Scene.Item->GetActorTransform().Equals(HeldItem));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSecondHandSnapTest, "VRShooter.Interaction.Attachment.SecondHandSnapAndDrive",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FSecondHandSnapTest::RunTest(const FString& Parameters)
{
	FAttachmentWorld Scene;
	UStaticMeshComponent* FirstBody;
	UHandSlot* First = Scene.AddHand(FirstBody);
	UStaticMeshComponent* SecondBody;
	UAttachmentTestHand* Second = Scene.AddHand<UAttachmentTestHand>(SecondBody);
	UInteractionPoint* SecondPoint = Scene.AddPoint();
	Scene.Body->SetSimulatePhysics(true);
	Scene.Body->SetMassOverrideInKg(NAME_None, 1.f);
	FirstBody->SetMassOverrideInKg(NAME_None, 1.f);
	SecondBody->SetMassOverrideInKg(NAME_None, 1.f);
	FirstBody->SetCollisionResponseToAllChannels(ECR_Ignore);
	SecondBody->SetCollisionResponseToAllChannels(ECR_Ignore);
	SecondPoint->SetRelativeLocationAndRotation(FVector(120., 0., 0.), FRotator(10., 20., -15.));
	SecondPoint->SetPointType(InteractablePointType::Hand);
	Second->SetPointType(InteractablePointType::Hand);
	Second->SetPointHand(InteractablePointHand::Right);
	UInteractionPointSocket* SecondSocket = NewObject<UInteractionPointSocket>(Scene.Item);
	Scene.Item->AddInstanceComponent(SecondSocket);
	SecondSocket->SetupAttachment(SecondPoint);
	SecondSocket->SetHand(InteractablePointHand::Right);
	SecondSocket->SetRelativeLocationAndRotation(FVector(12., -8., 5.), FRotator(-10., 30., 15.));
	SecondSocket->RegisterComponent();
	SecondBody->SetWorldLocationAndRotation(FVector(160., 40., 20.), FRotator(-10., 45., 5.));
	Second->SetWorldTransform(FTransform(FRotator(5., 60., 15.), FVector(165., 30., 25.), FVector(2.)));
	const FTransform TrackingTarget = SecondBody->GetComponentTransform();
	const FTransform SlotTarget = Second->GetPointTransform();
	const FTransform GripInHand = SlotTarget.GetRelativeTransform(TrackingTarget);
	const FTransform SlotRelativeTransform = Second->GetRelativeTransform();
	TestTrue(TEXT("The secondary slot follows its physical hand"), Second->GetAttachParent() == SecondBody);

	// Use the same free axes and position/orientation drives as AVRPlayer.
	UStaticMeshComponent* TargetBody = NewObject<UStaticMeshComponent>(Scene.Player);
	Scene.Player->AddInstanceComponent(TargetBody);
	TargetBody->SetStaticMesh(Scene.Body->GetStaticMesh());
	TargetBody->SetCollisionEnabled(ECollisionEnabled::PhysicsOnly);
	TargetBody->SetCollisionResponseToAllChannels(ECR_Ignore);
	TargetBody->SetWorldTransform(TrackingTarget);
	TargetBody->RegisterComponent();
	UPhysicsConstraintComponent* Drive = NewObject<UPhysicsConstraintComponent>(Scene.Player);
	Scene.Player->AddInstanceComponent(Drive);
	Drive->SetWorldLocationAndRotation(TrackingTarget.GetLocation(), TrackingTarget.GetRotation());
	Drive->SetLinearXLimit(LCM_Free, 0.f);
	Drive->SetLinearYLimit(LCM_Free, 0.f);
	Drive->SetLinearZLimit(LCM_Free, 0.f);
	Drive->SetAngularSwing1Limit(ACM_Free, 0.f);
	Drive->SetAngularSwing2Limit(ACM_Free, 0.f);
	Drive->SetAngularTwistLimit(ACM_Free, 0.f);
	Drive->SetLinearPositionDrive(true, true, true);
	Drive->SetLinearDriveParams(7000.f, 1000.f, 0.f);
	Drive->SetAngularDriveMode(EAngularDriveMode::SLERP);
	Drive->SetOrientationDriveSLERP(true);
	Drive->SetAngularVelocityDriveSLERP(true);
	Drive->SetAngularDriveParams(7000.f, 1000.f, 0.f);
	Drive->SetDisableCollision(true);
	Drive->RegisterComponent();
	Drive->SetConstrainedComponents(TargetBody, NAME_None, SecondBody, NAME_None);
	if (!TestTrue(TEXT("The tracking drive is active before the grab"), Drive->ConstraintInstance.IsValidConstraintInstance()))
		return false;

	First->SetRequestedInteractionPoint(TScriptInterface<IInteractableSlavePoint>(Scene.Point));
	Scene.Item->Tick(3.f);
	Scene.Point->ReconcileAttachment();
	const FTransform HeldItem = Scene.Item->GetActorTransform();
	const FTransform InitialFirstHand = FirstBody->GetComponentTransform();
	int32 WeldCount = 0;
	Second->OnWeld = [&]()
	{
		++WeldCount;
		const FTransform MovedGrip = GripInHand * SecondBody->GetComponentTransform();
		TestTrue(TEXT("The physical hand is translated and rotated to the second grip before completion"),
			MovedGrip.GetLocation().Equals(SecondSocket->GetComponentLocation(), 0.001)
			&& MovedGrip.GetRotation().Equals(SecondPoint->GetPointTransform().GetRotation(), 0.001));
	};
	Second->SetRequestedInteractionPoint(TScriptInterface<IInteractableSlavePoint>(SecondPoint));
	TestEqual(TEXT("Second-hand welding completes immediately"), WeldCount, 1);
	TestTrue(TEXT("Both hand joints survive the snap"), First->IsWeldedTo(Scene.Point) && Second->IsWeldedTo(SecondPoint));
	TestTrue(TEXT("Second-hand snapping preserves the item transform and scale"), Scene.Item->GetActorTransform().Equals(HeldItem));
	TestTrue(TEXT("Second-hand snapping preserves the first hand"), FirstBody->GetComponentTransform().Equals(InitialFirstHand));
	TestTrue(TEXT("Second-hand snapping preserves the slot's local hand offset"), Second->GetRelativeTransform().Equals(SlotRelativeTransform));
	TestTrue(TEXT("The slot follows the snapped hand with its original grip offset"),
		Second->GetPointTransform().Equals(GripInHand * SecondBody->GetComponentTransform(), 0.001));
	TestTrue(TEXT("The snapped slot matches the secondary grip position and rotation"),
		Second->GetPointTransform().GetLocation().Equals(SecondSocket->GetComponentLocation(), 0.001)
		&& Second->GetPointTransform().GetRotation().Equals(SecondPoint->GetPointTransform().GetRotation(), 0.001));
	TestTrue(TEXT("Second-hand snapping preserves the tracking target"), TargetBody->GetComponentTransform().Equals(TrackingTarget));
	TestTrue(TEXT("Teleport updates the simulated hand body as well as the component"),
		SecondBody->GetBodyInstance()->GetUnrealWorldTransform().GetLocation().Equals(SecondBody->GetComponentLocation(), 0.001)
		&& SecondBody->GetBodyInstance()->GetUnrealWorldTransform().GetRotation().Equals(SecondBody->GetComponentQuat(), 0.001));
	const FTransform SnappedHand = SecondBody->GetComponentTransform();
	SecondPoint->Attach(Second, true);
	TestEqual(TEXT("Repeated instant secondary attach does not weld again"), WeldCount, 1);
	TestTrue(TEXT("Repeated instant secondary attach does not teleport again"), SecondBody->GetComponentTransform().Equals(SnappedHand));
	const double InitialDistance = FVector::Distance(SnappedHand.GetLocation(), TrackingTarget.GetLocation());
	const double InitialAngle = SnappedHand.GetRotation().AngularDistance(TrackingTarget.GetRotation());
	TestTrue(TEXT("The fixture displaces the hand from its tracked position and orientation"), InitialDistance > 10. && InitialAngle > 0.1);
	const FTransform InitialGripInHand = SecondPoint->GetPointTransform().GetRelativeTransform(SnappedHand);
	Scene.World->BeginPlay();
	{
		TGuardValue<uint64> FrameCounterGuard(GFrameCounter, GFrameCounter);
		// Allow the unchanged angular drive to respond to the held item's inertia.
		for (int32 Step = 0; Step < 600; ++Step)
		{
			Scene.World->Tick(LEVELTICK_All, 1.f / 60.f);
			++GFrameCounter;
		}
	}
	TestTrue(TEXT("The existing drive returns the hand toward its tracked position"),
		FVector::Distance(SecondBody->GetComponentLocation(), TrackingTarget.GetLocation()) < InitialDistance * 0.25);
	TestTrue(TEXT("The existing drive returns the hand toward its tracked orientation"),
		SecondBody->GetComponentQuat().AngularDistance(TrackingTarget.GetRotation()) < InitialAngle * 0.25);
	TestTrue(TEXT("The held item follows the returning hand"), FVector::Distance(Scene.Item->GetActorLocation(), HeldItem.GetLocation()) > 10.);
	const FTransform FinalGripInHand = SecondPoint->GetPointTransform().GetRelativeTransform(SecondBody->GetComponentTransform());
	TestTrue(TEXT("The second grip keeps its snapped position during physics"), FinalGripInHand.GetLocation().Equals(InitialGripInHand.GetLocation(), 1.));
	TestTrue(TEXT("The second grip keeps its snapped orientation during physics"), FinalGripInHand.GetRotation().Equals(InitialGripInHand.GetRotation(), 0.01));
	TestTrue(TEXT("Both joints remain valid after the physics return"), First->IsWeldedTo(Scene.Point) && Second->IsWeldedTo(SecondPoint));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FInteractionRequestValidationTest, "VRShooter.Interaction.NetworkState.RequestValidation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FInteractionRequestValidationTest::RunTest(const FString& Parameters)
{
	FAttachmentWorld Scene;
	Scene.Item->DispatchBeginPlay();
	Scene.Player->DispatchBeginPlay();
	Scene.Slot->SetPointType(InteractablePointType::Hand);
	Scene.Point->SetPointType(InteractablePointType::Hand);
	for (double Distance : {64., 10000.})
	{
		Scene.Slot->SetWorldLocation(FVector(Distance, 0., 0.));
		Scene.Slot->RequestInteraction(Scene.Point);
		TestTrue(TEXT("RPC admits a point regardless of server-side distance"), Scene.Slot->GetRequestedInteractionPoint() == Scene.Point);
		Scene.Slot->RequestInteraction(nullptr);
	}
	Scene.Point->SetInteractionRange(0.f);
	Scene.Slot->RequestInteraction(Scene.Point);
	TestTrue(TEXT("RPC does not use the local selection range"), Scene.Slot->GetRequestedInteractionPoint() == Scene.Point);
	Scene.Slot->RequestInteraction(nullptr);
	Scene.Point->SetInteractionRange(64.f);
	Scene.Slot->SetWorldLocation(FVector::ZeroVector);
	Scene.Point->SetPointType(InteractablePointType::Outer);
	Scene.Slot->RequestInteraction(Scene.Point);
	TestNull(TEXT("RPC rejects an incompatible point type"), Scene.Slot->GetRequestedInteractionPoint());
	Scene.Point->SetPointType(InteractablePointType::Hand);
	Scene.Point->UnregisterComponent();
	Scene.Slot->RequestInteraction(Scene.Point);
	TestNull(TEXT("RPC rejects an unregistered point"), Scene.Slot->GetRequestedInteractionPoint());
	Scene.Point->RegisterComponent();
	Scene.Slot->RequestInteraction(Scene.Point);
	TestTrue(TEXT("RPC admits a valid nearby point"), Scene.Slot->GetRequestedInteractionPoint() == Scene.Point);
	const uint32 Id = Scene.Point->GetAttachmentState().AttachmentId;
	Scene.Slot->RequestInteraction(nullptr);
	TestNull(TEXT("Immediate release uses the same request revision"), Scene.Point->GetMasterPoint());
	Scene.Slot->RequestInteraction(Scene.Point);
	Scene.Slot->ServerCancelAttachment(Scene.Point, Id);
	TestTrue(TEXT("An obsolete failure cannot cancel a new request"), Scene.Slot->GetRequestedInteractionPoint() == Scene.Point);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FInteractionSecondaryCancelTest, "VRShooter.Interaction.NetworkState.CancelSecondaryWeld",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FInteractionSecondaryCancelTest::RunTest(const FString& Parameters)
{
	FAttachmentWorld Scene;
	UStaticMeshComponent* FirstBody;
	UHandSlot* First = Scene.AddHand(FirstBody);
	UStaticMeshComponent* SecondBody;
	UAttachmentTestHand* Second = Scene.AddHand<UAttachmentTestHand>(SecondBody);
	UInteractionPoint* SecondPoint = Scene.AddPoint();
	Scene.Body->SetSimulatePhysics(true);
	First->SetRequestedInteractionPoint(TScriptInterface<IInteractableSlavePoint>(Scene.Point));
	Scene.Item->Tick(3.f);
	Scene.Point->ReconcileAttachment();
	Second->OnWeld = [Second]() { Second->RequestInteraction(nullptr); };
	Second->SetRequestedInteractionPoint(TScriptInterface<IInteractableSlavePoint>(SecondPoint));
	TestTrue(TEXT("Cancelling secondary weld preserves the primary constraint"), First->IsWeldedTo(Scene.Point));
	TestFalse(TEXT("Cancelled secondary constraint is removed"), Second->IsWeldedTo(SecondPoint));
	TestNull(TEXT("Cancelled secondary reservation is removed"), SecondPoint->GetMasterPoint());
	TestNull(TEXT("Cancelled secondary has no actual occupancy"), Second->GetAttachedInteractionPoint());
	TestFalse(TEXT("Cancelled secondary cleanup preserves held-item gravity"), Scene.Body->IsGravityEnabled());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FPointConnectionLifecycleTest, "VRShooter.Interaction.Attachment.PointConnectionLifecycle",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FPointConnectionLifecycleTest::RunTest(const FString& Parameters)
{
	FAttachmentWorld Scene;
	UStaticMeshComponent* FirstBody;
	UHandSlot* First = Scene.AddHand(FirstBody);
	UStaticMeshComponent* SecondBody;
	UHandSlot* Second = Scene.AddHand(SecondBody);
	UInteractionPoint* SecondPoint = Scene.AddPoint();
	Scene.Body->SetSimulatePhysics(true);

	Scene.Point->Attach(First);
	TestFalse(TEXT("Interpolation does not create a completed connection"), Scene.Point->GetConnectionState().bIsConnected);
	Scene.Item->Tick(3.f);
	TestTrue(TEXT("The point stores the completed local master"),
		Scene.Point->GetConnectionState().bIsConnected && Scene.Point->GetConnectionState().MasterPoint.Get() == First);
	TestNull(TEXT("Direct local attachment does not require a replicated reservation"), Scene.Point->GetMasterPoint());
	SecondPoint->Attach(Second, true);
	TestTrue(TEXT("Both points own independent connections"),
		SecondPoint->GetConnectionState().bIsConnected && SecondPoint->GetConnectionState().MasterPoint.Get() == Second);

	Scene.Point->DestroyComponent();
	TestFalse(TEXT("Destroying a point immediately releases its hand"), First->IsWeldedTo(Scene.Point));
	TestTrue(TEXT("The actor discovers the surviving connection"), Scene.Item->IsAttached());
	TestTrue(TEXT("Destroying one point preserves the other joint"), Second->IsWeldedTo(SecondPoint));
	TestFalse(TEXT("Gravity stays disabled with a surviving connection"), Scene.Body->IsGravityEnabled());

	Second->Unweld(SecondPoint);
	Scene.Item->Tick(0.f);
	TestFalse(TEXT("A broken joint clears the point's connection"), SecondPoint->GetConnectionState().bIsConnected);
	TestFalse(TEXT("A broken joint clears the point's master"), SecondPoint->GetConnectionState().MasterPoint.IsValid());
	TestFalse(TEXT("The actor observes release of the final connection"), Scene.Item->IsAttached());
	TestTrue(TEXT("Gravity returns after the final connection is released"), Scene.Body->IsGravityEnabled());

	SecondPoint->Attach(Second, true);
	Scene.Item->Detach(SecondPoint);
	TestFalse(TEXT("Actor-side detach clears point-owned state"), SecondPoint->GetConnectionState().bIsConnected);
	TestFalse(TEXT("Actor-side detach releases the joint"), Second->IsWeldedTo(SecondPoint));
	SecondPoint->Detach();
	Scene.Item->DetachAll();
	TestFalse(TEXT("Repeated detach leaves no connection"), Scene.Item->IsAttached());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FPalmAttachmentTest, "VRShooter.Palms.Attachment",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FPalmAttachmentTest::RunTest(const FString&)
{
	const auto* Defaults = LoadClass<AVRPlayer>(nullptr, TEXT("/Game/Player/BP_VRPlayer.BP_VRPlayer_C"))->GetDefaultObject<AVRPlayer>();
	auto* Body = Defaults->GetMesh()->GetSkeletalMeshAsset();
	for (bool Left : {true,false})
	{
		FAttachmentWorld Scene(true);
		auto* Template = Left ? Defaults->LeftPalmAnimator.Get() : Defaults->RightPalmAnimator.Get();
		auto* Animator = NewObject<UPalmAnimator>(Scene.Player);
		Animator->SetSlot(Scene.Slot);
		Animator->PreviewHand = Template->PreviewHand;
		Animator->FreeHand = Template->FreeHand;
		if (!TestNotNull(TEXT("Free hand preview"), Animator->PreviewHand.Get()))
			return false;
		PalmFixture::Populate(Animator->FreeHand, Animator->PreviewHand, Left, false);
		Scene.Slot->SetPointType(InteractablePointType::Hand);
		Scene.Slot->SetPointHand(Left ? InteractablePointHand::Left : InteractablePointHand::Right);
		Scene.Point->SetPointType(InteractablePointType::Hand);
		auto* Socket = NewObject<UInteractionPointSocket>(Scene.Item);
		Scene.Item->AddInstanceComponent(Socket);
		Socket->SetupAttachment(Scene.Point);
		Socket->SetHand(Scene.Slot->GetInteractablePointHand());
		Socket->SetSkeletalMeshAsset(Template->PreviewHand);
		Socket->RegisterComponent();
		Scene.Item->DispatchBeginPlay();
		Scene.Player->DispatchBeginPlay();
		auto Sample = [&](float Seconds) { return Animator->Sample(Body, Seconds).Pose.Local[8]; };
		const FQuat Free = Sample(0);
		float Progress = 0.f;
		TestNull(TEXT("Hover"), Scene.Point->GetPalmSocket(*Scene.Slot, Progress));
		Scene.Slot->SetPointHand(Left ? InteractablePointHand::Right : InteractablePointHand::Left);
		Scene.Slot->RequestInteraction(Scene.Point);
		TestTrue(TEXT("Wrong hand rejected"), !Scene.Slot->GetRequestedInteractionPoint() && Sample(1).Equals(Free));
		Scene.Slot->SetPointHand(Socket->GetHand());
		Scene.Slot->SetRequestedInteractionPoint(Scene.Point, true);
		TestTrue(TEXT("No grip data"), Sample(1).Equals(Free));
		Scene.Slot->SetRequestedInteractionPoint(nullptr);
		Socket->HandPose.BasePose = NewObject<UAnimSequence>();
		Scene.Slot->SetRequestedInteractionPoint(Scene.Point, true);
		TestTrue(TEXT("Invalid grip base"), Sample(1).Equals(Free));
		Scene.Slot->SetRequestedInteractionPoint(nullptr);
		PalmFixture::Populate(Socket->HandPose, Animator->PreviewHand, Left, true);
		Scene.Slot->SetRequestedInteractionPoint(Scene.Point);
		Scene.Slot->SetWorldLocation(FVector(12., -17., 30.));
		Scene.Item->Tick(Scene.Item->GetAttachmentTime() * .5f);
		TestTrue(TEXT("Selected moving socket and progress"), Scene.Point->GetPalmSocket(*Scene.Slot, Progress) == Socket && FMath::IsNearlyEqual(Progress, .5f));
		const FQuat Mid = Sample(.01f);
		Scene.Item->Tick(Scene.Item->GetAttachmentTime());
		const FQuat Held = Sample(0.f);
		TestTrue(TEXT("Remote base and continuous completion"), Free.AngularDistance(Held) > .05 && Mid.Equals(FQuat::Slerp(Free, Held, .5), .0001));
		Scene.Slot->WeldedPoint = nullptr;
		TestTrue(TEXT("Lost constraint starts at visible pose"), Sample(0).Equals(Held));
		TestTrue(TEXT("Lost constraint releases"), Sample(1).Equals(Free));
		Scene.Slot->SetRequestedInteractionPoint(nullptr);
		Scene.Slot->SetRequestedInteractionPoint(Scene.Point);
		Scene.Item->Tick(Scene.Item->GetAttachmentTime() * .5f);
		TestTrue(TEXT("Moving before unsuccessful weld"), Sample(0).Equals(Mid));
		Scene.Item->Tick(Scene.Item->GetAttachmentTime());
		Scene.Slot->WeldedPoint = nullptr;
		TestTrue(TEXT("No weld at handoff releases from last visible pose"), Sample(0).Equals(Mid) && Sample(1).Equals(Free));
		Scene.Slot->SetRequestedInteractionPoint(nullptr);
		Scene.Slot->SetRequestedInteractionPoint(Scene.Point);
		Scene.Item->Tick(Scene.Item->GetAttachmentTime() * .5f);
		TestTrue(TEXT("New attempt"), Sample(0).Equals(Mid));
		Scene.Slot->SetRequestedInteractionPoint(nullptr);
		TestTrue(TEXT("Early release starts at last value"), Sample(0).Equals(Mid));
		const FQuat Interrupted = Sample(GetDefault<UPalmSettings>()->ReleaseSeconds * .5f);
		TestTrue(TEXT("Half release"), Interrupted.Equals(FQuat::Slerp(Mid, Free, .5)));
		Scene.Slot->SetRequestedInteractionPoint(Scene.Point, true);
		TestTrue(TEXT("Instant regrab preserves release pose"), Sample(0).Equals(Interrupted));
		TestTrue(TEXT("Instant grip duration"), Sample(GetDefault<UPalmSettings>()->InstantGripSeconds * .5f).Equals(FQuat::Slerp(Interrupted, Held, .5)));
		TestTrue(TEXT("Held again"), Sample(1).Equals(Held));
		Socket->DestroyComponent();
		TestTrue(TEXT("Destroyed socket releases from held value"), Sample(0).Equals(Held) && Sample(1).Equals(Free));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAttachmentSocketTest, "VRShooter.Interaction.Attachment.SocketAlignment",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAttachmentSocketTest::RunTest(const FString& Parameters)
{
	for (bool bInstant : {false, true})
	{
		FAttachmentWorld Scene;
		Scene.Point->SetPointType(InteractablePointType::Hand);
		Scene.Slot->SetPointType(InteractablePointType::Hand);
		Scene.Point->SetRelativeLocationAndRotation(FVector(20., -10., 15.), FRotator(10., 25., -15.));
		auto AddSocket = [&](InteractablePointHand Hand, const FTransform& Transform)
		{
			UInteractionPointSocket* Socket = NewObject<UInteractionPointSocket>(Scene.Item);
			Scene.Item->AddInstanceComponent(Socket);
			Socket->SetupAttachment(Scene.Point);
			Socket->SetHand(Hand);
			Socket->SetRelativeTransform(Transform);
			Socket->RegisterComponent();
			return Socket;
		};
		AddSocket(InteractablePointHand::None, FTransform(FVector(100., 0., 0.)));
		UInteractionPointSocket* Left = AddSocket(InteractablePointHand::Left,
			FTransform(FRotator(20., -40., 15.), FVector(-12., 8., 25.)));
		UInteractionPointSocket* Right = AddSocket(InteractablePointHand::Right,
			FTransform(FRotator(-15., 70., -20.), FVector(35., -5., -10.)));
		for (UInteractionPointSocket* Expected : {Left, Right})
		{
			Scene.Point->Detach();
			const FVector AuthoredScale(0.8, 1.2, 0.6);
			Scene.Item->SetActorTransform(FTransform(FRotator(10., 30., -20.), FVector(100., 40., -50.), AuthoredScale));
			Scene.Slot->SetPointHand(Expected->GetHand());
			Scene.Slot->ScaleRatio = 1.5f;
			Scene.Slot->SetWorldLocationAndRotation(FVector(-80., 150., 60.), FRotator(25., -60., 10.));
			const FTransform Start = Expected->GetComponentTransform();
			Scene.Point->Attach(Scene.Slot, bInstant);
			if (!bInstant)
			{
				Scene.Item->Tick(Scene.Item->GetAttachmentTime() / 3.f);
				TestTrue(TEXT("Interpolation moves the selected socket toward the slot"), Expected->GetComponentLocation().Equals(
					FMath::Lerp(Start.GetLocation(), Scene.Slot->GetPointLocation(), 1. / 3.), 0.001));
				Scene.Slot->SetWorldLocationAndRotation(FVector(50., -110., 90.), FRotator(-10., 80., 15.));
				Scene.Item->Tick(Scene.Item->GetAttachmentTime() * (2.f / 3.f));
			}
			TestTrue(TEXT("The selected socket aligns with slot position and rotation"),
				Expected->GetComponentLocation().Equals(Scene.Slot->GetPointLocation(), 0.001)
				&& Expected->GetComponentQuat().Equals(Scene.Slot->GetPointTransform().GetRotation(), 0.001));
			TestTrue(TEXT("The point exposes the final socket frame to Weld"), Scene.Point->GetPointTransform().Equals(Expected->GetComponentTransform()));
			TestTrue(TEXT("Socket alignment preserves the point as binding identity"), Scene.Slot->IsWeldedTo(Scene.Point));
			TestTrue(TEXT("Socket alignment multiplies authored scale by the player ratio"),
				Scene.Item->GetActorScale3D().Equals(AuthoredScale * 1.5, 0.001));
			Scene.Point->Detach();
			TestTrue(TEXT("Socket release restores authored nonuniform scale"), Scene.Item->GetActorScale3D().Equals(AuthoredScale, 0.001));
		}
		Scene.Point->Detach();
		Scene.Slot->SetPointType(InteractablePointType::Outer);
		Scene.Point->Attach(Scene.Slot, bInstant);
		TestFalse(TEXT("Mismatched point types never start attachment"), Scene.Item->IsAttaching() || Scene.Item->IsAttached());
		Scene.Point->SetPointType(InteractablePointType::Outer);
		Scene.Point->Attach(Scene.Slot, true);
		TestTrue(TEXT("Non-hand slots use a child socket without a hand restriction"), Scene.Item->IsAttached());
		Scene.Point->Detach();
		Scene.Point->SetPointType(InteractablePointType::Hand);
		Scene.Slot->SetPointType(InteractablePointType::Hand);
		Right->DestroyComponent();
		Scene.Slot->SetPointHand(InteractablePointHand::Right);
		Scene.Point->Attach(Scene.Slot, bInstant);
		TestFalse(TEXT("Missing matching socket rejects attachment including None fallback"), Scene.Item->IsAttaching() || Scene.Item->IsAttached());
	}
	return true;
}

#endif
