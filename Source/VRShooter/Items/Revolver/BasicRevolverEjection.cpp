#include "Items/Revolver/BasicRevolver.h"

#include "Components/SkeletalMeshComponent.h"
#include "Engine/World.h"
#include "Items/Revolver/ColtCartridge.h"
#include "Items/Revolver/ColtChamber.h"
#include "Items/Revolver/ColtSpentCasing.h"
#include "PhysicsEngine/BodyInstance.h"

void ABasicRevolver::EjectChamberContents(const FReloadPhysics& Physics)
{
	struct FRelease
	{
		UColtChamber* Chamber;
		AColtCartridge* Cartridge;
		FTransform Pose;
		AColtSpentCasing* Casing = nullptr;
	};
	TArray<FRelease, TInlineAllocator<6>> Releases;
	for (UColtChamber* Chamber : TInlineComponentArray<UColtChamber*>(this))
		if (AColtCartridge* Cartridge = Chamber->GetSeatedCartridge())
			Releases.Add({Chamber, Cartridge, Cartridge->GetActorTransform()});
	const auto* CasingDefaults = SpentCasingClass.GetDefaultObject();
	for (FRelease& Release : Releases)
	{
		if (Release.Cartridge->IsLive())
			continue;
		if (CasingDefaults && CasingDefaults->HasCasingMesh())
		{
			FActorSpawnParameters Params;
			Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
			Release.Casing = GetWorld()->SpawnActor<AColtSpentCasing>(SpentCasingClass, Release.Chamber->GetComponentTransform(), Params);
		}
		const auto* Body = Release.Casing ? Cast<UPrimitiveComponent>(Release.Casing->GetRootComponent()) : nullptr;
		if (!Body || !Body->IsSimulatingPhysics())
		{
			// Preserve every occupied chamber if a replacement could not be created.
			for (const FRelease& Pending : Releases)
				if (Pending.Casing)
					Pending.Casing->Destroy();
			return;
		}
	}

	const FVector AngularVelocity = Physics.Crane->GetUnrealWorldAngularVelocityInRadians();
	for (const FRelease& Release : Releases)
	{
		const FVector Velocity = Physics.Crane->GetUnrealWorldVelocityAtPoint(Release.Pose.GetLocation())
			- Release.Chamber->GetForwardVector() * EjectionSpeed * Physics.Scale;
		Release.Chamber->ForceRelease();
		if (Release.Casing)
		{
			Release.Casing->Launch(*ReloadMesh, Velocity, AngularVelocity);
			Release.Cartridge->Destroy();
		}
		else
			Release.Cartridge->LaunchFromChamber(Release.Pose, Velocity, AngularVelocity);
	}
}
