// Fill out your copyright notice in the Description page of Project Settings.


#include "Player/Component/Locomotion/LocomotionComponent.h"
#include "EnhancedInputComponent.h"
#include "EnhancedInputSubsystems.h"
#include "InputActionValue.h"
#include "Camera/CameraComponent.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Player/Component/Locomotion/RoomScaleMovementComponent.h"
#include "Player/Component/Locomotion/Interface/LocomotionCompatible.h"
#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "GameFramework/Character.h"
#include "DrawDebugHelpers.h"
#include "Player/VRPlayer.h"
#include "Player/Component/VRController/VRPoseReplicatorComponent.h"

// Sets default values for this component's properties
ULocomotionComponent::ULocomotionComponent()
{
	// Set this component to be initialized when the game starts, and to be ticked every frame.  You can turn these features
	// off to improve performance if you don't need them.
	PrimaryComponentTick.bCanEverTick = true;
}

// Called when the game starts
void ULocomotionComponent::BeginPlay()
{
	Super::BeginPlay();

	InitOwner();
}

// Called every frame
void ULocomotionComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	
	RefreshAnimationState();
}

void ULocomotionComponent::RefreshAnimationState()
{
	InitOwner();
	AVRPlayer* VRPlayer = Cast<AVRPlayer>(GetOwner());
	if (VRPlayer)
		VRPlayer->GetVRPoseReplicator()->PrepareForAnimation();
	CameraPitchValue = CameraComponent ? CameraComponent->GetComponentRotation().Pitch : DefaultCameraPitch;
	if (const AVRPlayer* Player = VRPlayer)
		if (Player->GetVROrigin() && (Player->IsLocallyControlled() || Player->GetVRPoseReplicator()->HasRemotePose()))
		{
			FTransform Tracking;
			// Hold the last valid orientation when tracking is lost.
			Player->SampleHMDTransform(Tracking);
			CameraPitchValue = Player->GetVROrigin()->GetComponentTransform().TransformRotation(Tracking.GetRotation()).Rotator().Pitch;
		}
	UpdateHeight();
	UpdateSpeedComponents();
	UpdateLandingPredictionValue();
	UpdateJumpState();
}


// Input -------------------------------------------------------------------------------------------------------------
void ULocomotionComponent::BindPlayerLocomotionInput(UInputComponent* PlayerInputComponent, bool bBindWalk)
{
	UEnhancedInputComponent* EnhancedInputComponent = Cast<UEnhancedInputComponent>(PlayerInputComponent);


	if (!EnhancedInputComponent)
	{
		UE_LOG(LogTemp, Error, TEXT("No EnhancedInputComponent"));
		return;
	}

	EnhancedInputComponent->BindAction(JumpAction, ETriggerEvent::Started, this, &ULocomotionComponent::JumpStart);
	if (bBindWalk)
		EnhancedInputComponent->BindAction(WalkAction, ETriggerEvent::Triggered, this, &ULocomotionComponent::HandleWalkInput);
}

void ULocomotionComponent::HandleWalkInput(const FInputActionValue& Value)
{
	Walk(Value.Get<FVector2D>());
}

void ULocomotionComponent::Walk(const FVector2D& MovementVector)
{
	if (MovementVector.IsZero() || !CameraComponent)
		return;

	if (Owner->IsInVRMode())
	{
		const FRotator Heading(0., CameraComponent->GetComponentRotation().Yaw, 0.);
		const FVector Input = Heading.RotateVector(FVector(MovementVector.Y, MovementVector.X, 0.));
		Owner->AddMovementInput(Input.GetClampedToMaxSize(1.));
		return;
	}

	FVector ForwardVector = CameraComponent->GetForwardVector();
	FVector RightVector = CameraComponent->GetRightVector();

	FVector InputVector = FVector(ForwardVector.X, ForwardVector.Y, 0);
	InputVector = InputVector.GetSafeNormal();
	Owner->AddMovementInput(InputVector * MovementVector.Y);

	InputVector = FVector(RightVector.X, RightVector.Y, 0);
	InputVector = InputVector.GetSafeNormal();
	Owner->AddMovementInput(InputVector * MovementVector.X);
}

