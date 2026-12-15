#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "Editor.h"
#include "Engine/NetDriver.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/WorldSettings.h"
#include "Tests/ScopedPIESettings.h"
#include "Tests/AutomationEditorCommon.h"
#include "Tests/InteractionNetworkTestTypes.h"
#include "Tests/PalmPoseFixture.h"
#include "Animation/AnimSequence.h"
#include "Engine/SkeletalMesh.h"
#include "EnhancedPlayerInput.h"
#include "InputAction.h"
#include "Player/VRPlayer.h"

namespace
{
struct FInteractionNetworkPIEState
{
	TOptional<FScopedPIESettings> PlaySettings;
	int32 Stage = 0;
	double Deadline = FPlatformTime::Seconds() + 60.;
	TWeakObjectPtr<AInteractionNetworkTestItem> ServerItem;
};

class FCheckInteractionNetworkPIE : public IAutomationLatentCommand
{
public:
	FCheckInteractionNetworkPIE(FAutomationTestBase* InTest, TSharedRef<FInteractionNetworkPIEState> InState)
		: Test(InTest), State(InState) {}

	virtual bool Update() override
	{
		if (FPlatformTime::Seconds() > State->Deadline)
		{
			Test->AddError(FString::Printf(TEXT("Network PIE timed out at stage %d."), State->Stage));
			return true;
		}
		UWorld* ServerWorld = nullptr;
		UWorld* ClientWorld = nullptr;
		for (const FWorldContext& Context : GEngine->GetWorldContexts())
		{
			UWorld* World = Context.World();
			if (Context.WorldType != EWorldType::PIE || !World || !World->HasBegunPlay())
				continue;
			if (World->GetNetMode() == NM_ListenServer)
				ServerWorld = World;
			else if (World->GetNetMode() == NM_Client)
				ClientWorld = World;
		}
		APlayerController* ClientController = ClientWorld ? ClientWorld->GetFirstPlayerController() : nullptr;
		AInteractionNetworkTestPawn* ClientPawn = ClientController ? Cast<AInteractionNetworkTestPawn>(ClientController->GetPawn()) : nullptr;
		if (!ServerWorld
			|| !ClientPawn
			|| !ClientWorld->GetNetDriver()
			|| !ClientWorld->GetNetDriver()->ServerConnection)
			return false;
		AInteractionNetworkTestPawn* ServerPawn = nullptr;
		for (TActorIterator<AInteractionNetworkTestPawn> It(ServerWorld); It; ++It)
			if (It->GetController() && !It->IsLocallyControlled())
				ServerPawn = *It;
		if (!ServerPawn)
			return false;
		if (State->Stage == 0)
		{
			State->ServerItem = ServerWorld->SpawnActor<AInteractionNetworkTestItem>(ServerPawn->Slot->GetComponentLocation(), FRotator::ZeroRotator);
			State->Stage = 1;
		}
		AInteractionNetworkTestItem* ClientItem = nullptr;
		for (TActorIterator<AInteractionNetworkTestItem> It(ClientWorld); It; ++It)
			ClientItem = *It;
		if (!ClientItem || !State->ServerItem.IsValid())
			return false;
		if (State->Stage == 1)
		{
			Test->TestTrue(TEXT("Client owns its replicated pawn"), ClientPawn->IsLocallyControlled() && !ClientPawn->HasAuthority());
			ClientPawn->Slot->RequestInteraction(ClientItem->Point);
			State->Stage = 2;
		}
		else if (State->Stage == 2)
		{
			if (!State->ServerItem->Point->GetAttachmentState().IsWeld
				|| !ClientItem->Point->GetAttachmentState().IsWeld
				|| !ServerPawn->Slot->GetAttachedInteractionPoint()
				|| !ClientPawn->Slot->GetAttachedInteractionPoint())
				return false;
			Test->TestTrue(TEXT("Request RPC resolves the server's point"), ServerPawn->Slot->GetRequestedInteractionPoint() == State->ServerItem->Point);
			Test->TestTrue(TEXT("Replicated master resolves the client's slot"), ClientItem->Point->GetMasterPoint() == ClientPawn->Slot);
			Test->TestTrue(TEXT("Replicated interface resolves the client's point"), ClientPawn->Slot->GetRequestedInteractionPoint() == ClientItem->Point);
			ClientPawn->Slot->RequestInteraction(nullptr);
			State->Stage = 3;
		}
		else if (State->Stage == 3)
		{
			if (ServerPawn->Slot->GetRequestedInteractionPoint()
				|| ClientPawn->Slot->GetRequestedInteractionPoint()
				|| ClientItem->Point->GetMasterPoint()
				|| ClientItem->IsAttached()
				|| ClientItem->IsAttaching())
				return false;
			Test->TestNull(TEXT("Release clears the client's actual occupancy"), ClientPawn->Slot->GetAttachedInteractionPoint());
			Test->TestNull(TEXT("Release clears the server's master"), State->ServerItem->Point->GetMasterPoint());
			ClientPawn->Slot->RequestInteraction(ClientItem->Point);
			State->Stage = 4;
		}
		else if (State->Stage == 4)
		{
			if (!State->ServerItem->Point->GetAttachmentState().IsWeld || !ClientItem->Point->GetAttachmentState().IsWeld)
				return false;
			State->ServerItem->CallDetach();
			State->Stage = 5;
		}
		else if (State->Stage == 5)
		{
			if (ClientPawn->Slot->GetRequestedInteractionPoint()
				|| ClientPawn->Slot->GetAttachedInteractionPoint()
				|| ClientItem->Point->GetMasterPoint()
				|| ClientItem->IsAttached()
				|| ClientItem->IsAttaching())
				return false;
			ClientPawn->Slot->RequestInteraction(ClientItem->Point);
			State->Stage = 6;
		}
		else if (State->Stage == 6)
		{
			if (!State->ServerItem->Point->GetAttachmentState().IsWeld || !ClientItem->Point->GetAttachmentState().IsWeld)
				return false;
			Test->TestTrue(TEXT("Replicated request revision permits a new grab after forced release"),
				ServerPawn->Slot->GetRequestedInteractionPoint() == State->ServerItem->Point);
			return true;
		}
		return false;
	}

private:
	FAutomationTestBase* Test;
	TSharedRef<FInteractionNetworkPIEState> State;
};

class FRestoreInteractionNetworkPIE : public IAutomationLatentCommand
{
public:
	FRestoreInteractionNetworkPIE(FAutomationTestBase* InTest, TSharedRef<FInteractionNetworkPIEState> InState)
		: Test(InTest), State(InState) {}

