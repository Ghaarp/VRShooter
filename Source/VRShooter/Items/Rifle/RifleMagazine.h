#pragma once

#include "InteractiveSystem/Actor/InteractableActor.h"
#include "RifleMagazine.generated.h"

class UInteractionPoint;
class UMagazineWell;

UCLASS(Blueprintable)
class VRSHOOTER_API ARifleMagazine : public AInteractableActor
{
	GENERATED_BODY()

public:
	virtual void PostInitializeComponents() override;
	virtual void Tick(float DeltaSeconds) override;
	virtual void ActionInput_Implementation(const FItemActionInput& Input) override;
	virtual void Action_Implementation(const FItemActionArgs& Args) override;
	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;
	bool TryTakeRound();
	int32 GetRoundsRemaining() const { return RoundsRemaining; }
	UInteractionPoint* GetInsertionPoint() const { return MagazineInsertionPoint; }

private:
	friend class UMagazineWell;

	UPROPERTY(EditAnywhere, Replicated, BlueprintReadOnly, Category = "Magazine", meta = (ClampMin = "0", AllowPrivateAccess = "true"))
	int32 RoundsRemaining = 2;

	UPROPERTY(Transient)
	TObjectPtr<UInteractionPoint> MagazineGrip;

	UPROPERTY(Transient)
	TObjectPtr<UInteractionPoint> MagazineInsertionPoint;

	TWeakObjectPtr<UMagazineWell> ReleasedWell;
};
