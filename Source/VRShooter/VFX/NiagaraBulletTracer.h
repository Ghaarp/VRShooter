// Fill out your copyright notice in the Description page of Project Settings.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "NiagaraBulletTracer.generated.h"

class UNiagaraComponent;
class UNiagaraSystem;
class USoundAttenuation;

UCLASS()
class VRSHOOTER_API ANiagaraBulletTracer : public AActor
{
	GENERATED_BODY()
	
public:	
	// Sets default values for this actor's properties
	ANiagaraBulletTracer();
	virtual void Tick(float DeltaTime) override;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Root")
		class USceneComponent* Root;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly)
		class UNiagaraComponent* Tracer;

	void ActivateActor(FVector InitialPosition, FVector InputEndPosition);
	bool IsAvailable() const { return !bIsActivated; }
	float GetMaxLifetime() const { return FMath::Max(0.01f, MaxLifeTime); }

protected:
	// Called when the game starts or when spawned
	virtual void BeginPlay() override;

	bool bIsActivated = false;

private:

	UPROPERTY(EditDefaultsOnly)
		class UNiagaraSystem* TracerVFX;

	float DistanceToTarget = 0.f;
	float Traveled = 0.f;
	bool bReachedEndpoint = false;
	float Lifetime = 0.f;
	FVector EndPosition;

	UFUNCTION()
	void OnTracerFinished(UNiagaraComponent* FinishedComponent);
	void PlayEndSound();

	UPROPERTY(EditDefaultsOnly, Category = "Sound")
		class UAudioComponent* HitSound;

	UPROPERTY(EditDefaultsOnly, Category = "Sound")
		USoundAttenuation* SoundAttenuationDefault;

	UPROPERTY(EditDefaultsOnly, Category = "Sound")
		class USoundConcurrency* SoundConcurrency;

	UPROPERTY(EditDefaultsOnly, Category = "Sound")
		class USoundCue* HitsCue;

	UPROPERTY(EditDefaultsOnly, Category = "Custom")
		float BeamSpeed = 500.f;

	UPROPERTY(EditDefaultsOnly, Category = "Custom", meta = (ClampMin = "0.01", Units = "s"))
		float MaxLifeTime = 1.5;
};