	virtual bool Update() override
	{
		if (GEditor->PlayWorld && FPlatformTime::Seconds() < State->Deadline + 10.)
			return false;
		Test->TestNull(TEXT("Network PIE shuts down"), GEditor->PlayWorld);
		State->PlaySettings.Reset();
		return true;
	}

private:
	FAutomationTestBase* Test;
	TSharedRef<FInteractionNetworkPIEState> State;
};

class FCheckPalmPIE : public IAutomationLatentCommand
{
	FAutomationTestBase* Test;
	TSharedRef<FInteractionNetworkPIEState> State;
	TWeakObjectPtr<APalmNetworkPawn> Owner;
	bool bDedicated;

	bool Check(APalmNetworkPawn* Pawn, APalmNetworkItem* Item, bool bHeld)
	{
		const auto* Defaults = LoadClass<AVRPlayer>(nullptr, TEXT("/Game/Player/BP_VRPlayer.BP_VRPlayer_C"))->GetDefaultObject<AVRPlayer>();
		auto* XR = Defaults->LeftPalmAnimator->PreviewHand.Get();
		auto* Body = Defaults->GetMesh()->GetSkeletalMeshAsset();
		if (!Pawn->Palm->PreviewHand)
		{
			Pawn->Palm->FreeHand = Defaults->LeftPalmAnimator->FreeHand;
			if (!XR || !Pawn->Palm->FreeHand.Channels.IsValidIndex(2))
				return false;
			Pawn->Palm->PreviewHand = XR;
			PalmFixture::Populate(Pawn->Palm->FreeHand, XR, true, false);
			Item->Grip->SetSkeletalMeshAsset(XR);
			Item->Grip->HandPose.Channels = {Pawn->Palm->FreeHand.Channels[2]};
			PalmFixture::Populate(Item->Grip->HandPose, XR, true, true);
		}
		auto* PC = Pawn->GetWorld()->GetFirstPlayerController();
		auto* Input = PC ? Cast<UEnhancedPlayerInput>(PC->PlayerInput) : nullptr;
		if (Input)
		{
			Input->InjectInputForAction(Pawn->Palm->FreeHand.Channels[2].InputAction, FInputActionValue(1.f));
			Input->ProcessInputStack({}, .1f, false);
		}
		{
			auto* Empty = NewObject<UPalmAnimator>(Pawn);
			Empty->PreviewHand = XR;
			Empty->SetSlot(Pawn->Slot);
			TGuardValue<TObjectPtr<UAnimSequence>> EmptyGrip(Item->Grip->HandPose.BasePose, nullptr);
			Test->TestEqual(TEXT("Empty hand passes through on each peer"), Empty->Sample(Body, 1.f).Weight, 0.f);
		}
		Palm::FSet Expected;
		Expected.Bind(bHeld ? Item->Grip->HandPose : Pawn->Palm->FreeHand, XR, Body, true);
		if (Expected.Signals.IsEmpty())
			return false;
		const bool bLocalInput = Input && Pawn->IsLocallyControlled();
		if (bLocalInput)
			Expected.Signals.Last() = {1.f, 1.f};
		const auto ExpectedFrame = Expected.Sample(bLocalInput);
		const auto& Actual = Pawn->Palm->Sample(Body, 1.f);
		if (ExpectedFrame.Weight != 1.f || Actual.Weight != 1.f)
			return false;
		for (int32 I = 0; I < Palm::BoneCount; ++I)
			if (ExpectedFrame.Pose.Local[I].AngularDistance(Actual.Pose.Local[I]) > .001)
				return false;
		return true;
	}

public:
	FCheckPalmPIE(FAutomationTestBase* InTest, TSharedRef<FInteractionNetworkPIEState> InState, bool Dedicated)
		: Test(InTest), State(InState), bDedicated(Dedicated) {}

