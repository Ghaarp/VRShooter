// Fill out your copyright notice in the Description page of Project Settings.


#include "Animation/UE5Skeleton/Locomotion/LocomotionAnimation.h"
#include "Curves/CurveFloat.h"
#include "GameFramework/Actor.h"
#include "Animation/UE5Skeleton/Locomotion/Interface/LocomotionAnimCompatible.h"
#include "Kismet/KismetMathLibrary.h"
#include "Math/UnrealMathUtility.h"
#include "Player/Component/Locomotion/VRLocomotionSettings.h"

void ULocomotionAnimation::NativeInitializeAnimation()
{
	Super::NativeInitializeAnimation();

	UpdateOwner();
	
}

void ULocomotionAnimation::NativeBeginPlay()
{
	Super::NativeBeginPlay();

	UpdateOwnerParams();
}

void ULocomotionAnimation::NativeUpdateAnimation(float DeltaSeconds)
{
	Super::NativeUpdateAnimation(DeltaSeconds);
}

void ULocomotionAnimation::NativeThreadSafeUpdateAnimation(float DeltaSeconds)
{
	Super::NativeThreadSafeUpdateAnimation(DeltaSeconds);

	if (!CachedOwnerLocomotionComponent.GetInterface())
		return;

	UpdateSpeed();
	UpdateAimPitch();
	UpdateSpeedComponents(DeltaSeconds);
	UpdateMovementDirection();
	UpdateGait();
	UpdateInAirParameters();
}

void ULocomotionAnimation::UpdateOwner()
{
	bIsInVRMode = false;
	AActor* Owner = GetOwningActor();
	if (!Owner)
		return;

	ILocomotionAnimCompatible* CachedOwnerDataItem = Owner->FindComponentByInterface<ILocomotionAnimCompatible>();
	if (!CachedOwnerDataItem)
	{
		UE_LOG(LogTemp, Error, TEXT("ILocomotionAnimCompatible component not identified in locomotion animation owner."));
		return;
	}
	CachedOwnerLocomotionComponent.SetObject(Cast<UObject>(CachedOwnerDataItem));
	CachedOwnerLocomotionComponent.SetInterface(CachedOwnerDataItem);
	bIsInVRMode = CachedOwnerDataItem->IsInVRMode();
}

void ULocomotionAnimation::UpdateOwnerParams()
{
	if (!CachedOwnerLocomotionComponent.GetInterface())
		return;

	CachedOwnerLocomotionComponent->InitOwner();
	PredictionVerticalSpeedMaxValue = CachedOwnerLocomotionComponent->GetPredictionVerticalSpeedMaxValue();
	PredictionVerticalSpeedMinValue = CachedOwnerLocomotionComponent->GetPredictionVerticalSpeedMinValue();
}

void ULocomotionAnimation::UpdateSpeed()
{
	Speed = CachedOwnerLocomotionComponent->GetSpeed();
}

void ULocomotionAnimation::UpdateAimPitch()
{
	AimPitch = CachedOwnerLocomotionComponent->GetCameraPitch() + AimPitchShift;
	float AimPitchDelta = 180 / 100;
	AimPitchTime = 1 - (AimPitch / 1.8) / 100;
}

void ULocomotionAnimation::UpdateSpeedComponents(float DeltaSeconds)
{

	float ForwardComponent = CachedOwnerLocomotionComponent->GetForwardSpeed();
	float RightComponent = CachedOwnerLocomotionComponent->GetRightSpeed();

	float NewSpeedForwardComponent = FMath::Clamp(ForwardComponent, 0.f, 1.f);
	float NewSpeedBackwardComponent = FMath::Clamp(ForwardComponent, -1.f, 0.f) * -1;
	float NewSpeedRightComponent = FMath::Clamp(RightComponent, 0.f, 1.f);
	float NewSpeedLeftComponent = FMath::Clamp(RightComponent, -1.f, 0.f) * -1;

	if (bInterpolateSpeedComponents)
	{
		SpeedComponents.Forward = FMath::Lerp(SpeedComponents.Forward, NewSpeedForwardComponent, DeltaSeconds * SpeedInterpolation);
		SpeedComponents.Backward = FMath::Lerp(SpeedComponents.Backward, NewSpeedBackwardComponent, DeltaSeconds * SpeedInterpolation);
		SpeedComponents.Right = FMath::Lerp(SpeedComponents.Right, NewSpeedRightComponent, DeltaSeconds * SpeedInterpolation);
		SpeedComponents.Left = FMath::Lerp(SpeedComponents.Left, NewSpeedLeftComponent, DeltaSeconds * SpeedInterpolation);
		return;
	}

	SpeedComponents.Forward = NewSpeedForwardComponent;
	SpeedComponents.Backward = NewSpeedBackwardComponent;
	SpeedComponents.Right = NewSpeedRightComponent;
	SpeedComponents.Left = NewSpeedLeftComponent;
}

