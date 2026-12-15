#include "Items/Revolver/BasicRevolver.h"

#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/World.h"
#include "Items/Revolver/ColtCartridge.h"
#include "Items/Revolver/ColtChamber.h"
#include "Items/Revolver/ColtSpentCasing.h"
#include "PhysicsEngine/BodyInstance.h"

UStaticMesh* ABasicRevolver::GetSpentCasingMesh() const
{
	const auto* Defaults = SpentCasingClass.GetDefaultObject();
	const auto* Visual = Defaults ? Cast<UStaticMeshComponent>(Defaults->GetRootComponent()) : nullptr;
	return Visual ? Visual->GetStaticMesh() : nullptr;
}

void ABasicRevolver::CancelChamberSlides()
{
	if (!bSliding)
		return;
	for (UColtChamber* Chamber : TInlineComponentArray<UColtChamber*>(this))
		if (Chamber->GetSlideProgress() > 0.f)
			Chamber->SetSlideProgress(0.f);
	bSliding = false;
	ForceNetUpdate();
}

void ABasicRevolver::UpdateChamberContents(const FReloadPhysics& Physics, float DeltaSeconds, bool bManual)
{
	if (bManual)
	{
		EjectChamberContents(Physics, 0.);
		return;
	}
	if (!(SlideStartAngle >= 0.f && SlideStartAngle < 90.f)
		|| !(SlideTimeAtVertical > 0.f && SlideTimeAtVertical <= SlideTimeAtThreshold)
		|| !FMath::IsFinite(SlideTimeAtThreshold))
	{
		CancelChamberSlides();
		return;
	}
	if (DeltaSeconds <= 0.f)
		return;

	const TInlineComponentArray<UColtChamber*> Chambers(this);
	if (Chambers.IsEmpty())
		return;
	// All chamber sockets share the cylinder axis. Their outward direction is local -X.
	const double Angle = FMath::RadiansToDegrees(FMath::Asin(Chambers[0]->GetForwardVector().Z));
	const bool bStart = Angle > SlideStartAngle + UE_DOUBLE_SMALL_NUMBER;
	if (!bStart && !bSliding)
		return;
	const double Alpha = FMath::Clamp((Angle - SlideStartAngle) / (90. - SlideStartAngle), 0., 1.);
	const double Rate = FMath::Lerp(1. / SlideTimeAtThreshold, 1. / SlideTimeAtVertical, Alpha);
	bool bComplete = false;
	bSliding = false;
	for (UColtChamber* Chamber : Chambers)
	{
		const float Previous = Chamber->GetSlideProgress();
		if (!bStart && Previous == 0.f)
			continue;
		const float Progress = FMath::Min(1., Previous + DeltaSeconds * Rate);
		if (!Chamber->SetSlideProgress(Progress))
		{
			bSliding = true;
			CancelChamberSlides();
			return;
		}
		bSliding |= Chamber->GetSlideProgress() > 0.f;
		bComplete |= Chamber->GetSlideProgress() == 1.f;
	}
	if (bComplete)
		EjectChamberContents(Physics, Rate);
}

void ABasicRevolver::EjectChamberContents(const FReloadPhysics& Physics, double SlideRate)
{
	struct FRelease
	{
		UColtChamber* Chamber;
		AColtCartridge* Cartridge;
		FTransform Anchor;
		double Speed;
		AColtSpentCasing* Casing = nullptr;
	};
	TArray<FRelease, TInlineAllocator<6>> Releases;
	for (UColtChamber* Chamber : TInlineComponentArray<UColtChamber*>(this))
	{
		if (SlideRate > 0. && Chamber->GetSlideProgress() < 1.f)
			continue;
		AColtCartridge* Cartridge = Chamber->GetSeatedCartridge();
		if (!Cartridge)
			continue;
		const FTransform Anchor = Cartridge->GetRechargeAttachmentPoint(*Chamber)->GetComponentTransform();
		const double Travel = FVector::Distance(Anchor.GetLocation(), Chamber->GetComponentLocation());
		Releases.Add({Chamber, Cartridge, Anchor, SlideRate > 0. ? Travel * SlideRate : EjectionSpeed * Physics.Scale});
	}
	const auto* CasingDefaults = SpentCasingClass.GetDefaultObject();
	for (FRelease& Release : Releases)
	{
		if (Release.Cartridge->IsLive())
			continue;
		if (CasingDefaults && CasingDefaults->HasCasingMesh())
		{
			FActorSpawnParameters Params;
			Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
			Release.Casing = GetWorld()->SpawnActor<AColtSpentCasing>(SpentCasingClass, Release.Anchor, Params);
		}
		const auto* Body = Release.Casing ? Cast<UPrimitiveComponent>(Release.Casing->GetRootComponent()) : nullptr;
		if (!Body || !Body->IsSimulatingPhysics())
		{
			// Preserve every occupied chamber if a replacement could not be created.
			for (const FRelease& Pending : Releases)
				if (Pending.Casing)
					Pending.Casing->Destroy();
			CancelChamberSlides();
			return;
		}
	}

	const FVector AngularVelocity = Physics.Crane->GetUnrealWorldAngularVelocityInRadians();
	for (const FRelease& Release : Releases)
	{
		const bool bWasSliding = Release.Chamber->GetSlideProgress() > 0.f;
		Release.Chamber->ForceRelease();
		FTransform Pose = Release.Casing ? Release.Anchor : Release.Cartridge->GetActorTransform();
		if (!Release.Casing && bWasSliding)
		{
			// Detaching restores the item's unheld scale. Keep the visible base at its exit.
			const auto* Mount = Release.Cartridge->GetRechargeAttachmentPoint(*Release.Chamber);
			Pose.AddToTranslation(Release.Anchor.GetLocation() - Mount->GetComponentLocation());
		}
		const FVector Velocity = Physics.Crane->GetUnrealWorldVelocityAtPoint(Pose.GetLocation())
			- Release.Chamber->GetForwardVector() * Release.Speed;
		if (Release.Casing)
		{
			Release.Casing->Launch(*ReloadMesh, Velocity, AngularVelocity);
			Release.Cartridge->Destroy();
		}
		else
			Release.Cartridge->LaunchFromChamber(Pose, Velocity, AngularVelocity);
	}
}
