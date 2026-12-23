// Fill out your copyright notice in the Description page of Project Settings.

#pragma once

#include "CoreMinimal.h"
#include "Player/BasicPlayer.h"
#include "Player/Component/VRController/Interface/VRControllable.h"
#include "InteractiveSystem/UI/InventoryLeashSettings.h"
#include "VRPlayer.generated.h"

DECLARE_LOG_CATEGORY_EXTERN(LogVRHandFrames, Warning, All);

class USceneComponent;
class UVRControllerComponent;
class UXRRecenterComponent;
class UVRPoseReplicatorComponent;
class UMotionControllerComponent;
class UStaticMeshComponent;
class UPhysicsConstraintComponent;
class UCapsuleComponent;
class UHandSlot;
class UPalmAnimator;
class UInteractionUIComponent;
class UInventoryInteractionUIComponent;
class UVRBodyMeshComponent;

struct FInputActionValue;

USTRUCT(BlueprintType)
struct FPhysicsBasedHand
{

	GENERATED_BODY()

public:

	FPhysicsBasedHand()
		: MotionController(nullptr)
		, MotionControllerPosition(nullptr)
		, Constraint(nullptr)
		, MotionControllerSimulated(nullptr)
		, Capsule(nullptr)
	{
	}

	FPhysicsBasedHand(
		UMotionControllerComponent* InMotionController,
		UStaticMeshComponent* InMotionControllerPosition,
		UPhysicsConstraintComponent* InPhysicsConstraint,
		UStaticMeshComponent* InMotionControllerSimulated,
		UCapsuleComponent* InCapsule
	)
		: MotionController(InMotionController)
		, MotionControllerPosition(InMotionControllerPosition)
		, Constraint(InPhysicsConstraint)
		, MotionControllerSimulated(InMotionControllerSimulated)
		, Capsule(InCapsule)
	{
	}

	UPROPERTY()
	TObjectPtr<UMotionControllerComponent> MotionController;

	UPROPERTY()
	TObjectPtr<UStaticMeshComponent> MotionControllerPosition;

	UPROPERTY()
	TObjectPtr<UPhysicsConstraintComponent> Constraint;

	UPROPERTY()
	TObjectPtr<UStaticMeshComponent> MotionControllerSimulated;

	UPROPERTY()
	TObjectPtr<UCapsuleComponent> Capsule;

	void SetupPhysicsSettings();
};

/**
 *
 */
UCLASS(Config = Game)
class VRSHOOTER_API AVRPlayer : public ABasicPlayer, public IVRControllable
{
	GENERATED_BODY()

public:
	// Sets default values for this pawn's properties
	AVRPlayer(const FObjectInitializer& ObjectInitializer = FObjectInitializer::Get());

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Hands")
	TObjectPtr<UPalmAnimator> LeftPalmAnimator;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Hands")
	TObjectPtr<UPalmAnimator> RightPalmAnimator;

	virtual void Tick(float DeltaTime) override;
	FRotator GetHandRayAngleOffset(InteractablePointHand Hand) const;
	float GetHandRayLength() const { return FMath::Max(HandRayLength, 0.f); }
	const FInventoryLeashSettings& GetInventoryLeashSettings() const { return InventoryLeashSettings; }

	// Called to bind functionality to input
	virtual void SetupPlayerInputComponent(class UInputComponent* PlayerInputComponent) override;

	// Functions ----------------------------------------

	// IVRControllable interface
	virtual UCameraComponent* GetCamera() const override { return Super::GetCamera(); };
	USceneComponent* GetVROrigin() const override { return VROrigin; };
	USceneComponent* GetMotionControllerRoot() const override { return MotionControllerRoot; };

