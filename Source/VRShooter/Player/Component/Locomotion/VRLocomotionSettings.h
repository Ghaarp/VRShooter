#pragma once

#include "Engine/DeveloperSettings.h"
#include "VRLocomotionSettings.generated.h"

UCLASS(Config=Game, DefaultConfig, meta=(DisplayName="Locomotion"))
class UVRLocomotionSettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:
	UPROPERTY(Config, EditAnywhere, Category="Movement", meta=(ClampMin="0.01", Units="cm"))
	float DefaultCapsuleRadius;

	UPROPERTY(Config, EditAnywhere, Category="Movement", meta=(ClampMin="0", Units="cm/s"))
	float WalkingSpeed;

	UPROPERTY(Config, EditAnywhere, Category="Movement", meta=(ClampMin="0", Units="cm/s"))
	float SprintSpeed;

	UPROPERTY(Config, EditAnywhere, Category="Movement", meta=(ClampMin="0", Units="cm/s"))
	float CrouchingSpeed;

	UPROPERTY(Config, EditAnywhere, Category="Movement", meta=(ClampMin="0", ClampMax="1"))
	float MinStandingForSprint;
};
