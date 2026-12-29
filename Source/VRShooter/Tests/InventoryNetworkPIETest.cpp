#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "Editor.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/WorldSettings.h"
#include "Tests/ScopedPIESettings.h"
#include "Tests/AutomationEditorCommon.h"
#include "Tests/InventoryTestTypes.h"

namespace
{
const FName InventoryPIEReachSocket(TEXT("SlotSpineLeft"));
const FName InventoryPIEStorageSocket(TEXT("pelvis"));

void ConfigureInventoryPIEPawn(AActor* Actor)
{
	if (AInventoryTestPawn* Pawn = Cast<AInventoryTestPawn>(Actor))
	{
		Pawn->Inventory->InteractionSocketName = InventoryPIEReachSocket;
		Pawn->Inventory->SetInteractionRange(16.f);
	}
}

struct FInventoryPIEState
{
	TOptional<FScopedPIESettings> PlaySettings;
	int32 Stage = 0;
	bool bUseStick = false;
	double Deadline = FPlatformTime::Seconds() + 90.;
	TWeakObjectPtr<UWorld> OwnerWorld;
	TWeakObjectPtr<AInteractableActor> ServerItem;
	TWeakObjectPtr<AInventoryTestPawn> ServerPawn;
};

class FCheckInventoryPIE : public IAutomationLatentCommand
{
public:
	FCheckInventoryPIE(FAutomationTestBase* InTest, TSharedRef<FInventoryPIEState> InState) : Test(InTest), State(InState)
	{
		// Configure each replica before its first attachment, including the late joiner's copy.
		if (!State->bUseStick)
		{
			WorldInit = FWorldDelegates::OnPostWorldInitialization.AddLambda([](UWorld* World, UWorld::InitializationValues)
			{
				if (World->WorldType == EWorldType::PIE)
					World->AddOnActorPreSpawnInitialization(FOnActorSpawned::FDelegate::CreateStatic(ConfigureInventoryPIEPawn));
			});
		}
	}

	virtual ~FCheckInventoryPIE() override
	{
		FWorldDelegates::OnPostWorldInitialization.Remove(WorldInit);
	}

