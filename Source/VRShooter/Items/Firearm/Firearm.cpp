#include "Items/Firearm/Firearm.h"

#include "EngineUtils.h"
#include "InteractiveSystem/Component/InteractionPoint.h"
#include "InteractiveSystem/Player/Component/HandSlot.h"
#include "Items/Firearm/FirearmMount.h"
#include "Items/Firearm/Recharger.h"
#include "Items/Firearm/TracerPoolComponent.h"
#include "NiagaraComponent.h"
#include "NiagaraFunctionLibrary.h"
#include "PhysicsEngine/ConstraintInstance.h"

UFirearmMount::UFirearmMount()
{
	SetPointType(InteractablePointType::Mount);
}

void AFirearm::TrySeatHeldRecharge(AInteractableActor& Carrier, UInteractionPoint& Grip, UInteractionPoint& Anchor,
	const UItemSlot* ExcludedMount)
{
	if (!Carrier.HasAuthority() || Carrier.GetMountParent())
		return;
	const auto& State = Grip.GetAttachmentState();
	auto* Hand = Cast<UHandSlot>(State.MasterPoint);
	if (!IsValid(Hand) || !State.IsWeld || State.BindingActor != &Carrier || !Hand->IsWeldedTo(&Grip))
		return;
	auto* Recharger = Cast<IRecharger>(&Carrier);
	if (!Recharger)
		return;

	UFirearmMount* Closest = nullptr;
	double BestDistance = TNumericLimits<double>::Max();
	for (TActorIterator<AFirearm> Firearm(Carrier.GetWorld()); Firearm; ++Firearm)
	{
		UFirearmMount* AimedMount = nullptr;
		double AimDistance = TNumericLimits<double>::Max();
		for (UFirearmMount* Mount : TInlineComponentArray<UFirearmMount*>(*Firearm))
		{
			if (!IsValid(Mount) || Recharger->GetRechargeAttachmentPoint(*Mount) != &Anchor)
				continue;
			const TOptional<double> Distance = Mount->GetCaptureDistanceSquared(Anchor);
			if (Distance && (*Distance < AimDistance || (*Distance == AimDistance && AimedMount
				&& Mount->GetFName().LexicalLess(AimedMount->GetFName()))))
			{
				AimedMount = Mount;
				AimDistance = *Distance;
			}
		}
		// Resolve aim before checking occupancy so an occupied chamber cannot redirect the cartridge.
		if (AimedMount && AimedMount != ExcludedMount && AimedMount->IsInteractionEnabled() && AimedMount->IsAvailableForInteraction()
			&& (AimDistance < BestDistance || (AimDistance == BestDistance && Closest
				&& Firearm->GetFName().LexicalLess(Closest->GetOwner()->GetFName()))))
		{
			Closest = AimedMount;
			BestDistance = AimDistance;
		}
	}
	if (!Closest)
		return;

	Hand->ForceRelease();
	if (Recharger->RequestRechargeAttachment(*Closest, true) && Closest->IsWeldedTo(&Anchor))
		return;
	if (Closest->GetRequestedInteractionPoint() == &Anchor)
		Closest->ForceRelease();
	if (Hand->IsAvailableForInteraction() && Grip.IsInteractionEnabled() && Carrier.IsFreeForInteraction())
		Hand->SetRequestedInteractionPoint(TScriptInterface<IInteractableSlavePoint>(&Grip), true);
}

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

void AFirearm::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	ClearShotSmoke();
	Super::EndPlay(EndPlayReason);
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

void AFirearm::ScheduleShotSmoke()
{
	if (!SmokeSystem || IsNetMode(NM_DedicatedServer))
		return;

	ClearShotSmoke();
	if (SmokeDelay > 0.f)
		GetWorldTimerManager().SetTimer(SmokeTimer, this, &AFirearm::SpawnShotSmoke, SmokeDelay);
	else
		SpawnShotSmoke();
}

void AFirearm::SpawnShotSmoke()
{
	USceneComponent* Root = GetRootComponent();
	if (!SmokeSystem || !Root || SmokeSocketName.IsNone() || !Root->DoesSocketExist(SmokeSocketName))
		return;

	ActiveSmoke = UNiagaraFunctionLibrary::SpawnSystemAttached(SmokeSystem, Root, SmokeSocketName,
		FVector::ZeroVector, FRotator::ZeroRotator, EAttachLocation::SnapToTarget, true);
}

void AFirearm::ClearShotSmoke()
{
	GetWorldTimerManager().ClearTimer(SmokeTimer);
	if (UNiagaraComponent* Smoke = ActiveSmoke.Get())
		Smoke->DestroyComponent();
	ActiveSmoke.Reset();
}

void AFirearm::NotifyBoltEnd(bool bAtRear)
{
	if (Shooting)
		Shooting->NotifyBoltEnd(bAtRear);
}

void AFirearm::Lock(FConstraintInstance& Constraint)
{
	FConstraintProfileProperties Profile = Constraint.ProfileInstance;
	Profile.LinearLimit.XMotion = LCM_Locked;
	Profile.LinearLimit.YMotion = LCM_Locked;
	Profile.LinearLimit.ZMotion = LCM_Locked;
	Profile.ConeLimit.Swing1Motion = ACM_Locked;
	Profile.ConeLimit.Swing2Motion = ACM_Locked;
	Profile.TwistLimit.TwistMotion = ACM_Locked;
	Profile.LinearDrive.SetLinearPositionDrive(false, false, false);
	Profile.LinearDrive.SetLinearVelocityDrive(false, false, false);
	Profile.AngularDrive.SlerpDrive.bEnablePositionDrive = false;
	Profile.AngularDrive.SlerpDrive.bEnableVelocityDrive = false;
	Profile.AngularDrive.SwingDrive.bEnablePositionDrive = false;
	Profile.AngularDrive.SwingDrive.bEnableVelocityDrive = false;
	Profile.AngularDrive.TwistDrive.bEnablePositionDrive = false;
	Profile.AngularDrive.TwistDrive.bEnableVelocityDrive = false;
	Constraint.CopyProfilePropertiesFrom(Profile);
}

void AFirearm::Unlock(FConstraintInstance& Constraint, const FConstraintProfileProperties& UnlockedProfile)
{
	Constraint.CopyProfilePropertiesFrom(UnlockedProfile);
}

void AFirearm::ConfigureShotTrace(FCollisionQueryParams& Params) const
{
	Params.AddIgnoredActor(GetOwner());
}