	FVRControllableSocketTransform GetVRViewPoint() override;
	FName GetVRViewSocketName() const { return VRViewSocketName; }
	UVRBodyMeshComponent* GetVRBodyMesh() const;
	// Floor-relative eye height in world units at the accepted standing scale.
	double GetStandingEyeHeight() const;
	// Capsule clearance diagnostic. Local VR eyes can cross this plane on steps.
	double GetViewCeilingZ() const;
	double GetHandPhysicsTargetZ(bool bLeft) const;
	virtual void AddActorWorldRotation(FRotator Input) override { Super::AddActorWorldRotation(Input);};
	virtual void AddActorWorldOffset(FVector Offset) override { Super::AddActorWorldOffset(Offset, true); };
	virtual FTransform GetActorTransform() const override { return Super::GetActorTransform(); }
	virtual FTransform GetHMDTransform() const override;
	virtual bool TryGetHMDTransform(FTransform& Transform) const;
	bool SampleHMDTransform(FTransform& Transform) const;
	void ResetHMDTrackingCache(float Height);
	void TracePublishedHandHeights() const;
	UXRRecenterComponent* GetXRRecenterComponent() const { return XRRecenterComponent; }
	UVRControllerComponent* GetVRControllerComponent() const { return VRControllerComponent; }
	UVRPoseReplicatorComponent* GetVRPoseReplicator() const { return VRPoseReplicator; }
	UMotionControllerComponent* GetLeftMotionController() const { return LeftMotionController; }
	UMotionControllerComponent* GetRightMotionController() const { return RightMotionController; }
	virtual FVector GetLocomotionVelocity() const override;
	virtual void PawnClientRestart() override;
	virtual void PossessedBy(AController* NewController) override;

	virtual float GetIKOffset() const { return IKOffset; };
	
	// ILocomotionCompatible interface override ---------
	virtual bool IsInVRMode() const override { return true; }
	virtual FLocomotionHeightValue GetHeightValue() const override;

	// IHandsIKCompatible interface -------------------------------------
	virtual FTransform GetLeftHandSimulatedTransform() const override;
	virtual FTransform GetRightHandSimulatedTransform() const override;

protected:

	// Called when the game starts or when spawned
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void GatherCurrentMovement() override;
	void InitializeLocalTracking();
	mutable FTransform LastHMDTransform = FTransform(FQuat::Identity, FVector(0., 0., 170.));
	
	// Eye height above the floor at spawn. XR Recenter can recalibrate the current pawn.
	UPROPERTY(EditDefaultsOnly, Category = "VRSettings|Height", meta = (DisplayName = "Default Standing Eye Height", ClampMin = "0", Units = "cm"))
	float StandingEyeHeightCm;

	UPROPERTY(EditAnywhere, Category = "VRSettings")
	FName VRViewSocketName = "VRViewPoint";

	// Shared world-space ray length in centimeters; zero disables ray selection.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "VRSettings|Hand Rays", meta = (ClampMin = "0.0", Units = "cm"))
	float HandRayLength = 150.f;

