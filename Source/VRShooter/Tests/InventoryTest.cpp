#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "Animation/AnimSequence.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Components/CapsuleComponent.h"
#include "InteractiveSystem/Physics/ChaosCollisionIgnoreSubsystem.h"
#include "Tests/InventoryTestTypes.h"
#include "UObject/UnrealType.h"
#include "InteractiveSystem/UI/InventoryInteractionUIComponent.h"
#include "Camera/CameraComponent.h"

namespace
{
struct FInventoryWorld
{
	UWorld* World;
	AInventoryTestPawn* Player;
	AInventoryTestItem* Item;
	FInventoryWorld()
	{
		const FName Name = MakeUniqueObjectName(GetTransientPackage(), UWorld::StaticClass());
		const auto Settings = UWorld::InitializationValues().CreatePhysicsScene(true).ShouldSimulatePhysics(true)
			.EnableTraceCollision(true).CreateNavigation(false).CreateAISystem(false);
		World = UWorld::CreateWorld(EWorldType::Game, false, Name, nullptr, true, ERHIFeatureLevel::Num, &Settings);
		GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
		World->InitializeActorsForPlay(FURL());
		Player = World->SpawnActor<AInventoryTestPawn>();
		APlayerController* Controller = World->SpawnActor<APlayerController>();
		Controller->SetAsLocalPlayerController();
		Controller->Possess(Player);
		Item = World->SpawnActor<AInventoryTestItem>();
		FindFProperty<FBoolProperty>(UInteractionPoint::StaticClass(), TEXT("bIsMainPoint"))->SetPropertyValue_InContainer(Item->Grip, true);
		Player->DispatchBeginPlay();
		Item->DispatchBeginPlay();
	}
	~FInventoryWorld()
	{
		World->DestroyWorld(false);
		GEngine->DestroyWorldContext(World);
	}
	void Grab()
	{
		Player->Hand->RequestInteraction(Item->Grip);
		Item->Tick(3.f);
		Item->Grip->ReconcileAttachment();
	}
	void ReleaseTo(UInventorySlot* Target)
	{
		Player->Hand->ServerReleaseToInventory(Target, Item->Grip, Item->Grip->GetAttachmentState().AttachmentId,
			Player->Hand->GetRequestRevision(), Target->GetRequestRevision());
	}
	void FinishStore()
	{
		Item->Tick(3.f);
		Item->Outer->ReconcileAttachment();
	}
};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FInventoryReachTest, "VRShooter.Interaction.Inventory.ReachSocket",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FInventoryReachTest::RunTest(const FString& Parameters)
{
	FInventoryWorld Scene;
	UInventorySlot* Slot = Scene.Player->Inventory;
	USkeletalMeshComponent* Mesh = Scene.Player->Mesh;
	const FName Reach(TEXT("SlotSpineLeft"));
	TestTrue(TEXT("An unconfigured slot uses its component"), Slot->GetPointLocation().Equals(Slot->GetComponentLocation()));
	Slot->InteractionSocketName = TEXT("MissingInventorySocket");
	TestTrue(TEXT("A missing socket uses the slot"), Slot->GetPointLocation().Equals(Slot->GetComponentLocation()));
	Slot->InteractionSocketName = Reach;
	{
		TGuardValue<TObjectPtr<USkeletalMeshComponent>> NoBody(Scene.Player->Mesh, nullptr);
		TestTrue(TEXT("An unavailable body uses the slot"), Slot->GetPointLocation().Equals(Slot->GetComponentLocation()));
	}

	Mesh->SetWorldTransform(FTransform(FRotator(10., 35., -15.), FVector(80., -20., 50.), FVector(1.5)));
	FVector Previous = FVector::ZeroVector;
	for (const TCHAR* PoseName : {TEXT("AS_Neutral_Pose"), TEXT("AS_CrouchLF_Pose")})
	{
		const FString Path = FString::Printf(TEXT("/Game/PlayerAnimation/LocomotionReworked/Poses/%s.%s"), PoseName, PoseName);
		UAnimSequence* Pose = LoadObject<UAnimSequence>(nullptr, *Path);
		if (!TestNotNull(TEXT("Inventory pose loads"), Pose))
			return false;
		Mesh->PlayAnimation(Pose, false);
		Mesh->TickAnimation(0.f, false);
		Mesh->RefreshBoneTransforms();
		const FVector Expected = Mesh->GetSocketLocation(Reach);
		TestTrue(TEXT("Reach follows the current pose in world space"), Slot->GetPointLocation().Equals(Expected, 0.001));
		TestFalse(TEXT("Reach is separate from storage"), Expected.Equals(Slot->GetComponentLocation(), 1.));
		if (Previous != FVector::ZeroVector)
			TestFalse(TEXT("Crouching moves the reach socket"), Expected.Equals(Previous, 1.));
		Previous = Expected;
	}

	Slot->RequestInteraction(Scene.Item->Outer);
	Scene.FinishStore();
	TestTrue(TEXT("Item is attached to storage"), Slot->IsWeldedTo(Scene.Item->Outer));
	const FTransform Stored = Scene.Item->GetActorTransform();
	Slot->InteractionSocketName = TEXT("SlotSpineRight");
	TestFalse(TEXT("Changing the socket moves reach"), Slot->GetPointLocation().Equals(Previous, 1.));
	TestTrue(TEXT("Changing reach leaves the stored item in place"), Scene.Item->GetActorTransform().Equals(Stored, 0.001));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FInventoryReachSelectionTest, "VRShooter.Interaction.Inventory.ReachSelection",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FInventoryReachSelectionTest::RunTest(const FString& Parameters)
{
	FInventoryWorld Scene;
	Scene.Grab();
	UInventorySlot* Slot = Scene.Player->Inventory;
	Slot->InteractionSocketName = TEXT("SlotSpineLeft");
	Slot->SetInteractionRange(16.f);
	const FVector Centre = Scene.Player->Mesh->GetSocketLocation(Slot->InteractionSocketName);
	const FVector Storage = Slot->GetComponentLocation();
	TestTrue(TEXT("Storage lies beyond the discovery cutoff"), FVector::Dist(Centre, Storage) > 20.);
	Scene.Player->Manager->SetInteractionDetectionCullingDistance(20.f);
	auto SelectAt = [&](const FVector& Position)
	{
		Scene.Player->Hand->SetWorldLocation(Position);
		Scene.Player->Manager->RefreshNearbyInteractionPoints();
		Scene.Player->Hand->TickComponent(0.f, LEVELTICK_All, nullptr);
		return Scene.Player->Hand->GetCachedInteractionResult().Point.GetObject();
	};
	TestTrue(TEXT("Discovery finds the slot at its reach socket"), SelectAt(Centre) == Slot);
	TestNull(TEXT("Storage alone does not select the slot"), SelectAt(Storage));
	TestTrue(TEXT("Just inside the radius"), SelectAt(Centre + FVector(0., 0., 15.99)) == Slot);
	TestNull(TEXT("Exactly on the boundary"), SelectAt(Centre + FVector(0., 0., 16.)));
	TestNull(TEXT("Just outside the radius"), SelectAt(Centre + FVector(0., 0., 16.01)));
	Slot->SetInteractionRange(0.f);
	TestNull(TEXT("Zero disables reach"), SelectAt(Centre));
	Slot->SetInteractionRange(16.f);

	UInventorySlot* Other = NewObject<UInventorySlot>(Scene.Player);
	Scene.Player->AddInstanceComponent(Other);
	Other->SetSocketName(Slot->InteractionSocketName);
	Other->InteractionSocketName = TEXT("SlotSpineRight");
	Other->SetInteractionRange(16.f);
	Other->RegisterComponent();
	const FVector Second = Scene.Player->Mesh->GetSocketLocation(Other->InteractionSocketName);
	TestTrue(TEXT("The other slot stores at the first reach centre"), Other->GetComponentLocation().Equals(Centre, 0.001));
	TestTrue(TEXT("Both slots qualify despite reversed storage distances"),
		SelectAt(Centre) == Slot && Scene.Player->Hand->CanUseInventorySlot(Other));
	TestTrue(TEXT("The other centre wins on its side"), SelectAt(Second) == Other);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FInventoryCalloutTest, "VRShooter.Interaction.UI.InventorySlots",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FInventoryCalloutTest::RunTest(const FString& Parameters)
{
	FInventoryWorld Scene;
	Scene.Player->Inventory->InteractionSocketName = TEXT("SlotSpineLeft");
	Scene.Player->Inventory->SetInteractionRange(16.f);
	const FVector Reach = Scene.Player->Mesh->GetSocketLocation(TEXT("SlotSpineLeft"));
	Scene.Player->Hand->Activate();
	UCameraComponent* Camera = NewObject<UCameraComponent>(Scene.Player);
	Scene.Player->AddInstanceComponent(Camera);
	Camera->SetupAttachment(Scene.Player->GetRootComponent());
	Camera->RegisterComponent();
	Camera->SetWorldLocation(Reach - FVector(200., 0., 0.));
	UHandSlot* OtherHand = NewObject<UHandSlot>(Scene.Player);
	Scene.Player->AddInstanceComponent(OtherHand);
	OtherHand->SetupAttachment(Scene.Player->GetRootComponent());
	OtherHand->SetPointType(InteractablePointType::Hand);
	OtherHand->SetPointHand(InteractablePointHand::Right);
	OtherHand->SetPhysicalHand(Scene.Player->HandBody);
	OtherHand->RegisterComponent();
	OtherHand->Activate();
	OtherHand->SetWorldLocation(FVector(10000., 0., 0.));
	TArray<UInventorySlot*> Slots = {Scene.Player->Inventory};
	TArray<UInventoryInteractionUIComponent*> Callouts;
	for (int32 Index = 0; Index < 4; ++Index)
	{
		if (Index > 0)
		{
			UInventorySlot* Slot = NewObject<UInventorySlot>(Scene.Player);
			Scene.Player->AddInstanceComponent(Slot);
			Slot->SetupAttachment(Scene.Player->GetRootComponent());
			Slot->RegisterComponent();
			Slot->SetWorldLocation(Reach + FVector(3., 4., 5.) * Index);
			Slots.Add(Slot);
		}
		UInventoryInteractionUIComponent* UI = NewObject<UInventoryInteractionUIComponent>(Scene.Player);
		Scene.Player->AddInstanceComponent(UI);
		UI->RegisterComponent();
		UI->SlotAnchor = static_cast<EInventoryUIAnchor>(Index);
		UI->InitializeSlot(Slots[Index], Camera);
		Callouts.Add(UI);
	}
	auto Tick = [&]()
	{
		for (UInventoryInteractionUIComponent* UI : Callouts)
			UI->TickComponent(0.01f, LEVELTICK_All, nullptr);
	};
	auto CheckConnector = [&]()
	{
		const FString Prefix = Callouts[0]->GetName() + TEXT("_Connector");
		for (const UStaticMeshComponent* Line : TInlineComponentArray<UStaticMeshComponent*>(Scene.Player))
			if (Line->GetName().StartsWith(Prefix) && Line->IsVisible() && Line->GetStaticMesh())
			{
				const double HalfLength = Line->GetStaticMesh()->GetBounds().BoxExtent.Z * Line->GetComponentScale().Z;
				TestTrue(TEXT("Connector starts at the interaction socket"),
					(Line->GetComponentLocation() - Line->GetUpVector() * HalfLength).Equals(Reach, 0.001));
				return;
			}
		AddError(TEXT("Missing inventory connector"));
	};
	Scene.Player->Hand->SetWorldLocation(Reach);
	Tick();
	for (UInventoryInteractionUIComponent* UI : Callouts)
		TestFalse(TEXT("Empty hand cannot activate an empty inventory slot"), UI->IsCalloutVisible());
	Scene.Player->Hand->RequestInteraction(Scene.Item->Grip);
	Tick();
	for (UInventoryInteractionUIComponent* UI : Callouts)
		TestFalse(TEXT("Pending hand attachment cannot activate a deposit leash"), UI->IsCalloutVisible());
	Scene.Item->Tick(3.f);
	Scene.Item->Grip->ReconcileAttachment();
	const uint32 Revision = Scene.Player->Hand->GetRequestRevision();
	Tick();
	for (int32 Index = 0; Index < 4; ++Index)
	{
		TestTrue(TEXT("Every compatible nearby slot has its own active deposit leash"), Callouts[Index]->IsCalloutVisible());
		TestEqual(TEXT("Each slot keeps its assigned quadrant"), Callouts[Index]->GetSelectedAnchorIndex(), Index);
	}
	TestEqual(TEXT("UI eligibility checks do not issue gameplay requests"), Scene.Player->Hand->GetRequestRevision(), Revision);
	CheckConnector();
	Scene.Player->Hand->SetWorldLocation(Slots[0]->GetComponentLocation());
	Tick();
	TestFalse(TEXT("Storage alone cannot activate the deposit leash"), Callouts[0]->IsCalloutVisible());
	Scene.Player->Hand->SetWorldLocation(Reach);
	UInteractionPoint* SecondGrip = NewObject<UInteractionPoint>(Scene.Item);
	Scene.Item->AddInstanceComponent(SecondGrip);
	SecondGrip->SetupAttachment(Scene.Item->GetRootComponent());
	SecondGrip->SetPointType(InteractablePointType::Hand);
	SecondGrip->RegisterComponent();
	OtherHand->SetRequestedInteractionPoint(TScriptInterface<IInteractableSlavePoint>(SecondGrip), true);
	TestTrue(TEXT("The fixture establishes a second confirmed hand grip"), OtherHand->IsWeldedTo(SecondGrip));
	Tick();
	for (UInventoryInteractionUIComponent* UI : Callouts)
		TestFalse(TEXT("An item still held by both hands cannot be stored"), UI->IsCalloutVisible());
	OtherHand->ForceRelease();
	Slots[1]->SetInteractionRange(0.f);
	Tick();
	TestFalse(TEXT("Disabled range hides just that slot"), Callouts[1]->IsCalloutVisible());
	Slots[1]->SetInteractionRange(64.f);
	Scene.Item->Outer->SetPointType(InteractablePointType::Hand);
	Tick();
	for (UInventoryInteractionUIComponent* UI : Callouts)
		TestFalse(TEXT("Incompatible held item has no deposit leash"), UI->IsCalloutVisible());
	Scene.Item->Outer->SetPointType(InteractablePointType::Outer);
	Scene.Item->InteractionDisplayName = FText::FromString(TEXT("Stored test item"));
	Scene.Player->Hand->ForceRelease();
	// A normal hand deposit completes instantly. Request a timed attachment to exercise pending UI.
	Scene.Player->Inventory->SetRequestedInteractionPoint(TScriptInterface<IInteractableSlavePoint>(Scene.Item->Outer));
	Tick();
	TestFalse(TEXT("A pending store cannot be extracted"), Callouts[0]->IsCalloutVisible());
	Scene.FinishStore();
	Tick();
	TestTrue(TEXT("Free hand activates the occupied slot for extraction"), Callouts[0]->IsCalloutVisible());
	CheckConnector();
	TestTrue(TEXT("Occupied slot uses its stored MainPoint's item name"), Callouts[0]->ResolveTargetText(Slots[0]).EqualTo(Scene.Item->InteractionDisplayName));
	for (int32 Index = 1; Index < 4; ++Index)
		TestFalse(TEXT("Other empty slots remain hidden"), Callouts[Index]->IsCalloutVisible());
	OtherHand->SetWorldLocation(Slots[0]->GetPointLocation());
	Tick();
	int32 VisibleSlots = 0;
	for (UInventoryInteractionUIComponent* UI : Callouts)
		VisibleSlots += UI->IsCalloutVisible() ? 1 : 0;
	TestEqual(TEXT("Two eligible hands still show just one leash for the occupied slot"), VisibleSlots, 1);
	OtherHand->SetWorldLocation(FVector(10000., 0., 0.));
	Scene.Player->Hand->SetWorldLocation(Slots[0]->GetComponentLocation());
	Tick();
	TestFalse(TEXT("Storage alone cannot activate the extraction leash"), Callouts[0]->IsCalloutVisible());
	OtherHand->SetWorldLocation(Slots[0]->GetPointLocation());
	Tick();
	TestTrue(TEXT("The other hand can activate the same slot"), Callouts[0]->IsCalloutVisible());
	TestEqual(TEXT("Changing hands cannot move a slot to another quadrant"), Callouts[0]->GetSelectedAnchorIndex(), 0);
	OtherHand->Deactivate();
	Tick();
	TestFalse(TEXT("Inactive hands cannot activate the slot"), Callouts[0]->IsCalloutVisible());
	OtherHand->Activate();
	CastChecked<APlayerController>(Scene.Player->GetController())->UnPossess();
	Tick();
	TestFalse(TEXT("Remote or unpossessed pawn representations do not render inventory leashes"), Callouts[0]->IsCalloutVisible());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FInventoryAttachmentTest, "VRShooter.Interaction.Inventory.Attachment",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FInventoryAttachmentTest::RunTest(const FString& Parameters)
{
	for (bool bInstant : {false, true})
	{
		FInventoryWorld Scene;
		Scene.Player->ScaleRatio = 1.5f;
		Scene.Player->Mesh->SetWorldScale3D(FVector(1.5));
		Scene.Player->Mesh->SetWorldLocationAndRotation(FVector(80., -20., 50.), FRotator(10., 35., -15.));
		TestTrue(TEXT("The inventory frame follows a valid skeletal socket"),
			Scene.Player->Inventory->GetPointTransform().Equals(Scene.Player->Mesh->GetSocketTransform(TEXT("pelvis")), 0.001));
		Scene.Item->Outer->Attach(Scene.Player->Inventory, bInstant);
		if (!bInstant)
			Scene.Item->Tick(3.f);
		TestTrue(TEXT("A real engine Attachment connects the root to the mesh socket"),
			Scene.Item->GetRootComponent()->GetAttachParent() == Scene.Player->Mesh
			&& Scene.Item->GetRootComponent()->GetAttachSocketName() == TEXT("pelvis"));
		TestTrue(TEXT("Outer position matches the slot"), Scene.Item->Outer->GetPointLocation().Equals(Scene.Player->Inventory->GetPointLocation(), 0.001));
		TestTrue(TEXT("Outer rotation matches the slot"), Scene.Item->Outer->GetPointTransform().GetRotation().Equals(Scene.Player->Inventory->GetPointTransform().GetRotation(), 0.001));
		TestTrue(TEXT("Player scale is applied"), Scene.Item->GetActorScale3D().Equals(FVector(1.5), 0.001));
		TestFalse(TEXT("Stored root never simulates"), CastChecked<UPrimitiveComponent>(Scene.Item->GetRootComponent())->IsSimulatingPhysics());
		TestTrue(TEXT("Inventory validates its engine attachment"), Scene.Player->Inventory->IsWeldedTo(Scene.Item->Outer));
		Scene.Player->Mesh->AddWorldOffset(FVector(150., 20., -40.));
		TestTrue(TEXT("Attachment follows the moving player without manual item ticks"),
			Scene.Item->Outer->GetPointLocation().Equals(Scene.Player->Inventory->GetPointLocation(), 0.001));
		Scene.Item->Outer->Detach();
		TestNull(TEXT("Release detaches the root"), Scene.Item->GetRootComponent()->GetAttachParent());
		TestTrue(TEXT("Release restores physics"), CastChecked<UPrimitiveComponent>(Scene.Item->GetRootComponent())->IsSimulatingPhysics());
		TestTrue(TEXT("Release restores gravity"), CastChecked<UPrimitiveComponent>(Scene.Item->GetRootComponent())->IsGravityEnabled());
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FInventoryTransferTest, "VRShooter.Interaction.Inventory.Transfer",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FInventoryTransferTest::RunTest(const FString& Parameters)
{
	FInventoryWorld Scene;
	UCapsuleComponent* Capsule = NewObject<UCapsuleComponent>(Scene.Player);
	Scene.Player->AddInstanceComponent(Capsule);
	Capsule->SetCollisionProfileName(TEXT("Pawn"));
	Capsule->RegisterComponent();
	UPrimitiveComponent* Body = CastChecked<UPrimitiveComponent>(Scene.Item->GetRootComponent());
	const auto* Registry = Scene.World->GetSubsystem<UChaosCollisionIgnoreSubsystem>();
	const auto OriginalCollision = Body->GetCollisionEnabled();
	Scene.Grab();
	TestTrue(TEXT("The source is a real hand constraint"), Scene.Player->Hand->IsWeldedTo(Scene.Item->Grip));
	Scene.Player->Hand->SetWorldLocation(Scene.Player->Inventory->GetPointLocation());
	Scene.Player->Manager->RefreshNearbyInteractionPoints();
	TestTrue(TEXT("The target remains usable at release"), Scene.Player->Hand->CanUseInteractionPoint(Scene.Player->Inventory));
	TestTrue(TEXT("Selection finds own inventory"), Scene.Player->Hand->FindPointForInteraction().Point.GetObject() == Scene.Player->Inventory);
	TestTrue(TEXT("Source weld is confirmed before release"), Scene.Item->Grip->GetAttachmentState().IsWeld);
	Scene.Player->Hand->TickComponent(0.f, LEVELTICK_All, nullptr);
	Scene.Player->Hand->Release();
	TestNull(TEXT("Release clears the source request"), Scene.Player->Hand->GetRequestedInteractionPoint());
	TestTrue(TEXT("Release selects the Outer point of the held item"), Scene.Player->Inventory->GetRequestedInteractionPoint() == Scene.Item->Outer);
	TestTrue(TEXT("Release requests instant Outer attachment"), Scene.Item->Outer->GetAttachmentState().bIsInstant);
	TestTrue(TEXT("Store completes a real engine attachment before the next tick"),
		Scene.Player->Inventory->IsWeldedTo(Scene.Item->Outer) && !Scene.Item->IsAttaching());
	TestEqual(TEXT("Stored item owns a capsule exclusion"), Registry->GetRequestCount(Capsule, Body), 1);
	TestTrue(TEXT("Stored item and capsule ignore reciprocal sweeps"),
		Capsule->GetMoveIgnoreComponents().Contains(Body) && Body->GetMoveIgnoreComponents().Contains(Capsule));
	TestEqual(TEXT("Storage still suspends item collision"), Body->GetCollisionEnabled(), ECollisionEnabled::NoCollision);
	Capsule->SetWorldLocation(Body->GetComponentLocation());
	FHitResult SweepHit;
	Capsule->AddWorldOffset(FVector(10., 0., 0.), true, &SweepHit);
	TestFalse(TEXT("Capsule movement through the stored item is clear"), SweepHit.bBlockingHit);
	const uint32 StoredOwnership = Scene.Item->Outer->GetAttachmentState().OwnershipId;
	Scene.Player->Hand->TickComponent(0.f, LEVELTICK_All, nullptr);
	Scene.Player->Hand->Grab();
	TestTrue(TEXT("Extraction completes instantly"), Scene.Player->Hand->IsWeldedTo(Scene.Item->Grip) && !Scene.Item->IsAttaching());
	TestNull(TEXT("Extraction clears inventory occupancy"), Scene.Player->Inventory->GetRequestedInteractionPoint());
	TestNull(TEXT("Extraction clears the engine attachment before moving to hand"), Scene.Item->GetRootComponent()->GetAttachParent());
	TestTrue(TEXT("Extraction uses a new generation"), Scene.Item->Grip->GetAttachmentState().OwnershipId > StoredOwnership);
	Scene.Item->Tick(3.f);
	Scene.Item->Grip->ReconcileAttachment();
	TestTrue(TEXT("Extraction returns to the hand constraint"), Scene.Player->Hand->IsWeldedTo(Scene.Item->Grip));
	TestTrue(TEXT("Extracted item simulates again"), CastChecked<UPrimitiveComponent>(Scene.Item->GetRootComponent())->IsSimulatingPhysics());
	TestEqual(TEXT("Extraction retains the capsule exclusion"), Registry->GetRequestCount(Capsule, Body), 1);
	Scene.Player->Hand->ForceRelease();
	Capsule->SetWorldLocation(Body->GetComponentLocation());
	Scene.Item->Tick(0.f);
	TestEqual(TEXT("An intersecting drop retains the capsule exclusion"), Registry->GetRequestCount(Capsule, Body), 1);
	TestEqual(TEXT("A drop restores normal collision"), Body->GetCollisionEnabled(), OriginalCollision);
	Capsule->AddWorldOffset(FVector(1000., 0., 0.));
	Scene.Item->Tick(0.f);
	TestEqual(TEXT("Separation releases the capsule exclusion"), Registry->GetRequestCount(Capsule, Body), 0);
	TestFalse(TEXT("Separation restores reciprocal sweeps"),
		Capsule->GetMoveIgnoreComponents().Contains(Body) || Body->GetMoveIgnoreComponents().Contains(Capsule));
	Scene.Grab();
	Scene.Player->Hand->Release();
	Scene.FinishStore();
	Scene.Player->Inventory->DestroyComponent();
	TestNull(TEXT("Destroying inventory detaches the item"), Scene.Item->GetRootComponent()->GetAttachParent());
	TestFalse(TEXT("Destroying inventory frees the item"), Scene.Item->IsAttached() || Scene.Item->IsAttaching());
	Scene.Item->Destroy();
	TestEqual(TEXT("Destroying the item removes its capsule exclusion"), Registry->GetRequestCount(Capsule, Body), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FInventorySelectionTest, "VRShooter.Interaction.Inventory.StoredSelection",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FInventorySelectionTest::RunTest(const FString& Parameters)
{
	FInventoryWorld Scene;
	Scene.Player->Inventory->RequestInteraction(Scene.Item->Outer);
	Scene.FinishStore();
	AInventoryTestPawn* Other = Scene.World->SpawnActor<AInventoryTestPawn>();
	Other->DispatchBeginPlay();
	for (AInventoryTestPawn* Player : {Scene.Player, Other})
	{
		TestFalse(TEXT("Stored item points cannot be reserved by any player"), Player->Hand->CanReserveInteractionPoint(Scene.Item->Grip));
		Player->Hand->RequestInteraction(Scene.Item->Grip);
		TestNull(TEXT("Direct server requests cannot extract stored points"), Player->Hand->GetRequestedInteractionPoint());
	}
	Scene.Item->Grip->InteractionDisplayName = FText::FromString(TEXT("Main grip"));
	TestTrue(TEXT("The slot uses MainPoint display data"), Scene.Player->Inventory->GetInteractionDisplayName().EqualTo(Scene.Item->Grip->InteractionDisplayName));
	Scene.Player->Hand->SetWorldLocation(Scene.Player->Inventory->GetPointLocation());
	TestTrue(TEXT("Only the owner can select the occupied slot"), Scene.Player->Hand->CanUseInteractionPoint(Scene.Player->Inventory));
	Other->Hand->SetWorldLocation(Scene.Player->Inventory->GetPointLocation());
	TestFalse(TEXT("Another player cannot select the occupied slot"), Other->Hand->CanUseInteractionPoint(Scene.Player->Inventory));
	Scene.Player->Hand->SetWorldLocation(Scene.Player->Inventory->GetPointLocation());
	Scene.Player->Manager->RefreshNearbyInteractionPoints();
	Scene.Player->Hand->TickComponent(0.f, LEVELTICK_All, nullptr);
	TestTrue(TEXT("Selection is anchored on the slot"), Scene.Player->Hand->GetCachedInteractionResult().Point.GetObject() == Scene.Player->Inventory);
	const uint32 SourceId = Scene.Item->Outer->GetAttachmentState().AttachmentId;
	Scene.Player->Hand->ServerGrabFromInventory(Scene.Player->Inventory, Scene.Item->Grip, Scene.Player->Hand->GetRequestRevision(),
		Scene.Player->Inventory->GetRequestRevision(), SourceId - 1);
	TestTrue(TEXT("A stale extraction leaves inventory intact"), Scene.Player->Inventory->IsWeldedTo(Scene.Item->Outer));
	FindFProperty<FBoolProperty>(UInteractionPoint::StaticClass(), TEXT("bIsMainPoint"))->SetPropertyValue_InContainer(Scene.Item->Grip, false);
	Scene.Player->Hand->Grab();
	TestTrue(TEXT("Cached extraction rejects a missing MainPoint"), Scene.Player->Inventory->IsWeldedTo(Scene.Item->Outer));
	FindFProperty<FBoolProperty>(UInteractionPoint::StaticClass(), TEXT("bIsMainPoint"))->SetPropertyValue_InContainer(Scene.Item->Grip, true);
	Scene.Player->Hand->Grab();
	TestTrue(TEXT("Grab instantly creates the MainPoint hand constraint"), Scene.Player->Hand->IsWeldedTo(Scene.Item->Grip));
	TestFalse(TEXT("Extraction has no interpolation session"), Scene.Item->IsAttaching());
	TestNull(TEXT("Extraction frees inventory"), Scene.Player->Inventory->GetRequestedInteractionPoint());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FInventoryTransferValidationTest, "VRShooter.Interaction.Inventory.Validation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FInventoryTransferValidationTest::RunTest(const FString& Parameters)
{
	FInventoryWorld Scene;
	Scene.Grab();
	Scene.Player->Hand->ServerReleaseToInventory(Scene.Player->Inventory, Scene.Item->Grip,
		Scene.Item->Grip->GetAttachmentState().AttachmentId - 1, Scene.Player->Hand->GetRequestRevision(), 0);
	TestTrue(TEXT("An obsolete source ID cannot release a new hold"), Scene.Player->Hand->IsWeldedTo(Scene.Item->Grip));
	AInventoryTestPawn* Other = Scene.World->SpawnActor<AInventoryTestPawn>();
	Other->DispatchBeginPlay();
	Scene.ReleaseTo(Other->Inventory);
	TestNull(TEXT("Another player's inventory cannot receive the item"), Other->Inventory->GetRequestedInteractionPoint());
	TestNull(TEXT("Rejected storage still releases the hand"), Scene.Player->Hand->GetRequestedInteractionPoint());
	Scene.Grab();
	Scene.Item->Outer->SetPointType(InteractablePointType::Inner);
	Scene.ReleaseTo(Scene.Player->Inventory);
	TestNull(TEXT("An item without Outer cannot be stored"), Scene.Player->Inventory->GetRequestedInteractionPoint());
	Scene.Item->Outer->SetPointType(InteractablePointType::Outer);
	Scene.Grab();
	Scene.Player->Hand->SetWorldLocation(Scene.Player->Inventory->GetPointLocation());
	Scene.Player->Manager->RefreshNearbyInteractionPoints();
	Scene.Player->Hand->TickComponent(0.f, LEVELTICK_All, nullptr);
	Scene.Player->Hand->AddWorldOffset(FVector(1000., 0., 0.));
	Scene.Player->Hand->Release();
	TestNull(TEXT("Release rechecks range after a cached selection"), Scene.Player->Inventory->GetRequestedInteractionPoint());
	Scene.Grab();
	Scene.Player->Inventory->ForceRelease();
	Scene.Player->Hand->ServerReleaseToInventory(Scene.Player->Inventory, Scene.Item->Grip,
		Scene.Item->Grip->GetAttachmentState().AttachmentId, Scene.Player->Hand->GetRequestRevision(), 0);
	TestNull(TEXT("A stale destination revision cannot reserve inventory"), Scene.Player->Inventory->GetRequestedInteractionPoint());
	AInventoryTestItem* StoredItem = Scene.World->SpawnActor<AInventoryTestItem>();
	StoredItem->DispatchBeginPlay();
	Scene.Player->Inventory->RequestInteraction(StoredItem->Outer);
	StoredItem->Tick(3.f);
	StoredItem->Outer->ReconcileAttachment();
	Scene.Grab();
	Scene.ReleaseTo(Scene.Player->Inventory);
	TestTrue(TEXT("A slot occupied during transfer is preserved"), Scene.Player->Inventory->GetRequestedInteractionPoint() == StoredItem->Outer);
	TestNull(TEXT("An occupied destination still allows release"), Scene.Player->Hand->GetRequestedInteractionPoint());
	Scene.Player->Inventory->ForceRelease();
	Scene.Grab();
	Scene.Player->Inventory->SetSocketName(TEXT("MissingSocket"));
	Scene.ReleaseTo(Scene.Player->Inventory);
	Scene.FinishStore();
	TestNull(TEXT("Failed attachment clears its reservation"), Scene.Player->Inventory->GetRequestedInteractionPoint());
	TestTrue(TEXT("Failed attachment restores physics"), CastChecked<UPrimitiveComponent>(Scene.Item->GetRootComponent())->IsSimulatingPhysics());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FInventoryTwoHandsTest, "VRShooter.Interaction.Inventory.TwoHands",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FInventoryTwoHandsTest::RunTest(const FString& Parameters)
{
	FInventoryWorld Scene;
	UStaticMeshComponent* Body = NewObject<UStaticMeshComponent>(Scene.Player);
	Scene.Player->AddInstanceComponent(Body);
	Body->SetStaticMesh(Scene.Player->HandBody->GetStaticMesh());
	Body->SetCollisionEnabled(ECollisionEnabled::PhysicsOnly);
	Body->SetWorldScale3D(FVector(0.1));
	Body->SetEnableGravity(false);
	Body->RegisterComponent();
	Body->SetSimulatePhysics(true);
	UHandSlot* Second = NewObject<UHandSlot>(Scene.Player);
	Scene.Player->AddInstanceComponent(Second);
	Second->SetPointType(InteractablePointType::Hand);
	Second->SetPhysicalHand(Body);
	Second->RegisterComponent();
	if (!Second->HasBegunPlay())
		static_cast<UActorComponent*>(Second)->BeginPlay();
	UInteractionPoint* Grip = NewObject<UInteractionPoint>(Scene.Item);
	Scene.Item->AddInstanceComponent(Grip);
	Grip->SetupAttachment(Scene.Item->GetRootComponent());
	Grip->SetPointType(InteractablePointType::Hand);
	Grip->RegisterComponent();
	if (!Grip->HasBegunPlay())
		static_cast<UActorComponent*>(Grip)->BeginPlay();
	Scene.Grab();
	Second->RequestInteraction(Grip);
	Grip->ReconcileAttachment();
	TestTrue(TEXT("Both hands hold the item before storage"), Second->IsWeldedTo(Grip) && Scene.Player->Hand->IsWeldedTo(Scene.Item->Grip));
	Scene.ReleaseTo(Scene.Player->Inventory);
	TestTrue(TEXT("Releasing the first hand preserves the other"), Second->IsWeldedTo(Grip));
	TestNull(TEXT("The first release does not store a held item"), Scene.Player->Inventory->GetRequestedInteractionPoint());
	Second->ServerReleaseToInventory(Scene.Player->Inventory, Grip, Grip->GetAttachmentState().AttachmentId,
		Second->GetRequestRevision(), Scene.Player->Inventory->GetRequestRevision());
	Scene.FinishStore();
	TestTrue(TEXT("Releasing the final hand stores the item"), Scene.Player->Inventory->IsWeldedTo(Scene.Item->Outer));
	TestTrue(TEXT("Both hands are free after storage"), Scene.Player->Hand->IsHandFree() && Second->IsHandFree());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FInventoryReplicationOrderTest, "VRShooter.Interaction.Inventory.ReplicationOrder",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FInventoryReplicationOrderTest::RunTest(const FString& Parameters)
{
	for (bool bDestinationFirst : {false, true})
	{
		FInventoryWorld Scene;
		Scene.Grab();
		FInterfaceProperty* Request = FindFProperty<FInterfaceProperty>(UItemSlot::StaticClass(), TEXT("RequestedInteractionPoint"));
		FStructProperty* StateProperty = FindFProperty<FStructProperty>(UInteractionPoint::StaticClass(), TEXT("AttachmentState"));
		auto Receive = [&](UInteractionPoint* Point, UItemSlot* Slot, uint32 Ownership)
		{
			auto* State = StateProperty->ContainerPtrToValuePtr<FInteractionAttachmentState>(Point);
			++State->AttachmentId;
			State->OwnershipId = Ownership;
			State->MasterPoint = Slot;
			State->BindingActor = CastChecked<AInteractableActor>(Point->GetOwner());
			State->IsWeld = true;
			*Request->ContainerPtrToValuePtr<TScriptInterface<IInteractableSlavePoint>>(Slot) = TScriptInterface<IInteractableSlavePoint>(Point);
			Point->ReconcileAttachment();
		};
		auto Release = [&](UItemSlot* Slot, UInteractionPoint* Point)
		{
			*Request->ContainerPtrToValuePtr<TScriptInterface<IInteractableSlavePoint>>(Slot) = nullptr;
			Point->ReconcileAttachment();
		};
		if (!bDestinationFirst)
			Release(Scene.Player->Hand, Scene.Item->Grip);
		Receive(Scene.Item->Outer, Scene.Player->Inventory, 2);
		if (bDestinationFirst)
		{
			Scene.Item->Grip->ReconcileAttachment();
			TestTrue(TEXT("An old grip snapshot cannot disturb stored physics"), Scene.Player->Inventory->IsWeldedTo(Scene.Item->Outer));
			Release(Scene.Player->Hand, Scene.Item->Grip);
		}
		TestTrue(TEXT("Either arrival order produces an inventory attachment"), Scene.Player->Inventory->IsWeldedTo(Scene.Item->Outer));
		if (!bDestinationFirst)
			Release(Scene.Player->Inventory, Scene.Item->Outer);
		Receive(Scene.Item->Grip, Scene.Player->Hand, 3);
		if (bDestinationFirst)
			Release(Scene.Player->Inventory, Scene.Item->Outer);
		TestTrue(TEXT("Either extraction arrival order preserves the new hand weld"), Scene.Player->Hand->IsWeldedTo(Scene.Item->Grip));
		TestNull(TEXT("Extraction leaves no engine attachment"), Scene.Item->GetRootComponent()->GetAttachParent());
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FInventoryStickAssetTest, "VRShooter.Interaction.Inventory.StickAsset",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FInventoryStickAssetTest::RunTest(const FString& Parameters)
{
	UClass* StickClass = LoadClass<AInteractableActor>(nullptr, TEXT("/Game/Items/BP_TwoHandStick.BP_TwoHandStick_C"));
	if (!TestNotNull(TEXT("The saved Stick Blueprint loads"), StickClass))
		return false;
	for (float Scale : {1.f, 1.5f})
		for (InteractablePointHand Hand : {InteractablePointHand::Left, InteractablePointHand::Right})
		{
			FInventoryWorld Scene;
			Scene.Item->Destroy();
			AInteractableActor* Stick = Scene.World->SpawnActor<AInteractableActor>(StickClass);
			if (!TestNotNull(TEXT("The actual Stick Blueprint spawns"), Stick))
				return false;
			Stick->DispatchBeginPlay();
			UCapsuleComponent* Body = Cast<UCapsuleComponent>(Stick->GetRootComponent());
			if (!TestNotNull(TEXT("Stick retains its capsule root"), Body))
				return false;
			UInteractionPoint* Outer = Scene.Player->Inventory->FindCompatiblePoint(Stick);
			if (!TestNotNull(TEXT("Stick has an active Outer point"), Outer))
				return false;
			TestTrue(TEXT("Outer is offset from the actor pivot"), Outer->GetRelativeLocation().Equals(FVector(8., 0., 20.), 0.001));
			TestTrue(TEXT("Outer has a distinct orientation"), Outer->GetRelativeRotation().Equals(FRotator(0., 90., 0.), 0.001));
			TestTrue(TEXT("Outer is attached directly to StickBody"), Outer->GetAttachParent() == Body);
			TestTrue(TEXT("The free Stick initially simulates"), Body->IsSimulatingPhysics());
			Scene.Player->ScaleRatio = Scale;
			Scene.Player->Mesh->SetWorldScale3D(FVector(Scale));
			Scene.Player->Mesh->SetWorldLocationAndRotation(FVector(120., -60., 80.), FRotator(15., 40., -10.));
			Scene.Player->Hand->SetPointHand(Hand);
			TInlineComponentArray<UInteractionPoint*> Points(Stick);
			TestEqual(TEXT("Stick has two grips and one Outer"), Points.Num(), 3);
			int32 GripCount = 0;
			for (UInteractionPoint* Grip : Points)
			{
				if (Grip->GetInteractablePointType() != InteractablePointType::Hand)
					continue;
				++GripCount;
				TestEqual(TEXT("Both original hand sockets remain"), Grip->GetSockets().Num(), 2);
				Scene.Player->Hand->SetWorldLocation(Grip->GetPointLocation());
				Scene.Player->Manager->RefreshNearbyInteractionPoints();
				Scene.Player->Hand->TickComponent(0.f, LEVELTICK_All, nullptr);
				Scene.Player->Hand->Grab();
				Stick->Tick(Stick->GetAttachmentTime());
				Grip->ReconcileAttachment();
				TestTrue(TEXT("Grab holds the saved Stick grip with a real constraint"), Scene.Player->Hand->IsWeldedTo(Grip));
				Scene.Player->Hand->SetWorldLocation(Scene.Player->Inventory->GetPointLocation());
				Scene.Player->Manager->RefreshNearbyInteractionPoints();
				Scene.Player->Hand->TickComponent(0.f, LEVELTICK_All, nullptr);
				Scene.Player->Hand->Release();
				TestTrue(TEXT("Release reserves the saved Outer point"), Scene.Player->Inventory->GetRequestedInteractionPoint() == Outer);
				Stick->Tick(Stick->GetAttachmentTime());
				Outer->ReconcileAttachment();
				TestTrue(TEXT("Stick is welded to inventory"), Scene.Player->Inventory->IsWeldedTo(Outer));
				TestTrue(TEXT("Stick root attaches directly to the player mesh socket"), Body->GetAttachParent() == Scene.Player->Mesh && Body->GetAttachSocketName() == TEXT("pelvis"));
				TestFalse(TEXT("Stored Stick does not simulate"), Body->IsSimulatingPhysics());
				TestTrue(TEXT("Outer position matches the socket"), Outer->GetPointLocation().Equals(Scene.Player->Inventory->GetPointLocation(), 0.001));
				TestTrue(TEXT("Outer rotation matches the socket"), Outer->GetPointTransform().GetRotation().Equals(Scene.Player->Inventory->GetPointTransform().GetRotation(), 0.001));
				TestFalse(TEXT("The actor pivot stays offset from the socket"), Stick->GetActorLocation().Equals(Scene.Player->Inventory->GetPointLocation(), 1.));
				TestTrue(TEXT("Stick respects the player's scale"), Stick->GetActorScale3D().Equals(FVector(Scale), 0.001));
				Scene.Player->Mesh->AddWorldOffset(FVector(50., -40., 20.));
				Scene.Player->Mesh->AddWorldRotation(FRotator(5., 25., -10.));
				TestTrue(TEXT("Outer follows the moving and rotating socket without item ticks"), Outer->GetPointLocation().Equals(Scene.Player->Inventory->GetPointLocation(), 0.001)
					&& Outer->GetPointTransform().GetRotation().Equals(Scene.Player->Inventory->GetPointTransform().GetRotation(), 0.001));
				FindFProperty<FBoolProperty>(UInteractionPoint::StaticClass(), TEXT("bIsMainPoint"))->SetPropertyValue_InContainer(Grip, true);
				Scene.Player->Hand->SetWorldLocation(Scene.Player->Inventory->GetPointLocation());
				Scene.Player->Manager->RefreshNearbyInteractionPoints();
				Scene.Player->Hand->TickComponent(0.f, LEVELTICK_All, nullptr);
				Scene.Player->Hand->Grab();
				FindFProperty<FBoolProperty>(UInteractionPoint::StaticClass(), TEXT("bIsMainPoint"))->SetPropertyValue_InContainer(Grip, false);
				TestNull(TEXT("Grab extracts Stick from inventory"), Scene.Player->Inventory->GetRequestedInteractionPoint());
				TestNull(TEXT("Extraction detaches the capsule before hand attachment"), Body->GetAttachParent());
				Stick->Tick(Stick->GetAttachmentTime());
				Grip->ReconcileAttachment();
				TestTrue(TEXT("Extracted Stick returns to the same hand grip"), Scene.Player->Hand->IsWeldedTo(Grip));
				Scene.Player->Hand->RequestInteraction(nullptr);
				TestTrue(TEXT("Dropping Stick restores simulation and gravity"), Body->IsSimulatingPhysics() && Body->IsGravityEnabled());
			}
			TestEqual(TEXT("Both grips were tested"), GripCount, 2);
		}
	return true;
}

#endif
