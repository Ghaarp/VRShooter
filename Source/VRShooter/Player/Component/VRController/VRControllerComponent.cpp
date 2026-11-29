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
	static ConstructorHelpers::FObjectFinderOptional<UInputAction> LeftAxis(TEXT("/Game/Input/IA_HammerAxisLeft.IA_HammerAxisLeft"));
	static ConstructorHelpers::FObjectFinderOptional<UInputAction> RightAxis(TEXT("/Game/Input/IA_HammerAxisRight.IA_HammerAxisRight"));
	static ConstructorHelpers::FObjectFinderOptional<UInputAction> LeftClick(TEXT("/Game/Input/IA_HammerClickLeft.IA_HammerClickLeft"));
	static ConstructorHelpers::FObjectFinderOptional<UInputAction> RightClick(TEXT("/Game/Input/IA_HammerClickRight.IA_HammerClickRight"));
	LeftHammerAxis = LeftAxis.Get();
	RightHammerAxis = RightAxis.Get();
	LeftHammerClick = LeftClick.Get();
	RightHammerClick = RightClick.Get();
	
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
				Slot->AnalogActionInput(State.Trigger, State.bStickClicked ? State.HammerPull : 0.f,
					State.bStickClicked && State.HammerPull > 0.f, State.bCanceled);
			State.bCanceled = false;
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
void UVRControllerComponent::BindPlayerInput(UInputComponent* PlayerInputComponent)
{
	UEnhancedInputComponent* EnhancedInputComponent = Cast<UEnhancedInputComponent>(PlayerInputComponent);


	if (!EnhancedInputComponent)
	{
		UE_LOG(LogTemp, Error, TEXT("No EnhancedInputComponent"));
		return;
	}

	EnhancedInputComponent->BindAction(TurnAction, ETriggerEvent::Triggered, this, &UVRControllerComponent::Turn);
	bLeftGrabActive = false;
	bRightGrabActive = false;
	LeftActionState = {};
	RightActionState = {};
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
	for (const InteractablePointHand Hand : {InteractablePointHand::Left, InteractablePointHand::Right})
	{
		const bool bLeft = Hand == InteractablePointHand::Left;
		if (const UInputAction* Axis = bLeft ? LeftHammerAxis.Get() : RightHammerAxis.Get())
		{
			EnhancedInputComponent->BindAction(Axis, ETriggerEvent::Triggered, this, &UVRControllerComponent::HandleHammerAxis, Hand);
			EnhancedInputComponent->BindAction(Axis, ETriggerEvent::Completed, this, &UVRControllerComponent::ResetHammerAxis, Hand);
			EnhancedInputComponent->BindAction(Axis, ETriggerEvent::Canceled, this, &UVRControllerComponent::CancelHammerInput, Hand);
		}
		if (const UInputAction* Click = bLeft ? LeftHammerClick.Get() : RightHammerClick.Get())
		{
			EnhancedInputComponent->BindAction(Click, ETriggerEvent::Started, this, &UVRControllerComponent::HandleHammerClick, Hand, true);
			EnhancedInputComponent->BindAction(Click, ETriggerEvent::Completed, this, &UVRControllerComponent::HandleHammerClick, Hand, false);
			EnhancedInputComponent->BindAction(Click, ETriggerEvent::Canceled, this, &UVRControllerComponent::CancelHammerInput, Hand);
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
	GetActionState(Hand).bCanceled = true;
}

void UVRControllerComponent::HandleHammerAxis(const FInputActionValue& Value, InteractablePointHand Hand)
{
	GetActionState(Hand).HammerPull = FMath::Clamp(-Value.Get<float>(), 0.f, 1.f);
}

void UVRControllerComponent::ResetHammerAxis(InteractablePointHand Hand)
{
	GetActionState(Hand).HammerPull = 0.f;
}

void UVRControllerComponent::HandleHammerClick(InteractablePointHand Hand, bool bClicked)
{
	GetActionState(Hand).bStickClicked = bClicked;
}

void UVRControllerComponent::CancelHammerInput(InteractablePointHand Hand)
{
	auto& State = GetActionState(Hand);
	State.bCanceled |= State.bStickClicked && State.HammerPull > 0.f;
	State.bStickClicked = false;
	State.HammerPull = 0.f;
}

bool UVRControllerComponent::IsUsingHammerStick(InteractablePointHand Hand) const
{
	const auto& State = Hand == InteractablePointHand::Left ? LeftActionState : RightActionState;
	const auto* Slot = GrabManager ? GrabManager->FindHandSlot(Hand) : nullptr;
	return State.bStickClicked && Slot && Slot->HasAnalogActionGrip();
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

void UVRControllerComponent::Turn(const FInputActionValue& Value)
{
	if (!CameraComponent || !VROrigin)
		return;

	if (!bDisableVRCamera)
	{
		const float Angle = RotationRate * Value.Get<FVector2D>().X * GetWorld()->GetDeltaSeconds();
		if (auto* Movement = GetOwner()->FindComponentByClass<URoomScaleMovementComponent>())
			Movement->AddRoomScaleTurn(Angle);
	}
	else
	{
		FVector2D TurnVector = Value.Get<FVector2D>();
		float DeltaAxisX = TurnVector.X;
		float DeltaAxisY = TurnVector.Y;
		if (DeltaAxisY < 0.f && IsUsingHammerStick(InteractablePointHand::Right))
			DeltaAxisY = 0.f;
		float DeltaTime = GetWorld()->GetDeltaSeconds();

		float AngleX = RotationRate * DeltaAxisX * DeltaTime;
		float AngleY = RotationRate * DeltaAxisY * DeltaTime;

		VROrigin->AddRelativeRotation(FRotator(AngleY, AngleX, 0));
	}
	
}
