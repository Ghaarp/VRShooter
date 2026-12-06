#pragma once

#include "InputModifiers.h"
#include "InputModifierPositiveAxis.generated.h"

UCLASS(MinimalAPI, NotBlueprintable, meta = (DisplayName = "Positive Axis"))
class UInputModifierPositiveAxis final : public UInputModifier
{
	GENERATED_BODY()

protected:
	virtual FInputActionValue ModifyRaw_Implementation(const UEnhancedPlayerInput* PlayerInput,
		FInputActionValue CurrentValue, float DeltaTime) override;
};
