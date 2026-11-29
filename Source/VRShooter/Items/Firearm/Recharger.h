#pragma once

#include "Items/Firearm/AmmoType.h"
#include "UObject/Interface.h"
#include "Recharger.generated.h"

class UItemSlot;
class UInteractionPoint;

UINTERFACE(MinimalAPI, meta = (CannotImplementInterfaceInBlueprint))
class URecharger : public UInterface
{
	GENERATED_BODY()
};

class VRSHOOTER_API IRecharger
{
	GENERATED_BODY()

public:
	virtual EAmmoType GetAmmoType() const = 0;
	virtual int32 GetCapacity() const = 0;
	virtual int32 GetRoundsRemaining() const = 0;
	virtual bool SetRoundsRemaining(int32 Rounds) = 0;
	virtual UInteractionPoint* GetRechargeAttachmentPoint(UItemSlot& Target) const = 0;

	// Returns whether the normal attachment path accepted the request.
	virtual bool RequestRechargeAttachment(UItemSlot& Target, bool bInstant);
};
