#include "InteractiveSystem/UI/InventoryInteractionUIComponent.h"

#include "InteractiveSystem/UI/InteractionUILayout.h"
#include "InteractiveSystem/Player/Component/InventorySlot.h"
#include "InteractiveSystem/Player/Component/HandSlot.h"
#include "Player/VRPlayer.h"

void UInventoryInteractionUIComponent::InitializeSlot(UInventorySlot* InSlot, UCameraComponent* InCamera)
{
	if (InventorySlot.IsValid())
		RemoveTickPrerequisiteComponent(InventorySlot.Get());
	InventorySlot = InSlot;
	bFollowHandSelection = false;
	Initialize(nullptr, InCamera);
	if (InSlot)
		AddTickPrerequisiteComponent(InSlot);
	if (GetOwner())
		for (UHandSlot* Hand : TInlineComponentArray<UHandSlot*>(GetOwner()))
			AddTickPrerequisiteComponent(Hand);
}

void UInventoryInteractionUIComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	if (const AVRPlayer* Player = Cast<AVRPlayer>(GetOwner()))
	{
		const FInventoryLeashSettings& Settings = Player->GetInventoryLeashSettings();
		ApplyLeashSettings(Settings);
		SlotAnchorRadius = Settings.SlotAnchorRadius;
	}
	UInventorySlot* Slot = InventorySlot.Get();
	bool bCanInteract = false;
	if (IsActive()
		&& IsLocalView()
		&& Slot
		&& Slot->GetOwner() == GetOwner()
		&& Slot->IsInteractionEnabled())
		for (UHandSlot* Hand : TInlineComponentArray<UHandSlot*>(GetOwner()))
			if (Hand->IsRegistered()
				&& Hand->HasBegunPlay()
				&& Hand->IsActive()
				&& Hand->IsComponentTickEnabled()
				&& Hand->CanUseInventorySlot(Slot))
			{
				bCanInteract = true;
				break;
			}
	SetTarget(bCanInteract ? Slot : nullptr);
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
}

bool UInventoryInteractionUIComponent::BuildCalloutLayout(const FVector& LocalPoint, const FVector2D& DesiredSize,
	InteractablePointHand Hand, float DeltaTime, InteractionUILayout::FLayout& Layout)
{
	return InteractionUILayout::BuildInventorySlot(static_cast<int32>(SlotAnchor), Distance,
		SlotAnchorRadius * FMath::Max(0.f, AnchorRadiusPercent) / 100.f, SafeHalfAngles,
		FVector2D(FMath::Max(1.f, LabelWidth), FMath::Max(0.1f, LabelHeight)), DesiredSize, LabelGap, Layout);
}
