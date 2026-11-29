#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS

#include "Components/BoxComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Editor.h"
#include "Engine/NetDriver.h"
#include "EngineUtils.h"
#include "GameFramework/WorldSettings.h"
#include "Items/ItemCube.h"
#include "Items/Revolver/BasicRevolver.h"
#include "Items/Rifle/MagazineWell.h"
#include "Items/Rifle/Rifle.h"
#include "Items/Rifle/RifleMagazine.h"
#include "NiagaraComponent.h"
#include "PhysicsEngine/BodyInstance.h"
#include "PhysicsEngine/ConstraintInstance.h"
#include "Tests/AutomationEditorCommon.h"
#include "Tests/InventoryTestTypes.h"
#include "Tests/ScopedPIESettings.h"
#include "VFX/NiagaraBulletTracer.h"
#include "UObject/UnrealType.h"

namespace
{
TArray<ANiagaraBulletTracer*> GetShotTracers(AFirearm& Firearm)
{
	TArray<ANiagaraBulletTracer*> Tracers;
	for (TActorIterator<ANiagaraBulletTracer> It(Firearm.GetWorld()); It; ++It)
		if (It->GetOwner() == &Firearm)
			Tracers.Add(*It);
	return Tracers;
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FRifleCycleNetworkPIETest, "VRShooter.Interaction.Rifle.CycleNetworkPIE",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FRifleCycleNetworkPIETest::RunTest(const FString& Parameters)
{
	UWorld* Map = FAutomationEditorCommonUtils::CreateNewMap();
	Map->GetWorldSettings()->DefaultGameMode = AInventoryTestGameMode::StaticClass();
	auto Settings = MakeShared<FScopedPIESettings>(PIE_ListenServer, 3);
	const double Deadline = FPlatformTime::Seconds() + 60.;
	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	auto Check = [this, Deadline, Stage = 0, Endpoint = FVector::ZeroVector, ImpactDirection = FVector::ZeroVector,
		ObserverTimes = TArray<double>(),
		PoolShotInterval = 0., LastObservedSchedule = -1., StopTime = -1., SecondConfirmationTime = -1., ShotsAtStop = 0,
		bPredictedSecond = false,
		ServerStarts = TMap<const ANiagaraBulletTracer*, FVector>()]() mutable
	{
		if (FPlatformTime::Seconds() > Deadline)
		{
			AddError(FString::Printf(TEXT("Rifle cycle timed out at stage %d"), Stage));
			return true;
		}
		UWorld* Server = nullptr;
		TArray<UWorld*> Clients;
		for (const FWorldContext& Context : GEngine->GetWorldContexts())
		{
			UWorld* World = Context.World();
			if (Context.WorldType != EWorldType::PIE || !World || !World->HasBegunPlay())
				continue;
			if (World->GetNetMode() == NM_ListenServer)
				Server = World;
			else if (World->GetNetMode() == NM_Client)
				Clients.Add(World);
		}
		if (!Server || Clients.Num() != 2)
			return false;
		if (Stage == 0)
		{
			AInventoryTestPawn* Holder = nullptr;
			for (TActorIterator<AInventoryTestPawn> It(Server); It; ++It)
				if (It->GetController() && !It->IsLocallyControlled())
					Holder = *It;
			if (!Holder)
				return false;
			auto* Class = LoadClass<ARifle>(nullptr, TEXT("/Game/Items/Weapons/BlockoutRifle/BP_Rifle.BP_Rifle_C"));
			ARifle* Rifle = Server->SpawnActor<ARifle>(Class, Holder->GetActorLocation(), FRotator::ZeroRotator);
			if (!TestNotNull(TEXT("Server rifle spawned"), Rifle))
				return true;
			Holder->Hand->SetRequestedInteractionPoint(TScriptInterface<IInteractableSlavePoint>(Rifle->GetMainPoint()->_getUObject()), true);
			auto* MagazineClass = LoadClass<ARifleMagazine>(nullptr, TEXT("/Game/Items/Weapons/BlockoutRifle/BP_RifleMagazine.BP_RifleMagazine_C"));
			if (!TestNotNull(TEXT("Magazine Blueprint"), MagazineClass))
				return true;
			auto* Magazine = Server->SpawnActor<ARifleMagazine>(MagazineClass);
			if (!TestNotNull(TEXT("Server magazine spawned"), Magazine))
				return true;
			// Leave a chambered round after the burst so release is the reason prediction stops.
			const auto* Rounds = FindFProperty<FIntProperty>(MagazineClass, TEXT("RoundsRemaining"));
			if (!TestNotNull(TEXT("Magazine round count property"), Rounds))
				return true;
			Rounds->SetPropertyValue_InContainer(Magazine, 5);
			auto* Anchor = Magazine->GetInsertionPoint();
			if (!TestNotNull(TEXT("Authored insertion point"), Anchor))
				return true;
			Rifle->GetMagazineWell()->SetRequestedInteractionPoint(TScriptInterface<IInteractableSlavePoint>(Anchor), true);
			++Stage;
			return false;
		}
		TActorIterator<ARifle> Authority(Server);
		UWorld* Client = nullptr;
		ARifle* ObservedRifle = nullptr;
		for (UWorld* World : Clients)
			if (TActorIterator<ARifle> Rifle(World); Rifle && IsValid(Rifle->GetOwner()))
			{
				if (Rifle->HasLocalNetOwner())
					Client = World;
				else
					ObservedRifle = *Rifle;
			}
		if (!Client || !ObservedRifle)
			return false;
		TActorIterator<ARifle> Replica(Client);
		TActorIterator<ARifleMagazine> Magazine(Client);
		if (!Authority || !Replica || !Magazine)
			return false;
		auto* Holder = Cast<AInventoryTestPawn>(Replica->GetOwner());
		if (!Holder || !Holder->IsLocallyControlled() || !Replica->GetMagazineWell()->GetSeatedMagazine())
			return false;
		const double ObserverNow = ObservedRifle->GetWorld()->GetTimeSeconds();
		if (ObservedRifle->GetShootComponent()->NextObservedShotTime > LastObservedSchedule)
		{
			LastObservedSchedule = ObservedRifle->GetShootComponent()->NextObservedShotTime;
			ObserverTimes.Add(LastObservedSchedule - ObservedRifle->GetShootComponent()->GetShotInterval());
			AddInfo(FString::Printf(TEXT("Observer shot %d at %.3f s (unconfirmed visuals: %d)"),
				ObserverTimes.Num(), ObserverTimes.Last(), ObservedRifle->GetShootComponent()->UnconfirmedVisualShots));
			if (ObserverTimes.Num() == 2)
				bPredictedSecond = ObservedRifle->GetShootComponent()->UnconfirmedVisualShots > 0;
		}
		if (bPredictedSecond && SecondConfirmationTime < 0. && ObservedRifle->GetShootComponent()->bBurstActive
			&& ObservedRifle->GetShootComponent()->UnconfirmedVisualShots == 0)
		{
			SecondConfirmationTime = ObserverNow;
			AddInfo(FString::Printf(TEXT("Late confirmation consumed %.0f ms after observer shot 2"),
				(SecondConfirmationTime - ObserverTimes[1]) * 1000.));
		}
		if (Stage == 1)
		{
			// Keep the jitter window shorter than one shot interval, independent of asset tuning.
			PoolShotInterval = Replica->GetShootComponent()->GetShotInterval();
			for (ARifle* Rifle : {*Authority, *Replica, ObservedRifle})
				Rifle->GetShootComponent()->RoundsPerMinute = 120.f;
			// Supply a measured rear pose. RiflePhysicalBolt covers producing it with a physical hand.
			auto* Mesh = CastChecked<USkeletalMeshComponent>(Authority->GetRootComponent());
			auto* Joint = Mesh->FindConstraintInstance(TEXT("BoltSlide"));
			FBodyInstance* Bolt = Mesh->GetBodyInstance(TEXT("bolt"));
			const FTransform Parent = Mesh->GetBodyInstance(TEXT("root"))->GetUnrealWorldTransform();
			FTransform Pose = Bolt->GetUnrealWorldTransform();
			Pose.AddToTranslation(-Parent.TransformVectorNoScale(Joint->PriAxis2) * (2. * Joint->GetLinearLimit()));
			Bolt->SetBodyTransform(Pose, ETeleportType::TeleportPhysics);
			Authority->Tick(0.f);
			if (!TestTrue(TEXT("Server processes the manual rear crossing"), Authority->HasChamberedRound()))
				return true;
			++Stage;
		}
		else if (Stage == 2)
		{
			const auto* Grip = Cast<UInteractionPoint>(Replica->GetMainPoint()->_getUObject());
			if (!Replica->CanFire()
				|| Magazine->GetRoundsRemaining() != 4
				|| !Authority->CanFire()
				|| !Grip->GetAttachmentState().IsWeld
				|| !Holder->Hand->IsWeldedTo(Grip))
				return false;
			FTransform ServerMuzzle;
			if (!TestTrue(TEXT("Authority has the authored muzzle socket"), Authority->GetShootComponent()->TryGetMuzzleTransform(ServerMuzzle)))
				return true;
			ImpactDirection = ServerMuzzle.GetUnitAxis(EAxis::X);
			const FVector CubeLocation = ServerMuzzle.GetLocation() + ImpactDirection * 250.;
			TActorIterator<AItemCube> ServerCube(Server);
			if (!ServerCube)
			{
				auto* CubeClass = LoadClass<AItemCube>(nullptr, TEXT("/Game/Items/BP_Cube.BP_Cube_C"));
				if (!TestNotNull(TEXT("Cube Blueprint"), CubeClass))
					return true;
				return !TestNotNull(TEXT("Server cube spawned"), Server->SpawnActor<AItemCube>(CubeClass, CubeLocation, FRotator::ZeroRotator));
			}
			TActorIterator<AItemCube> ShooterCube(Client);
			TActorIterator<AItemCube> ObserverCube(ObservedRifle->GetWorld());
			if (!ShooterCube || !ObserverCube)
				return false;
			for (auto* Cube : {*ServerCube, *ShooterCube, *ObserverCube})
			{
				auto* Body = CastChecked<UPrimitiveComponent>(Cube->GetRootComponent());
				if (!TestTrue(TEXT("Cube simulates and blocks the shot trace"), Body->IsSimulatingPhysics()
					&& Body->GetCollisionResponseToChannel(ECC_Visibility) == ECR_Block))
					return true;
				Body->SetEnableGravity(false);
				const FVector CenterOffset = Body->Bounds.Origin - Cube->GetActorLocation();
				Cube->SetActorLocation(CubeLocation - CenterOffset, false, nullptr, ETeleportType::TeleportPhysics);
				Body->SetPhysicsLinearVelocity(FVector::ZeroVector);
			}
			FHitResult CubeHit;
			if (!TestTrue(TEXT("Server muzzle ray reaches the test cube"),
				Authority->GetShootComponent()->TraceShot(ServerMuzzle, ImpactDirection, CubeHit) && CubeHit.GetActor() == *ServerCube))
				return true;
			auto* Mesh = CastChecked<USkeletalMeshComponent>(Replica->GetRootComponent());
			if (!TestTrue(TEXT("Replica has the authored muzzle socket"), Mesh->DoesSocketExist(TEXT("Muzzle"))))
				return true;
			const FTransform Muzzle = Mesh->GetSocketTransform(TEXT("Muzzle"));
			const FVector Start = Muzzle.GetLocation();
			const FVector Forward = Muzzle.GetUnitAxis(EAxis::X);
			Endpoint = Start + Forward * 95.;

			// Only the firing client has this obstruction.
			auto* Target = Client->SpawnActor<AActor>();
			auto* Box = NewObject<UBoxComponent>(Target);
			Target->SetRootComponent(Box);
			Box->SetBoxExtent(FVector(5., 20., 20.));
			Box->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
			Box->SetCollisionResponseToAllChannels(ECR_Ignore);
			Box->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
			Box->SetWorldLocationAndRotation(Start + Forward * 100., Muzzle.GetRotation());
			Box->RegisterComponent();

			const auto ClientPool = GetShotTracers(**Replica);
			for (auto* Tracer : GetShotTracers(**Authority))
				ServerStarts.Add(Tracer, Tracer->GetActorLocation());
			if (!TestTrue(TEXT("Both worlds have matching preallocated tracer pools"),
				!ClientPool.IsEmpty() && ClientPool.Num() == ServerStarts.Num()))
				return true;
			const int32 ConcurrentTracers = FMath::CeilToInt(ClientPool[0]->GetMaxLifetime() / PoolShotInterval);
			TestEqual(TEXT("Pool size uses the authored shot interval plus 20 percent headroom"),
				ClientPool.Num(), FMath::CeilToInt32(ConcurrentTracers * 1.2));
			FPacketSimulationSettings PacketSettings;
			PacketSettings.PktIncomingLagMin = 20;
			PacketSettings.PktIncomingLagMax = 70;
			ObservedRifle->GetWorld()->GetNetDriver()->SetPacketSimulationSettings(PacketSettings);
			AddInfo(TEXT("Observer inbound packet delay ranges from 20 to 70 ms for shot 1"));
			Holder->Hand->ActionInput(true);
			TestTrue(TEXT("Shooter prediction does not apply the cube impulse before server acceptance"),
				CastChecked<UPrimitiveComponent>(ShooterCube->GetRootComponent())->GetPhysicsLinearVelocity().IsNearlyZero());
			auto* const* PredictedTracer = ClientPool.FindByPredicate([&Start, &Forward](const ANiagaraBulletTracer* Tracer)
			{
				return Tracer->GetActorLocation().Equals(Start) && Tracer->Tracer->GetForwardVector().Equals(Forward);
			});
			if (TestNotNull(TEXT("Local shot starts a pooled tracer at the muzzle before the RPC arrives"), PredictedTracer))
			{
				auto* Tracer = *PredictedTracer;
				Tracer->Tick(Tracer->GetMaxLifetime());
				TestTrue(TEXT("Expired tracer is available for reuse"), Tracer->IsAvailable());
				const FVector NextStart = Start + FVector(0., 0., 10.);
				Tracer->ActivateActor(NextStart, Endpoint);
				bool bHasResetFlag = false;
				const bool bDestroyBullet = Tracer->Tracer->GetVariableBool(TEXT("User.DestroyBullet"), bHasResetFlag);
				TestTrue(TEXT("Reused tracer starts at the new muzzle and resets the Niagara kill flag"),
					Tracer->GetActorLocation().Equals(NextStart) && bHasResetFlag && !bDestroyBullet);
			}
			++Stage;
		}
		else if (Stage == 3
			&& Replica->GetVirtualShots() == 1
			&& Replica->CanFire()
			&& Authority->CanFire()
			&& ObserverTimes.Num() == 1)
		{
			TestEqual(TEXT("One remote action produces one server shot"), Authority->GetVirtualShots(), 1);
			for (UWorld* World : {Server, Client, ObservedRifle->GetWorld()})
				if (TActorIterator<AItemCube> Cube(World); TestTrue(TEXT("Impact cube exists on each peer"), bool(Cube)))
				{
					auto* Body = CastChecked<UPrimitiveComponent>(Cube->GetRootComponent());
					const FVector Velocity = Body->GetPhysicsLinearVelocity();
					AddInfo(FString::Printf(TEXT("Cube velocity in %s: %s cm/s"),
						World == Server ? TEXT("server") : World == Client ? TEXT("shooter") : TEXT("observer"), *Velocity.ToString()));
					TestTrue(TEXT("Confirmed shot moves the cube along the server shot direction"),
						FVector::DotProduct(Velocity, ImpactDirection) > 1. && Velocity.GetSafeNormal().Equals(ImpactDirection, 0.03));
				}
			for (TActorIterator<AItemCube> Cube(Server); Cube; ++Cube)
				Cube->Destroy();
			const auto ServerPool = GetShotTracers(**Authority);
			TestEqual(TEXT("Shot leaves the server pool size unchanged"), ServerPool.Num(), ServerStarts.Num());
			TestTrue(TEXT("Server view aims its pooled tracer at the client's impact point"),
				ServerPool.ContainsByPredicate([&ServerStarts, &Endpoint](const ANiagaraBulletTracer* Tracer)
				{
					const FVector Start = Tracer->GetActorLocation();
					const FVector* InitialLocation = ServerStarts.Find(Tracer);
					return InitialLocation && !InitialLocation->Equals(Start)
						&& Tracer->Tracer->GetForwardVector().Equals((Endpoint - Start).GetSafeNormal(), 0.003);
				}));
			FPacketSimulationSettings PacketSettings;
			PacketSettings.PktIncomingLagMin = 180;
			PacketSettings.PktIncomingLagMax = 300;
			ObservedRifle->GetWorld()->GetNetDriver()->SetPacketSimulationSettings(PacketSettings);
			AddInfo(TEXT("Observer inbound packet delay ranges from 180 to 300 ms for shots 2 and 3 and for release"));
			Holder->Hand->ActionInput(true);
			++Stage;
		}
		else if (Stage == 4 && Replica->GetVirtualShots() == 2 && Replica->CanFire() && Authority->CanFire())
		{
			Holder->Hand->ActionInput(true);
			Holder->Hand->ActionInput(false);
			++Stage;
		}
		else if (Stage == 5 && !ObservedRifle->GetShootComponent()->bBurstActive)
		{
			StopTime = ObserverNow;
			ShotsAtStop = ObserverTimes.Num();
			AddInfo(FString::Printf(TEXT("Observer received release at %.3f s after %d visual shots"), StopTime, ShotsAtStop));
			++Stage;
		}
		else if (Stage == 6 && ObserverNow >= StopTime + 1.1)
		{
			TestTrue(TEXT("Shot 2 was predicted and its late confirmation was consumed"), bPredictedSecond && SecondConfirmationTime >= 0.);
			TestEqual(TEXT("Three accepted shots produce exactly three observed shots"), ShotsAtStop, Authority->GetVirtualShots());
			TestEqual(TEXT("Held input produces three accepted shots"), Authority->GetVirtualShots(), 3);
			TestTrue(TEXT("A round is still chambered after release"), Authority->CanFire() && Authority->HasChamberedRound());
			for (int32 Index = 1; Index < ShotsAtStop; ++Index)
			{
				const double Interval = ObserverTimes[Index] - ObserverTimes[Index - 1];
				AddInfo(FString::Printf(TEXT("Observer interval %d: %.0f ms"), Index, Interval * 1000.));
				TestTrue(TEXT("Observer interval matches 120 RPM within 35 ms"), FMath::IsNearlyEqual(Interval, 0.5, 0.035));
			}
			TestEqual(TEXT("No further observed shots after release"), ObserverTimes.Num(), ShotsAtStop);
			TestTrue(TEXT("Observer bolt is at rest after release"), ObservedRifle->GetBoltTravel() <= 0.1f);
			return true;
		}
		return false;
	};
	FAutomationTestFramework::Get().EnqueueLatentCommand(MakeShared<FFunctionLatentCommand>(MoveTemp(Check)));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	FAutomationTestFramework::Get().EnqueueLatentCommand(MakeShared<FFunctionLatentCommand>([Settings, Deadline]()
	{
		return !GEditor->PlayWorld || FPlatformTime::Seconds() > Deadline + 10.;
	}));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFirearmSemiAutoNetworkPIETest, "VRShooter.Interaction.Firearm.SemiAutoNetworkPIE",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFirearmSemiAutoNetworkPIETest::RunTest(const FString& Parameters)
{
	UClass* RifleClass = LoadClass<ARifle>(nullptr, TEXT("/Game/Items/Weapons/BlockoutRifle/BP_Rifle.BP_Rifle_C"));
	UClass* MagazineClass = LoadClass<ARifleMagazine>(nullptr, TEXT("/Game/Items/Weapons/BlockoutRifle/BP_RifleMagazine.BP_RifleMagazine_C"));
	if (!TestTrue(TEXT("Rifle and magazine Blueprints"), RifleClass && MagazineClass))
		return false;
	UWorld* Map = FAutomationEditorCommonUtils::CreateNewMap();
	Map->GetWorldSettings()->DefaultGameMode = AInventoryTestGameMode::StaticClass();
	auto Settings = MakeShared<FScopedPIESettings>(PIE_ListenServer, 2, false);
	const double Deadline = FPlatformTime::Seconds() + 30.;
	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	auto Check = [this, RifleClass, MagazineClass, Deadline, Stage = 0]() mutable
	{
		if (FPlatformTime::Seconds() > Deadline)
		{
			AddError(FString::Printf(TEXT("Semi-auto network test timed out at stage %d"), Stage));
			return true;
		}
		UWorld* Server = nullptr;
		UWorld* Client = nullptr;
		for (const FWorldContext& Context : GEngine->GetWorldContexts())
			if (UWorld* World = Context.World(); Context.WorldType == EWorldType::PIE && World && World->HasBegunPlay())
			{
				if (World->GetNetMode() == NM_ListenServer)
					Server = World;
				else if (World->GetNetMode() == NM_Client)
					Client = World;
			}
		if (!Server || !Client)
			return false;
		if (Stage == 0)
		{
			for (TActorIterator<AInventoryTestPawn> It(Server); It; ++It)
				if (It->GetController() && !It->IsLocallyControlled())
				{
					auto* Rifle = Server->SpawnActor<ARifle>(RifleClass, It->GetActorLocation(), FRotator::ZeroRotator);
					auto* Magazine = Server->SpawnActor<ARifleMagazine>(MagazineClass);
					if (!TestTrue(TEXT("Server Rifle starts with a main grip and chamber feed"), Rifle && Rifle->GetMainPoint() && Magazine))
						return true;
					Rifle->GetMagazineWell()->SetRequestedInteractionPoint(TScriptInterface<IInteractableSlavePoint>(Magazine->GetInsertionPoint()), true);
					Rifle->GetShootComponent()->NotifyBoltEnd(true);
					Rifle->GetShootComponent()->NotifyBoltEnd(false);
					It->Hand->SetRequestedInteractionPoint(TScriptInterface<IInteractableSlavePoint>(Rifle->GetMainPoint()->_getUObject()), true);
					++Stage;
					break;
				}
			return false;
		}
		TActorIterator<AFirearm> Authority(Server, RifleClass);
		TActorIterator<AFirearm> Replica(Client, RifleClass);
		if (!Authority || !Replica || !Replica->HasLocalNetOwner())
			return false;
		const auto* Holder = CastChecked<AInventoryTestPawn>(Replica->GetOwner());
		const auto* Grip = CastChecked<UInteractionPoint>(Replica->GetMainPoint()->_getUObject());
		if (!Grip->GetAttachmentState().IsWeld || !Holder->Hand->IsWeldedTo(Grip))
			return false;
		const auto OwnerTracers = GetShotTracers(**Replica);
		const auto IsActive = [](const ANiagaraBulletTracer* Tracer) { return !Tracer->IsAvailable(); };
		if (Stage == 1 && Replica->CanFire())
		{
			const auto* Mode = FindFProperty<FEnumProperty>(UShootComponent::StaticClass(), TEXT("FireMode"));
			for (AFirearm* Rifle : {*Authority, *Replica})
				Mode->GetUnderlyingProperty()->SetIntPropertyValue(Mode->ContainerPtrToValuePtr<void>(Rifle->GetShootComponent()),
					static_cast<uint64>(EFireMode::SemiAuto));
			FPacketSimulationSettings Lag;
			Lag.PktIncomingLagMin = Lag.PktIncomingLagMax = 350;
			Client->GetNetDriver()->SetPacketSimulationSettings(Lag);
			Holder->Hand->ActionInput(true);
			Holder->Hand->ActionInput(false);
			TestFalse(TEXT("Client waits for confirmation before playing the first shot"), OwnerTracers.ContainsByPredicate(IsActive));
			++Stage;
		}
		else if (Stage == 2 && Authority->GetVirtualShots() == 1 && Authority->CanFire()
			&& Replica->GetVirtualShots() == 1 && !Replica->HasChamberedRound())
		{
			TestFalse(TEXT("Client still thinks its chamber is empty when the server has finished cycling"), Replica->CanFire());
			for (auto* Tracer : OwnerTracers)
				if (IsActive(Tracer))
					Tracer->Tick(Tracer->GetMaxLifetime());
			Holder->Hand->ActionInput(true);
			Holder->Hand->ActionInput(false);
			++Stage;
		}
		else if (Stage == 3 && Replica->GetVirtualShots() == 2 && OwnerTracers.ContainsByPredicate(IsActive))
		{
			TestEqual(TEXT("Server accepts the press sent with stale client chamber state"), Authority->GetVirtualShots(), 2);
			return true;
		}
		return false;
	};
	FAutomationTestFramework::Get().EnqueueLatentCommand(MakeShared<FFunctionLatentCommand>(MoveTemp(Check)));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	FAutomationTestFramework::Get().EnqueueLatentCommand(MakeShared<FFunctionLatentCommand>([Settings]() { return !GEditor->PlayWorld; }));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FColtReloadNetworkPIETest, "VRShooter.Interaction.Firearm.ColtReloadNetworkPIE",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FColtReloadNetworkPIETest::RunTest(const FString& Parameters)
{
	UClass* Class = LoadClass<ABasicRevolver>(nullptr, TEXT("/Game/Items/Weapons/Colt/BP_SemiAutoRevoler.BP_SemiAutoRevoler_C"));
	if (!TestNotNull(TEXT("Colt Blueprint"), Class))
		return false;
	UWorld* Map = FAutomationEditorCommonUtils::CreateNewMap();
	Map->GetWorldSettings()->DefaultGameMode = AInventoryTestGameMode::StaticClass();
	auto Settings = MakeShared<FScopedPIESettings>(PIE_ListenServer, 3, false);
	const double Deadline = FPlatformTime::Seconds() + 45.;
	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	auto Check = [this, Class, Deadline, Stage = 0, Closed = FTransform::Identity]() mutable
	{
		if (FPlatformTime::Seconds() > Deadline)
		{
			AddError(FString::Printf(TEXT("Colt reload network check timed out at stage %d"), Stage));
			return true;
		}
		UWorld* Server = nullptr;
		TArray<UWorld*, TInlineAllocator<2>> Clients;
		for (const FWorldContext& Context : GEngine->GetWorldContexts())
		{
			UWorld* World = Context.World();
			if (Context.WorldType != EWorldType::PIE || !World || !World->HasBegunPlay())
				continue;
			if (World->GetNetMode() == NM_ListenServer)
				Server = World;
			else if (World->GetNetMode() == NM_Client)
				Clients.Add(World);
		}
		if (!Server || Clients.Num() != 2)
			return false;
		if (Stage == 0)
		{
			for (TActorIterator<AInventoryTestPawn> Pawn(Server); Pawn; ++Pawn)
				if (Pawn->GetController() && !Pawn->IsLocallyControlled())
				{
					auto* Colt = Server->SpawnActor<ABasicRevolver>(Class, Pawn->GetActorLocation(), FRotator::ZeroRotator);
					Pawn->Hand->SetRequestedInteractionPoint(TScriptInterface<IInteractableSlavePoint>(Colt->GetMainPoint()->_getUObject()), true);
					++Stage;
					break;
				}
			return false;
		}
		TActorIterator<ABasicRevolver> Authority(Server);
		ABasicRevolver* HolderColt = nullptr;
		ABasicRevolver* ObserverColt = nullptr;
		for (UWorld* Client : Clients)
			if (TActorIterator<ABasicRevolver> Colt(Client); Colt && Colt->GetOwner())
			{
				if (Colt->HasLocalNetOwner())
					HolderColt = *Colt;
				else
					ObserverColt = *Colt;
			}
		if (!Authority || !HolderColt || !ObserverColt)
			return false;
		auto* Holder = Cast<AInventoryTestPawn>(HolderColt->GetOwner());
		auto* Main = Cast<UInteractionPoint>(HolderColt->GetMainPoint()->_getUObject());
		if (!Holder || !Main || !Main->GetAttachmentState().IsWeld || !Holder->Hand->IsWeldedTo(Main))
			return false;

		auto* Mesh = CastChecked<USkeletalMeshComponent>(Authority->GetRootComponent());
		const FTransform Frame = Mesh->GetBodyInstance(TEXT("Frame1"))->GetUnrealWorldTransform();
		FBodyInstance* Crane = Mesh->GetBodyInstance(TEXT("Crane"));
		const FTransform Relative = Crane->GetUnrealWorldTransform().GetRelativeTransform(Frame);
		if (Stage == 1)
		{
			Closed = Relative;
			Holder->Hand->ReloadAction();
			Holder->Hand->ReloadAction();
			++Stage;
		}
		else if (Stage == 2 && Authority->IsCylinderOpen() && HolderColt->IsCylinderOpen() && ObserverColt->IsCylinderOpen()
			&& FMath::RadiansToDegrees(Closed.GetRotation().AngularDistance(Relative.GetRotation())) > 10.)
		{
			const FQuat Swing = Closed.GetRotation().Inverse() * Relative.GetRotation();
			TestTrue(TEXT("The remote reload opens the crane on the corrected side"), Swing.GetTwistAngle(FVector::ForwardVector) < 0.);
			TestEqual(TEXT("Observer sees an unlocked hinge"),
				CastChecked<USkeletalMeshComponent>(ObserverColt->GetRootComponent())
					->FindConstraintInstance(TEXT("CraneConstraint"))->GetAngularTwistMotion(), ACM_Limited);
			// Apply closing torque in the authoritative simulation after all peers observe the opening.
			Crane->AddAngularImpulseInRadians(Frame.TransformVectorNoScale(Closed.GetUnitAxis(EAxis::X)) * 12., true);
			++Stage;
		}
		else if (Stage == 3 && !Authority->IsCylinderOpen() && !HolderColt->IsCylinderOpen() && !ObserverColt->IsCylinderOpen())
		{
			for (ABasicRevolver* Colt : {*Authority, HolderColt, ObserverColt})
				TestEqual(TEXT("Every peer relatches the hinge"), CastChecked<USkeletalMeshComponent>(Colt->GetRootComponent())
					->FindConstraintInstance(TEXT("CraneConstraint"))->GetAngularTwistMotion(), ACM_Locked);
			Holder->Hand->ReloadAction();
			++Stage;
		}
		else if (Stage == 4 && Authority->IsCylinderOpen() && HolderColt->IsCylinderOpen() && ObserverColt->IsCylinderOpen())
			return true;
		return false;
	};
	FAutomationTestFramework::Get().EnqueueLatentCommand(MakeShared<FFunctionLatentCommand>(MoveTemp(Check)));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	FAutomationTestFramework::Get().EnqueueLatentCommand(MakeShared<FFunctionLatentCommand>([Settings]() { return !GEditor->PlayWorld; }));
	return true;
}

#endif
