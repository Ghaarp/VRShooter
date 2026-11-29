#pragma once

#include "GameFramework/GameModeBase.h"
#include "Items/Rifle/RifleMagazine.h"
#include "Player/BasicPlayer.h"
#include "RechargeSlotTestTypes.generated.h"

class UHandSlot;

UCLASS(Transient, NotBlueprintable)
class ARechargeTestPawn : public ABasicPlayer
{
	GENERATED_BODY()

public:
	ARechargeTestPawn();
	URechargeSlot* GetLeftSlot() const { return LeftRechargeSlot; }
	URechargeSlot* GetRightSlot() const { return RightRechargeSlot; }

	UPROPERTY()
	TObjectPtr<UHandSlot> LeftHand;

	UPROPERTY()
	TObjectPtr<UHandSlot> RightHand;
};

UCLASS(Transient, NotBlueprintable)
class ARechargeTestGameMode : public AGameModeBase
{
	GENERATED_BODY()

public:
	ARechargeTestGameMode() { DefaultPawnClass = ARechargeTestPawn::StaticClass(); }
};

UCLASS(Transient, NotBlueprintable)
class ARechargeTestMagazine : public ARifleMagazine
{
	GENERATED_BODY()

public:
	ARechargeTestMagazine();
	virtual int32 GetCapacity() const override { return 10; }
};
