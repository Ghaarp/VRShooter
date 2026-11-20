#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "Engine/NetSerialization.h"
#include "ItemActionComponent.generated.h"

class AInteractableActor;
class UInteractionPoint;

USTRUCT(BlueprintType)
struct VRSHOOTER_API FItemActionArgs
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Interaction")
	bool bHasEndpoint = false;

	UPROPERTY(BlueprintReadOnly, Category = "Interaction")
	FVector_NetQuantize10 Endpoint = FVector::ZeroVector;
};

USTRUCT(BlueprintType)
struct VRSHOOTER_API FItemActionInput
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Interaction")
	TObjectPtr<UInteractionPoint> Point;

	UPROPERTY(BlueprintReadOnly, Category = "Interaction")
	bool bJustPressed = false;

	UPROPERTY(BlueprintReadOnly, Category = "Interaction")
	bool bSecondary = false;

	UPROPERTY()
	uint32 AttachmentId = 0;
};

UCLASS()
class VRSHOOTER_API UItemActionComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UItemActionComponent();

	/** Execute one action using the grip from ActionInput. Keep the input for deferred execution if needed. */
	UFUNCTION(BlueprintCallable, Category = "Interaction")
	bool ExecuteAction(const FItemActionInput& Input);
	bool IsPrimaryActionGrip(UInteractionPoint* Point, uint32 AttachmentId) const;

private:
	AInteractableActor* ResolveGrip(UInteractionPoint* Point, uint32 AttachmentId, bool& bSecondary) const;

	UFUNCTION(Server, Reliable)
	void ServerExecuteAction(UInteractionPoint* Point, uint32 AttachmentId, const FItemActionArgs& Args);

	UFUNCTION(NetMulticast, Reliable)
	void MulticastExecuteAction(AActor* Source, bool bSecondary, const FItemActionArgs& Args);
};