void ULocomotionComponent::JumpStart()
{
	if (bCanJump)
	{
		Jump();
		bCanJump = false;
	}
}

void ULocomotionComponent::Jump()
{
	if(!Owner.GetInterface())
		return;
	Owner->Jump();
}

void ULocomotionComponent::UpdateJumpState()
{
	bCanJump = OwnerMovement ? !OwnerMovement->IsFalling() : false;
}

// Functions ---------------------------------------------------------------------------------------------------------
void ULocomotionComponent::UpdateSpeedComponents()
{
	if (!OwnerMovement || !CameraComponent || !Owner)
	{
		ResetTravelSlope();
		return;
	}

	float MaxSpeed = OwnerMovement->GetMaxSpeed();

	const bool bRoomScale = Cast<URoomScaleMovementComponent>(OwnerMovement) != nullptr;
	FQuat BodyRotation = OwnerMovement->UpdatedComponent->GetComponentQuat();
	if (bRoomScale)
		if (const ACharacter* Character = OwnerMovement->GetCharacterOwner())
			if (const USkeletalMeshComponent* Mesh = Character->GetMesh())
				// Remove the model import rotation, preserving the network-smoothed body heading.
				BodyRotation = Mesh->GetComponentQuat() * Character->GetBaseRotationOffset().Inverse();
	FVector CameraVectorNormalized = bRoomScale ? BodyRotation.GetForwardVector() : CameraComponent->GetForwardVector();
	CameraVectorNormalized.Z = 0;
	CameraVectorNormalized = CameraVectorNormalized.GetSafeNormal();

	FVector CameraRightVectorNormalized = bRoomScale ? BodyRotation.GetRightVector() : CameraComponent->GetRightVector();
	CameraRightVectorNormalized.Z = 0;
	CameraRightVectorNormalized = CameraRightVectorNormalized.GetSafeNormal();

	FVector Velocity = Owner->GetLocomotionVelocity();
	VerticalSpeedValue = Velocity.Z;

	Velocity.Z = 0;
	FVector VelocityNormalized = Velocity.GetSafeNormal();

	//Here an alpha-values for future animations
	ForwardSpeedValue = (float)CameraVectorNormalized.Dot(VelocityNormalized);
	RightSpeedValue = (float)CameraRightVectorNormalized.Dot(VelocityNormalized);
	MovementAngleValue = FMath::RadiansToDegrees(FMath::Atan2(-RightSpeedValue, ForwardSpeedValue));
	SpeedValue = Velocity.Size();
	UpdateTravelSlope(VelocityNormalized);
}

bool ULocomotionComponent::IsGroundedForAnimation(const ACharacter& Player, const UCharacterMovementComponent& Movement)
{
	if (Player.GetLocalRole() != ROLE_SimulatedProxy)
		return Movement.IsMovingOnGround();

	TEnumAsByte<EMovementMode> Mode, GroundMode;
	uint8 CustomMode;
	Movement.UnpackNetworkMovementMode(Player.GetReplicatedMovementMode(), Mode, CustomMode, GroundMode);
	return Mode == MOVE_Walking || Mode == MOVE_NavWalking;
}

void ULocomotionComponent::ResetTravelSlope()
{
	// Animation can skip the frame in which movement stopped or teleported.
	if (TravelSlope.Degrees.IsSet())
		++TravelSlope.ResetSerial;
	TravelSlope.Degrees.Reset();
	SlopeFrame = MAX_uint64;
}

