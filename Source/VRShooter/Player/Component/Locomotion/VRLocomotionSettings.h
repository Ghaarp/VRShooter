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

	UPROPERTY(Config, EditAnywhere, Category="VR Posture", meta=(ClampMin="0", Units="cm"))
	float StandingTrackingHeight;

	UPROPERTY(Config, EditAnywhere, Category="VR Posture", meta=(ClampMin="0", Units="cm"))
	float CrouchingTrackingHeight;

	float GetStandingFraction(float TrackingHeight) const
	{
		const float HeightRange = StandingTrackingHeight - CrouchingTrackingHeight;
		if (!FMath::IsFinite(TrackingHeight) || !FMath::IsFinite(HeightRange) || HeightRange <= UE_SMALL_NUMBER)
			return 1.f;
		return FMath::Clamp((TrackingHeight - CrouchingTrackingHeight) / HeightRange, 0.f, 1.f);
	}
};
