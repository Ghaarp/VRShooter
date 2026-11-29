#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS

#include "Editor.h"
#include "GameFramework/WorldSettings.h"
#include "Items/Rifle/Rifle.h"
#include "NiagaraComponent.h"
#include "NiagaraSystem.h"
#include "Tests/AutomationEditorCommon.h"
#include "Tests/InventoryTestTypes.h"
#include "Tests/ScopedPIESettings.h"
#include "UObject/UnrealType.h"

namespace
{
UNiagaraComponent* FindSmoke(const AFirearm* Firearm)
{
	for (USceneComponent* Child : Firearm->GetRootComponent()->GetAttachChildren())
		if (auto* Smoke = Cast<UNiagaraComponent>(Child); IsValid(Smoke))
			return Smoke;
	return nullptr;
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFirearmSmokeTest, "VRShooter.Firearm.Smoke.PIE",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::NonNullRHI | EAutomationTestFlags::EngineFilter)

bool FFirearmSmokeTest::RunTest(const FString& Parameters)
{
	UWorld* Map = FAutomationEditorCommonUtils::CreateNewMap();
	Map->GetWorldSettings()->DefaultGameMode = AInventoryTestGameMode::StaticClass();
	auto Settings = MakeShared<FScopedPIESettings>(PIE_Standalone, 1, false);
	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));

	const double Deadline = FPlatformTime::Seconds() + 30.;
	auto Check = [this, Deadline, Rifle = TWeakObjectPtr<ARifle>(), FirstSmoke = TWeakObjectPtr<UNiagaraComponent>(),
		Stage = 0, NextCheck = 0.]() mutable
	{
		if (FPlatformTime::Seconds() > Deadline)
		{
			AddError(FString::Printf(TEXT("Firearm smoke timed out at stage %d"), Stage));
			return true;
		}

		UWorld* World = GEditor->PlayWorld;
		if (!World || !World->HasBegunPlay() || World->GetTimeSeconds() < NextCheck)
			return false;

		const auto* System = FindFProperty<FObjectProperty>(AFirearm::StaticClass(), TEXT("SmokeSystem"));
		const auto* Delay = FindFProperty<FFloatProperty>(AFirearm::StaticClass(), TEXT("SmokeDelay"));
		const auto* Socket = FindFProperty<FNameProperty>(AFirearm::StaticClass(), TEXT("SmokeSocketName"));
		if (!TestNotNull(TEXT("Smoke system setting"), System) || !TestNotNull(TEXT("Smoke delay setting"), Delay)
			|| !TestNotNull(TEXT("Smoke socket setting"), Socket))
			return true;

		const FName SmokeSocket(TEXT("Recoil"));
		const double Now = World->GetTimeSeconds();
		UNiagaraSystem* Asset = nullptr;
		if (Stage == 0)
		{
			auto* Class = LoadClass<ARifle>(nullptr, TEXT("/Game/Items/Weapons/BlockoutRifle/BP_Rifle.BP_Rifle_C"));
			Asset = LoadObject<UNiagaraSystem>(nullptr, TEXT("/Game/VFX/Weapon/Smoke/NS_GunSmoke.NS_GunSmoke"));
			if (!TestNotNull(TEXT("Rifle Blueprint"), Class) || !TestNotNull(TEXT("Smoke asset"), Asset))
				return true;

			Rifle = World->SpawnActor<ARifle>(Class, FVector(300, 0, 200), FRotator::ZeroRotator);
			if (!TestNotNull(TEXT("Rifle"), Rifle.Get()) || !TestNotNull(TEXT("Shooting component"), Rifle->GetShootComponent())
				|| !TestTrue(TEXT("Alternate socket exists"), Rifle->GetRootComponent()->DoesSocketExist(SmokeSocket)))
				return true;

			const auto* Defaults = GetDefault<AFirearm>();
			TestNull(TEXT("Default smoke system"), System->GetObjectPropertyValue_InContainer(Defaults));
			TestEqual(TEXT("Default smoke delay"), Delay->GetPropertyValue_InContainer(Defaults), 0.25f);
			TestEqual(TEXT("Default smoke socket"), Socket->GetPropertyValue_InContainer(Defaults), FName(TEXT("Muzzle")));
			TestNotEqual(TEXT("Smoke and shooting sockets differ"), Rifle->GetShootComponent()->GetMuzzleSocketName(), SmokeSocket);
		}

		if (!TestTrue(TEXT("Rifle remains available"), Rifle.IsValid()))
			return true;

		auto PlayShot = [&]()
		{
			FItemActionArgs Args;
			UShootComponent* Shooting = Rifle->GetShootComponent();
			if (TestTrue(TEXT("A shot was confirmed"), Shooting->ConfirmMechanismShot(Args)))
				Shooting->PlayMechanismShot(Args);
		};

		switch (Stage)
		{
		case 0:
			System->SetObjectPropertyValue_InContainer(Rifle.Get(), nullptr);
			PlayShot();
			TestNull(TEXT("Unconfigured smoke does not spawn"), FindSmoke(Rifle.Get()));
			System->SetObjectPropertyValue_InContainer(Rifle.Get(), Asset);
			Socket->SetPropertyValue_InContainer(Rifle.Get(), SmokeSocket);
			Delay->SetPropertyValue_InContainer(Rifle.Get(), 0.8f);
			PlayShot();
			TestNull(TEXT("Smoke waits after a shot"), FindSmoke(Rifle.Get()));
			NextCheck = Now + 0.4;
			break;
		case 1:
			PlayShot();
			NextCheck = Now + 0.55;
			break;
		case 2:
			TestNull(TEXT("Smoke still absent after the first shot's deadline"), FindSmoke(Rifle.Get()));
			NextCheck = Now + 0.33;
			break;
		case 3:
			FirstSmoke = FindSmoke(Rifle.Get());
			if (!TestNotNull(TEXT("Smoke starts after the latest shot's delay"), FirstSmoke.Get()))
				return true;
			TestEqual(TEXT("Smoke attaches to the selected socket"), FirstSmoke->GetAttachSocketName(), SmokeSocket);
			TestTrue(TEXT("Smoke starts at the socket location"), FirstSmoke->GetComponentLocation().Equals(
				Rifle->GetRootComponent()->GetSocketLocation(SmokeSocket), 1.f));
			TestFalse(TEXT("The rifle has no chambered round"), Rifle->HasChamberedRound());
			Rifle->Action_Implementation(FItemActionArgs{});
			TestTrue(TEXT("An empty-chamber firing attempt leaves active smoke alone"), FirstSmoke.IsValid());
			PlayShot();
			TestFalse(TEXT("A shot immediately destroys the in-progress playback"), FirstSmoke.IsValid());
			TestNull(TEXT("Replacement smoke waits after interruption"), FindSmoke(Rifle.Get()));
			NextCheck = Now + 0.9;
			break;
		case 4:
			if (!TestNotNull(TEXT("Smoke plays again after interruption"), FindSmoke(Rifle.Get())))
				return true;
			break;
		case 5:
			if (FindSmoke(Rifle.Get()))
				return false;

			Delay->SetPropertyValue_InContainer(Rifle.Get(), 0.f);
			Socket->SetPropertyValue_InContainer(Rifle.Get(), NAME_None);
			PlayShot();
			TestNull(TEXT("An empty socket suppresses smoke"), FindSmoke(Rifle.Get()));
			Socket->SetPropertyValue_InContainer(Rifle.Get(), FName(TEXT("NoSuchSmokeSocket")));
			PlayShot();
			TestNull(TEXT("A nonexistent socket suppresses smoke"), FindSmoke(Rifle.Get()));
			Socket->SetPropertyValue_InContainer(Rifle.Get(), SmokeSocket);
			PlayShot();
			FirstSmoke = FindSmoke(Rifle.Get());
			TestNotNull(TEXT("Zero delay starts smoke immediately"), FirstSmoke.Get());
			Rifle->Destroy();
			TestFalse(TEXT("Teardown destroys active smoke"), FirstSmoke.IsValid());
			return true;
		}

		++Stage;
		return false;
	};
	FAutomationTestFramework::Get().EnqueueLatentCommand(MakeShared<FFunctionLatentCommand>(MoveTemp(Check)));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	FAutomationTestFramework::Get().EnqueueLatentCommand(MakeShared<FFunctionLatentCommand>([Settings]() { return !GEditor->PlayWorld; }));
	return true;
}

#endif
