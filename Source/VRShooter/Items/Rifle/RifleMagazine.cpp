#include "Items/Rifle/RifleMagazine.h"

#include "Net/UnrealNetwork.h"
#include "InteractiveSystem/Component/InteractionPoint.h"
#include "Items/Firearm/Firearm.h"
#include "Items/Rifle/MagazineWell.h"

void ARifleMagazine::PostInitializeComponents()
{
	Super::PostInitializeComponents();
	for (UInteractionPoint* Point : TInlineComponentArray<UInteractionPoint*>(this))
	{
		const InteractablePointType Type = Point->GetInteractablePointType();
		if (Type == InteractablePointType::Hand && Point->IsMainPoint())
			MagazineGrip = Point;
		else if (Type == InteractablePointType::Mount)
			MagazineInsertionPoint = Point;
	}
}

void ARifleMagazine::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(ARifleMagazine, RoundsRemaining);
}

bool ARifleMagazine::TryTakeRound()
{
	if (!HasAuthority() || RoundsRemaining <= 0)
		return false;
	--RoundsRemaining;
	ForceNetUpdate();
	return true;
}

bool ARifleMagazine::SetRoundsRemaining(int32 Rounds)
{
	// A placed magazine from an older asset can still surrender its authored rounds.
	if (!HasAuthority() || Rounds < 0 || Rounds > FMath::Max(Capacity, RoundsRemaining))
		return false;
	RoundsRemaining = Rounds;
	ForceNetUpdate();
	return true;
}

UInteractionPoint* ARifleMagazine::GetRechargeAttachmentPoint(UItemSlot& Target) const
{
	if (Target.GetInteractablePointType() == InteractablePointType::Hand)
		return IsValid(MagazineGrip) && MagazineGrip->SupportsHand(Target.GetInteractablePointHand()) ? MagazineGrip.Get() : nullptr;
	return Cast<UMagazineWell>(&Target) ? MagazineInsertionPoint.Get() : nullptr;
}

bool ARifleMagazine::RequestRechargeAttachment(UItemSlot& Target, bool bInstant)
{
	if (const UMagazineWell* Well = Cast<UMagazineWell>(&Target))
		if (Well == ReleasedWell.Get() || !IsValid(MagazineInsertionPoint) || !Well->CanSeat(*MagazineInsertionPoint))
			return false;
	return IRecharger::RequestRechargeAttachment(Target, bInstant);
}

void ARifleMagazine::ActionInput_Implementation(const FItemActionInput& Input)
{
	if (GetMountParent())
		Super::ActionInput_Implementation(Input);
}

void ARifleMagazine::Action_Implementation(const FItemActionArgs& Args)
{
	if (AInteractableActor* Carrier = GetMountParent(); Carrier && HasAuthority())
		Carrier->ReloadAction();
}

void ARifleMagazine::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (!HasAuthority()
		|| !IsValid(MagazineGrip)
		|| !IsValid(MagazineInsertionPoint)
		|| GetMountParent())
		return;
	const FVector Anchor = MagazineInsertionPoint->GetComponentLocation();
	if (ReleasedWell.IsValid() && !ReleasedWell->IsInCaptureRange(Anchor))
		ReleasedWell.Reset();
	AFirearm::TrySeatHeldRecharge(*this, *MagazineGrip, *MagazineInsertionPoint, ReleasedWell.Get());
}
