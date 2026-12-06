// Fill out your copyright notice in the Description page of Project Settings.


#include "Player/Component/VRController/VRControllerComponent.h"
#include "Player/Component/Locomotion/RoomScaleMovementComponent.h"
#include "Player/Component/VRController/VRViewCameraComponent.h"

#include <ntstatus.h>

#include "Player/Component/VRController/Interface/VRControllable.h"
#include "EnhancedInputComponent.h"
#include "EnhancedInputSubsystems.h"
#include "InputAction.h"
#include "InputActionValue.h"
#include "Camera/CameraComponent.h"
#include "InteractiveSystem/Interface/GrabManagerCompatible.h"
#include "InteractiveSystem/Player/Component/GrabManager.h"
#include "InteractiveSystem/Player/Component/HandSlot.h"
#include "GameFramework/Pawn.h"
#include "UObject/ConstructorHelpers.h"

// Sets default values for this component's properties
UVRControllerComponent::UVRControllerComponent()
{
	static ConstructorHelpers::FObjectFinder<UInputAction> LeftAction(TEXT("/Game/Input/IA_ActionLeft.IA_ActionLeft"));
	static ConstructorHelpers::FObjectFinder<UInputAction> RightAction(TEXT("/Game/Input/IA_ActionRight.IA_ActionRight"));
	LeftTriggerAction = LeftAction.Object;
	RightTriggerAction = RightAction.Object;
	static ConstructorHelpers::FObjectFinder<UInputAction> LeftReload(TEXT("/Game/Input/IA_ReloadActionLeft.IA_ReloadActionLeft"));
	static ConstructorHelpers::FObjectFinder<UInputAction> RightReload(TEXT("/Game/Input/IA_ReloadActionRight.IA_ReloadActionRight"));
	LeftReloadAction = LeftReload.Object;
	RightReloadAction = RightReload.Object;
	static ConstructorHelpers::FObjectFinder<UInputAction> LeftPhysicalAxis(TEXT("/Game/Input/IA_Thumbstick2DLeft.IA_Thumbstick2DLeft"));
	static ConstructorHelpers::FObjectFinderOptional<UInputAction> LeftAxis(TEXT("/Game/Input/IA_ThumbstickYLeft.IA_ThumbstickYLeft"));
	static ConstructorHelpers::FObjectFinderOptional<UInputAction> RightAxis(TEXT("/Game/Input/IA_ThumbstickYRight.IA_ThumbstickYRight"));
	static ConstructorHelpers::FObjectFinderOptional<UInputAction> LeftClick(TEXT("/Game/Input/IA_ThumbstickClickLeft.IA_ThumbstickClickLeft"));
	static ConstructorHelpers::FObjectFinderOptional<UInputAction> RightClick(TEXT("/Game/Input/IA_ThumbstickClickRight.IA_ThumbstickClickRight"));
	LeftThumbstickY = LeftAxis.Get();
	LeftThumbstick2D = LeftPhysicalAxis.Object;
	RightThumbstickY = RightAxis.Get();
	LeftThumbstickClick = LeftClick.Get();
	RightThumbstickClick = RightClick.Get();
	
	SecondaryComponentTick.bCanEverTick = true;
	SecondaryComponentTick.bStartWithTickEnabled = true;
	SecondaryComponentTick.TickGroup = TG_PostUpdateWork;
	SecondaryComponentTick.TargetComponent = this;
}

void UVRControllerComponent::RegisterComponentTickFunctions(bool bRegister)
{
	Super::RegisterComponentTickFunctions(bRegister);

	if (bRegister)
	{
		if (SecondaryComponentTick.bCanEverTick && !SecondaryComponentTick.IsTickFunctionRegistered())
		{
			SecondaryComponentTick.TargetComponent = this;
			SecondaryComponentTick.RegisterTickFunction(GetOwner()->GetLevel());
		}
	}
	else
	{
		if (SecondaryComponentTick.IsTickFunctionRegistered())
		{
			SecondaryComponentTick.UnRegisterTickFunction();
		}
	}
}

