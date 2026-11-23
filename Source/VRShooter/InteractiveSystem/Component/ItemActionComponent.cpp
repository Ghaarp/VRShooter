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
	if (!Item || (!Item->HasAuthority() && !Item->HasLocalNetOwner()))
		return false;
	const bool bPredict = Item->ShouldPredictItemAction(bSecondary);
	if ((Item->HasAuthority() || bPredict) && !Item->CanExecuteItemAction(bSecondary))
		return false;

	FItemActionArgs Args;
	if (!bSecondary && bPredict)
		Item->BuildActionArgs(Args);

	// Queue the execution before a predicted handler can change the current grip.
	ServerExecuteAction(Input.Point, Input.AttachmentId, Args);
	if (bPredict && !Item->HasAuthority())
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
	bool bSecondary = false;
	const AInteractableActor* Item = ResolveGrip(Point, AttachmentId, bSecondary);
	if (!Item || !Item->CanExecuteItemAction(bSecondary))
		return;
	if ((!Args.bHasEndpoint && !Args.AdditionalEndpoints.IsEmpty())
		|| Args.AdditionalEndpoints.Num() + int32(Args.bHasEndpoint) > Item->GetMaxItemActionEndpoints(bSecondary)
		|| (Args.bHasEndpoint && Args.Endpoint.ContainsNaN())
		|| Args.AdditionalEndpoints.ContainsByPredicate([](const FVector& Endpoint) { return Endpoint.ContainsNaN(); }))
		return;
	if (Item->ShouldPredictItemAction(bSecondary))
		MulticastExecuteAction(Item->GetOwner(), bSecondary, Args);
	else
	{
		FItemActionArgs ConfirmedArgs;
		if (!bSecondary)
			Item->BuildActionArgs(ConfirmedArgs);
		// No peer played this action early, so include the requesting owner.
		MulticastExecuteAction(nullptr, bSecondary, ConfirmedArgs);
	}
}

void UItemActionComponent::MulticastExecuteAction_Implementation(AActor* Source, bool bSecondary, const FItemActionArgs& Args)
{
	if (auto* Item = Cast<AInteractableActor>(GetOwner()))
		if (Item->HasAuthority() || !IsValid(Source) || !Source->HasLocalNetOwner())
			Item->DispatchAction(bSecondary, Args);
}
