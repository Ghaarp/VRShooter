#pragma once

#include "CoreMinimal.h"
#include "InteractiveSystem/UI/InteractionUIComponent.h"
#include "InventoryInteractionUIComponent.generated.h"

class UInventorySlot;

UENUM(BlueprintType)
enum class EInventoryUIAnchor : uint8
{
	LeftSpine,
	RightSpine,
	LeftBelt,
	RightBelt
};

/** One local leash per inventory slot, shared by both eligible hands. */
UCLASS(ClassGroup=(Interaction), HideCategories=("Interaction UI", "Interaction UI|Layout", "Interaction UI|Appearance", "Interaction UI|Rendering", "Interaction UI|Inventory"), meta=(BlueprintSpawnableComponent))
class VRSHOOTER_API UInventoryInteractionUIComponent : public UInteractionUIComponent
{
	GENERATED_BODY()

public:
	void InitializeSlot(UInventorySlot* InSlot, UCameraComponent* InCamera);
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Interaction UI|Inventory")
	EInventoryUIAnchor SlotAnchor = EInventoryUIAnchor::RightBelt;

	/** Physical radius shared by all four diagonal anchors; safe fitting may reduce it. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Interaction UI|Inventory", meta=(ClampMin="0.0", Units="cm"))
	float SlotAnchorRadius = 25.f;

protected:
	virtual bool BuildCalloutLayout(const FVector& LocalPoint, const FVector2D& DesiredSize,
		InteractablePointHand Hand, float DeltaTime, InteractionUILayout::FLayout& Layout) override;

private:
	TWeakObjectPtr<UInventorySlot> InventorySlot;
};
