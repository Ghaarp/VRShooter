// Fill out your copyright notice in the Description page of Project Settings.


#include "Player/VRController.h"
#include "Player/VRPlayer.h"
#include "Player/FlatScreenPlayer.h"
#include "Player/Component/VRController/VRControllerComponent.h"
#include "EnhancedInputSubsystems.h"
#include "InputMappingContext.h"
#include "Engine/LocalPlayer.h"
#include "Net/UnrealNetwork.h"

void AVRController::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(AVRController, LoginPlayerMode);
}

void AVRController::SetLoginPlayerMode(EPlayerPawnMode Mode)
{
	if (HasAuthority())
		LoginPlayerMode = Mode == EPlayerPawnMode::VR ? EPlayerPawnMode::VR : EPlayerPawnMode::Flat;
}

void AVRController::SeamlessTravelTo(APlayerController* NewPC)
{
	Super::SeamlessTravelTo(NewPC);
	if (AVRController* NewController = Cast<AVRController>(NewPC))
		NewController->SetLoginPlayerMode(LoginPlayerMode);
}

void AVRController::PostProcessInput(const float DeltaTime, const bool bGamePaused)
{
	Super::PostProcessInput(DeltaTime, bGamePaused);
	if (!IsLocalPlayerController())
		return;
	if (auto* VRPlayer = GetPawn<AVRPlayer>())
		VRPlayer->GetVRControllerComponent()->ResolveStickInput();
	else if (auto* FlatPlayer = GetPawn<AFlatScreenPlayer>())
		FlatPlayer->ResolveMovementInput();
}

void AVRController::FlushPressedKeys()
{
	Super::FlushPressedKeys();
	if (!IsLocalPlayerController())
		return;
	if (auto* VRPlayer = GetPawn<AVRPlayer>())
		VRPlayer->GetVRControllerComponent()->ResetStickInput();
	else if (auto* FlatPlayer = GetPawn<AFlatScreenPlayer>())
		FlatPlayer->ResetMovementInput();
}

void AVRController::SetupInputComponent()
{
	Super::SetupInputComponent();

	if (!IsLocalPlayerController())
		return;

	
	if (UEnhancedInputLocalPlayerSubsystem* Subsystem = ULocalPlayer::GetSubsystem<UEnhancedInputLocalPlayerSubsystem>(GetLocalPlayer()))
	{
		for (UInputMappingContext* CurrentContext : DefaultMappingContexts)
		{
			Subsystem->AddMappingContext(CurrentContext, 0);
		}
	}
		
}
