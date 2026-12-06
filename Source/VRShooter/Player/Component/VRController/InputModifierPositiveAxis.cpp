#include "Player/Component/VRController/InputModifierPositiveAxis.h"

FInputActionValue UInputModifierPositiveAxis::ModifyRaw_Implementation(const UEnhancedPlayerInput* PlayerInput,
	FInputActionValue CurrentValue, float DeltaTime)
{
	FVector Value = CurrentValue.Get<FVector>();
	Value.X = FMath::Max(Value.X, 0.);
	return FInputActionValue(CurrentValue.GetValueType(), Value);
}
