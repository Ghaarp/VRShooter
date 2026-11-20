#include "Items/Rifle/RifleMagazine.h"

#include "EngineUtils.h"
#include "Net/UnrealNetwork.h"
#include "InteractiveSystem/Component/InteractionPoint.h"
#include "InteractiveSystem/Player/Component/HandSlot.h"
#include "Items/Rifle/MagazineWell.h"
#include "Items/Rifle/Rifle.h"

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
	const auto& State = MagazineGrip->GetAttachmentState();
	auto* Hand = Cast<UHandSlot>(State.MasterPoint);
	if (!Hand || !State.IsWeld || !Hand->IsWeldedTo(MagazineGrip))
		return;

	UMagazineWell* Closest = nullptr;
	double BestDistance = TNumericLimits<double>::Max();
	for (TActorIterator<ARifle> It(GetWorld()); It; ++It)
	{
		UMagazineWell* Well = It->GetMagazineWell();
		if (!IsValid(Well) || Well == ReleasedWell.Get() || !Well->CanSeat(*MagazineInsertionPoint))
			continue;
		const double Distance = FVector::DistSquared(Anchor, Well->GetComponentLocation());
		if (Distance < BestDistance)
		{
			BestDistance = Distance;
			Closest = Well;
		}
	}
	if (Closest)
	{
		Hand->ForceRelease();
		Closest->SetRequestedInteractionPoint(TScriptInterface<IInteractableSlavePoint>(MagazineInsertionPoint), true);
	}
}