	// Local rotation relative to the physical hand; zero points along its -Z axis.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "VRSettings|Hand Rays")
	FRotator LeftHandRayAngleOffset = FRotator::ZeroRotator;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "VRSettings|Hand Rays")
	FRotator RightHandRayAngleOffset = FRotator::ZeroRotator;

	/** One presentation shared by the four inventory-slot Leashes. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "VRSettings|Inventory Leashes")
	FInventoryLeashSettings InventoryLeashSettings;

	// Components ---------------------------------------
	UPROPERTY(Category = Character, VisibleAnywhere, BlueprintReadOnly, meta = (AllowPrivateAccess = "true"))
	TObjectPtr<USceneComponent> VROrigin;

	UPROPERTY(Category = Character, VisibleAnywhere, BlueprintReadOnly, meta = (AllowPrivateAccess = "true"))
	TObjectPtr<UVRControllerComponent> VRControllerComponent;

	UPROPERTY(Category = Character, VisibleAnywhere, BlueprintReadOnly, meta = (AllowPrivateAccess = "true"))
	TObjectPtr<UXRRecenterComponent> XRRecenterComponent;

	UPROPERTY(Category = Character, VisibleAnywhere, BlueprintReadOnly, meta = (AllowPrivateAccess = "true"))
	TObjectPtr<UVRPoseReplicatorComponent> VRPoseReplicator;

	UPROPERTY(Category = Character, VisibleAnywhere, BlueprintReadOnly, meta = (AllowPrivateAccess = "true"))
	TObjectPtr<USceneComponent> MotionControllerRoot;

	// VR Hands -----------------------------------------
	UPROPERTY(Category = Character, VisibleAnywhere, BlueprintReadOnly)
	TObjectPtr<UHandSlot> LeftHandSlot;

	UPROPERTY(Category = Character, VisibleAnywhere, BlueprintReadOnly)
	TObjectPtr<UHandSlot> RightHandSlot;

	UPROPERTY(Category = "Interaction UI", VisibleAnywhere, BlueprintReadOnly)
	TObjectPtr<UInteractionUIComponent> LeftInteractionUI;

	UPROPERTY(Category = "Interaction UI", VisibleAnywhere, BlueprintReadOnly)
	TObjectPtr<UInteractionUIComponent> RightInteractionUI;

	UPROPERTY(Category = "Interaction UI", VisibleAnywhere, BlueprintReadOnly)
	TObjectPtr<UInventoryInteractionUIComponent> LeftSpineInteractionUI;

	UPROPERTY(Category = "Interaction UI", VisibleAnywhere, BlueprintReadOnly)
	TObjectPtr<UInventoryInteractionUIComponent> RightSpineInteractionUI;

	UPROPERTY(Category = "Interaction UI", VisibleAnywhere, BlueprintReadOnly)
	TObjectPtr<UInventoryInteractionUIComponent> LeftBeltInteractionUI;

	UPROPERTY(Category = "Interaction UI", VisibleAnywhere, BlueprintReadOnly)
	TObjectPtr<UInventoryInteractionUIComponent> RightBeltInteractionUI;

	UPROPERTY(meta = (AllowPrivateAccess = "true"))
	FPhysicsBasedHand LeftHand;

	UPROPERTY(meta = (AllowPrivateAccess = "true"))
	FPhysicsBasedHand RightHand;

	UPROPERTY(Category = Character, VisibleAnywhere, BlueprintReadOnly, meta = (AllowPrivateAccess = "true"))
	TObjectPtr<UMotionControllerComponent> LeftMotionController;

	UPROPERTY(Category = Character, VisibleAnywhere, BlueprintReadOnly, meta = (AllowPrivateAccess = "true"))
	TObjectPtr<UStaticMeshComponent> LeftMotionControllerPosition;

	UPROPERTY(Category = Character, VisibleAnywhere, BlueprintReadOnly, meta = (AllowPrivateAccess = "true"))
	TObjectPtr<UPhysicsConstraintComponent> LeftConstraint;

	UPROPERTY(Category = Character, VisibleAnywhere, BlueprintReadOnly, meta = (AllowPrivateAccess = "true"))
	TObjectPtr<UStaticMeshComponent> LeftMotionControllerSimulated;

	UPROPERTY(Category = Character, VisibleAnywhere, BlueprintReadOnly, meta = (AllowPrivateAccess = "true"))
	TObjectPtr<UMotionControllerComponent> RightMotionController;

	UPROPERTY(Category = Character, VisibleAnywhere, BlueprintReadOnly, meta = (AllowPrivateAccess = "true"))
	TObjectPtr<UStaticMeshComponent> RightMotionControllerPosition;

	UPROPERTY(Category = Character, VisibleAnywhere, BlueprintReadOnly, meta = (AllowPrivateAccess = "true"))
	TObjectPtr<UPhysicsConstraintComponent> RightConstraint;

	UPROPERTY(Category = Character, VisibleAnywhere, BlueprintReadOnly, meta = (AllowPrivateAccess = "true"))
	TObjectPtr<UStaticMeshComponent> RightMotionControllerSimulated;

	FPhysicsBasedHand InitPhysicsBasedHand( 
		FName MotionSource, 
		UMotionControllerComponent* MotionController, 
		UStaticMeshComponent* MotionControllerPosition, 
		UPhysicsConstraintComponent* Constraint, 
		UStaticMeshComponent* MotionControllerSimulated,
		UCapsuleComponent* Capsule
	);

	// Common
	void CreateHandSlot(TObjectPtr<UHandSlot>& Slot, FName SlotName,
		InteractablePointHand Hand, UStaticMeshComponent* SimulatedHand);

	FTransform CalculateSimulatedHandTransform(const FPhysicsBasedHand& Hand) const;

private:
	friend class URoomScaleMovementComponent;
	friend class UXRRecenterComponent;

	void CalibrateFromTrackingHeight(float Height);
	UFUNCTION(Server, Reliable)
	void ServerCalibrateStandingHeight(float Height);
	void CommitStandingHeight(float Height);
	bool ApplyStandingScale(float Ratio, bool bPreserveCapsuleBase, bool bCheckCollision);

	void ApplyCapsuleHeight(float HalfHeight, bool bPreserveBase, ETeleportType Teleport = ETeleportType::None);
	float GetClearHalfHeight(float Target) const;
	float GetPostureHalfHeight(float EyeHeight, double StandingEyeHeight) const;

	FTransform AuthoredMeshTransform;
	float AuthoredCapsuleRadius = 0.f;
	float AuthoredCapsuleHalfHeight = 0.f;
};
