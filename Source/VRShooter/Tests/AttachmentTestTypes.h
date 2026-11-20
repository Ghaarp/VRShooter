#pragma once

#include "CoreMinimal.h"
#include "InteractiveSystem/Player/Component/InventorySlot.h"
#include "InteractiveSystem/Player/Component/HandSlot.h"
#include "Items/ItemCube.h"
#include "AttachmentTestTypes.generated.h"

UCLASS(Transient, NotBlueprintable)
class UAttachmentTestSlot : public UItemSlot
{
	GENERATED_BODY()

public:
	virtual float GetAttachmentScaleRatio() const override { return ScaleRatio; }
	virtual bool UsesPhysicsAttachment() const override { return true; }
	virtual bool Weld(IInteractableSlavePoint* SlavePoint, bool bTeleportToSlave = false) override
	{
		++WeldCount;
		if (OnWeld)
			OnWeld();
		WeldedPoint = SlavePoint;
		return true;
	}
	virtual void Unweld(IInteractableSlavePoint* SlavePoint) override
	{
		if (WeldedPoint == SlavePoint)
			WeldedPoint = nullptr;
	}
	virtual bool IsWeldedTo(const IInteractableSlavePoint* SlavePoint) const override { return SlavePoint && WeldedPoint == SlavePoint; }

	IInteractableSlavePoint* WeldedPoint = nullptr;
	float ScaleRatio = 1.f;
	int32 WeldCount = 0;
	TFunction<void()> OnWeld;
};

UCLASS(Transient, NotBlueprintable)
class UAttachmentTestHand : public UHandSlot
{
	GENERATED_BODY()

public:
	virtual float GetAttachmentScaleRatio() const override { return ScaleRatio; }
	virtual bool Weld(IInteractableSlavePoint* SlavePoint, bool bTeleportToSlave = false) override
	{
		const bool bResult = Super::Weld(SlavePoint, bTeleportToSlave);
		if (OnWeld)
			OnWeld();
		return bResult;
	}

	float ScaleRatio = 1.f;
	TFunction<void()> OnWeld;
};

UCLASS(Transient, NotBlueprintable)
class AAttachmentActionTestItem : public AItemCube
{
	GENERATED_BODY()

public:
	virtual void Action_Implementation(const FItemActionArgs& Args) override { ++Actions; }
	virtual void SecondaryAction_Implementation() override { ++SecondaryActions; }

	int32 Actions = 0;
	int32 SecondaryActions = 0;
};
