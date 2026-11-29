#include "InteractiveSystem/Player/Component/RechargeSlot.h"

#include "Components/SkeletalMeshComponent.h"
#include "Engine/OverlapResult.h"
#include "Engine/World.h"
#include "InteractiveSystem/Component/InteractionPoint.h"
#include "InteractiveSystem/Player/Component/HandSlot.h"
#include "Items/Firearm/Firearm.h"
#include "Items/Firearm/Recharger.h"
#include "Player/BasicPlayer.h"

namespace
{
constexpr float ReturnRadius = 10.f;

struct FDirectRechargeCandidate
{
	AFirearm* Firearm;
	UItemSlot* Mount;
	URechargeSlot* Slot;
	double DistanceSquared;
};

void AlignInsertionPoint(AInteractableActor& Carrier, const UInteractionPoint& Point, UItemSlot& Target)
{
	const FTransform Relative = Point.GetComponentTransform().GetRelativeTransform(Carrier.GetActorTransform());
	const FTransform Mount = Target.GetPointTransform();
	const FQuat Rotation = Mount.GetRotation() * Relative.GetRotation().Inverse();
	const FVector Offset = Rotation.RotateVector(Relative.GetLocation() * Carrier.GetActorScale3D());
	Carrier.SetActorLocationAndRotation(Mount.GetLocation() - Offset, Rotation, false, nullptr, ETeleportType::TeleportPhysics);
}
}

bool URechargeSlot::IsInteractionEnabled() const
{
	const auto* Mesh = Cast<USkeletalMeshComponent>(GetAttachParent());
	return Super::IsInteractionEnabled()
		&& IsActive()
		&& IsValid(Mesh)
		&& GetAttachSocketName() == GetSocketName()
		&& Mesh->DoesSocketExist(GetSocketName());
}

FText URechargeSlot::GetAmmoLabel(const UHandSlot& Hand) const
{
	const auto* Player = Cast<ABasicPlayer>(GetOwner());
	const AFirearm* Firearm = Hand.GetOtherHandFirearm();
	if (!IsValid(Player) || !IsValid(Firearm) || Hand.GetOwner() != Player || !Hand.IsHandFree())
		return FText::GetEmpty();

	const EAmmoType Type = Firearm->GetAmmoType();
	FText TypeName;
	switch (Type)
	{
	case EAmmoType::Rifle: TypeName = NSLOCTEXT("Ammo", "Rifle", "Rifle"); break;
	case EAmmoType::Revolver: TypeName = NSLOCTEXT("Ammo", "Revolver", "Revolver"); break;
	default: return FText::GetEmpty();
	}

	const auto* NumberFormat = &FNumberFormattingOptions::DefaultNoGrouping();
	return FText::Format(NSLOCTEXT("Ammo", "ReserveLabel", "{0} ({1}/{2})"), TypeName,
		FText::AsNumber(Player->GetCurrentAmmo(Type), NumberFormat),
		FText::AsNumber(Player->GetMaximumAmmo(Type), NumberFormat));
}

void URechargeSlot::Withdraw(UHandSlot& Hand, AFirearm& Firearm)
{
	auto* Player = Cast<ABasicPlayer>(GetOwner());
	if (IsValid(Player) && Player->HasAuthority()
		&& (this == Player->LeftRechargeSlot || this == Player->RightRechargeSlot))
		Issue(*Player, Firearm, Hand);
}

URechargeSlot::EIssueResult URechargeSlot::Issue(ABasicPlayer& Player, AFirearm& Firearm, UItemSlot& Target)
{
	const EAmmoType Type = Firearm.GetAmmoType();
	const UClass* ItemClass = Firearm.GetRechargerClass().Get();
	const auto* Defaults = IsValid(ItemClass) ? Cast<IRecharger>(ItemClass->GetDefaultObject()) : nullptr;
	if (!IsInteractionEnabled()
		|| Type == EAmmoType::None
		|| !Defaults
		|| ItemClass->HasAnyClassFlags(CLASS_Abstract)
		|| Defaults->GetAmmoType() != Type
		|| !Target.IsInteractionEnabled()
		|| !Target.IsAvailableForInteraction())
		return EIssueResult::Unavailable;

	int32 Available = Player.GetCurrentAmmo(Type);
	for (const auto& Pending : Player.PendingRechargeIssues)
		if (Pending.Value.Type == Type)
			Available -= Pending.Value.Rounds;
	const int32 Rounds = FMath::Min(Defaults->GetCapacity(), Available);
	if (Rounds <= 0)
		return EIssueResult::Unavailable;

	FActorSpawnParameters Spawn;
	Spawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	auto* Carrier = GetWorld()->SpawnActor<AInteractableActor>(Firearm.GetRechargerClass(), Target.GetPointTransform(), Spawn);
	if (!IsValid(Carrier))
		return EIssueResult::Failed;

	IRecharger* Recharger = CastChecked<IRecharger>(Carrier);
	UInteractionPoint* Point = Recharger->GetRechargeAttachmentPoint(Target);
	if (!IsValid(Point) || Point->GetOwner() != Carrier || !Recharger->SetRoundsRemaining(Rounds))
	{
		Carrier->Destroy();
		return EIssueResult::Failed;
	}
	Carrier->SetReplicates(true);
	if (Target.GetInteractablePointType() == InteractablePointType::Mount)
		AlignInsertionPoint(*Carrier, *Point, Target);

	Player.PendingRechargeIssues.Add(Point, {Carrier, &Target, Type, Rounds});
	Point->RechargeWeldConfirmed.BindUObject(this, &URechargeSlot::CommitIssue, TWeakObjectPtr<UInteractionPoint>(Point));
	if (!Recharger->RequestRechargeAttachment(Target, true) || !Target.IsWeldedTo(Point))
	{
		CancelIssue(Player, Point);
		return EIssueResult::Failed;
	}
	return EIssueResult::Accepted;
}

