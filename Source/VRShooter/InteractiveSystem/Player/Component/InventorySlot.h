// Fill out your copyright notice in the Description page of Project Settings.

#pragma once

#include "CoreMinimal.h"
#include "InteractiveSystem/Player/Component/ItemSlot.h"
#include "InventorySlot.generated.h"

/**
 * 
 */
UCLASS()
class VRSHOOTER_API UInventorySlot : public UItemSlot
{
	GENERATED_BODY()

public:
	UInventorySlot();

	/** Optional body socket for hand reach and the Leash. Storage still uses SocketName. */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Interaction")
	FName InteractionSocketName;

	virtual FVector GetPointLocation() const override;
	UInteractionPoint* GetStoredMainPoint() const;
	UInteractionPoint* FindStoragePoint(const UItemSlot& Source, AActor* Item);
	UInteractionPoint* FindDepositPoint(const UItemSlot& Source, const UInteractionPoint& Grip);
	virtual FText GetInteractionDisplayName() const override;
	virtual bool IsInventorySlot() const override { return true; }
};
