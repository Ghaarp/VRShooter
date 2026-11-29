#include "Items/Firearm/ShootComponent.h"

#include "Components/PrimitiveComponent.h"
#include "Engine/World.h"
#include "GameFramework/GameStateBase.h"
#include "InteractiveSystem/Component/InteractionPoint.h"
#include "Items/Firearm/Firearm.h"
#include "Net/UnrealNetwork.h"

UShootComponent::UShootComponent()
{
	SetIsReplicatedByDefault(true);
}

void UShootComponent::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(UShootComponent, bHasChamberedRound);
	DOREPLIFETIME(UShootComponent, VirtualShots);
	DOREPLIFETIME_CONDITION(UShootComponent, bBurstActive, COND_InitialOnly);
	DOREPLIFETIME_CONDITION(UShootComponent, ShotStartServerTime, COND_InitialOnly);
}

bool UShootComponent::TriggerInput(const FItemActionInput& Input)
{
	if (Input.bJustPressed)
		ServerSetTriggerHeld(Input.Point, Input.AttachmentId, true);
	return FireMode == EFireMode::Auto || Input.bJustPressed;
}

void UShootComponent::ReleaseTrigger(UInteractionPoint* Point, uint32 AttachmentId)
{
	ServerSetTriggerHeld(Point, AttachmentId, false);
}

bool UShootComponent::CanFire() const
{
	return bHasChamberedRound && !ProjectileDirections.IsEmpty() && PredictedSingleShot != VirtualShots;
}

bool UShootComponent::CanExecuteTrigger() const
{
	return FireMode == EFireMode::Auto || !GetOwner()->HasAuthority() || (TriggerGrip.IsValid() && !bPressConsumed);
}

void UShootComponent::ServerSetTriggerHeld_Implementation(UInteractionPoint* Point, uint32 AttachmentId, bool bHeld)
{
	if (bHeld)
	{
		if ((TriggerGrip != Point || TriggerAttachmentId != AttachmentId)
			&& GetOwner<AFirearm>()->GetActionComponent()->IsPrimaryActionGrip(Point, AttachmentId))
		{
			TriggerGrip = Point;
			TriggerAttachmentId = AttachmentId;
			bPressConsumed = false;
		}
	}
	else if (TriggerGrip == Point && TriggerAttachmentId == AttachmentId)
	{
		TriggerGrip.Reset();
		SetBurstActive(false);
	}
}

void UShootComponent::SetBurstActive(bool bActive)
{
	if (bBurstActive == bActive)
		return;
	bBurstActive = bActive;
	MulticastSetBurstActive(bActive);
}

void UShootComponent::MulticastSetBurstActive_Implementation(bool bActive)
{
	bBurstActive = bActive;
	if (!bActive)
		UnconfirmedVisualShots = 0;
}

void UShootComponent::NotifyBoltEnd(bool bAtRear)
{
	if (bAtRear)
		PredictedSingleShot.Reset();
	auto* Firearm = GetOwner<AFirearm>();
	if (!Firearm->HasAuthority())
		return;

	Firearm->LifecycleState = bAtRear ? EItemLifecycleState::Cycling : EItemLifecycleState::Idle;
	if (bAtRear && !bHasChamberedRound)
		bHasChamberedRound = Firearm->TryFeedRound();
	Firearm->ForceNetUpdate();
}

bool UShootComponent::TryGetMuzzleTransform(FTransform& OutTransform) const
{
	const USceneComponent* Source = GetOwner()->GetRootComponent();
	if (!Source || MuzzleSocketName.IsNone() || !Source->DoesSocketExist(MuzzleSocketName))
		return false;
	OutTransform = Source->GetSocketTransform(MuzzleSocketName);
	return true;
}