void ULocomotionComponent::UpdateTravelSlope(const FVector& Direction)
{
	check(IsInGameThread());
	const ACharacter* Player = OwnerMovement->GetCharacterOwner();
	const auto* Mesh = Player ? Player->GetMesh() : nullptr;
	if (!Mesh
		|| !CapsuleComponent
		|| Direction.IsZero()
		|| Direction.ContainsNaN()
		|| !IsGroundedForAnimation(*Player, *OwnerMovement))
	{
		ResetTravelSlope();
		return;
	}

	// A server move and the component tick can refresh the same pivot in one frame.
	const FVector Pivot = Mesh->GetComponentLocation();
	if (SlopeFrame != GFrameCounter || !Pivot.Equals(SlopePivot))
	{
		const FVector Vertical = FVector::UpVector * CapsuleComponent->GetScaledCapsuleHalfHeight();
		FCollisionQueryParams Query(SCENE_QUERY_STAT(LocomotionSlope), false, Player);
		FCollisionResponseParams Response;
		CapsuleComponent->InitSweepCollisionParams(Query, Response);
		FHitResult Hit;
		GetWorld()->LineTraceSingleByChannel(Hit, Pivot + Vertical, Pivot - Vertical,
			CapsuleComponent->GetCollisionObjectType(), Query, Response);
		const bool bWalkable = OwnerMovement->IsWalkable(Hit) && Hit.ImpactNormal.Z > UE_SMALL_NUMBER;
		if (!bWalkable)
			ResetTravelSlope();
		SlopeFrame = GFrameCounter;
		SlopePivot = Pivot;
		FloorNormal = bWalkable ? FVector(Hit.ImpactNormal) : FVector::ZeroVector;
	}

	if (FloorNormal.Z > UE_SMALL_NUMBER)
		TravelSlope.Degrees = FMath::RadiansToDegrees(FMath::Atan2(FMath::Abs(FloorNormal | Direction), FloorNormal.Z));
}

void ULocomotionComponent::UpdateLandingPredictionValue()
{
	LandingPredictionValue = 0.f;

	if (!OwnerMovement || !LandPredictionCurve)
		return;

	if (!OwnerMovement->IsFalling()
		|| VerticalSpeedValue > 0)
	{
		return;
	}

	FVector Velocity = Owner->GetVelocity();
	float VerticalSpeedValueClamped = FMath::Abs(FMath::Clamp(VerticalSpeedValue, -PredictionVerticalSpeedMaxValue, -PredictionVerticalSpeedMinValue));

	FVector TraceStart = Owner->GetActorLocation();
	FVector TraceEnd = TraceStart + Velocity.GetUnsafeNormal() * VerticalSpeedValueClamped;

	// Debug
	UWorld* World = GetWorld();
	if (!World) return;

	/*DrawDebugSphere(
		World,
		TraceStart,
		10.0f,          // Радиус
		12,             // Количество сегментов
		FColor::Green,    // Цвет
		false,          // Перманентность (false = исчезнет через время)
		0.5f            // Длительность отображения в секундах
	);*/

	/*DrawDebugSphere(
		World,
		TraceEnd,
		10.0f,          // Радиус
		12,             // Количество сегментов
		FColor::Red,    // Цвет
		false,          // Перманентность (false = исчезнет через время)
		0.5f            // Длительность отображения в секундах
	);*/

	

	// ~Debug

	FCollisionShape Shape = FCollisionShape::MakeCapsule(CapsuleComponent->GetScaledCapsuleRadius(), CapsuleComponent->GetScaledCapsuleHalfHeight());

	FCollisionQueryParams Params = FCollisionQueryParams();
	Params.AddIgnoredActor(Cast<AActor>(Owner.GetObject()));

	/*TArray<IHoldable*> IgnoredItems = BasePlayerOwner->GetOwningItems();
	for (IHoldable* Item : IgnoredItems)
	{
		Params.AddIgnoredActor(Cast<AActor>(Item));
	}*/

	FCollisionResponseParams ResponseParams;

	FHitResult Result;
	if (!GetWorld()->SweepSingleByChannel(Result, TraceStart, TraceEnd, FQuat(), ECollisionChannel::ECC_Visibility, Shape, Params, ResponseParams))
		return;

	/*DrawDebugSphere(
		World,
		Result.ImpactPoint,
		10.0f,          // Радиус
		12,             // Количество сегментов
		FColor::Yellow,    // Цвет
		false,          // Перманентность (false = исчезнет через время)
		0.5f            // Длительность отображения в секундах
	);

	DrawDebugLine(
		World,
		TraceStart,
		Result.ImpactPoint,
		FColor::Red,
		false,
		0.0f,
		0,              // Priority
		2.0f            // Толщина линии
	);*/

	if (!Result.bBlockingHit)
		return;

	float Time = Result.Time;
	LandingPredictionValue = LandPredictionCurve->GetFloatValue(Time);
	
}


