#pragma once

#include "InteractiveSystem/Player/Component/ItemSlot.h"
#include "FirearmMount.generated.h"

UCLASS(Abstract)
class VRSHOOTER_API UFirearmMount : public UItemSlot
{
	GENERATED_BODY()

public:
	UFirearmMount();
	virtual TOptional<double> GetCaptureDistanceSquared(const UInteractionPoint& Anchor) const PURE_VIRTUAL(UFirearmMount::GetCaptureDistanceSquared, return {};);
};
