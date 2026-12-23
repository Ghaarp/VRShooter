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

	/** Signed offset in source frames. Positive values advance along playback. */
	UPROPERTY(Config, EditAnywhere, Category="Foot Support")
	float SupportOffsetFrames;

	/** Uphill delays the load transfer. Downhill advances it. Zero disables the slope term. */
	UPROPERTY(Config, EditAnywhere, Category="Foot Support", meta=(ClampMin="0"))
	float SupportDegreesPerFrame;

	/** Time spent rising and unloading before a sole inside the contact band releases. */
	UPROPERTY(Config, EditAnywhere, Category="Foot Support", meta=(ClampMin="0", Units="s"))
	float SupportReleaseSeconds;
};
