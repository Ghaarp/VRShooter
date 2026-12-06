#pragma once

#include "GameFramework/CharacterMovementComponent.h"
#include "PlayerMovementComponent.generated.h"

class FSavedMove_Player : public FSavedMove_Character
{
public:
	virtual void Clear() override;
	virtual uint8 GetCompressedFlags() const override;
	virtual void SetMoveFor(ACharacter* Character, float InDeltaTime, const FVector& NewAcceleration,
		FNetworkPredictionData_Client_Character& ClientData) override;

private:
	bool bSprinting = false;
};

UCLASS()
class VRSHOOTER_API UPlayerMovementComponent : public UCharacterMovementComponent
{
	GENERATED_BODY()

public:
	UPlayerMovementComponent();

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Character Movement: Walking", meta=(ClampMin="0", Units="cm/s"))
	float MaxRunningSpeed;

	bool UpdateSprintInput(const FVector2D& Intent, const FVector2D& MovementInput, bool bPressed);
	void StopSprint() { bSprinting = false; }
	virtual float GetStandingFraction() const;
	virtual float GetMaxSpeed() const override;
	virtual FNetworkPredictionData_Client* GetPredictionData_Client() const override;
	virtual void MoveAutonomous(float ClientTimeStamp, float DeltaTime, uint8 CompressedFlags, const FVector& NewAcceleration) override;

protected:
	virtual void BeginPlay() override;
	virtual void UpdateCharacterStateBeforeMovement(float DeltaSeconds) override;

private:
	float GetStanceSpeed(float StandingSpeed, float StandingFraction) const;
	bool CanSprintAtStanding(float StandingFraction) const;
	friend class FSavedMove_Player;
	bool bSprinting = false;
};
