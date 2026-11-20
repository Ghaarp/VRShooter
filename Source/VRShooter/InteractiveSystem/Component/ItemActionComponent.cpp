#include "InteractiveSystem/Component/ItemActionComponent.h"

#include "InteractiveSystem/Actor/InteractableActor.h"
#include "InteractiveSystem/Component/InteractionPoint.h"
#include "InteractiveSystem/Player/Component/HandSlot.h"

UItemActionComponent::UItemActionComponent()
{
	SetIsReplicatedByDefault(true);
}

bool UItemActionComponent::ExecuteAction(const FItemActionInput& Input)
{
	bool bSecondary = false;
	AInteractableActor* Item = ResolveGrip(Input.Point, Input.AttachmentId, bSecondary);
	if (!Item || (!Item->HasAuthority() && !Item->HasLocalNetOwner()) || !Item->CanExecuteItemAction(bSecondary))
		return false;

	FItemActionArgs Args;
	if (!bSecondary)
		Item->BuildActionArgs(Args);

	// Queue the execution before a predicted handler can change the current grip.
	ServerExecuteAction(Input.Point, Input.AttachmentId, Args);
	if (!Item->HasAuthority())
		Item->DispatchAction(bSecondary, Args);
	return true;
}

bool UItemActionComponent::IsPrimaryActionGrip(UInteractionPoint* Point, uint32 AttachmentId) const
{
	bool bSecondary = false;
	return ResolveGrip(Point, AttachmentId, bSecondary) && !bSecondary;
}

AInteractableActor* UItemActionComponent::ResolveGrip(UInteractionPoint* Point, uint32 AttachmentId, bool& bSecondary) const
{
	if (!IsValid(Point))
		return nullptr;
	AInteractableActor* Item = Point->GetActionTarget(bSecondary);
	if (!IsValid(Item) || Item != GetOwner())
		return nullptr;
	const auto& State = Point->GetAttachmentState();
	const auto* Hand = Cast<UHandSlot>(State.MasterPoint);
	if (!IsValid(Hand)
		|| Item->GetOwner() != Hand->GetOwner()
		|| Hand->GetRequestedInteractionPoint() != Point
		|| State.AttachmentId != AttachmentId
		|| !State.IsWeld
		|| State.BindingActor != Point->GetPointOwner())
		return nullptr;
	return Item;
}

void UItemActionComponent::ServerExecuteAction_Implementation(UInteractionPoint* Point, uint32 AttachmentId, const FItemActionArgs& Args)
{
	if (Args.bHasEndpoint && Args.Endpoint.ContainsNaN())
		return;
	bool bSecondary = false;
	if (const AInteractableActor* Item = ResolveGrip(Point, AttachmentId, bSecondary); Item && Item->CanExecuteItemAction(bSecondary))
		MulticastExecuteAction(Item->GetOwner(), bSecondary, Args);
}

void UItemActionComponent::MulticastExecuteAction_Implementation(AActor* Source, bool bSecondary, const FItemActionArgs& Args)
{
	if (auto* Item = Cast<AInteractableActor>(GetOwner()))
		if (Item->HasAuthority() || !IsValid(Source) || !Source->HasLocalNetOwner())
			Item->DispatchAction(bSecondary, Args);
}
