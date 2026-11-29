#include "Items/Revolver/ColtSpentCasing.h"

#include "Components/StaticMeshComponent.h"

AColtSpentCasing::AColtSpentCasing()
{
	bReplicates = true;
	SetReplicateMovement(true);
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = false;

	Mesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("CasingMesh"));
	SetRootComponent(Mesh);
	Mesh->SetCollisionProfileName(TEXT("PhysicsActor"));
	Mesh->SetGenerateOverlapEvents(false);
	Mesh->SetSimulatePhysics(true);
}

bool AColtSpentCasing::HasCasingMesh() const
{
	return Mesh->GetStaticMesh() != nullptr;
}

void AColtSpentCasing::Launch(UPrimitiveComponent& Carrier, const FVector& Velocity, const FVector& AngularVelocity)
{
	UPrimitiveComponent* Carriers[] = {&Carrier};
	UPrimitiveComponent* Bodies[] = {Mesh};
	CollisionIgnores.Update(*this, {}, Carriers, Bodies);
	CollisionIgnores.Update(*this, {}, {}, {});
	SetActorTickEnabled(true);
	Mesh->SetPhysicsLinearVelocity(Velocity);
	Mesh->SetPhysicsAngularVelocityInRadians(AngularVelocity);
}

void AColtSpentCasing::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	CollisionIgnores.RestoreSeparated(*this);
	if (CollisionIgnores.IsEmpty())
		SetActorTickEnabled(false);
}

void AColtSpentCasing::EndPlay(const EEndPlayReason::Type Reason)
{
	CollisionIgnores.Clear(*this);
	Super::EndPlay(Reason);
}
