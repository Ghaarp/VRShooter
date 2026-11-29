#pragma once

#include "InteractiveSystem/Actor/InteractableActor.h"
#include "InteractiveSystem/Component/InteractionPoint.h"
#include "Items/Firearm/Recharger.h"
#include "ColtCartridge.generated.h"

UCLASS(meta = (BlueprintSpawnableComponent))
class VRSHOOTER_API UColtCartridgeGrip : public UInteractionPoint
{
	GENERATED_BODY()

public:
	virtual bool IsInteractionEnabled() const override;
};

UCLASS(Blueprintable)
class VRSHOOTER_API AColtCartridge : public AInteractableActor, public IRecharger
{
	GENERATED_BODY()

public:
	AColtCartridge();
	virtual void PostInitializeComponents() override;
	virtual void Tick(float DeltaSeconds) override;
	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;
	virtual EAmmoType GetAmmoType() const override { return EAmmoType::Revolver; }
	virtual int32 GetCapacity() const override { return 1; }
	virtual int32 GetRoundsRemaining() const override { return RoundsRemaining; }
	virtual bool SetRoundsRemaining(int32 Rounds) override;
	virtual UInteractionPoint* GetRechargeAttachmentPoint(UItemSlot& Target) const override;
	virtual bool RequestRechargeAttachment(UItemSlot& Target, bool bInstant) override;
	bool GetNosePosition(FVector& Position) const;
	bool HasChamberReservation() const;
	bool IsLive() const { return RoundsRemaining == 1 && !bSpent; }
	void MarkSpent();
	void LaunchFromChamber(const FTransform& SeatedPose, const FVector& Velocity, const FVector& AngularVelocity);

private:
	UPROPERTY(Transient)
	TObjectPtr<UColtCartridgeGrip> Grip;

	UPROPERTY(Transient)
	TObjectPtr<UInteractionPoint> InsertionPoint;

	double NoseLength = 0.;
	UPROPERTY(Replicated)
	int32 RoundsRemaining = 1;
	UPROPERTY(Replicated, VisibleInstanceOnly, BlueprintReadOnly, Category = "Ammo", meta = (AllowPrivateAccess = "true"))
	bool bSpent = false;
};
