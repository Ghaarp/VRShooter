// Fill out your copyright notice in the Description page of Project Settings.


#include "InteractiveSystem/Player/Component/InventorySlot.h"
#include "InteractiveSystem/Actor/InteractableActor.h"
#include "InteractiveSystem/Component/InteractionPoint.h"

UInventorySlot::UInventorySlot()
{
	SetPointType(InteractablePointType::Outer);
	InteractionDisplayName = NSLOCTEXT("Interaction", "InventorySlot", "Inventory");
}

UInteractionPoint* UInventorySlot::GetStoredMainPoint() const
{
	const UInteractionPoint* Stored = Cast<UInteractionPoint>(GetRequestedInteractionPoint() ? GetRequestedInteractionPoint()->_getUObject() : nullptr);
	if (!IsValid(Stored) || Stored->GetAttachmentState().MasterPoint != this || !Stored->GetAttachmentState().IsWeld)
		return nullptr;
	AInteractableActor* Item = Cast<AInteractableActor>(Stored->GetOwner());
	IInteractableSlavePoint* Main = Item ? Item->GetMainPoint() : nullptr;
	return Main ? Cast<UInteractionPoint>(Main->_getUObject()) : nullptr;
}

FText UInventorySlot::GetInteractionDisplayName() const
{
	const UInteractionPoint* Main = GetStoredMainPoint();
	return Main ? Main->GetInteractionDisplayName() : Super::GetInteractionDisplayName();
}

UInteractionPoint* UInventorySlot::FindStoragePoint(const UItemSlot& Source, AActor* Item)
{
	if (!IsInventorySlot()
		|| GetOwner() != Source.GetOwner()
		|| GetWorld() != Source.GetWorld()
		|| !IsInteractionEnabled()
		|| GetInteractablePointType() != InteractablePointType::Outer
		|| !IsAvailableForInteraction()
		|| Item == GetPointOwner())
		return nullptr;
	return FindCompatiblePoint(Item);
}

UInteractionPoint* UInventorySlot::FindDepositPoint(const UItemSlot& Source, const UInteractionPoint& Grip)
{
	const auto& State = Grip.GetAttachmentState();
	if (State.MasterPoint != &Source || !State.IsWeld)
		return nullptr;
	AInteractableActor* Item = Cast<AInteractableActor>(Grip.GetPointOwner());
	UInteractionPoint* Outer = FindStoragePoint(Source, Item);
	if (!Outer)
		return nullptr;
	for (const UInteractionPoint* Point : Item->GetInteractionPoints())
		if (IsValid(Point->GetAttachmentState().MasterPoint) && Point->GetAttachmentState().MasterPoint != &Source)
			return nullptr;
	return Outer;
}

