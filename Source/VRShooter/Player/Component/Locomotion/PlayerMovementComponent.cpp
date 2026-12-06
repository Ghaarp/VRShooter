#include "Player/Component/Locomotion/PlayerMovementComponent.h"

#include "GameFramework/Character.h"
#include "Player/Component/Locomotion/Interface/LocomotionCompatible.h"
#include "Player/Component/Locomotion/VRLocomotionSettings.h"

namespace
{
class FNetworkPredictionData_Client_Player : public FNetworkPredictionData_Client_Character
{
public:
	explicit FNetworkPredictionData_Client_Player(const UCharacterMovementComponent& Movement)
		: FNetworkPredictionData_Client_Character(Movement) {}

	virtual FSavedMovePtr AllocateNewMove() override
	{
		return FSavedMovePtr(new FSavedMove_Player());
	}
};
}

void FSavedMove_Player::Clear()
{
	FSavedMove_Character::Clear();
	bSprinting = false;
}

uint8 FSavedMove_Player::GetCompressedFlags() const
{
	return FSavedMove_Character::GetCompressedFlags() | (bSprinting ? FLAG_Custom_0 : 0);
}

void FSavedMove_Player::SetMoveFor(ACharacter* Character, float InDeltaTime, const FVector& NewAcceleration,
	FNetworkPredictionData_Client_Character& ClientData)
{
	FSavedMove_Character::SetMoveFor(Character, InDeltaTime, NewAcceleration, ClientData);
	bSprinting = CastChecked<UPlayerMovementComponent>(Character->GetCharacterMovement())->bSprinting;
}

UPlayerMovementComponent::UPlayerMovementComponent()
{
	const auto* Settings = GetDefault<UVRLocomotionSettings>();
	MaxWalkSpeed = Settings->WalkingSpeed;
	MaxRunningSpeed = Settings->SprintSpeed;
	MaxWalkSpeedCrouched = Settings->CrouchingSpeed;
}

void UPlayerMovementComponent::BeginPlay()
{
	Super::BeginPlay();

	const auto* Defaults = GetDefault<UPlayerMovementComponent>();
	const auto* Settings = GetDefault<UVRLocomotionSettings>();
	if (MaxWalkSpeed == Defaults->MaxWalkSpeed)
		MaxWalkSpeed = Settings->WalkingSpeed;
	if (MaxRunningSpeed == Defaults->MaxRunningSpeed)
		MaxRunningSpeed = Settings->SprintSpeed;
	if (MaxWalkSpeedCrouched == Defaults->MaxWalkSpeedCrouched)
		MaxWalkSpeedCrouched = Settings->CrouchingSpeed;
}

float UPlayerMovementComponent::GetStandingFraction() const
{
	if (IsCrouching())
		return 0.f;
	const auto* Locomotion = Cast<ILocomotionCompatible>(CharacterOwner);
	const float Crouch = Locomotion ? Locomotion->GetHeightValue().CrouchDelta : 0.f;
	return FMath::IsFinite(Crouch) ? 1.f - FMath::Clamp(Crouch, 0.f, 1.f) : 1.f;
}

float UPlayerMovementComponent::GetStanceSpeed(float StandingSpeed, float StandingFraction) const
{
	return FMath::Lerp(MaxWalkSpeedCrouched, StandingSpeed, StandingFraction);
}

bool UPlayerMovementComponent::CanSprintAtStanding(float StandingFraction) const
{
	const float Threshold = GetDefault<UVRLocomotionSettings>()->MinStandingForSprint;
	return StandingFraction > 0.f && StandingFraction >= Threshold && MaxRunningSpeed > MaxWalkSpeed;
}

void UPlayerMovementComponent::UpdateCharacterStateBeforeMovement(float DeltaSeconds)
{
	Super::UpdateCharacterStateBeforeMovement(DeltaSeconds);
	if (bSprinting && !CanSprintAtStanding(GetStandingFraction()))
		StopSprint();
}

bool UPlayerMovementComponent::UpdateSprintInput(const FVector2D& Intent, const FVector2D& MovementInput, bool bPressed)
{
	if (!bSprinting && !bPressed)
		return false;

	const double Deflection = FMath::Min(MovementInput.Size(), 1.);
	const float StandingFraction = GetStandingFraction();
	const float DesiredSprintSpeed = static_cast<float>(GetStanceSpeed(MaxRunningSpeed, StandingFraction) * Deflection);
	if (Intent.Y <= -FMath::Abs(Intent.X)
		|| !CanSprintAtStanding(StandingFraction)
		|| DesiredSprintSpeed < GetStanceSpeed(MaxWalkSpeed, StandingFraction))
		StopSprint();
	else
		bSprinting = true;
	return bSprinting;
}

float UPlayerMovementComponent::GetMaxSpeed() const
{
	if (!IsMovingOnGround() && !IsFalling())
		return Super::GetMaxSpeed();

	const float StandingFraction = GetStandingFraction();
	const bool bUseSprintCap = bSprinting && CanSprintAtStanding(StandingFraction);
	return GetStanceSpeed(bUseSprintCap ? MaxRunningSpeed : MaxWalkSpeed, StandingFraction);
}

FNetworkPredictionData_Client* UPlayerMovementComponent::GetPredictionData_Client() const
{
	if (!ClientPredictionData)
		const_cast<UPlayerMovementComponent*>(this)->ClientPredictionData = new FNetworkPredictionData_Client_Player(*this);
	return ClientPredictionData;
}

void UPlayerMovementComponent::MoveAutonomous(float ClientTimeStamp, float DeltaTime, uint8 CompressedFlags,
	const FVector& NewAcceleration)
{
	const TGuardValue<bool> SprintForMove(bSprinting, (CompressedFlags & FSavedMove_Character::FLAG_Custom_0) != 0);
	Super::MoveAutonomous(ClientTimeStamp, DeltaTime, CompressedFlags, NewAcceleration);
}
