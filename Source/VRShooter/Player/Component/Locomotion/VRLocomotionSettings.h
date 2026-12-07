#pragma once

#include "Engine/DeveloperSettings.h"
#include "VRLocomotionSettings.generated.h"

UCLASS(Config=Game, DefaultConfig, meta=(DisplayName="Locomotion"))
class UVRLocomotionSettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:
	UPROPERTY(Config, EditAnywhere, Category="Movement", meta=(ClampMin="0", Units="cm/s"))
	float WalkingSpeed;

	UPROPERTY(Config, EditAnywhere, Category="Movement", meta=(ClampMin="0", Units="cm/s"))
	float SprintSpeed;

	UPROPERTY(Config, EditAnywhere, Category="Movement", meta=(ClampMin="0", Units="cm/s"))
	float CrouchingSpeed;

	UPROPERTY(Config, EditAnywhere, Category="Movement", meta=(ClampMin="0", ClampMax="1"))
	float MinStandingForSprint;

	UPROPERTY(Config, EditAnywhere, Category="Body IK", meta=(ClampMin="0", Units="s"))
	float FootSupportConfirmationTime;

	UPROPERTY(Config, EditAnywhere, Category="Body IK", meta=(ClampMin="0", Units="cm/s"))
	float FootSupportStationarySpeed;

	UPROPERTY(Config, EditAnywhere, Category="Body IK", meta=(ClampMin="0", Units="cm"))
	float FootSupportSurfaceTolerance;

	UPROPERTY(Config, EditAnywhere, Category="Body IK", meta=(ClampMin="1", Units="cm/s"))
	float DesktopSupportHeightSpeed;

	UPROPERTY(Config, EditAnywhere, Category="Body IK", meta=(ClampMin="1", Units="cm/s"))
	float VRSupportHeightSpeed;

	UPROPERTY(Config, EditAnywhere, Category="Body IK", meta=(ClampMin="1", ClampMax="100", DisplayName="Maximum Leg IK Reach (%)"))
	float MaximumLegIKReachPercent;
};
