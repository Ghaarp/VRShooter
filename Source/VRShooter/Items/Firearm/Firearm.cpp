#include "Items/Firearm/Firearm.h"

#include "Items/Firearm/TracerPoolComponent.h"

void AFirearm::PostInitializeComponents()
{
	Super::PostInitializeComponents();
	Shooting = FindComponentByClass<UShootComponent>();
	Tracers = FindComponentByClass<UTracerPoolComponent>();
}

void AFirearm::BeginPlay()
{
	Super::BeginPlay();
	if (Shooting && Tracers)
		Tracers->InitializePool(GetRootComponent(), Shooting->GetMuzzleSocketName(),
			Shooting->GetShotInterval(), Shooting->GetProjectileCount());
}

void AFirearm::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	TickBolt(DeltaSeconds);
	if (Shooting)
		Shooting->UpdateFire();
}

bool AFirearm::CanFire() const
{
	return Shooting
		&& Shooting->CanFire()
		&& LifecycleState == EItemLifecycleState::Idle
		&& IsBoltReady();
}

bool AFirearm::HasChamberedRound() const
{
	return Shooting && Shooting->HasChamberedRound();
}

int32 AFirearm::GetVirtualShots() const
{
	return Shooting ? Shooting->GetVirtualShots() : 0;
}

bool AFirearm::CanExecuteItemAction(bool bSecondary) const
{
	return bSecondary || (CanFire() && Shooting->CanExecuteTrigger());
}

void AFirearm::ActionInput_Implementation(const FItemActionInput& Input)
{
	if (Input.bSecondary)
		Super::ActionInput_Implementation(Input);
	else if (Shooting && Shooting->TriggerInput(Input))
		GetActionComponent()->ExecuteAction(Input);
}

void AFirearm::OnActionInputReleased(UInteractionPoint* Point, uint32 AttachmentId)
{
	if (Shooting && GetActionComponent()->IsPrimaryActionGrip(Point, AttachmentId))
		Shooting->ReleaseTrigger(Point, AttachmentId);
}

void AFirearm::BuildActionArgs(FItemActionArgs& Args) const
{
	if (Shooting)
		Shooting->BuildShotArgs(Args);
}

bool AFirearm::ShouldPredictItemAction(bool bSecondary) const
{
	return bSecondary || !Shooting || Shooting->GetFireMode() != EFireMode::SemiAuto;
}

int32 AFirearm::GetMaxItemActionEndpoints(bool bSecondary) const
{
	return !bSecondary && Shooting ? Shooting->GetProjectileCount() : 0;
}

void AFirearm::Action_Implementation(const FItemActionArgs& Args)
{
	if (Shooting)
		Shooting->ExecuteShot(Args);
}

void AFirearm::Shot_Implementation(const TArray<FVector>& Endpoints)
{
	if (Tracers)
		Tracers->Shot(Endpoints);
	if (Shooting)
		Shooting->ApplyRecoil(GetRecoilBody());
}

void AFirearm::NotifyBoltEnd(bool bAtRear)
{
	if (Shooting)
		Shooting->NotifyBoltEnd(bAtRear);
}

void AFirearm::ConfigureShotTrace(FCollisionQueryParams& Params) const
{
	Params.AddIgnoredActor(GetOwner());
}
