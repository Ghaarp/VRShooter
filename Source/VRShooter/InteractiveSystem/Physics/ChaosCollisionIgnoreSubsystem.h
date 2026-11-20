#pragma once

#include "CoreMinimal.h"
#include "Components/PrimitiveComponent.h"
#include "Subsystems/WorldSubsystem.h"
#include "ChaosCollisionIgnoreSubsystem.generated.h"

struct FChaosCollisionIgnoreState;
struct FChaosCollisionIgnoreStateDeleter
{
	void operator()(FChaosCollisionIgnoreState* State) const;
};

/** Owns pairwise simulation exclusions without creating joints or changing channels. */
UCLASS()
class VRSHOOTER_API UChaosCollisionIgnoreSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	UChaosCollisionIgnoreSubsystem();
	virtual ~UChaosCollisionIgnoreSubsystem() override;

	/** Idempotent per owner. All owners must release the component pair to restore collision. */
	void SetIgnored(UObject* Owner, UPrimitiveComponent* First, UPrimitiveComponent* Second, bool bIgnore);
	void RemoveOwner(UObject* Owner);
	void Refresh();
	int32 GetRequestCount(const UPrimitiveComponent* First, const UPrimitiveComponent* Second) const;

	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;
	virtual void Deinitialize() override;

private:
	UFUNCTION()
	void OnPhysicsStateChanged(UPrimitiveComponent* Component, EComponentPhysicsStateChange Change);

	TUniquePtr<FChaosCollisionIgnoreState, FChaosCollisionIgnoreStateDeleter> State;
};
