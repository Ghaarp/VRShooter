// Fill out your copyright notice in the Description page of Project Settings.

#pragma once

#include "CoreMinimal.h"
#include "InteractiveSystem/Player/Component/ItemSlot.h"
#include "UObject/WeakInterfacePtr.h"
#include "HandSlot.generated.h"

class UPhysicsConstraintComponent;
class UPrimitiveComponent;
class UGrabManager;
class UInventorySlot;
class AInteractableActor;
class AFirearm;
class URechargeSlot;

USTRUCT()
struct FInteractionPointResult
{
	GENERATED_BODY()

public:
	TWeakInterfacePtr<IInteractablePoint> Point;
	bool bIsInventorySlot = false;
};

UCLASS()
class VRSHOOTER_API UHandSlot : public UItemSlot
{
	GENERATED_BODY()

public:
	UHandSlot();
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

	void SetPhysicalHand(UPrimitiveComponent* InPhysicalHand);
	UPrimitiveComponent* GetPhysicalHand() const { return PhysicalHand.Get(); }
	void SetGrabManager(UGrabManager* InGrabManager);
	UGrabManager* GetGrabManager() const { return GrabManager.Get(); }
	virtual bool UsesPhysicsAttachment() const override { return true; }
	// Attachment follows the live IK target; selection keeps the component origin.
	virtual FTransform GetPointTransform() const override;
	FInteractionPointResult FindPointForInteraction();
	void Grab();
	const FInteractionPointResult& GetCachedInteractionResult() const { return CachedInteractionResult; }
	void Release();
	void ActionInput(bool bHeld, float Pressure = 1.f);
	void AnalogActionInput(float Pressure, float HammerPull, bool bManualGesture, bool bCanceled = false);
	bool HasAnalogActionGrip() const;
	void ReloadAction();

	UFUNCTION(Server, Reliable)
	void ServerReloadAction(UInteractionPoint* Point, uint32 AttachmentId);

	UFUNCTION(Server, Reliable)
	void ServerReleaseToInventory(UInventorySlot* Target, UInteractionPoint* SourcePoint, uint32 SourceAttachmentId,
		uint32 ExpectedRevision, uint32 TargetRevision);
	UFUNCTION(Server, Reliable)
	void ServerGrabFromInventory(UInventorySlot* Source, UInteractionPoint* MainPoint, uint32 ExpectedRevision,
		uint32 SourceRevision, uint32 SourceAttachmentId);
	UFUNCTION(Server, Reliable)
	void ServerGrabFromRechargeSlot(URechargeSlot* Source, AFirearm* ExpectedFirearm, uint32 ExpectedRevision);

	AFirearm* GetConfirmedFirearm() const;
	AFirearm* GetOtherHandFirearm() const;
	bool IsHandFree() const { return IsAvailableForInteraction(); }
	
	bool GetInteractionRay(FVector& Start, FVector& End);
	bool CanUseInteractionPoint(IInteractablePoint* Point);
	bool CanUseInventorySlot(UInventorySlot* Slot);

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual bool CreateWeld(IInteractableSlavePoint* SlavePoint, USceneComponent* Root, bool bTeleportToSlave) override;
	virtual void DestroyWeld() override;
	virtual bool IsWeldValid() const override;

private:
	bool CanReachInteractionPoint(IInteractablePoint* Point) const;
	bool CanInteractWith(IInteractablePoint* Point);
	bool IsHeldByOtherHand(const IInteractableSlavePoint* Point) const;
	UPrimitiveComponent* GetWeldedBody() const;
	void ReleaseConstraint();

	UPROPERTY()
	TObjectPtr<UPrimitiveComponent> PhysicalHand;

	UPROPERTY()
	TObjectPtr<UPhysicsConstraintComponent> WeldConstraint;

	TWeakObjectPtr<UGrabManager> GrabManager;
	TWeakObjectPtr<UInteractionPoint> ActiveActionPoint;
	TWeakObjectPtr<AInteractableActor> ActiveActionItem;
	uint32 ActiveActionAttachmentId = 0;
	// Updated by TickComponent; Grab consumes the last selection without another query.
	FInteractionPointResult CachedInteractionResult;
	
	
	FInteractionPointResult FindPointByRange();
	FInteractionPointResult FindPointByRaycast();
};