	virtual bool Update() override
	{
		if (FPlatformTime::Seconds() > State->Deadline)
		{
			Test->AddError(FString::Printf(TEXT("Inventory network PIE timed out at stage %d"), State->Stage));
			return true;
		}
		UWorld* ServerWorld = nullptr;
		UWorld* LateWorld = nullptr;
		for (const FWorldContext& Context : GEngine->GetWorldContexts())
		{
			UWorld* World = Context.World();
			if (Context.WorldType != EWorldType::PIE || !World || !World->HasBegunPlay())
				continue;
			if (World->GetNetMode() == NM_ListenServer)
				ServerWorld = World;
			else if (World->GetNetMode() == NM_Client)
			{
				if (!State->OwnerWorld.IsValid())
					State->OwnerWorld = World;
				else if (State->OwnerWorld.Get() != World)
					LateWorld = World;
			}
		}
		UWorld* ClientWorld = State->OwnerWorld.Get();
		APlayerController* Controller = ClientWorld ? ClientWorld->GetFirstPlayerController() : nullptr;
		AInventoryTestPawn* ClientPawn = Controller ? Cast<AInventoryTestPawn>(Controller->GetPawn()) : nullptr;
		if (!ServerWorld || !ClientPawn)
			return false;
		if (!State->ServerPawn.IsValid())
			for (TActorIterator<AInventoryTestPawn> It(ServerWorld); It; ++It)
				if (It->GetController() && !It->IsLocallyControlled())
					State->ServerPawn = *It;
		AInventoryTestPawn* ServerPawn = State->ServerPawn.Get();
		if (!ServerPawn)
			return false;
		if (State->Stage == 0)
		{
			UClass* ItemClass = State->bUseStick
				? LoadClass<AInteractableActor>(nullptr, TEXT("/Game/Items/BP_TwoHandStick.BP_TwoHandStick_C"))
				: AInventoryTestItem::StaticClass();
			if (!Test->TestNotNull(TEXT("Inventory test item class loads"), ItemClass))
				return true;
			State->ServerItem = ServerWorld->SpawnActor<AInteractableActor>(ItemClass);
			State->Stage = 1;
		}
		AInteractableActor* ClientItem = nullptr;
		for (TActorIterator<AInteractableActor> It(ClientWorld); It; ++It)
			ClientItem = *It;
		if (!ClientItem || !State->ServerItem.IsValid())
			return false;
		UInteractionPoint* ClientGrip = ClientPawn->Hand->FindCompatiblePoint(ClientItem);
		UInteractionPoint* ClientOuter = ClientPawn->Inventory->FindCompatiblePoint(ClientItem);
		UInteractionPoint* ServerGrip = ServerPawn->Hand->FindCompatiblePoint(State->ServerItem.Get());
		UInteractionPoint* ServerOuter = ServerPawn->Inventory->FindCompatiblePoint(State->ServerItem.Get());
		if (!ClientGrip || !ClientOuter || !ServerGrip || !ServerOuter)
			return false;
		if (State->Stage == 1)
		{
			if (!CheckReach(*ClientPawn) || !CheckReach(*ServerPawn))
				return true;
			// MainPoint configuration is authored locally, rather than replicated.
			ClientGrip->SetMainPoint(true);
			ServerGrip->SetMainPoint(true);
			ClientPawn->Hand->RequestInteraction(ClientGrip);
			State->Stage = 2;
		}
		else if (State->Stage == 2)
		{
			if (!ClientGrip->GetAttachmentState().IsWeld || !ServerGrip->GetAttachmentState().IsWeld)
				return false;
			if (!Test->TestTrue(TEXT("Network deposit selects the empty slot"), SelectInventory(*ClientPawn)))
				return true;
			ClientPawn->Hand->Release();
			State->Stage = 3;
		}
		else if (State->Stage == 3)
		{
			if (!ClientOuter->GetAttachmentState().IsWeld || !ServerOuter->GetAttachmentState().IsWeld)
				return false;
			Test->TestTrue(TEXT("Network deposit requests instant Outer attachment"),
				ClientOuter->GetAttachmentState().bIsInstant && ServerOuter->GetAttachmentState().bIsInstant);
			Test->TestTrue(TEXT("Owner and server use real inventory attachments"),
				ClientPawn->Inventory->IsWeldedTo(ClientOuter) && ServerPawn->Inventory->IsWeldedTo(ServerOuter));
			Test->TestTrue(TEXT("Owner aligns Outer to storage"), IsStoredAtSocket(*ClientPawn, *ClientOuter));
			Test->TestTrue(TEXT("Server aligns Outer to storage"), IsStoredAtSocket(*ServerPawn, *ServerOuter));
			Test->TestFalse(TEXT("Stored item physics is disabled on the owner"), CastChecked<UPrimitiveComponent>(ClientItem->GetRootComponent())->IsSimulatingPhysics());
			Test->TestFalse(TEXT("Stored item physics is disabled on the server"), CastChecked<UPrimitiveComponent>(State->ServerItem->GetRootComponent())->IsSimulatingPhysics());
			Test->TestNull(TEXT("Transfer RPC frees the owning hand"), ClientPawn->Hand->GetRequestedInteractionPoint());
			GEditor->RequestLateJoin();
			State->Stage = 4;
		}
		else if (State->Stage == 4)
		{
			if (!LateWorld)
				return false;
			AInteractableActor* LateItem = nullptr;
			for (TActorIterator<AInteractableActor> It(LateWorld); It; ++It)
				LateItem = *It;
			UInteractionPoint* LateOuter = nullptr;
			if (LateItem)
			{
				TInlineComponentArray<UInteractionPoint*> Points(LateItem);
				for (UInteractionPoint* Point : Points)
					if (Point->IsInteractionEnabled() && Point->GetInteractablePointType() == InteractablePointType::Outer)
						LateOuter = Point;
			}
			UItemSlot* Slot = LateOuter ? LateOuter->GetAttachmentState().MasterPoint.Get() : nullptr;
			if (!Slot || !Slot->IsWeldedTo(LateOuter))
				return false;
			const AInventoryTestPawn* LatePawn = Cast<AInventoryTestPawn>(Slot->GetOwner());
			if (!Test->TestNotNull(TEXT("Late join resolves the inventory pawn"), LatePawn) || !CheckReach(*LatePawn))
				return true;
			Test->TestFalse(TEXT("Late join rebuilds stored item without simulation"), CastChecked<UPrimitiveComponent>(LateItem->GetRootComponent())->IsSimulatingPhysics());
			Test->TestTrue(TEXT("Late join aligns Outer to storage"), IsStoredAtSocket(*LatePawn, *LateOuter));
			Test->TestTrue(TEXT("The stored MainPoint is the original grip on both peers"),
				ClientPawn->Inventory->GetStoredMainPoint() == ClientGrip && ServerPawn->Inventory->GetStoredMainPoint() == ServerGrip);
			if (!Test->TestTrue(TEXT("Network extraction selects the occupied slot"), SelectInventory(*ClientPawn)))
				return true;
			ClientPawn->Hand->Grab();
			State->Stage = 5;
		}
		else if (State->Stage == 5)
		{
			if (!ClientGrip->GetAttachmentState().IsWeld || !ServerGrip->GetAttachmentState().IsWeld)
				return false;
			Test->TestNull(TEXT("Network extraction clears inventory"), ClientPawn->Inventory->GetRequestedInteractionPoint());
			Test->TestNull(TEXT("Network extraction removes engine Attachment"), ClientItem->GetRootComponent()->GetAttachParent());
			Test->TestTrue(TEXT("Network extraction restores the MainPoint hand weld on both peers"),
				ClientPawn->Hand->IsWeldedTo(ClientGrip) && ServerPawn->Hand->IsWeldedTo(ServerGrip));
			Test->TestTrue(TEXT("Network extraction requests instant MainPoint attachment"),
				ClientGrip->GetAttachmentState().bIsInstant && ServerGrip->GetAttachmentState().bIsInstant);
			if (auto* ActionItem = Cast<AInventoryTestItem>(ClientItem))
			{
				if (ClientItem->GetOwner() != ClientPawn)
					return false;
				Test->TestEqual(TEXT("The server assigns the holder as the item's net owner"), State->ServerItem->GetOwner(), static_cast<AActor*>(ServerPawn));
				for (int32 Index = 0; Index < 6; ++Index)
					ClientPawn->Hand->ActionInput(true);
				Test->TestEqual(TEXT("Client receives every held-trigger sample"), ActionItem->ActionInputs, 6);
				Test->TestEqual(TEXT("Item immediately executes only the actions it chose"), ActionItem->Actions, 2);
				State->Stage = 6;
			}
			else
			{
				ClientPawn->Hand->RequestInteraction(nullptr);
				State->Stage = 7;
			}
		}
		else if (State->Stage == 6)
		{
			AInventoryTestItem* ObserverItem = nullptr;
			if (LateWorld)
				for (TActorIterator<AInventoryTestItem> It(LateWorld); It; ++It)
					ObserverItem = *It;
			auto* ServerActionItem = CastChecked<AInventoryTestItem>(State->ServerItem.Get());
			if (!ObserverItem || ObserverItem->Actions < 2 || ServerActionItem->Actions < 2)
				return false;
			Test->TestEqual(TEXT("Server runs each accepted action once"), ServerActionItem->Actions, 2);
			Test->TestEqual(TEXT("Observer receives each action once"), ObserverItem->Actions, 2);
			Test->TestEqual(TEXT("Multicast skips the originating client"), CastChecked<AInventoryTestItem>(ClientItem)->Actions, 2);
			Test->TestEqual(TEXT("Server and observer receive no input samples"), ServerActionItem->ActionInputs + ObserverItem->ActionInputs, 0);
			ClientPawn->Hand->RequestInteraction(nullptr);
			State->Stage = 7;
		}
		else if (State->Stage == 7 && !ClientItem->IsAttached() && !ClientItem->IsAttaching() && !State->ServerItem->IsAttached())
		{
			if (ClientItem->GetOwner())
				return false;
			Test->TestNull(TEXT("Release removes the server's grip owner"), State->ServerItem->GetOwner());
			return true;
		}
		return false;
	}
private:
	bool CheckReach(const AInventoryTestPawn& Pawn) const
	{
		if (!Test->TestTrue(TEXT("Storage socket exists"), Pawn.Mesh->DoesSocketExist(InventoryPIEStorageSocket)))
			return false;
		const FVector Storage = Pawn.Mesh->GetSocketLocation(InventoryPIEStorageSocket);
		if (State->bUseStick)
			return Test->TestTrue(TEXT("Unconfigured inventory reaches the storage socket"),
				Pawn.Inventory->InteractionSocketName.IsNone() && Pawn.Inventory->GetPointLocation().Equals(Storage, 0.01));
		if (!Test->TestTrue(TEXT("Reach socket exists"), Pawn.Mesh->DoesSocketExist(InventoryPIEReachSocket)))
			return false;
		const FVector Reach = Pawn.Mesh->GetSocketLocation(InventoryPIEReachSocket);
		return Test->TestTrue(TEXT("Reach is outside storage range on this replica"),
			Pawn.Inventory->GetPointLocation().Equals(Reach, 0.01)
			&& FVector::Dist(Reach, Storage) > Pawn.Inventory->GetInteractionRange());
	}