void FSecondaryTickFunction::ExecuteTick(float DeltaTime, ELevelTick TickType, ENamedThreads::Type CurrentThread, const FGraphEventRef& MyCompletionGraphEvent)
{
	// Проверяем валидность компонента перед вызовом
	if (TargetComponent && !TargetComponent->IsUnreachable())
	{
		TargetComponent->SecondaryTick(DeltaTime);
	}
}

FString FSecondaryTickFunction::DiagnosticMessage()
{
	return TEXT("UVRControllerComponent_SecondaryTick");
}
 
// Called when the game starts
void UVRControllerComponent::BeginPlay()
{
	Super::BeginPlay();
	if (const IGrabManagerCompatible* GrabOwner = Cast<IGrabManagerCompatible>(GetOwner()))
		GrabManager = GrabOwner->GetGrabManager();

	IVRControllable* OwnerItem = GetOwner<IVRControllable>();

	if (!OwnerItem)
	{
		UE_LOG(LogTemp, Error, TEXT("VR controller component can only be added to actors implementing IVRControllable interface."));
		return;
	}

	Owner.SetObject(Cast<UObject>(OwnerItem));
	Owner.SetInterface(OwnerItem);

	CameraComponent = Owner->GetCamera();
	VROrigin = Owner->GetVROrigin();
	if (auto* ViewCamera = Cast<UVRViewCameraComponent>(CameraComponent))
		ViewCamera->SetFollowVRViewPoint(!bDisableVRCamera);
	MotionControllerRoot = Owner->GetMotionControllerRoot();
	if (auto* Movement = GetOwner()->FindComponentByClass<URoomScaleMovementComponent>())
		Movement->SetRoomScaleEnabled(!bDisableVRCamera);
}

void UVRControllerComponent::SecondaryTick(float DeltaTime)
{
	const auto* Pawn = Cast<APawn>(GetOwner());
	if (GrabManager && Pawn && Pawn->IsLocallyControlled())
		for (const InteractablePointHand Hand : {InteractablePointHand::Left, InteractablePointHand::Right})
		{
			auto& State = GetActionState(Hand);
			if (auto* Slot = GrabManager->FindHandSlot(Hand))
				Slot->AnalogActionInput(State.Trigger, State.ClickedDown, State.ClickedDown > 0.f, State.bAnalogCanceled);
			State.bAnalogCanceled = false;
		}
	/*
	if(!bDisableVRCamera)
	{}	

	if (MotionControllerRoot && CameraRoot)
	{
		FVector RootPosition = CameraRoot->GetComponentLocation();
		RootPosition.Z += Owner->GetIKOffset();
		//MotionControllerRoot->SetWorldLocation(RootPosition, false);
	}*/
		
}

