#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS

#include "Animation/AnimSequence.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "Player/VRPlayer.h"
#include "Tests/InventoryTestTypes.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FInventoryShoulderTest, "VRShooter.Interaction.Inventory.ShoulderSlots",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FInventoryShoulderTest::RunTest(const FString& Parameters)
{
	auto* PlayerClass = LoadClass<AVRPlayer>(nullptr, TEXT("/Game/Player/BP_VRPlayer.BP_VRPlayer_C"));
	auto* Neutral = LoadObject<UAnimSequence>(nullptr, TEXT("/Game/PlayerAnimation/LocomotionReworked/Poses/AS_Neutral_Pose.AS_Neutral_Pose"));
	if (!TestNotNull(TEXT("Saved VR player"), PlayerClass) || !TestNotNull(TEXT("Neutral pose"), Neutral))
		return false;

	const auto Settings = UWorld::InitializationValues().CreatePhysicsScene(true).ShouldSimulatePhysics(true)
		.EnableTraceCollision(true).CreateNavigation(false).CreateAISystem(false);
	const FName Name = MakeUniqueObjectName(GetTransientPackage(), UWorld::StaticClass());
	auto* World = UWorld::CreateWorld(EWorldType::Game, false, Name, nullptr, true, ERHIFeatureLevel::Num, &Settings);
	GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
	ON_SCOPE_EXIT
	{
		World->DestroyWorld(false);
		GEngine->DestroyWorldContext(World);
	};
	World->InitializeActorsForPlay(FURL());
	auto* Player = World->SpawnActor<AVRPlayer>(PlayerClass);
	if (!TestNotNull(TEXT("VR player spawns"), Player))
		return false;
	auto* Controller = World->SpawnActor<APlayerController>();
	Controller->SetAsLocalPlayerController();
	Controller->Possess(Player);
	World->BeginPlay();
	if (!Player->HasActorBegunPlay())
		Player->DispatchBeginPlay();
	// Let the saved hand bodies enter simulation before the first grip.
	World->Tick(LEVELTICK_All, 1.f / 90.f);
	auto* Mesh = Player->GetFullBodyMesh();
	Mesh->SetDisablePostProcessBlueprint(true);
	Mesh->PlayAnimation(Neutral, false);
	Mesh->TickAnimation(0.f, false);
	Mesh->RefreshBoneTransforms();

	auto* Item = World->SpawnActor<AInventoryTestItem>();
	Item->Grip->SetMainPoint(true);
	if (!Item->HasActorBegunPlay())
		Item->DispatchBeginPlay();
	auto* Manager = Player->GetGrabManager();
	for (bool bLeft : {true, false})
	{
		PushContext(bLeft ? TEXT("Left") : TEXT("Right"));
		ON_SCOPE_EXIT { PopContext(); };
		auto* Hand = Manager->FindHandSlot(bLeft ? InteractablePointHand::Left : InteractablePointHand::Right);
		auto* Back = FindObject<UInventorySlot>(Player, bLeft ? TEXT("Left spine slot") : TEXT("Right spine slot"));
		auto* Belt = FindObject<UInventorySlot>(Player, bLeft ? TEXT("Left belt slot") : TEXT("Right belt slot"));
		if (!TestTrue(TEXT("Hand and both inventory slots exist"), Hand && Back && Belt)
			|| !TestNotNull(TEXT("Physical hand"), Hand->GetPhysicalHand())
			|| !TestTrue(TEXT("Hand body is simulating"), Hand->GetPhysicalHand()->IsSimulatingPhysics()))
			return false;

		const FName ReachName = bLeft ? TEXT("SlotShoulderLeft") : TEXT("SlotShoulderRight");
		const FName StorageName = bLeft ? TEXT("SlotSpineLeft") : TEXT("SlotSpineRight");
		if (!TestTrue(TEXT("Shoulder and back sockets exist"), Mesh->DoesSocketExist(ReachName) && Mesh->DoesSocketExist(StorageName)))
			return false;
		TestEqual(TEXT("Back slot uses its shoulder"), Back->InteractionSocketName, ReachName);
		TestEqual(TEXT("Back slot range in cm"), Back->GetInteractionRange(), 16.f);
		TestEqual(TEXT("Belt socket"), Belt->GetAttachSocketName(), FName(bLeft ? TEXT("SlotPelvisLeft") : TEXT("SlotPelvisRight")));
		TestEqual(TEXT("Belt slot range in cm"), Belt->GetInteractionRange(), 16.f);
		TestTrue(TEXT("Belt selection stays at the slot"), Belt->InteractionSocketName.IsNone()
			&& Belt->GetPointLocation().Equals(Belt->GetComponentLocation()));

		const FVector Reach = Mesh->GetSocketLocation(ReachName);
		const FVector Shoulder = Mesh->GetSocketLocation(bLeft ? TEXT("upperarm_l") : TEXT("upperarm_r"));
		const FTransform Storage = Mesh->GetSocketTransform(StorageName);
		const FVector Forward = Player->GetActorForwardVector();
		const double Range = Back->GetInteractionRange();
		TestTrue(TEXT("Back slot is reachable at its mesh socket"), Back->GetPointLocation().Equals(Reach, 0.001));
		Hand->GetPhysicalHand()->SetWorldLocation(Reach + Forward * (Range * 0.5), false, nullptr, ETeleportType::TeleportPhysics);
		Hand->SetRequestedInteractionPoint(TScriptInterface<IInteractableSlavePoint>(Item->Grip.Get()), true);
		const FVector Origin = Hand->GetPointLocation();
		AddInfo(FString::Printf(TEXT("Shoulder distances in cm (reach %.2f, storage %.2f, centre to storage %.2f)"),
			FVector::Dist(Origin, Reach), FVector::Dist(Origin, Storage.GetLocation()), FVector::Dist(Reach, Storage.GetLocation())));
		TestTrue(TEXT("Hand is above and in front of the shoulder"), Origin.Z > Shoulder.Z && (Origin - Shoulder).Dot(Forward) > 0.);
		TestTrue(TEXT("Hand reaches only the shoulder sphere"), FVector::Dist(Origin, Reach) < Range
			&& FVector::Dist(Origin, Storage.GetLocation()) > Range);

		const auto SelectBack = [&]()
		{
			Manager->RefreshNearbyInteractionPoints();
			Hand->TickComponent(0.f, LEVELTICK_All, nullptr);
			return Hand->GetCachedInteractionResult().Point.GetObject() == Back;
		};
		if (!TestTrue(TEXT("The item is welded to the hand"), Hand->IsWeldedTo(Item->Grip)))
			return false;
		TestTrue(TEXT("Holding the item selects the empty back slot"), SelectBack());
		Hand->Release();
		TestTrue(TEXT("Release stores Outer on the original back socket"), Back->IsWeldedTo(Item->Outer)
			&& Item->GetRootComponent()->GetAttachSocketName() == StorageName
			&& Item->Outer->GetPointTransform().EqualsNoScale(Storage, 0.001));
		TestTrue(TEXT("Free hand selects the occupied back slot"), SelectBack() && Hand->IsHandFree());
		Hand->Grab();
		TestTrue(TEXT("Grab transfers MainPoint to the hand"), Back->IsAvailableForInteraction() && Hand->IsWeldedTo(Item->Grip));
		Hand->ForceRelease();
	}
	return true;
}

#endif
