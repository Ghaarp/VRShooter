#pragma once

#include "Items/Revolver/BasicRevolver.h"
#include "SemiAutoRevoler.generated.h"

UCLASS(Blueprintable)
class VRSHOOTER_API ASemiAutoRevoler : public ABasicRevolver
{
	GENERATED_BODY()

protected:
	virtual void BeginPlay() override;
	virtual void StartAutomaticStroke(float Elapsed) override;
	virtual void TickBolt(float DeltaSeconds) override;
	virtual bool IsAutomaticStrokeActive() const override { return CycleRemaining > 0.f; }
	virtual bool IsBoltReady() const override { return !IsAutomaticStrokeActive(); }
	// Placeholder supply until the cylinder is implemented.
	virtual bool TryFeedRound() override { return true; }

private:
	float CycleRemaining = 0.f;
};
