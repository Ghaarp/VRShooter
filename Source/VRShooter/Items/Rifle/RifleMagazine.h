#pragma once

#include "InteractiveSystem/Actor/InteractableActor.h"
#include "Items/Firearm/Recharger.h"
#include "RifleMagazine.generated.h"

class UInteractionPoint;
class UMagazineWell;

UCLASS(Blueprintable)
class VRSHOOTER_API ARifleMagazine : public AInteractableActor, public IRecharger
{
	GENERATED_BODY()

public:
	virtual void PostInitializeComponents() override;
	virtual void Tick(float DeltaSeconds) override;
	virtual void ActionInput_Implementation(const FItemActionInput& Input) override;
	virtual void Action_Implementation(const FItemActionArgs& Args) override;
	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;
	bool TryTakeRound();
	virtual EAmmoType GetAmmoType() const override { return EAmmoType::Rifle; }
	virtual int32 GetCapacity() const override { return Capacity; }
	virtual int32 GetRoundsRemaining() const override { return RoundsRemaining; }
	virtual bool SetRoundsRemaining(int32 Rounds) override;
	virtual UInteractionPoint* GetRechargeAttachmentPoint(UItemSlot& Target) const override;
	virtual bool RequestRechargeAttachment(UItemSlot& Target, bool bInstant) override;
	UInteractionPoint* GetInsertionPoint() const { return MagazineInsertionPoint; }

private:
	friend class UMagazineWell;

	UPROPERTY(EditAnywhere, Replicated, BlueprintReadOnly, Category = "Magazine", meta = (ClampMin = "0", AllowPrivateAccess = "true"))
	int32 RoundsRemaining = 2;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Magazine", meta = (ClampMin = "1", AllowPrivateAccess = "true"))
	int32 Capacity = 25;

	UPROPERTY(Transient)
	TObjectPtr<UInteractionPoint> MagazineGrip;

	UPROPERTY(Transient)
	TObjectPtr<UInteractionPoint> MagazineInsertionPoint;

	TWeakObjectPtr<UMagazineWell> ReleasedWell;
};
