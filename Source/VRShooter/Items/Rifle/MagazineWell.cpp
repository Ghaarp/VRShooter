#include "Items/Rifle/MagazineWell.h"

#include "InteractiveSystem/Component/InteractionPoint.h"
#include "InteractiveSystem/Player/Component/HandSlot.h"
#include "Items/Rifle/RifleMagazine.h"

bool UMagazineWell::IsInCaptureRange(const FVector& Anchor) const
{
	return FVector::DistSquared(Anchor, GetComponentLocation()) <= FMath::Square(CaptureRadius);
}

bool UMagazineWell::CanSeat(const UInteractionPoint& Anchor) const
{
	return IsInteractionEnabled() && IsAvailableForInteraction() && GetCaptureDistanceSquared(Anchor).IsSet();
}

TOptional<double> UMagazineWell::GetCaptureDistanceSquared(const UInteractionPoint& Anchor) const
{
	const double Distance = FVector::DistSquared(Anchor.GetComponentLocation(), GetComponentLocation());
	if (Distance <= FMath::Square(CaptureRadius)
		&& GetComponentQuat().AngularDistance(Anchor.GetComponentQuat()) <= FMath::DegreesToRadians(CaptureAngle))
		return Distance;
	return {};
}

ARifleMagazine* UMagazineWell::GetSeatedMagazine() const
{
	auto* Anchor = GetRequestedInteractionPoint();
	return Anchor && IsWeldedTo(Anchor) ? Cast<ARifleMagazine>(Anchor->GetPointOwner()) : nullptr;
}

void UMagazineWell::Eject()
{
	IInteractableSlavePoint* Anchor = GetRequestedInteractionPoint();
	if (!Anchor || !GetOwner()->HasAuthority())
		return;
	auto* Magazine = Cast<ARifleMagazine>(Anchor->GetPointOwner());
	UInteractionPoint* Grip = Magazine ? Magazine->MagazineGrip.Get() : nullptr;
	auto* Hand = Grip ? Cast<UHandSlot>(Grip->GetAttachmentState().MasterPoint) : nullptr;
	const bool bKeepGrip = Hand && Hand->IsWeldedTo(Grip);
	if (Hand)
		Hand->ForceRelease();
	ForceRelease();
	if (bKeepGrip)
		Hand->SetRequestedInteractionPoint(TScriptInterface<IInteractableSlavePoint>(Grip), true);
}

void UMagazineWell::DestroyWeld()
{
	if (const IInteractableSlavePoint* Point = GetWeldedPoint())
		if (auto* Magazine = Cast<ARifleMagazine>(Point->GetPointOwner()))
			Magazine->ReleasedWell = this;
	Super::DestroyWeld();
}