void URechargeSlot::CommitIssue(TWeakObjectPtr<UInteractionPoint> PendingPoint)
{
	auto* Player = Cast<ABasicPlayer>(GetOwner());
	ABasicPlayer::FRechargeIssue Issue;
	if (IsValid(Player) && Player->PendingRechargeIssues.RemoveAndCopyValue(PendingPoint, Issue))
	{
		Player->CurrentAmmo.Set(Issue.Type, Player->GetCurrentAmmo(Issue.Type) - Issue.Rounds);
		Player->ForceNetUpdate();
	}
}

void URechargeSlot::CancelIssue(ABasicPlayer& Player, const TWeakObjectPtr<UInteractionPoint>& PendingPoint)
{
	ABasicPlayer::FRechargeIssue Issue;
	if (!Player.PendingRechargeIssues.RemoveAndCopyValue(PendingPoint, Issue))
		return;
	if (UInteractionPoint* Point = PendingPoint.Get())
	{
		Point->RechargeWeldConfirmed.Unbind();
		if (UItemSlot* Target = Issue.Target.Get(); Target && Target->GetRequestedInteractionPoint() == Point)
			Target->ForceRelease();
	}
	if (AInteractableActor* Carrier = Issue.Carrier.Get())
		Carrier->Destroy();
}

void URechargeSlot::CancelPendingIssues(ABasicPlayer& Player)
{
	TArray<TWeakObjectPtr<UInteractionPoint>> Pending;
	Player.PendingRechargeIssues.GetKeys(Pending);
	for (const TWeakObjectPtr<UInteractionPoint>& Point : Pending)
		CancelIssue(Player, Point);
}

void URechargeSlot::FindReturnContacts(TSet<TWeakObjectPtr<AInteractableActor>>& NewContacts)
{
	TSet<TWeakObjectPtr<AInteractableActor>> Contacts;
	if (IsInteractionEnabled())
	{
		TArray<FOverlapResult> Overlaps;
		FCollisionQueryParams Query(SCENE_QUERY_STAT(RechargeSlotReturn), false, GetOwner());
		GetWorld()->OverlapMultiByObjectType(Overlaps, GetComponentLocation(), FQuat::Identity,
			FCollisionObjectQueryParams(FCollisionObjectQueryParams::AllObjects), FCollisionShape::MakeSphere(ReturnRadius), Query);
		for (const FOverlapResult& Overlap : Overlaps)
		{
			auto* Carrier = Cast<AInteractableActor>(Overlap.GetActor());
			if (!IsValid(Carrier) || Contacts.Contains(Carrier) || !Cast<IRecharger>(Carrier)
				|| !Carrier->IsFreeForInteraction())
				continue;

			const auto Points = Carrier->GetInteractionPoints();
			if (Points.ContainsByPredicate([](const UInteractionPoint* Point)
				{ return IsValid(Point) && Point->RechargeWeldConfirmed.IsBound(); }))
				continue;

			Contacts.Add(Carrier);
			if (!ReturnContacts.Contains(Carrier))
				NewContacts.Add(Carrier);
		}
	}
	ReturnContacts = MoveTemp(Contacts);
}

void URechargeSlot::ReturnCarrier(ABasicPlayer& Player, AInteractableActor& Carrier)
{
	auto* Recharger = CastChecked<IRecharger>(&Carrier);
	const EAmmoType Type = Recharger->GetAmmoType();
	const int32 Rounds = Recharger->GetRoundsRemaining();
	if (Type == EAmmoType::None || Rounds < 0)
		return;

	const int32 Current = Player.GetCurrentAmmo(Type);
	const int32 Transfer = FMath::Min(Rounds, Player.GetMaximumAmmo(Type) - Current);
	if (Transfer > 0 && Recharger->SetRoundsRemaining(Rounds - Transfer))
	{
		Player.CurrentAmmo.Set(Type, Current + Transfer);
		Player.ForceNetUpdate();
	}
	if (Recharger->GetRoundsRemaining() == 0)
		Carrier.Destroy();
}