// Input -------------------------------------------------------------------------------------------------------------
void UVRControllerComponent::BindPlayerInput(UInputComponent* PlayerInputComponent, const UInputAction* WalkAction)
{
	UEnhancedInputComponent* EnhancedInputComponent = Cast<UEnhancedInputComponent>(PlayerInputComponent);


	if (!EnhancedInputComponent)
	{
		UE_LOG(LogTemp, Error, TEXT("No EnhancedInputComponent"));
		return;
	}

	EnhancedInputComponent->ClearBindingsForObject(this);
	bLeftGrabActive = false;
	bRightGrabActive = false;
	LeftActionState.Trigger = 0.f;
	RightActionState.Trigger = 0.f;
	ResetStickInput();
	if (LeftGrabAction)
	{
		EnhancedInputComponent->BindAction(LeftGrabAction, ETriggerEvent::Triggered, this, &UVRControllerComponent::HandleGrabInput, InteractablePointHand::Left);
		EnhancedInputComponent->BindAction(LeftGrabAction, ETriggerEvent::Completed, this, &UVRControllerComponent::ResetGrabInput, InteractablePointHand::Left);
		EnhancedInputComponent->BindAction(LeftGrabAction, ETriggerEvent::Canceled, this, &UVRControllerComponent::ResetGrabInput, InteractablePointHand::Left);
	}
	if (RightGrabAction)
	{
		EnhancedInputComponent->BindAction(RightGrabAction, ETriggerEvent::Triggered, this, &UVRControllerComponent::HandleGrabInput, InteractablePointHand::Right);
		EnhancedInputComponent->BindAction(RightGrabAction, ETriggerEvent::Completed, this, &UVRControllerComponent::ResetGrabInput, InteractablePointHand::Right);
		EnhancedInputComponent->BindAction(RightGrabAction, ETriggerEvent::Canceled, this, &UVRControllerComponent::ResetGrabInput, InteractablePointHand::Right);
	}
	if (LeftTriggerAction)
	{
		EnhancedInputComponent->BindAction(LeftTriggerAction, ETriggerEvent::Triggered, this, &UVRControllerComponent::HandleActionInput, InteractablePointHand::Left);
		EnhancedInputComponent->BindAction(LeftTriggerAction, ETriggerEvent::Completed, this, &UVRControllerComponent::ResetActionInput, InteractablePointHand::Left);
		EnhancedInputComponent->BindAction(LeftTriggerAction, ETriggerEvent::Canceled, this, &UVRControllerComponent::CancelActionInput, InteractablePointHand::Left);
	}
	if (RightTriggerAction)
	{
		EnhancedInputComponent->BindAction(RightTriggerAction, ETriggerEvent::Triggered, this, &UVRControllerComponent::HandleActionInput, InteractablePointHand::Right);
		EnhancedInputComponent->BindAction(RightTriggerAction, ETriggerEvent::Completed, this, &UVRControllerComponent::ResetActionInput, InteractablePointHand::Right);
		EnhancedInputComponent->BindAction(RightTriggerAction, ETriggerEvent::Canceled, this, &UVRControllerComponent::CancelActionInput, InteractablePointHand::Right);
	}
	if (LeftReloadAction)
		EnhancedInputComponent->BindAction(LeftReloadAction, ETriggerEvent::Started, this, &UVRControllerComponent::HandleReloadInput, InteractablePointHand::Left);
	if (RightReloadAction)
		EnhancedInputComponent->BindAction(RightReloadAction, ETriggerEvent::Started, this, &UVRControllerComponent::HandleReloadInput, InteractablePointHand::Right);
	if (LeftThumbstick2D)
	{
		EnhancedInputComponent->BindAction(LeftThumbstick2D, ETriggerEvent::Triggered, this, &UVRControllerComponent::HandlePhysicalMovementStick);
		EnhancedInputComponent->BindAction(LeftThumbstick2D, ETriggerEvent::Canceled, this, &UVRControllerComponent::ResetSprintInput);
	}
	for (const InteractablePointHand Hand : {InteractablePointHand::Left, InteractablePointHand::Right})
	{
		const bool bLeft = Hand == InteractablePointHand::Left;
		if (const UInputAction* Axis = bLeft ? WalkAction : TurnAction)
			EnhancedInputComponent->BindAction(Axis, ETriggerEvent::Triggered, this, &UVRControllerComponent::HandleStickAxis, Hand);
		if (const UInputAction* Axis = bLeft ? LeftThumbstickY.Get() : RightThumbstickY.Get())
		{
			EnhancedInputComponent->BindAction(Axis, ETriggerEvent::Triggered, this, &UVRControllerComponent::HandleThumbstickY, Hand);
			EnhancedInputComponent->BindAction(Axis, ETriggerEvent::Canceled, this, &UVRControllerComponent::CancelStickInput, Hand, false);
		}
		if (const UInputAction* Click = bLeft ? LeftThumbstickClick.Get() : RightThumbstickClick.Get())
		{
			EnhancedInputComponent->BindAction(Click, ETriggerEvent::Started, this, &UVRControllerComponent::HandleThumbstickClick, Hand, true);
			EnhancedInputComponent->BindAction(Click, ETriggerEvent::Completed, this, &UVRControllerComponent::HandleThumbstickClick, Hand, false);
			EnhancedInputComponent->BindAction(Click, ETriggerEvent::Canceled, this, &UVRControllerComponent::CancelStickInput, Hand, true);
		}
	}
}

