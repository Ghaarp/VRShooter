// Fill out your copyright notice in the Description page of Project Settings.

#pragma once

#include "CoreMinimal.h"
#include "Animation/AnimInstance.h"
#include "Animation/ProjectAnimEnums.h"
#include "Animation/UE5Skeleton/Locomotion/LocomotionAnimationBase.h"
#include "Animation/UE5Skeleton/Locomotion/CustomNodes/SetPoseHeight/Interface/PoseHeightNodeCompatible.h"
#include "LocomotionAnimation.generated.h"

class ILocomotionAnimCompatible;
class UCurveFloat;
namespace FootSupport { struct FPoseBalance; }

USTRUCT(BlueprintType)
struct FSpeedComponents
{
	GENERATED_BODY()

public:

	UPROPERTY(BlueprintReadwrite)
	float Forward = 0.f;

	UPROPERTY(BlueprintReadwrite)
	float Backward = 0.f;

	UPROPERTY(BlueprintReadwrite)
	float Right = 0.f;

	UPROPERTY(BlueprintReadwrite)
	float Left = 0.f;

};

UCLASS()
class VRSHOOTER_API ULocomotionAnimation : public ULocomotionAnimationBase, public IPoseHeightNodeCompatible
{
	GENERATED_BODY()

public:
	virtual void NativeBeginPlay() override;
	virtual void NativeInitializeAnimation() override;
	virtual void NativeLinkedAnimationLayersInitialized() override;
	virtual void NativePostEvaluateAnimation() override;
	virtual void NativeUpdateAnimation(float DeltaSeconds) override;
	virtual void NativeThreadSafeUpdateAnimation(float DeltaSeconds) override;
	float GetStride() const { return Stride; }
	bool HasMovementPhase() const;
	float GetSupportBalanceAtOffset(float SignedFrames, float EvaluatedBalance) const;

#if WITH_DEV_AUTOMATION_TESTS
	bool HasCurrentSupportSources() const;
	const FootSupport::FPoseBalance& GetSupportSources() const;
#endif

protected:
	virtual FAnimInstanceProxy* CreateAnimInstanceProxy() override;

	// Props -----------------------------------------------------

	// Settings
	UPROPERTY(EditDefaultsOnly, Category = "Settings")
	bool bInterpolateSpeedComponents = true;

	UPROPERTY(EditDefaultsOnly, Category = "Settings")
	float SpeedInterpolation = 5.f;

	UPROPERTY(EditDefaultsOnly, Category="Play rate settings", meta=(ClampMin="0", Units="cm/s"))
	float AnimWalkingSpeed;

	UPROPERTY(EditDefaultsOnly, Category="Play rate settings", meta=(ClampMin="0", Units="cm/s"))
	float AnimRunningSpeed;

	UPROPERTY(EditDefaultsOnly, Category="Play rate settings")
	TObjectPtr<UCurveFloat> WalkingStrideCurve;

	UPROPERTY(EditDefaultsOnly, Category="Play rate settings")
	TObjectPtr<UCurveFloat> RunningStrideCurve;

	/** Unsigned travel slope in degrees to a multiplier of the bounded speed stride. */
	UPROPERTY(EditDefaultsOnly, Category="Play rate settings")
	TObjectPtr<UCurveFloat> SlopeStrideCurve;

	/** Seconds to close half the gap to the requested multiplier. Zero applies it immediately. */
	UPROPERTY(EditDefaultsOnly, Category="Play rate settings", meta=(ClampMin="0", Units="s"))
	float SlopeHalfLife;

	float SlopeScale = 1.f;
	uint32 SlopeResetSerial = 0;

	// ABP
	UPROPERTY(BlueprintReadOnly, Category = "Custom")
	bool bIsInVRMode = false;

	UPROPERTY(BlueprintReadOnly, Category = "Custom")
	float Speed = 0.f;

	UPROPERTY(BlueprintReadOnly, Category = "Custom")
	float Stand = 0.999;

	UPROPERTY(BlueprintReadOnly, Category = "Custom")
	float Crouch = 0.001;

	UPROPERTY(BlueprintReadOnly, Category = "Custom")
	float Walkrun = 0.f;

	UPROPERTY(BlueprintReadOnly, Category = "Custom")
	float Stride = 0.f;

	UPROPERTY(BlueprintReadOnly, Category = "Custom")
	float PlayRate = 1.f;

	UPROPERTY(BlueprintReadwrite, Category = "Custom")
	bool bIsFalling = false;

	UPROPERTY(BlueprintReadwrite, Category = "Custom")
	float VerticalSpeed = 0.f;

	UPROPERTY(BlueprintReadwrite, Category = "Custom")
	float LandingAlpha = 0.f;

	UPROPERTY(BlueprintReadwrite, Category = "Custom")
	float LandPrediction = 0.f;

	UPROPERTY(BlueprintReadwrite, Category = "Custom")
	float BodyPositionSaved;

	UPROPERTY(BlueprintReadOnly, Category = "Custom")
	FSpeedComponents SpeedComponents;

	UPROPERTY(BlueprintReadOnly, Category = "Custom")
	EMovementDirections MovementDirection = EMovementDirections::Forward;

	UPROPERTY(BlueprintReadOnly, Category = "Custom")
	float UseHead = 1.f;

	UPROPERTY(BlueprintReadOnly, Category = "Custom")
	float AimPitch = 0.f;

	UPROPERTY(BlueprintReadOnly, Category = "Custom")
	float AimPitchTime = 0.f;

	UPROPERTY(EditDefaultsOnly, Category = "Default values")
	float AimPitchShift = 90.f;

	UPROPERTY()
	float PredictionVerticalSpeedMaxValue = 4000.f;
	
	UPROPERTY()
	float PredictionVerticalSpeedMinValue = 10.f;

	// Other
	UPROPERTY()
	TScriptInterface<ILocomotionAnimCompatible> CachedOwnerLocomotionComponent;

	//Functions ----------------------------------------------------

	//Initialization
	void UpdateOwner();
	void UpdateOwnerParams();

	//Tick updates
	void UpdateSpeed();
	void UpdateAimPitch();
	void UpdateSpeedComponents(float DeltaSeconds);
	void UpdateMovementDirection();
	void UpdateGait(float DeltaSeconds);
	void UpdateInAirParameters();
	void UpdateStance();

	//IPoseHeightNodeCompatible implementation
	virtual void UpdateHeightValue(float HeightStanding, float HeightCrouching) override;
};