// ILocomotionAnimCompatible interface -------------------------------------------------------------------------------
UCharacterMovementComponent* ULocomotionComponent::GetCharacterMovementComponent() const
{
	return Owner.GetInterface() ? Owner->GetCharacterMovementComponent() : nullptr;
}

void ULocomotionComponent::InitOwner()
{

	if (Owner.GetInterface())
		return;

	ILocomotionCompatible* OwnerItem = GetOwner<ILocomotionCompatible>();

	if (!OwnerItem)
	{
		UE_LOG(LogTemp, Error, TEXT("Locomotion component can only be added to actors implementing ILocomotionCompatible interface."));
		return;
	}

	Owner.SetObject(Cast<UObject>(OwnerItem));
	Owner.SetInterface(OwnerItem);

	OwnerMovement = Owner->GetCharacterMovementComponent();
	CameraComponent = Owner->GetCamera();
	CapsuleComponent = Owner->GetCapsuleComponent();
}

bool ULocomotionComponent::IsInVRMode() const
{
	const ILocomotionCompatible* LocomotionOwner = GetOwner<ILocomotionCompatible>();
	return LocomotionOwner && LocomotionOwner->IsInVRMode();
}

float ULocomotionComponent::GetMaxWalkingSpeed() const
{
	return Owner.GetInterface() ? Owner->GetMaxWalkingSpeed() : 0.f;
}

float ULocomotionComponent::GetMaxRunningSpeed() const
{
	return Owner.GetInterface() ? Owner->GetMaxRunningSpeed() : 0.f;
}

float ULocomotionComponent::GetCameraPitch() const
{
	return CameraPitchValue;
}

float ULocomotionComponent::GetScaleRatio() const
{
	return Owner.GetInterface() ? Owner->GetScaleRatio() : 0.f;
}

bool ULocomotionComponent::GetIsFalling() const
{
	return OwnerMovement ? OwnerMovement->IsFalling() : false;
}

void ULocomotionComponent::UpdateHeight()
{
	if (!Owner.GetInterface())
		return;

	FLocomotionHeightValue Value = Owner->GetHeightValue();
	const auto* RoomScale = Value.bIsVR ? Cast<URoomScaleMovementComponent>(OwnerMovement) : nullptr;
	if (RoomScale && GetOwnerRole() == ROLE_SimulatedProxy)
	{
		const uint32 Generation = RoomScale->GetTrackingGeneration();
		const bool bSameGeneration = SimulatedCrouchGeneration.IsSet() && *SimulatedCrouchGeneration == Generation;
		if (bSameGeneration && SimulatedCrouchFrame == GFrameCounter)
			return;

		const double Now = GetWorld()->GetTimeSeconds();
		if (bSameGeneration)
		{
			constexpr double CrouchResponseTime = 0.08;
			const double Elapsed = FMath::Max(0., Now - SimulatedCrouchTime);
			const double Alpha = 1. - FMath::Exp(-Elapsed / CrouchResponseTime);
			Value.Height = FMath::Lerp(PrecalculatedHeightValue.Height, Value.Height, Alpha);
		}
		SimulatedCrouchGeneration = Generation;
		SimulatedCrouchFrame = GFrameCounter;
		SimulatedCrouchTime = Now;
	}
	else
		SimulatedCrouchGeneration.Reset();

	if (RoomScale)
		Value.CrouchDelta = 1.f - RoomScale->CalculateStandingFraction(Value.Height);

	PrecalculatedHeightValue = { Value.bIsVR, Value.Height, Value.CrouchDelta };
}

FAnimLocomotionHeightValue ULocomotionComponent::GetHeightValue() const
{
	return PrecalculatedHeightValue;
}


