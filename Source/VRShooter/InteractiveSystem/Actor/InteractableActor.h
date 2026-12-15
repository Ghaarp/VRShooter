// Fill out your copyright notice in the Description page of Project Settings.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "InteractiveSystem/Interface/Interactable.h"
#include "InteractiveSystem/Physics/ItemCollisionIgnores.h"
#include "UObject/WeakInterfacePtr.h"
#include "InteractableActor.generated.h"

class UPrimitiveComponent;
class UInteractionPoint;
class UItemActionComponent;
struct FItemActionArgs;
struct FItemActionInput;

USTRUCT(BlueprintType)
struct VRSHOOTER_API FAttachmentSession
{
	GENERATED_BODY()

	FAttachmentSession() = default;
	FAttachmentSession(IInteractableSlavePoint* InSlavePoint, IInteractableMasterPoint* InMasterPoint, const FTransform& ActorTransform);

	UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category = "Interaction")
	bool bIsAttaching = false;

	float TimeElapsed = 0.f;
	FTransform StartPointTransform = FTransform::Identity;
	FTransform PointRelativeTransform = FTransform::Identity;
	FVector StartActorScale = FVector::OneVector;
	TWeakInterfacePtr<IInteractableSlavePoint> SlavePoint;
	TWeakInterfacePtr<IInteractableMasterPoint> MasterPoint;
	TArray<TWeakObjectPtr<UPrimitiveComponent>> SimulatedComponents;
};

UCLASS(Abstract)
class VRSHOOTER_API AInteractableActor : public AActor, public IInteractable
{
	GENERATED_BODY()
	
public:	
	// Sets default values for this actor's properties
	AInteractableActor();

protected:
	// Called when the game starts or when spawned
	virtual void BeginPlay() override;
	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Interaction", meta = (AllowPrivateAccess = "true"))
	InteractionActorType ActorType = InteractionActorType::None;

	UPROPERTY(Replicated, VisibleInstanceOnly, BlueprintReadOnly, Category = "Interaction")
	EItemLifecycleState LifecycleState = EItemLifecycleState::Idle;
	
public:	
	// Called every frame
	virtual void Tick(float DeltaTime) override;

	virtual InteractionActorType GetInteractionActorType() const override { return ActorType; }
	virtual IInteractableSlavePoint* GetMainPoint() override;
	bool IsFreeForInteraction() const;
	AInteractableActor* GetMountParent() const;
	TInlineComponentArray<UInteractionPoint*> GetInteractionPoints() const;

	/** Local Trigger sample. The item decides when to execute an action. */
	UFUNCTION(BlueprintNativeEvent, Category = "Interaction")
	void ActionInput(const FItemActionInput& Input);
	virtual bool UsesAnalogPrimaryAction() const { return false; }
	virtual void ActionInput_Implementation(const FItemActionInput& Input);
	virtual void OnActionInputReleased(UInteractionPoint* Point, uint32 AttachmentId) {}

	UItemActionComponent* GetActionComponent() const { return ActionComponent; }

	UFUNCTION(BlueprintNativeEvent, Category = "Interaction")
	void Action(const FItemActionArgs& Args);
	virtual void Action_Implementation(const FItemActionArgs& Args);
	virtual bool CanExecuteItemAction(bool bSecondary) const { return true; }
	EItemLifecycleState GetLifecycleState() const { return LifecycleState; }

	UFUNCTION(BlueprintNativeEvent, Category = "Interaction")
	void ReloadAction();
	virtual void ReloadAction_Implementation();

	UFUNCTION(BlueprintNativeEvent, Category = "Interaction")
	void SecondaryAction();
	virtual void SecondaryAction_Implementation();

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction")
	FText InteractionDisplayName = NSLOCTEXT("Interaction", "Item", "Item");
	virtual void Attach(IInteractableSlavePoint* SlavePoint, IInteractableMasterPoint* MasterPoint, bool bIsInstant = false) override;
	virtual void Detach(IInteractableSlavePoint* SlavePoint) override;
	virtual void DetachAll() override;
	bool IsAttaching() const { return AttachmentSession.bIsAttaching; }
	bool IsAttached() const;
	void CallDetach();
	uint32 NextOwnershipId() { return ++OwnershipSerial; }
	bool AcceptOwnership(uint32 Id);
	float GetAttachmentTime() const { return AttachmentTime; }

protected:
	virtual void BuildActionArgs(FItemActionArgs& Args) const {}
	virtual bool ShouldPredictItemAction(bool bSecondary) const { return true; }
	virtual int32 GetMaxItemActionEndpoints(bool bSecondary) const { return bSecondary ? 0 : 1; }
	void AttachmentTick(float DeltaTime);

private:
	friend class UInteractionPoint;
	friend class UItemActionComponent;
	void DispatchAction(bool bSecondary, const FItemActionArgs& Args);
	void RefreshGripOwner(const AInteractableActor& BindingActor);

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Interaction", meta = (AllowPrivateAccess = "true"))
	TObjectPtr<UItemActionComponent> ActionComponent;

	TOptional<TWeakObjectPtr<AActor>> OwnerBeforeGrip;

	void UpdateAttachmentTransform(float Alpha);
	float AttachmentProgress() const;
	void CompleteAttachment(bool bTeleportMasterToSlave = false);
	void ResetAttachment(bool bRestorePhysics);
	void UpdateAttachmentPhysics(bool bRestoreOriginal);
	void CapturePhysicsState();
	void UpdateAttachmentCollision(bool bRestoreOriginal);
	struct FOriginalPhysicsState
	{
		TWeakObjectPtr<UPrimitiveComponent> Body;
		bool bSimulating;
		bool bGravity;
		ECollisionEnabled::Type CollisionEnabled;
	};
	FItemCollisionIgnores PlayerCollisionIgnores;
	TArray<FOriginalPhysicsState> OriginalPhysicsState;
	TOptional<FVector> OriginalActorScale;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Interaction", meta = (AllowPrivateAccess = "true", ClampMin = "0.0", Units = "s"))
	float AttachmentTime = 0.2f;

	UPROPERTY(Transient, VisibleInstanceOnly, BlueprintReadOnly, Category = "Interaction", meta = (AllowPrivateAccess = "true"))
	FAttachmentSession AttachmentSession;

	uint64 AttachmentSerial = 0;
	uint32 OwnershipSerial = 0;
	uint32 AppliedOwnershipId = 0;
};
