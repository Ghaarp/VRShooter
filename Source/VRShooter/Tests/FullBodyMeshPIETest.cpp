#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "Tests/RoomScaleTestTypes.h"
#include "Tests/BodySupportFixture.h"
#include "Player/Component/Locomotion/LocomotionComponent.h"
#include "Player/Component/IK/LegsIKComponent.h"
#include "Player/Component/IK/VRBodyMeshComponent.h"
#include "Player/Component/VRController/VRPoseReplicatorComponent.h"
#include "Camera/CameraComponent.h"
#include "Animation/AnimInstance.h"
#include "Camera/CameraTypes.h"
#include "Components/BoxComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Editor.h"
#include "Engine/NetDriver.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerStart.h"
#include "GameFramework/PlayerState.h"
#include "GameFramework/WorldSettings.h"
#include "Tests/ScopedPIESettings.h"
#include "Tests/AutomationEditorCommon.h"
#include "UObject/UnrealType.h"

namespace
{
constexpr double GroundZ = -100.;

struct FBodyMeshPIEState
{
	FAutomationTestBase* Test;
	TOptional<FScopedPIESettings> PlaySettings;
	double Deadline = FPlatformTime::Seconds() + 90.;
	double Started = 0.;
	double StepInstalledAt = 0.;
	bool bSawSmoothing = false;
	int32 SmoothedAnchorSamples = 0;
	double MaxSmoothedAnchorError = 0.;
	double MaxObserverPoseError = 0.;
	double MaxServerPoseError = 0.;
	double MaxObserverSocketOffset = 0.;
	double MaxServerSocketOffset = 0.;
	int32 ServerPoseSamples = 0;
	double MaxRemoteSweepShift = 0.;
	int32 RemoteSweepSamples = 0;
	bool bSawSpeed = false;
	bool bSawAnimatedSpeed = false;
};

class FCheckBodyMeshPIE : public IAutomationLatentCommand
{
public:
	explicit FCheckBodyMeshPIE(TSharedRef<FBodyMeshPIEState> InState) : State(InState) {}
	virtual bool Update() override
	{
		if (FPlatformTime::Seconds() > State->Deadline)
		{
			State->Test->AddError(TEXT("Native body mesh PIE timed out."));
			return true;
		}
		TArray<UWorld*> Clients;
		UWorld* ServerWorld = nullptr;
		for (const FWorldContext& Context : GEngine->GetWorldContexts())
			if (UWorld* World = Context.World(); Context.WorldType == EWorldType::PIE && World && World->HasBegunPlay())
			{
				if (World->GetNetMode() == NM_Client)
					Clients.Add(World);
				else
					ServerWorld = World;
			}
		if (Clients.Num() < 2 || !ServerWorld)
			return false;
		APlayerController* Controller = Clients[0]->GetFirstPlayerController();
		AVRPlayer* Owner = Controller ? Cast<AVRPlayer>(Controller->GetPawn()) : nullptr;
		if (!Owner || !Owner->GetPlayerState() || Controller->AcknowledgedPawn != Owner)
			return false;
		const auto FindPeer = [Owner](UWorld* World) -> AVRPlayer*
		{
			for (TActorIterator<AVRPlayer> It(World); It; ++It)
				if (It->GetPlayerState() && It->GetPlayerState()->GetPlayerId() == Owner->GetPlayerState()->GetPlayerId())
					return *It;
			return nullptr;
		};
		AVRPlayer* Server = FindPeer(ServerWorld);
		AVRPlayer* Observer = FindPeer(Clients[1]);
		if (!Server || !Observer)
			return false;
		if (State->StepInstalledAt > 0.)
		{
			if (Owner->GetWorld()->GetTimeSeconds() - State->StepInstalledAt < 1.5)
				return false;
			const auto* ServerIK = Server->FindComponentByClass<ULegsIKComponent>();
			if (!State->Test->TestNotNull(TEXT("Server calculator"), ServerIK))
				return true;
			for (const AVRPlayer* Peer : {Server, Observer})
			{
				const auto* IK = Peer->FindComponentByClass<ULegsIKComponent>();
				if (!State->Test->TestNotNull(TEXT("Peer has a leg calculator"), IK))
					return true;
				BodySupportFixture::CheckFeet(*State->Test, *Peer, *IK, GroundZ);
				if (Peer == Observer)
				{
					State->Test->TestTrue(TEXT("Authority and proxy agree on settled support"),
						FMath::IsNearlyEqual(ServerIK->GetLastViewSupportZ(), IK->GetLastViewSupportZ(), 0.02));
					for (bool bLeft : {true, false})
						State->Test->TestTrue(TEXT("Matched foot targets agree before alignment"),
							FMath::IsNearlyEqual(ServerIK->GetLastSweep(bLeft).RequestedZ, IK->GetLastSweep(bLeft).RequestedZ, 0.02));
				}
			}
			return true;
		}
		for (const AVRPlayer* Peer : {Server, Observer})
		{
			const auto* IK = Peer->FindComponentByClass<ULegsIKComponent>();
			if (IK && IK->GetLegSolveCount() > 0)
			{
				for (bool bLeft : {true, false})
				{
					const FLegSweep& Sample = IK->GetLastSweep(bLeft);
					State->MaxRemoteSweepShift = FMath::Max(State->MaxRemoteSweepShift,
						FVector::Dist2D(Sample.AnimatedAnkle, Sample.AnkleTarget));
				}
				++State->RemoteSweepSamples;
			}
		}
		if (State->Started == 0.)
		{
			State->Started = Owner->GetWorld()->GetTimeSeconds();
			FPacketSimulationSettings Packets;
			Packets.PktLag = 60;
			Owner->GetWorld()->GetNetDriver()->SetPacketSimulationSettings(Packets);
		}
		const double Elapsed = Owner->GetWorld()->GetTimeSeconds() - State->Started;
		if (Elapsed < 2.)
			Owner->AddMovementInput(FVector::ForwardVector);
		const FVector VisualOffset = Observer->GetMesh()->GetRelativeLocation() - Observer->GetBaseTranslationOffset();
		State->bSawSmoothing |= VisualOffset.Size() > 1.;
		if (VisualOffset.Size2D() > 1. && Observer->GetVRPoseReplicator()->HasRemotePose())
		{
			const auto Socket = Observer->GetVRViewPoint();
			const auto* Mesh = Observer->GetVRBodyMesh();
			if (Socket.bIsSocketFound && Mesh->GetBodyPoseFrame() != MAX_uint64)
			{
				FMinimalViewInfo View;
				Observer->GetCamera()->GetCameraView(0.1f, View);
				const FVector SmoothedCenter = Observer->GetActorTransform().TransformPosition(VisualOffset);
				const double CameraError = FVector::Dist2D(SmoothedCenter, View.Location);
				const double SocketError = FVector::Dist2D(View.Location, Socket.SocketTransform.GetLocation());
				const double PoseError = FVector::Dist2D(Mesh->GetUncenteredBodyViewLocation(), Socket.SocketTransform.GetLocation());
				State->MaxSmoothedAnchorError = FMath::Max(State->MaxSmoothedAnchorError, CameraError);
				State->MaxObserverPoseError = FMath::Max(State->MaxObserverPoseError, PoseError);
				State->MaxObserverSocketOffset = FMath::Max(State->MaxObserverSocketOffset, SocketError);
				++State->SmoothedAnchorSamples;
			}
		}
		const auto ServerSocket = Server->GetVRViewPoint();
		const auto* ServerMesh = Server->GetVRBodyMesh();
		if (Elapsed < 2. && ServerSocket.bIsSocketFound && ServerMesh->GetBodyPoseFrame() != MAX_uint64)
		{
			const FVector Published = ServerSocket.SocketTransform.GetLocation();
			const double PoseError = FVector::Dist2D(ServerMesh->GetUncenteredBodyViewLocation(), Published);
			State->MaxServerPoseError = FMath::Max(State->MaxServerPoseError, PoseError);
			State->MaxServerSocketOffset = FMath::Max(State->MaxServerSocketOffset, FVector::Dist2D(Server->GetActorLocation(), Published));
			++State->ServerPoseSamples;
		}
		State->bSawSpeed |= Owner->FindComponentByClass<ULocomotionComponent>()->GetSpeed() > 30.f
			&& Server->FindComponentByClass<ULocomotionComponent>()->GetSpeed() > 30.f
			&& Observer->FindComponentByClass<ULocomotionComponent>()->GetSpeed() > 30.f;
		bool bAnimationMoving = true;
		for (AVRPlayer* Peer : {Owner, Server, Observer})
		{
			UAnimInstance* Animation = Peer->GetMesh()->GetAnimInstance();
			const FFloatProperty* Speed = Animation ? FindFProperty<FFloatProperty>(Animation->GetClass(), TEXT("Speed")) : nullptr;
			bAnimationMoving &= Speed && Speed->GetPropertyValue_InContainer(Animation) > 30.f;
		}
		State->bSawAnimatedSpeed |= bAnimationMoving;
		if (Elapsed < 4.)
			return false;
		State->Test->TestTrue(TEXT("The visible native mesh was network-smoothed"), State->bSawSmoothing);
		State->Test->AddInfo(FString::Printf(TEXT("Smoothed horizontal anchor samples: %d, maximum error: %.5f cm"),
			State->SmoothedAnchorSamples, State->MaxSmoothedAnchorError));
		State->Test->TestTrue(TEXT("The remote camera follows the visually smoothed capsule"),
			State->SmoothedAnchorSamples > 0 && State->MaxSmoothedAnchorError < 0.02);
		State->Test->AddInfo(FString::Printf(TEXT("Maximum observer and server socket offsets: %.3f and %.3f cm; pose errors: %.5f and %.5f cm"),
			State->MaxObserverSocketOffset, State->MaxServerSocketOffset, State->MaxObserverPoseError, State->MaxServerPoseError));
		State->Test->TestTrue(TEXT("The simulated proxy preserves the Body socket XY during smoothing"),
			State->SmoothedAnchorSamples > 0 && State->MaxObserverPoseError < 0.02 && State->MaxObserverSocketOffset > 0.1);
		State->Test->TestTrue(TEXT("The remote authority copy preserves the Body socket XY"),
			State->ServerPoseSamples > 0 && State->MaxServerPoseError < 0.02 && State->MaxServerSocketOffset > 0.1);
		State->Test->TestTrue(TEXT("Remote sweeps use their own uncentered animated ankles"),
			State->RemoteSweepSamples > 0 && State->MaxRemoteSweepShift < 0.1);
		State->Test->TestTrue(TEXT("Real player locomotion receives velocity on every peer"), State->bSawSpeed);
		State->Test->TestTrue(TEXT("Actual AnimBP receives movement speed on every peer"), State->bSawAnimatedSpeed);
		State->Test->TestTrue(TEXT("Native body movement converges"), FVector::Dist(Owner->GetActorLocation(), Observer->GetActorLocation()) < 8.);
		for (AVRPlayer* Peer : {Owner, Server, Observer})
		{
			State->Test->TestTrue(TEXT("VR peer uses its pawn template rates"), BodySupportFixture::UsesTemplateRates(*Peer));
			TInlineComponentArray<USkeletalMeshComponent*> Meshes(Peer);
			State->Test->TestEqual(TEXT("Only one skeletal body component exists"), Meshes.Num(), 1);
			State->Test->TestTrue(TEXT("Body alias is the CMC mesh"), Peer->GetFullBodyMesh() == Peer->GetMesh());
			State->Test->TestNotNull(TEXT("The real locomotion AnimBP runs on the native mesh"), Peer->GetMesh()->GetAnimInstance());
			FMinimalViewInfo View;
			Peer->GetCamera()->GetCameraView(0.1f, View);
			const auto ViewPoint = Peer->GetVRViewPoint();
			if (State->Test->TestTrue(TEXT("Real camera has an authored view socket"), ViewPoint.bIsSocketFound))
			{
				State->Test->TestTrue(TEXT("The presented body socket height matches the camera on each peer"),
					FMath::IsNearlyEqual(View.Location.Z, ViewPoint.SocketTransform.GetLocation().Z, 0.02));
				if (Peer == Owner)
				{
					State->Test->TestTrue(TEXT("The local body socket matches the camera in XY"),
						FVector::Dist2D(View.Location, ViewPoint.SocketTransform.GetLocation()) < 0.02);
					State->Test->TestTrue(TEXT("The owning view uses the collision capsule's XY"),
						FVector::Dist2D(View.Location, Owner->GetActorLocation()) < 0.02);
				}
			}
		}
		for (AVRPlayer* Peer : {Owner, Server, Observer})
		{
			const auto* IK = Peer->FindComponentByClass<ULegsIKComponent>();
			if (!State->Test->TestNotNull(TEXT("Peer has a leg calculator"), IK))
				return true;
			BodySupportFixture::AddStep(*Peer, *IK, GroundZ, false);
		}
		Server->ForceNetUpdate();
		State->StepInstalledAt = Owner->GetWorld()->GetTimeSeconds();
		return false;
	}
private:
	TSharedRef<FBodyMeshPIEState> State;
};


bool QueueBodyMeshPIE(FAutomationTestBase* Test, bool bDedicated)
{
	UClass* PlayerClass = LoadClass<AVRPlayer>(nullptr, TEXT("/Game/Player/BP_VRPlayer.BP_VRPlayer_C"));
	if (!Test->TestNotNull(TEXT("Migrated player Blueprint loads"), PlayerClass))
		return false;
	UWorld* World = FAutomationEditorCommonUtils::CreateNewMap();
	World->GetWorldSettings()->DefaultGameMode = ABodyMeshTestGameMode::StaticClass();
	AActor* Floor = World->SpawnActor<AActor>();
	UBoxComponent* Box = NewObject<UBoxComponent>(Floor);
	Floor->AddInstanceComponent(Box);
	Floor->SetRootComponent(Box);
	Box->SetBoxExtent(FVector(5000., 5000., 50.));
	Box->SetCollisionProfileName(TEXT("BlockAll"));
	Box->SetWorldLocation(FVector(0., 0., GroundZ - 50.));
	Box->SetMobility(EComponentMobility::Static);
	Box->RegisterComponent();
	for (int32 Index = 0; Index < 3; ++Index)
		World->SpawnActor<APlayerStart>(FVector(0., Index * 600., 0.), FRotator::ZeroRotator);
	const TSharedRef<FBodyMeshPIEState> State = MakeShared<FBodyMeshPIEState>();
	State->Test = Test;
	State->PlaySettings.Emplace(bDedicated ? PIE_Client : PIE_ListenServer, bDedicated ? 2 : 3, bDedicated);
	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	FAutomationTestFramework::Get().EnqueueLatentCommand(MakeShared<FCheckBodyMeshPIE>(State));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	FAutomationTestFramework::Get().EnqueueLatentCommand(MakeShared<FFunctionLatentCommand>([State]() { State->PlaySettings.Reset(); return true; }));
	return true;
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFullBodyMeshDedicatedTest, "VRShooter.Movement.BodyMesh.DedicatedPIE",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FFullBodyMeshDedicatedTest::RunTest(const FString& Parameters) { return QueueBodyMeshPIE(this, true); }

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFullBodyMeshListenTest, "VRShooter.Movement.BodyMesh.ListenPIE",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FFullBodyMeshListenTest::RunTest(const FString& Parameters) { return QueueBodyMeshPIE(this, false); }

#endif