void UVRControllerComponent::HandleReloadInput(InteractablePointHand Hand)
{
	if (GrabManager)
		GrabManager->ReloadAction(Hand);
}

void UVRControllerComponent::HandleActionInput(const FInputActionValue& Value, InteractablePointHand Hand)
{
	const float Pressure = FMath::Clamp(Value.Get<float>(), 0.f, 1.f);
	GetActionState(Hand).Trigger = Pressure;
	if (GrabManager)
		GrabManager->ActionInput(Hand, Pressure >= GrabThreshold, Pressure);
}

void UVRControllerComponent::ResetActionInput(InteractablePointHand Hand)
{
	GetActionState(Hand).Trigger = 0.f;
	if (GrabManager)
		GrabManager->ActionInput(Hand, false);
}

void UVRControllerComponent::CancelActionInput(InteractablePointHand Hand)
{
	ResetActionInput(Hand);
	GetActionState(Hand).bAnalogCanceled = true;
}

void UVRControllerComponent::HandleStickAxis(const FInputActionValue& Value, InteractablePointHand Hand)
{
	GetActionState(Hand).Stick = Value.Get<FVector2D>();
}

void UVRControllerComponent::HandleThumbstickY(const FInputActionValue& Value, InteractablePointHand Hand)
{
	GetActionState(Hand).DownAxis = FMath::Clamp(-Value.Get<float>(), 0.f, 1.f);
}

void UVRControllerComponent::HandlePhysicalMovementStick(const FInputActionValue& Value)
{
	LeftPhysicalStick = Value.Get<FVector2D>();
}

void UVRControllerComponent::HandleThumbstickClick(InteractablePointHand Hand, bool bClicked)
{
	auto& State = GetActionState(Hand);
	if (Hand == InteractablePointHand::Left)
		bLeftStickPressed |= bClicked && !State.bStickClicked;
	State.bStickClicked = bClicked;
}

void UVRControllerComponent::CancelStickInput(InteractablePointHand Hand, bool bClickCanceled)
{
	auto& State = GetActionState(Hand);
	State.bStickCanceled = true;
	if (bClickCanceled)
		State.bStickClicked = false;
}

void UVRControllerComponent::ResetSprintInput()
{
	LeftPhysicalStick = FVector2D::ZeroVector;
	bLeftStickPressed = false;
	if (AActor* OwningActor = GetOwner())
		if (auto* Movement = OwningActor->FindComponentByClass<URoomScaleMovementComponent>())
			Movement->StopSprint();
}

void UVRControllerComponent::ResetStickInput()
{
	ResetSprintInput();
	for (const InteractablePointHand Hand : {InteractablePointHand::Left, InteractablePointHand::Right})
	{
		auto& State = GetActionState(Hand);
		const bool bWasActive = State.ClickedDown > 0.f;
		State.Stick = FVector2D::ZeroVector;
		State.DownAxis = 0.f;
		State.ClickedDown = 0.f;
		State.bStickClicked = false;
		State.bStickCanceled = false;
		State.bAnalogCanceled |= bWasActive;
		if (bWasActive)
			OnClickedDownInput.Broadcast(Hand, 0.f, ETriggerEvent::Canceled);
	}
}