void URechargeSlot::UpdatePlayer(ABasicPlayer& Player)
{
	TArray<TWeakObjectPtr<UInteractionPoint>, TInlineAllocator<2>> Cancelled;
	for (const auto& Pending : Player.PendingRechargeIssues)
	{
		const UInteractionPoint* Point = Pending.Key.Get();
		const UItemSlot* Target = Pending.Value.Target.Get();
		if (!IsValid(Point) || !IsValid(Target) || Target->GetRequestedInteractionPoint() != Point
			|| !Target->IsWeldedTo(Point))
			Cancelled.Add(Pending.Key);
	}
	for (const auto& Point : Cancelled)
		CancelIssue(Player, Point);

	URechargeSlot* Slots[] = {Player.LeftRechargeSlot, Player.RightRechargeSlot};
	TSet<TWeakObjectPtr<AInteractableActor>> Returns;
	bool bHasOperationalSlot = false;
	for (URechargeSlot* Slot : Slots)
		if (IsValid(Slot))
		{
			Slot->FindReturnContacts(Returns);
			bHasOperationalSlot |= Slot->IsInteractionEnabled();
		}
	for (const TWeakObjectPtr<AInteractableActor>& Return : Returns)
		if (AInteractableActor* Carrier = Return.Get(); IsValid(Carrier) && Carrier->IsFreeForInteraction())
			ReturnCarrier(Player, *Carrier);

	if (bHasOperationalSlot)
		UpdateDirectRecharge(Player);
	else
		Player.FailedDirectMounts.Reset();
}

double URechargeSlot::DirectDistanceSquared(const UItemSlot& Mount) const
{
	if (!IsInteractionEnabled())
		return TNumericLimits<double>::Max();
	const double Distance = FVector::DistSquared(GetComponentLocation(), Mount.GetPointLocation());
	return Distance <= FMath::Square(DirectRechargeRadius) ? Distance : TNumericLimits<double>::Max();
}

void URechargeSlot::UpdateDirectRecharge(ABasicPlayer& Player)
{
	URechargeSlot* Slots[] = {Player.LeftRechargeSlot, Player.RightRechargeSlot};
	TArray<FDirectRechargeCandidate, TInlineAllocator<2>> Candidates;
	for (const UHandSlot* Hand : TInlineComponentArray<UHandSlot*>(&Player))
	{
		AFirearm* Firearm = IsValid(Hand) ? Hand->GetConfirmedFirearm() : nullptr;
		if (!IsValid(Firearm) || !Firearm->IsDirectRechargeEnabled())
			continue;

		UItemSlot* Mount = Firearm->GetReadyRechargeMount();
		if (!IsValid(Mount) || Candidates.ContainsByPredicate([Mount](const auto& Entry) { return Entry.Mount == Mount; }))
			continue;

		FDirectRechargeCandidate Best{Firearm, Mount, nullptr, TNumericLimits<double>::Max()};
		for (URechargeSlot* Slot : Slots)
			if (IsValid(Slot))
			{
				const double Distance = Slot->DirectDistanceSquared(*Mount);
				if (Distance < Best.DistanceSquared)
				{
					Best.Slot = Slot;
					Best.DistanceSquared = Distance;
				}
			}
		if (Best.Slot)
			Candidates.Add(Best);
	}

	for (auto Failed = Player.FailedDirectMounts.CreateIterator(); Failed; ++Failed)
		if (!Candidates.ContainsByPredicate([&Failed](const auto& Entry)
			{ return Failed.Key().Get() == Entry.Mount && Failed.Value().Get() == Entry.Slot; }))
			Failed.RemoveCurrent();

	Candidates.Sort([](const auto& Left, const auto& Right)
	{
		if (Left.DistanceSquared != Right.DistanceSquared)
			return Left.DistanceSquared < Right.DistanceSquared;
		return Left.Mount->GetUniqueID() < Right.Mount->GetUniqueID();
	});
	for (const auto& Entry : Candidates)
		if (IsValid(Entry.Firearm)
			&& IsValid(Entry.Mount)
			&& Entry.Firearm->GetReadyRechargeMount() == Entry.Mount
			&& Entry.Slot->DirectDistanceSquared(*Entry.Mount) < TNumericLimits<double>::Max()
			&& !Player.FailedDirectMounts.Contains(Entry.Mount))
			if (Entry.Slot->Issue(Player, *Entry.Firearm, *Entry.Mount) == EIssueResult::Failed)
				Player.FailedDirectMounts.Add(Entry.Mount, Entry.Slot);
}
