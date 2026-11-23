#include "Items/Firearm/TracerPoolComponent.h"

#include "Components/SceneComponent.h"
#include "Engine/World.h"
#include "VFX/NiagaraBulletTracer.h"

void UTracerPoolComponent::InitializePool(USceneComponent* Source, FName Socket, double ShotInterval, int32 ProjectilesPerShot)
{
	MuzzleSource = Source;
	MuzzleSocket = Socket;
	if (!TracerClass
		|| !TracerPool.IsEmpty()
		|| GetNetMode() == NM_DedicatedServer
		|| ShotInterval <= 0.
		|| ProjectilesPerShot <= 0)
		return;

	const int32 Concurrent = FMath::CeilToInt32(TracerClass.GetDefaultObject()->GetMaxLifetime() / ShotInterval) * ProjectilesPerShot;
	const int32 PoolSize = Concurrent + FMath::DivideAndRoundUp(Concurrent, 5);
	TracerPool.Reserve(PoolSize);
	FActorSpawnParameters Params;
	Params.Owner = GetOwner();
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	for (int32 Index = 0; Index < PoolSize; ++Index)
		if (auto* Tracer = GetWorld()->SpawnActor<ANiagaraBulletTracer>(TracerClass, GetOwner()->GetActorLocation(), FRotator::ZeroRotator, Params))
			TracerPool.Add(Tracer);
}

void UTracerPoolComponent::Shot(const TArray<FVector>& Endpoints)
{
	if (Endpoints.IsEmpty() || !MuzzleSource.IsValid() || !MuzzleSource->DoesSocketExist(MuzzleSocket))
		return;

	const FVector Start = MuzzleSource->GetSocketLocation(MuzzleSocket);
	int32 Index = 0;
	for (ANiagaraBulletTracer* Tracer : TracerPool)
		if (IsValid(Tracer) && Tracer->IsAvailable())
		{
			Tracer->ActivateActor(Start, Endpoints[Index]);
			if (++Index == Endpoints.Num())
				break;
		}
}

void UTracerPoolComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (const UWorld* World = GetWorld(); World && !World->bIsTearingDown)
		for (ANiagaraBulletTracer* Tracer : TracerPool)
			if (IsValid(Tracer))
				Tracer->Destroy();
	TracerPool.Reset();
	Super::EndPlay(EndPlayReason);
}
