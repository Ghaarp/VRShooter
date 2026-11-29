#pragma once

#include "InteractiveSystem/Player/Component/ItemSlot.h"
#include "RechargeSlot.generated.h"

class ABasicPlayer;
class AFirearm;
class AInteractableActor;
class UHandSlot;

UCLASS()
class VRSHOOTER_API URechargeSlot : public UItemSlot
{
	GENERATED_BODY()

public:
	virtual bool IsInteractionEnabled() const override;
	FText GetAmmoLabel(const UHandSlot& Hand) const;
	void Withdraw(UHandSlot& Hand, AFirearm& Firearm);

protected:
	// Recharge slots transact ammunition through the hand or weapon mount.
	virtual void ServerRequestInteraction_Implementation(UInteractionPoint*, uint32) override {}

private:
	friend class ABasicPlayer;

	enum class EIssueResult : uint8
	{
		Unavailable,
		Failed,
		Accepted
	};

	UPROPERTY(EditDefaultsOnly, Category = "Ammo",
		meta = (DisplayName = "Direct recharge radius", ClampMin = "0", Units = "cm"))
	float DirectRechargeRadius = 15.f;

	static void UpdatePlayer(ABasicPlayer& Player);
	static void UpdateDirectRecharge(ABasicPlayer& Player);
	static void CancelPendingIssues(ABasicPlayer& Player);
	static void CancelIssue(ABasicPlayer& Player, const TWeakObjectPtr<UInteractionPoint>& PendingPoint);
	static void ReturnCarrier(ABasicPlayer& Player, AInteractableActor& Carrier);
	void FindReturnContacts(TSet<TWeakObjectPtr<AInteractableActor>>& NewContacts);
	EIssueResult Issue(ABasicPlayer& Player, AFirearm& Firearm, UItemSlot& Target);
	void CommitIssue(TWeakObjectPtr<UInteractionPoint> PendingPoint);
	double DirectDistanceSquared(const UItemSlot& Mount) const;

	TSet<TWeakObjectPtr<AInteractableActor>> ReturnContacts;
};