	bool Update() override
	{
		if (FPlatformTime::Seconds() > State->Deadline)
		{
			Test->AddError(FString::Printf(TEXT("Palm network stage %d timed out"), State->Stage));
			return true;
		}
		UWorld* Server = nullptr;
		TArray<UWorld*> Worlds;
		for (const auto& Context : GEngine->GetWorldContexts())
			if (Context.WorldType == EWorldType::PIE && Context.World() && Context.World()->HasBegunPlay())
			{
				auto* World = Context.World();
				if (World->GetNetMode() == (bDedicated ? NM_DedicatedServer : NM_ListenServer))
					Server = World;
				if (World->GetNetMode() == NM_Client)
					Worlds.Add(World);
			}
		if (!Server || Worlds.IsEmpty())
			return false;
		if (!Owner.IsValid())
		{
			auto* PC = Worlds[0]->GetFirstPlayerController();
			if (!PC || !PC->GetPawn() || PC->GetPawn() != PC->AcknowledgedPawn)
				return false;
			Owner = CastChecked<APalmNetworkPawn>(PC->GetPawn());
			State->ServerItem = Server->SpawnActor<APalmNetworkItem>();
		}
		TActorIterator<APalmNetworkItem> LocalItem(Owner->GetWorld());
		if (!LocalItem)
			return false;
		if (State->Stage == 0)
		{
			Owner->Slot->RequestInteraction(LocalItem->Point);
			State->Stage = 1;
			return false;
		}
		if (State->Stage == 1)
		{
			if (!State->ServerItem->Point->GetAttachmentState().IsWeld)
				return false;
			GEditor->RequestLateJoin();
			State->Stage = 2;
			return false;
		}
		if (Worlds.Num() < 2)
			return false;
		Worlds.Add(Server);
		for (auto* World : Worlds)
		{
			TActorIterator<APalmNetworkItem> Item(World);
			if (!Item)
				return false;
			if (State->Stage == 2)
			{
				auto* Slot = Item->Point->GetAttachmentState().MasterPoint.Get();
				if (!Slot || !Slot->IsWeldedTo(Item->Point))
					return false;
				auto* Pawn = CastChecked<APalmNetworkPawn>(Slot->GetOwner());
				Test->TestTrue(TEXT("Local pressure and remote base during late join"), Check(Pawn, *Item, true));
			}
			else
			{
				if (Item->Point->GetAttachmentState().MasterPoint || Item->IsAttached())
					return false;
				for (TActorIterator<APalmNetworkPawn> Pawn(World); Pawn; ++Pawn)
					if (Pawn->Palm->PreviewHand)
						Test->TestTrue(TEXT("Remote and local release"), Check(*Pawn, *Item, false));
			}
		}
		if (State->Stage == 3)
			return true;
		Owner->Slot->RequestInteraction(nullptr);
		State->Stage = 3;
		return false;
	}
};

bool QueuePalmPIE(FAutomationTestBase* Test, bool bDedicated)
{
	auto* World = FAutomationEditorCommonUtils::CreateNewMap();
	World->GetWorldSettings()->DefaultGameMode = APalmNetworkMode::StaticClass();
	auto State = MakeShared<FInteractionNetworkPIEState>();
	State->PlaySettings.Emplace(bDedicated ? PIE_Client : PIE_ListenServer, bDedicated ? 1 : 2, bDedicated);
	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	FAutomationTestFramework::Get().EnqueueLatentCommand(MakeShared<FCheckPalmPIE>(Test, State, bDedicated));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	FAutomationTestFramework::Get().EnqueueLatentCommand(MakeShared<FRestoreInteractionNetworkPIE>(Test, State));
	return true;
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FPalmListen, "VRShooter.Palms.Network.Listen",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FPalmListen::RunTest(const FString&) { return QueuePalmPIE(this, false); }

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FPalmDedicated, "VRShooter.Palms.Network.Dedicated",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FPalmDedicated::RunTest(const FString&) { return QueuePalmPIE(this, true); }

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FInteractionNetworkPIETest, "VRShooter.Interaction.NetworkTransport.PIE",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FInteractionNetworkPIETest::RunTest(const FString& Parameters)
{
	UWorld* World = FAutomationEditorCommonUtils::CreateNewMap();
	World->GetWorldSettings()->DefaultGameMode = AInteractionNetworkTestGameMode::StaticClass();
	const TSharedRef<FInteractionNetworkPIEState> State = MakeShared<FInteractionNetworkPIEState>();
	State->PlaySettings.Emplace(PIE_ListenServer, 2);
	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	FAutomationTestFramework::Get().EnqueueLatentCommand(MakeShared<FCheckInteractionNetworkPIE>(this, State));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	FAutomationTestFramework::Get().EnqueueLatentCommand(MakeShared<FRestoreInteractionNetworkPIE>(this, State));
	return true;
}

#endif