void UVRControllerComponent::ResolveStickInput()
{
	for (const InteractablePointHand Hand : {InteractablePointHand::Left, InteractablePointHand::Right})
	{
		auto& State = GetActionState(Hand);
		const bool bWasActive = State.ClickedDown > 0.f;
		const bool bCanceled = State.bStickCanceled;
		FVector2D Stick = State.Stick;
		const bool bSuppressDown = State.bStickClicked || (bWasActive && bCanceled);
		if (bSuppressDown)
			Stick.Y = FMath::Max(Stick.Y, 0.);


		const float ClickedDown = State.bStickClicked && !bCanceled ? State.DownAxis : 0.f;
		State.ClickedDown = ClickedDown;
		State.bAnalogCanceled |= bWasActive && bCanceled;
		State.Stick = FVector2D::ZeroVector;
		State.DownAxis = 0.f;
		State.bStickCanceled = false;

		if (ClickedDown > 0.f)
			OnClickedDownInput.Broadcast(Hand, ClickedDown, bWasActive ? ETriggerEvent::Triggered : ETriggerEvent::Started);
		else if (bWasActive)
			OnClickedDownInput.Broadcast(Hand, 0.f, bCanceled ? ETriggerEvent::Canceled : ETriggerEvent::Completed);

		if (Hand == InteractablePointHand::Left)
		{
			if (auto* Movement = GetOwner()->FindComponentByClass<URoomScaleMovementComponent>())
			{
				FVector2D MovementStick = LeftPhysicalStick;
				if (bSuppressDown)
					MovementStick.Y = FMath::Max(MovementStick.Y, 0.);

				if (bCanceled)
					Movement->StopSprint();
				else if (Movement->UpdateSprintInput(LeftPhysicalStick, MovementStick, bLeftStickPressed))
					Stick = MovementStick;
			}
			LeftPhysicalStick = FVector2D::ZeroVector;
			bLeftStickPressed = false;
			OnLeftStickInput.Broadcast(Stick);
		}
		else
		{
			OnRightStickInput.Broadcast(Stick);
			Turn(Stick);
		}
	}
}

void UVRControllerComponent::HandleGrabInput(const FInputActionValue& Value, InteractablePointHand Hand)
{
	bool& bGrabActive = Hand == InteractablePointHand::Left ? bLeftGrabActive : bRightGrabActive;
	const bool bAboveThreshold = Value.Get<float>() >= GrabThreshold;
	const bool bStartGrab = bAboveThreshold && !bGrabActive;
	const bool bReleaseGrab = !bAboveThreshold && bGrabActive;
	bGrabActive = bAboveThreshold;
	if (bStartGrab)
		Grab(Hand);
	else if (bReleaseGrab)
		Release(Hand);
}

void UVRControllerComponent::ResetGrabInput(InteractablePointHand Hand)
{
	bool& bGrabActive = Hand == InteractablePointHand::Left ? bLeftGrabActive : bRightGrabActive;
	if (!bGrabActive)
		return;

	bGrabActive = false;
	Release(Hand);
}

void UVRControllerComponent::Grab(InteractablePointHand Hand)
{
	if (GrabManager)
		GrabManager->Grab(Hand);
}

void UVRControllerComponent::Release(InteractablePointHand Hand)
{
	if (GrabManager)
		GrabManager->Release(Hand);
}

void UVRControllerComponent::Turn(const FVector2D& Stick)
{
	if (Stick.IsZero() || !CameraComponent || !VROrigin)
		return;

	if (!bDisableVRCamera)
	{
		const float Angle = RotationRate * Stick.X * GetWorld()->GetDeltaSeconds();
		if (auto* Movement = GetOwner()->FindComponentByClass<URoomScaleMovementComponent>())
			Movement->AddRoomScaleTurn(Angle);
	}
	else
	{
		const FVector2D Angles = Stick * (RotationRate * GetWorld()->GetDeltaSeconds());
		VROrigin->AddRelativeRotation(FRotator(Angles.Y, Angles.X, 0));
	}
	
}