bool UShootComponent::TraceShot(const FTransform& Muzzle, const FVector& Direction, FHitResult& Hit) const
{
	const FVector Start = Muzzle.GetLocation();
	FCollisionQueryParams Params(SCENE_QUERY_STAT(FirearmShot), false, GetOwner());
	GetOwner<AFirearm>()->ConfigureShotTrace(Params);
	return GetWorld()->LineTraceSingleByChannel(Hit, Start, Start + Direction * ShotRange, ECC_Visibility, Params);
}

void UShootComponent::BuildShotArgs(FItemActionArgs& Args) const
{
	FTransform Muzzle;
	if (!TryGetMuzzleTransform(Muzzle))
		return;
	for (const FRotator& Rotation : ProjectileDirections)
	{
		FHitResult Hit;
		TraceShot(Muzzle, Muzzle.TransformVectorNoScale(Rotation.Vector()), Hit);
		const FVector Endpoint = Hit.bBlockingHit ? Hit.ImpactPoint : Hit.TraceEnd;
		if (Args.bHasEndpoint)
			Args.AdditionalEndpoints.Add(Endpoint);
		else
		{
			Args.bHasEndpoint = true;
			Args.Endpoint = Endpoint;
		}
	}
}

void UShootComponent::ApplyShotImpacts()
{
	FTransform Muzzle;
	if (ShotImpactImpulse <= 0.f || !TryGetMuzzleTransform(Muzzle))
		return;

	for (const FRotator& Rotation : ProjectileDirections)
	{
		const FVector Direction = Muzzle.TransformVectorNoScale(Rotation.Vector());
		FHitResult Hit;
		if (TraceShot(Muzzle, Direction, Hit) && !Hit.bStartPenetrating)
			ApplyHitImpulse(Hit, Direction);
	}
}

void UShootComponent::ApplyHitImpulse(const FHitResult& Hit, const FVector& Direction)
{
	UPrimitiveComponent* Target = Hit.GetComponent();
	if (!IsValid(Target) || !Target->IsSimulatingPhysics(Hit.BoneName))
		return;

	const FVector_NetQuantize10 Impulse = Direction * ShotImpactImpulse;
	const FVector_NetQuantize10 LocalPoint = Target->GetSocketTransform(Hit.BoneName).InverseTransformPosition(Hit.ImpactPoint);
	const AActor* TargetOwner = Target->GetOwner();
	if (IsValid(TargetOwner) && TargetOwner->GetIsReplicated() && Target->IsSupportedForNetworking())
		MulticastShotImpact(Target, Hit.BoneName, Impulse, LocalPoint);
	else
		MulticastShotImpact_Implementation(Target, Hit.BoneName, Impulse, LocalPoint);
}

void UShootComponent::MulticastShotImpact_Implementation(UPrimitiveComponent* Target, FName Bone,
	FVector_NetQuantize10 Impulse, FVector_NetQuantize10 LocalPoint)
{
	if (IsValid(Target) && Target->IsSimulatingPhysics(Bone))
		Target->AddImpulseAtLocation(Impulse, Target->GetSocketTransform(Bone).TransformPosition(LocalPoint), Bone);
}

void UShootComponent::ApplyRecoil(FName Body)
{
	auto* Receiver = Cast<UPrimitiveComponent>(GetOwner()->GetRootComponent());
	if (RecoilImpulse <= 0.f
		|| !IsValid(Receiver)
		|| RecoilSocketName.IsNone()
		|| !Receiver->DoesSocketExist(RecoilSocketName)
		|| !Receiver->IsSimulatingPhysics(Body))
		return;
	const FTransform Socket = Receiver->GetSocketTransform(RecoilSocketName);
	Receiver->AddImpulseAtLocation(Socket.GetUnitAxis(EAxis::X) * RecoilImpulse, Socket.GetLocation(), Body);
}

double UShootComponent::GetServerTime() const
{
	const AGameStateBase* GameState = GetWorld()->GetGameState();
	return GameState ? GameState->GetServerWorldTimeSeconds() : GetWorld()->GetTimeSeconds();
}

