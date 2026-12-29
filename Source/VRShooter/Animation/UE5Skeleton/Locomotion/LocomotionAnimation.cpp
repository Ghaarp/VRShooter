// Fill out your copyright notice in the Description page of Project Settings.


#include "Animation/UE5Skeleton/Locomotion/LocomotionAnimation.h"
#include "Animation/UE5Skeleton/Locomotion/FootSupportBalance.h"
#include "Curves/CurveFloat.h"
#include "GameFramework/Actor.h"
#include "Animation/UE5Skeleton/Locomotion/Interface/LocomotionAnimCompatible.h"
#include "Kismet/KismetMathLibrary.h"
#include "Math/UnrealMathUtility.h"

void ULocomotionAnimation::NativeInitializeAnimation()
{
	Super::NativeInitializeAnimation();

	Gait = {};
	GaitScale = 0.f;
	Stride = PlayRate = Walkrun = JumpWalkRun = 0.f;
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
	UpdateStance();
	UpdateGait(DeltaSeconds);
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

namespace
{
	float SpeedStride(const UCurveFloat* Curve, double Ratio)
	{
		const float X = float(FMath::Min(Ratio, 1.));
		const float Value = Curve ? Curve->GetFloatValue(X) : X;
		return FMath::IsFinite(Value) ? FMath::Clamp(Value, X, 1.f) : X;
	}
}

void ULocomotionAnimation::UpdateGait(float DeltaSeconds)
{
	const FTravelSlope Slope = CachedOwnerLocomotionComponent->GetTravelSlope();
	const float Scale = CachedOwnerLocomotionComponent->GetScaleRatio();
	const bool bReset = Scale != GaitScale || Slope.TeleportSerial != TeleportSerial;
	const float PreviousY = bReset ? 0.f : Walkrun;
	GaitScale = Scale;
	TeleportSerial = Slope.TeleportSerial;
#if WITH_DEV_AUTOMATION_TESTS
	bResetGait = bReset;
#endif
	Gait = {};
	Walkrun = JumpWalkRun = 0.f;
	if (!FMath::IsFinite(Speed)
		|| Speed < 0.f
		|| !FMath::IsFinite(Scale)
		|| Scale <= UE_SMALL_NUMBER
		|| !FMath::IsFinite(AnimWalkingSpeed)
		|| !FMath::IsFinite(AnimRunningSpeed)
		|| AnimWalkingSpeed <= UE_SMALL_NUMBER
		|| AnimRunningSpeed <= AnimWalkingSpeed)
		return;

	const float V = Speed / Scale;
	if (!FMath::IsFinite(V))
		return;

	const float FullRun = FullRunSpeed > AnimWalkingSpeed && FullRunSpeed <= AnimRunningSpeed ? FullRunSpeed : AnimRunningSpeed;
	Gait.Speed = V;
	Gait.PreviousX = bReset ? 0.f : Stride;
	Gait.Alpha = LocomotionGait::HalfLifeAlpha(DeltaSeconds, StrideHalfLife);
	Gait.TargetY = FMath::Clamp((V - AnimWalkingSpeed) / (FullRun - AnimWalkingSpeed), 0.f, 1.f);
	Walkrun = FMath::Lerp(PreviousY, float(Gait.TargetY), LocomotionGait::HalfLifeAlpha(DeltaSeconds, WalkRunHalfLife));
	Gait.FilteredY = Walkrun;
	if (V == 0.f)
		return;

	JumpWalkRun = V > AnimWalkingSpeed ? 1.f : 0.f;
	if (V <= AnimWalkingSpeed)
		Gait.TargetX = SpeedStride(WalkingStrideCurve, V / AnimWalkingSpeed);
	else
	{
		const float RunX = SpeedStride(RunningStrideCurve, FMath::Max(V, FullRun) / AnimRunningSpeed);
		Gait.TargetX = FMath::Lerp(1., double(RunX), Gait.TargetY);
	}

	if (!SlopeStrideCurve || !Slope.Degrees.IsSet() || !FMath::IsFinite(*Slope.Degrees))
		return;

	const double Limit = SlopeStrideCurve->GetFloatValue(*Slope.Degrees);
	if (FMath::IsFinite(Limit) && Limit > UE_SMALL_NUMBER)
		Gait.Ceiling = FMath::Min(1., Limit);
}

void ULocomotionAnimation::UpdateInAirParameters()
{
	BodyPositionSaved = FootSupport::ReadBalance([this](FName Name, float& Value)
	{
		return GetCurveValue(Name, Value);
	});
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
	UpdateStance();
}

void ULocomotionAnimation::UpdateStance()
{
	if (!CachedOwnerLocomotionComponent.GetInterface())
		return;

	const FAnimLocomotionHeightValue Height = CachedOwnerLocomotionComponent->GetHeightValue();
	const float RawCrouch = Height.CrouchDelta;
	Crouch = FMath::Clamp(FMath::IsFinite(RawCrouch) ? RawCrouch : 0.f, 0.001f, 0.999f);
	Stand = 1.f - Crouch;
}
