// Fill out your copyright notice in the Description page of Project Settings.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Character.h"
#include "InteractiveSystem/Interface/InteractionMaster.h"
#include "InteractiveSystem/Interface/GrabManagerCompatible.h"
#include "InteractiveSystem/Common/Enums.h"
#include "Items/Firearm/AmmoType.h"

#include "Player/Component/Locomotion/Interface/LocomotionCompatible.h"
#include "Player/Component/IK/Interface/BodyIKCompatible.h"
#include "Player/Component/IK/Interface/HandsIKCompatible.h"
#include "BasicPlayer.generated.h"

class UInventorySlot;
class USkeletalMeshComponent;
class UCameraComponent;
class ULocomotionComponent;
class ULegsIKComponent;
class UHandsIKHelper;
class UGrabManager;
class URechargeSlot;
class UInteractionPoint;
class UItemSlot;
class AInteractableActor;

struct FSocketTransformLocal;

UCLASS()
class VRSHOOTER_API ABasicPlayer : public ACharacter, 
	public ILocomotionCompatible, 
	public IBodyIKCompatible,
	public IHandsIKCompatible,
	public IInteractionMaster,
	public IGrabManagerCompatible
{
	GENERATED_BODY()

public:
	// Sets default values for this pawn's properties
	ABasicPlayer(const FObjectInitializer& ObjectInitializer = FObjectInitializer::Get());

	// Called every frame
	virtual void Tick(float DeltaTime) override;
	virtual void TeleportSucceeded(bool bIsATest) override;
	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

	int32 GetCurrentAmmo(EAmmoType Type) const { return CurrentAmmo.Get(Type); }
	int32 GetMaximumAmmo(EAmmoType Type) const { return MaximumAmmo.Get(Type); }

	// Called to bind functionality to input
	virtual void SetupPlayerInputComponent(class UInputComponent* PlayerInputComponent) override;
	virtual FSocketTransformLocal GetSocketTransform(FName Socket);

	// Functions ----------------------------------------

	// ILocomotionCompatible interface ----------------------------------
	virtual UCameraComponent* GetCamera() const override { return CameraComponent; };
	virtual void AddMovementInput(FVector Input) override { Super::AddMovementInput(Input); };
	virtual UCharacterMovementComponent* GetCharacterMovementComponent() const override;
	virtual UCapsuleComponent* GetCapsuleComponent() const override { return Super::GetCapsuleComponent(); };
	virtual float GetMaxWalkingSpeed() const override;
	virtual float GetMaxRunningSpeed() const override;
	virtual FVector GetVelocity() const override { return Super::GetVelocity(); };
	virtual FVector GetActorLocation() const override { return Super::GetActorLocation(); };
	virtual float GetScaleRatio() const override { return PlayerScaleRatio; };
	virtual void UpdateWalkRun(bool bIsRunning) const override;
	virtual void Jump() override { Super::Jump(); };
	virtual FLocomotionHeightValue GetHeightValue() const override;

	// IBodyIKCompatible interface -------------------------------------
	virtual void SetIKOffset(float Offset) override { IKOffset = Offset; }

	// IHandsIKCompatible interface -------------------------------------
	virtual FTransform GetLeftHandSimulatedTransform() const override { return FTransform(); };
	virtual FTransform GetRightHandSimulatedTransform() const override { return FTransform(); };
	virtual FVector GetMeshForwardVector() const override;
	virtual float GetMeshToCapsuleYawOffset() const override;
	virtual FVector GetAimPoint() const override;
	
	// IInteractionMaster interface -------------------------------------
	virtual USkeletalMeshComponent* GetFullBodyMesh() const override { return FullBodyMesh; };

	// IGrabManagerCompatible interface ---------------------------------
	virtual UGrabManager* GetGrabManager() const override { return GrabManager; }

protected:
	// Called when the game starts or when spawned
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

	// Components ---------------------------------------
	UPROPERTY(Category = Character, VisibleAnywhere, BlueprintReadOnly, meta = (AllowPrivateAccess = "true"))
	TObjectPtr<UCameraComponent> CameraComponent;

	// Blueprint compatibility alias for ACharacter's single native mesh component.
	UPROPERTY(Category = Character, VisibleAnywhere, BlueprintReadOnly, meta = (AllowPrivateAccess = "true", DisplayName = "FullBodyMesh"))
	TObjectPtr<USkeletalMeshComponent> FullBodyMesh;

	UPROPERTY(Category = Character, VisibleAnywhere, BlueprintReadOnly, meta = (AllowPrivateAccess = "true"))
	TObjectPtr<ULocomotionComponent> LocomotionComponent;

	UPROPERTY(Category = Character, VisibleAnywhere, BlueprintReadOnly, meta = (AllowPrivateAccess = "true"))
	TObjectPtr<ULegsIKComponent> BodyIKHelper;

	UPROPERTY(Category = Character, VisibleAnywhere, BlueprintReadOnly, meta = (AllowPrivateAccess = "true"))
	TObjectPtr<UHandsIKHelper> HandsIKHelper;

	UPROPERTY(Category = Character, VisibleAnywhere, BlueprintReadOnly, meta = (AllowPrivateAccess = "true"))
	TObjectPtr<UGrabManager> GrabManager;
	
	UPROPERTY(Category = Character, VisibleAnywhere, BlueprintReadOnly)
	TObjectPtr<UInventorySlot> LeftBeltSlot;

	UPROPERTY(Category = Character, VisibleAnywhere, BlueprintReadOnly)
	TObjectPtr<UInventorySlot> RightBeltSlot;

	UPROPERTY(Category = Character, VisibleAnywhere, BlueprintReadOnly)
	TObjectPtr<UInventorySlot> LeftSpineSlot;

	UPROPERTY(Category = Character, VisibleAnywhere, BlueprintReadOnly)
	TObjectPtr<UInventorySlot> RightSpineSlot;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Ammo")
	TObjectPtr<URechargeSlot> LeftRechargeSlot;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Ammo")
	TObjectPtr<URechargeSlot> RightRechargeSlot;

	// Settings  ----------------------------------------
	UPROPERTY(VisibleDefaultsOnly, Category = "Settings")
	float PlayerScaleRatio = 1.f;

	UPROPERTY(EditAnywhere, Category = "Movement")
	float MaxWalkingSpeed = 175.f;

	UPROPERTY(EditAnywhere, Category = "Movement")
	float MaxRunningSpeed = 375.f;

	// Functions ----------------------------------------
	void CreateInteractionComponents();
	virtual bool UsesResolvedWalkInput() const { return IsInVRMode(); }

	template <typename TSlot>
	void CreateItemSlot(TObjectPtr<TSlot>& Slot,
		FName SlotName, InteractablePointType PointType,
		InteractablePointHand PointHand = InteractablePointHand::None);
	// Props --------------------------------------------
	UPROPERTY()
	float IKOffset = 0.f;

private:
	friend class URechargeSlot;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Ammo", meta = (AllowPrivateAccess = "true"))
	FAmmoReserve StartingAmmo;

	UPROPERTY(EditDefaultsOnly, Replicated, BlueprintReadOnly, Category = "Ammo", meta = (AllowPrivateAccess = "true"))
	FAmmoReserve MaximumAmmo;

	UPROPERTY(VisibleInstanceOnly, Replicated, BlueprintReadOnly, Category = "Ammo", meta = (AllowPrivateAccess = "true"))
	FAmmoReserve CurrentAmmo;

	struct FRechargeIssue
	{
		TWeakObjectPtr<AInteractableActor> Carrier;
		TWeakObjectPtr<UItemSlot> Target;
		EAmmoType Type = EAmmoType::None;
		int32 Rounds = 0;
	};

	TMap<TWeakObjectPtr<UInteractionPoint>, FRechargeIssue> PendingRechargeIssues;
	TMap<TWeakObjectPtr<UItemSlot>, TWeakObjectPtr<URechargeSlot>> FailedDirectMounts;

	UPROPERTY()
	float CrouchAlpha = 0.f;
	
};