	bool SelectInventory(AInventoryTestPawn& Pawn) const
	{
		const FName Target = State->bUseStick ? InventoryPIEStorageSocket : InventoryPIEReachSocket;
		Pawn.Hand->SetWorldLocation(Pawn.Mesh->GetSocketLocation(Target));
		Pawn.Manager->RefreshNearbyInteractionPoints();
		Pawn.Hand->TickComponent(0.f, LEVELTICK_All, nullptr);
		return Pawn.Hand->GetCachedInteractionResult().Point.GetObject() == Pawn.Inventory;
	}

	static bool IsStoredAtSocket(const AInventoryTestPawn& Pawn, const UInteractionPoint& Outer)
	{
		const FTransform Storage = Pawn.Mesh->GetSocketTransform(InventoryPIEStorageSocket);
		return Outer.GetOwner()->GetRootComponent()->GetAttachSocketName() == InventoryPIEStorageSocket
			&& Outer.GetPointLocation().Equals(Storage.GetLocation(), 0.01)
			&& Outer.GetPointTransform().GetRotation().Equals(Storage.GetRotation(), 0.001);
	}

	FDelegateHandle WorldInit;
	FAutomationTestBase* Test;
	TSharedRef<FInventoryPIEState> State;
};

class FRestoreInventoryPIE : public IAutomationLatentCommand
{
public:
	FRestoreInventoryPIE(TSharedRef<FInventoryPIEState> InState) : State(InState) {}
	virtual bool Update() override
	{
		if (GEditor->PlayWorld && FPlatformTime::Seconds() < State->Deadline + 10.)
			return false;
		State->PlaySettings.Reset();
		return true;
	}
private:
	TSharedRef<FInventoryPIEState> State;
};
bool QueueInventoryNetworkPIE(FAutomationTestBase* Test, bool bUseStick)
{
	UWorld* World = FAutomationEditorCommonUtils::CreateNewMap();
	World->GetWorldSettings()->DefaultGameMode = AInventoryTestGameMode::StaticClass();
	const TSharedRef<FInventoryPIEState> State = MakeShared<FInventoryPIEState>();
	State->bUseStick = bUseStick;
	State->PlaySettings.Emplace(PIE_ListenServer, 2);
	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	FAutomationTestFramework::Get().EnqueueLatentCommand(MakeShared<FCheckInventoryPIE>(Test, State));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	FAutomationTestFramework::Get().EnqueueLatentCommand(MakeShared<FRestoreInventoryPIE>(State));
	return true;
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FInventoryNetworkPIETest, "VRShooter.Interaction.Inventory.NetworkPIE",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FInventoryNetworkPIETest::RunTest(const FString& Parameters)
{
	return QueueInventoryNetworkPIE(this, false);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FInventoryStickNetworkPIETest, "VRShooter.Interaction.Inventory.StickNetworkPIE",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FInventoryStickNetworkPIETest::RunTest(const FString& Parameters)
{
	return QueueInventoryNetworkPIE(this, true);
}

#endif
