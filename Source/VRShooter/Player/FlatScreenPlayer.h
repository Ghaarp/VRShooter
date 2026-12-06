#pragma once

#include "CoreMinimal.h"
#include "Player/BasicPlayer.h"
#include "FlatScreenPlayer.generated.h"

class USpringArmComponent;
class UInputAction;
struct FInputActionValue;

/** Desktop observer for testing VR players without another headset. */
UCLASS()
class VRSHOOTER_API AFlatScreenPlayer : public ABasicPlayer
{
	GENERATED_BODY()

public:
	AFlatScreenPlayer(const FObjectInitializer& ObjectInitializer = FObjectInitializer::Get());
	virtual void SetupPlayerInputComponent(UInputComponent* PlayerInputComponent) override;
	virtual bool IsTrackedIKEnabled() const override { return false; }
	void ResolveMovementInput();
	void ResetMovementInput();

protected:
	virtual bool UsesResolvedWalkInput() const override { return true; }
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Camera")
	TObjectPtr<USpringArmComponent> CameraBoom;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Camera", meta = (ClampMin = "0.0"))
	float MouseSensitivity = 1.f;

private:
	UPROPERTY()
	TObjectPtr<UInputAction> KeyboardWalkAction;
	UPROPERTY()
	TObjectPtr<UInputAction> KeyboardSprintAction;
	FVector2D WalkInput = FVector2D::ZeroVector;
	FVector2D KeyboardWalkInput = FVector2D::ZeroVector;
	bool bSprintPressed = false;

	void CollectWalk(const FInputActionValue& Value);
	void CollectKeyboardWalk(const FInputActionValue& Value);
	void CollectSprintPress() { bSprintPressed = true; }
	void LookYaw(float Value);
	void LookPitch(float Value);
};
