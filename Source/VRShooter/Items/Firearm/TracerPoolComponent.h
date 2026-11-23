#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "TracerPoolComponent.generated.h"

class ANiagaraBulletTracer;

UCLASS(ClassGroup = (Firearm), meta = (BlueprintSpawnableComponent))
class VRSHOOTER_API UTracerPoolComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	void InitializePool(USceneComponent* Source, FName Socket, double ShotInterval, int32 ProjectilesPerShot);

	UFUNCTION(BlueprintCallable, Category = "Firearm|Tracers")
	void Shot(const TArray<FVector>& Endpoints);

protected:
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

private:
	UPROPERTY(EditDefaultsOnly, Category = "Firearm|Tracers")
	TSubclassOf<ANiagaraBulletTracer> TracerClass;

	UPROPERTY(Transient)
	TArray<TObjectPtr<ANiagaraBulletTracer>> TracerPool;

	TWeakObjectPtr<USceneComponent> MuzzleSource;
	FName MuzzleSocket;
};
