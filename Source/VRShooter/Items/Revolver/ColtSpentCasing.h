#pragma once

#include "GameFramework/Actor.h"
#include "InteractiveSystem/Physics/ItemCollisionIgnores.h"
#include "ColtSpentCasing.generated.h"

class UStaticMeshComponent;

UCLASS(Abstract, Blueprintable)
class VRSHOOTER_API AColtSpentCasing : public AActor
{
	GENERATED_BODY()

public:
	AColtSpentCasing();
	virtual void Tick(float DeltaSeconds) override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;
	void Launch(UPrimitiveComponent& Carrier, const FVector& Velocity, const FVector& AngularVelocity);
	bool HasCasingMesh() const;

private:
	UPROPERTY(VisibleAnywhere, Category = "Casing")
	TObjectPtr<UStaticMeshComponent> Mesh;

	FItemCollisionIgnores CollisionIgnores;
};