void ULocomotionAnimation::UpdateMovementDirection()
{
	float MovementAngle = CachedOwnerLocomotionComponent->GetMovementAngle();

	float SectorWidth = 45.f;

	int SectorsTotal = (int)360.f / SectorWidth;
	float SectorOffset = SectorWidth / 2;

	MovementAngle += 180 + SectorOffset;

	int CurrentSector = (int)MovementAngle / SectorWidth;
	CurrentSector = CurrentSector % 8;

	MovementDirection = static_cast<EMovementDirections>(CurrentSector);
	//UE_LOG(LogTemp, Warning, TEXT("Movement angle: %f, Direction: %d"), MovementAngle, (int)MovementDirection);
}

void ULocomotionAnimation::UpdateGait()
{
	Stride = 0.f;
	Walkrun = 0.f;
	PlayRate = 0.f;

	const float CharacterScale = CachedOwnerLocomotionComponent->GetScaleRatio();
	if (!FMath::IsFinite(Speed)
		|| Speed <= 0.f
		|| !FMath::IsFinite(CharacterScale)
		|| CharacterScale <= UE_SMALL_NUMBER
		|| !FMath::IsFinite(AnimWalkingSpeed)
		|| !FMath::IsFinite(AnimRunningSpeed)
		|| AnimWalkingSpeed <= UE_SMALL_NUMBER
		|| AnimRunningSpeed <= AnimWalkingSpeed)
		return;

	const float ScaledSpeed = Speed / CharacterScale;
	const bool bRunning = ScaledSpeed > AnimWalkingSpeed;
	const float SpeedRatio = ScaledSpeed / (bRunning ? AnimRunningSpeed : AnimWalkingSpeed);
	if (!FMath::IsFinite(SpeedRatio))
		return;

	Walkrun = bRunning ? 1.f : 0.f;
	const float CurveInput = FMath::Min(SpeedRatio, 1.f);
	const UCurveFloat* StrideCurve = bRunning ? RunningStrideCurve : WalkingStrideCurve;
	const float CurveStride = StrideCurve ? StrideCurve->GetFloatValue(CurveInput) : CurveInput;
	Stride = FMath::Clamp(FMath::IsFinite(CurveStride) ? CurveStride : CurveInput, CurveInput, 1.f);
	PlayRate = Stride > 0.f ? SpeedRatio / Stride : 0.f;
}

void ULocomotionAnimation::UpdateInAirParameters()
{
	BodyPositionSaved = GetCurveValue(FName(TEXT("BodyPosition")));
	bIsFalling = CachedOwnerLocomotionComponent->GetIsFalling();

	if (bIsFalling)
	{
		VerticalSpeed = CachedOwnerLocomotionComponent->GetVerticalSpeed();
		LandingAlpha = (float)UKismetMathLibrary::MapRangeClamped(
			FMath::Abs(VerticalSpeed),
			PredictionVerticalSpeedMinValue,
			PredictionVerticalSpeedMaxValue,
			0.f,
			1.f);
		LandPrediction = CachedOwnerLocomotionComponent->GetLandingPrediction();
		//UE_LOG(LogTemp, Error, TEXT("VerticalSpeed: %f"), VerticalSpeed);
	}
}

void ULocomotionAnimation::UpdateHeightValue(float, float)
{
	if (!CachedOwnerLocomotionComponent.GetInterface())
		return;

	const FAnimLocomotionHeightValue Height = CachedOwnerLocomotionComponent->GetHeightValue();
	const float RawCrouch = Height.bIsVR
		? 1.f - GetDefault<UVRLocomotionSettings>()->GetStandingFraction(Height.Height)
		: Height.CrouchDelta;
	Crouch = FMath::Clamp(FMath::IsFinite(RawCrouch) ? RawCrouch : 0.f, 0.001f, 0.999f);
	Stand = 1.f - Crouch;
}
