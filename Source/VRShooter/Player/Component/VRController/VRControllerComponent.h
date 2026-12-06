// Fill out your copyright notice in the Description page of Project Settings.

#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "Engine/EngineBaseTypes.h"
#include "InteractiveSystem/Common/Enums.h"
#include "VRControllerComponent.generated.h"

class IVRControllable;
class UInputComponent;
class UCameraComponent;
class USceneComponent;
class APawn;

class UInputAction;
class UGrabManager;
struct FInputActionValue;
enum class ETriggerEvent : uint8;

DECLARE_MULTICAST_DELEGATE_OneParam(FVRStickInput, const FVector2D&);
DECLARE_MULTICAST_DELEGATE_ThreeParams(FVRClickedDownInput, InteractablePointHand, float, ETriggerEvent);

USTRUCT()
struct FSecondaryTickFunction : public FActorComponentTickFunction
{
	GENERATED_BODY()

	UVRControllerComponent* TargetComponent;

	virtual void ExecuteTick(float DeltaTime, ELevelTick TickType, ENamedThreads::Type CurrentThread, const FGraphEventRef& MyCompletionGraphEvent) override;

	virtual FString DiagnosticMessage() override;

	virtual FName DiagnosticContext(bool bDetailed) override { return FName(TEXT("SecondaryTickFunction")); }
};

template<>
struct TStructOpsTypeTraits<FSecondaryTickFunction> : public TStructOpsTypeTraitsBase2<FSecondaryTickFunction>
{
	enum { WithCopy = false };
};

UCLASS( ClassGroup=(Custom), meta=(BlueprintSpawnableComponent) )
class VRSHOOTER_API UVRControllerComponent : public UActorComponent
{
	GENERATED_BODY()

public:	
	// Sets default values for this component's properties
	UVRControllerComponent();

	void SecondaryTick(float DeltaTime);
	void BindPlayerInput(UInputComponent* PlayerInputComponent, const UInputAction* WalkAction = nullptr);
	void ResolveStickInput();
	void ResetStickInput();

	FVRStickInput OnLeftStickInput;
	FVRStickInput OnRightStickInput;
	FVRClickedDownInput OnClickedDownInput;

protected:

	virtual void RegisterComponentTickFunctions(bool bRegister) override;

	UPROPERTY()
	FSecondaryTickFunction SecondaryComponentTick;

	// Called when the game starts
	virtual void BeginPlay() override;

	// Properties ---------------------------------------
	UPROPERTY(EditAnywhere, Category = "Input|Actions")
	UInputAction* TurnAction;

	UPROPERTY(EditAnywhere, Category = "Input|Actions")
	UInputAction* LeftGrabAction = nullptr;

	UPROPERTY(EditAnywhere, Category = "Input|Actions")
	UInputAction* RightGrabAction = nullptr;

	UPROPERTY()
	TObjectPtr<UInputAction> LeftTriggerAction;

	UPROPERTY()
	TObjectPtr<UInputAction> RightTriggerAction;

	UPROPERTY()
	TObjectPtr<UInputAction> LeftReloadAction;

	UPROPERTY()
	TObjectPtr<UInputAction> RightReloadAction;

	UPROPERTY()
	TObjectPtr<UInputAction> LeftThumbstickY;
	UPROPERTY()
	TObjectPtr<UInputAction> LeftThumbstick2D;
	UPROPERTY()
	TObjectPtr<UInputAction> RightThumbstickY;
	UPROPERTY()
	TObjectPtr<UInputAction> LeftThumbstickClick;
	UPROPERTY()
	TObjectPtr<UInputAction> RightThumbstickClick;

	// Shared analog threshold for grips and triggers, on a scale from 0 to 1.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Input|Settings", meta = (ClampMin = "0.0", ClampMax = "1.0", UIMin = "0.0", UIMax = "1.0"))
	float GrabThreshold = 0.8f;

	UPROPERTY(EditAnywhere, Category = "Movement settings")
	float RotationRate = 15.f;

	UPROPERTY(EditAnywhere, Category = "VRSettings")
	bool bDisableVRCamera = false;

	// Linked Components --------------------------------
	UPROPERTY()
	UCameraComponent* CameraComponent;

	UPROPERTY()
	USceneComponent* VROrigin;

	UPROPERTY()
	USceneComponent* MotionControllerRoot;

	UPROPERTY(Transient)
	TObjectPtr<UGrabManager> GrabManager = nullptr;

	UPROPERTY()
	TScriptInterface<IVRControllable> Owner;

private:
	struct FHandActionState
	{
		FVector2D Stick = FVector2D::ZeroVector;
		float Trigger = 0.f;
		float DownAxis = 0.f;
		float ClickedDown = 0.f;
		bool bStickClicked = false;
		bool bStickCanceled = false;
		bool bAnalogCanceled = false;
	};

	FHandActionState LeftActionState, RightActionState;
	FVector2D LeftPhysicalStick = FVector2D::ZeroVector;
	bool bLeftStickPressed = false;
	FHandActionState& GetActionState(InteractablePointHand Hand)
	{
		return Hand == InteractablePointHand::Left ? LeftActionState : RightActionState;
	}

	bool bLeftGrabActive = false;
	bool bRightGrabActive = false;

	// Functions ----------------------------------------
	void Turn(const FVector2D& Stick);
	void HandleStickAxis(const FInputActionValue& Value, InteractablePointHand Hand);
	void HandlePhysicalMovementStick(const FInputActionValue& Value);
	void ResetSprintInput();
	void HandleGrabInput(const FInputActionValue& Value, InteractablePointHand Hand);
	void HandleActionInput(const FInputActionValue& Value, InteractablePointHand Hand);
	void ResetActionInput(InteractablePointHand Hand);
	void CancelActionInput(InteractablePointHand Hand);
	void HandleThumbstickY(const FInputActionValue& Value, InteractablePointHand Hand);
	void HandleThumbstickClick(InteractablePointHand Hand, bool bClicked);
	void CancelStickInput(InteractablePointHand Hand, bool bClickCanceled);
	void HandleReloadInput(InteractablePointHand Hand);
	void ResetGrabInput(InteractablePointHand Hand);
	void Grab(InteractablePointHand Hand);
	void Release(InteractablePointHand Hand);

};