void UShootComponent::OnRep_ShotStart()
{
	if (FireMode == EFireMode::Single || ShotStartServerTime < 0.)
		return;
	const double Age = GetServerTime() - ShotStartServerTime;
	if (Age < GetShotInterval())
		GetOwner<AFirearm>()->StartAutomaticStroke(FMath::Max(0., Age));
}

void UShootComponent::ExecuteShot(const FItemActionArgs& Args)
{
	auto* Firearm = GetOwner<AFirearm>();
	if (Firearm->HasAuthority())
	{
		if (!Firearm->CanExecuteItemAction(false))
			return;
		bPressConsumed = true;
		bHasChamberedRound = false;
		++VirtualShots;
		Firearm->LifecycleState = EItemLifecycleState::Cycling;
		ShotStartServerTime = GetServerTime();
		SetBurstActive(FireMode == EFireMode::Auto && Firearm->GetActionComponent()->IsPrimaryActionGrip(TriggerGrip.Get(), TriggerAttachmentId));
		ApplyShotImpacts();
		Firearm->ForceNetUpdate();
	}
	else if (!Firearm->HasLocalNetOwner())
	{
		if (UnconfirmedVisualShots > 0)
			--UnconfirmedVisualShots;
		else if (FireMode == EFireMode::Auto)
			ObservedShots.Add(Args);
		else
			PlayShot(Args);
		return;
	}
	else if (FireMode == EFireMode::Single)
		PredictedSingleShot = VirtualShots;

	PlayShot(Args);
}

bool UShootComponent::ConfirmMechanismShot(FItemActionArgs& Args)
{
	if (!GetOwner()->HasAuthority())
		return false;
	BuildShotArgs(Args);
	if (!Args.bHasEndpoint)
		return false;
	++VirtualShots;
	ApplyShotImpacts();
	GetOwner()->ForceNetUpdate();
	return true;
}

void UShootComponent::PlayMechanismShot(const FItemActionArgs& Args)
{
	PlayShot(Args, false);
}

void UShootComponent::PlayShot(const FItemActionArgs& Args, bool bCycle)
{
	TArray<FVector> Endpoints;
	if (Args.bHasEndpoint)
	{
		Endpoints.Reserve(1 + Args.AdditionalEndpoints.Num());
		Endpoints.Add(Args.Endpoint);
		for (const FVector& Endpoint : Args.AdditionalEndpoints)
			Endpoints.Add(Endpoint);
	}
	auto* Firearm = GetOwner<AFirearm>();
	if (bCycle && FireMode != EFireMode::Single)
		Firearm->StartAutomaticStroke(0.f);
	Firearm->ScheduleShotSmoke();
	Firearm->Shot(Endpoints);
}

void UShootComponent::UpdateFire()
{
	auto* Firearm = GetOwner<AFirearm>();
	if (Firearm->HasAuthority())
	{
		if (TriggerGrip.IsValid() && !Firearm->GetActionComponent()->IsPrimaryActionGrip(TriggerGrip.Get(), TriggerAttachmentId))
			TriggerGrip.Reset();
		if (bBurstActive && (!TriggerGrip.IsValid() || (!Firearm->IsAutomaticStrokeActive() && !Firearm->CanFire())))
			SetBurstActive(false);
	}
	else if (!Firearm->HasLocalNetOwner() && FireMode == EFireMode::Auto)
		TickObservedFire();
}

void UShootComponent::TickObservedFire()
{
	const double Now = GetWorld()->GetTimeSeconds();
	if (Now < NextObservedShotTime)
		return;

	FItemActionArgs Args;
	if (!ObservedShots.IsEmpty())
	{
		Args = MoveTemp(ObservedShots[0]);
		ObservedShots.RemoveAt(0, EAllowShrinking::No);
	}
	else
	{
		if (!bBurstActive || NextObservedShotTime < 0.)
			return;
		BuildShotArgs(Args);
		++UnconfirmedVisualShots;
	}

	PlayShot(Args);
	NextObservedShotTime = Now + GetShotInterval();
}
