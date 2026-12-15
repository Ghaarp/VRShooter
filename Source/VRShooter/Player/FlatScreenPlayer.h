#pragma once

#include "CoreMinimal.h"
#include "GameFramework/SpringArmComponent.h"
#include "Player/BasicPlayer.h"
#include "FlatScreenPlayer.generated.h"

class UInputAction;
struct FInputActionValue;

UCLASS()
class UFlatCameraBoomComponent : public USpringArmComponent
{
	GENERATED_BODY()

protected:
	virtual void BeginPlay() override;
	virtual void UpdateDesiredArmLocation(bool bDoTrace, bool bDoLocationLag, bool bDoRotationLag, float DeltaTime) override;

private:
	double InitialMeshRelativeZ = 0.;
};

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
