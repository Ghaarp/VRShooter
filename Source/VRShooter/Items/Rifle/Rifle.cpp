#include "Items/Rifle/Rifle.h"
#include "Items/Rifle/MagazineWell.h"
#include "Items/Rifle/RifleMagazine.h"
#include "Engine/World.h"
#include "GameFramework/GameStateBase.h"
#include "InteractiveSystem/Component/ItemActionComponent.h"
#include "Net/UnrealNetwork.h"

#include "Components/SkeletalMeshComponent.h"
#include "InteractiveSystem/Component/InteractionPoint.h"
#include "PhysicsEngine/BodyInstance.h"
#include "PhysicsEngine/ConstraintInstance.h"
#include "VFX/NiagaraBulletTracer.h"

namespace
{
const FName BoltBone(TEXT("bolt"));
const FName BoltSlide(TEXT("BoltSlide"));
constexpr float HomeThreshold = 0.1f;
constexpr float RearThreshold = 0.9f;
}

void ARifle::PostInitializeComponents()
{
	Super::PostInitializeComponents();
	ReceiverMesh = Cast<USkeletalMeshComponent>(GetRootComponent());
	ResolvedMagazineWell = FindComponentByClass<UMagazineWell>();
	for (UInteractionPoint* Point : TInlineComponentArray<UInteractionPoint*>(this))
		if (Point->GetInteractablePointType() == InteractablePointType::Hand && Point->GripBodyBone == BoltBone)
		{
			BoltGrip = Point;
			break;
		}
}

void ARifle::BeginPlay()
{
	Super::BeginPlay();
	if (IsNetMode(NM_DedicatedServer) || !TracerClass)
		return;

	const float TracerLifetime = TracerClass.GetDefaultObject()->GetMaxLifetime();
	const int32 ConcurrentTracers = FMath::CeilToInt32(TracerLifetime / GetShotInterval());
	// Round the 20% headroom up so a small pool still has a spare.
	const int32 PoolSize = ConcurrentTracers + FMath::DivideAndRoundUp(ConcurrentTracers, 5);
	TracerPool.Reserve(PoolSize);
	FActorSpawnParameters Params;
	Params.Owner = this;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	for (int32 Index = 0; Index < PoolSize; ++Index)
		if (auto* Tracer = GetWorld()->SpawnActor<ANiagaraBulletTracer>(TracerClass, GetActorLocation(), FRotator::ZeroRotator, Params))
			TracerPool.Add(Tracer);
}

void ARifle::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (!GetWorld()->bIsTearingDown)
		for (ANiagaraBulletTracer* Tracer : TracerPool)
			if (IsValid(Tracer))
				Tracer->Destroy();
	TracerPool.Reset();
	Super::EndPlay(EndPlayReason);
}

bool ARifle::TryGetMuzzleTransform(FTransform& OutTransform) const
{
	if (!IsValid(ReceiverMesh) || MuzzleSocketName.IsNone() || !ReceiverMesh->DoesSocketExist(MuzzleSocketName))
		return false;
	OutTransform = ReceiverMesh->GetSocketTransform(MuzzleSocketName);
	return true;
}

void ARifle::BuildActionArgs(FItemActionArgs& Args) const
{
	FTransform Muzzle;
	if (!TryGetMuzzleTransform(Muzzle))
		return;
	FHitResult Hit;
	TraceShot(Muzzle, Hit);
	Args.Endpoint = Hit.bBlockingHit ? Hit.ImpactPoint : Hit.TraceEnd;
	Args.bHasEndpoint = true;
}

bool ARifle::TraceShot(const FTransform& Muzzle, FHitResult& Hit) const
{
	const FVector Start = Muzzle.GetLocation();
	const FVector End = Start + Muzzle.GetUnitAxis(EAxis::X) * ShotRange;
	FCollisionQueryParams Params(SCENE_QUERY_STAT(RifleShot), false, this);
	Params.AddIgnoredActor(GetOwner());
	if (IsValid(ResolvedMagazineWell))
		Params.AddIgnoredActor(ResolvedMagazineWell->GetSeatedMagazine());
	return GetWorld()->LineTraceSingleByChannel(Hit, Start, End, ECC_Visibility, Params);
}

void ARifle::ApplyShotImpact()
{
	FTransform Muzzle;
	FHitResult Hit;
	if (ShotImpactImpulse <= 0.f || !TryGetMuzzleTransform(Muzzle) || !TraceShot(Muzzle, Hit) || Hit.bStartPenetrating)
		return;
	UPrimitiveComponent* Target = Hit.GetComponent();
	if (!IsValid(Target) || !Target->IsSimulatingPhysics(Hit.BoneName))
		return;

	const FVector_NetQuantize10 Impulse = Muzzle.GetUnitAxis(EAxis::X) * ShotImpactImpulse;
	const FVector_NetQuantize10 LocalPoint = Target->GetSocketTransform(Hit.BoneName).InverseTransformPosition(Hit.ImpactPoint);
	const AActor* TargetOwner = Target->GetOwner();
	if (IsValid(TargetOwner) && TargetOwner->GetIsReplicated() && Target->IsSupportedForNetworking())
		MulticastShotImpact(Target, Hit.BoneName, Impulse, LocalPoint);
	else
		MulticastShotImpact_Implementation(Target, Hit.BoneName, Impulse, LocalPoint);
}

void ARifle::MulticastShotImpact_Implementation(UPrimitiveComponent* Target, FName Bone,
	FVector_NetQuantize10 Impulse, FVector_NetQuantize10 LocalPoint)
{
	if (IsValid(Target) && Target->IsSimulatingPhysics(Bone))
		Target->AddImpulseAtLocation(Impulse, Target->GetSocketTransform(Bone).TransformPosition(LocalPoint), Bone);
}

void ARifle::PlayShotTracer(const FVector& Endpoint)
{
	FTransform Muzzle;
	if (TracerPool.IsEmpty() || !TryGetMuzzleTransform(Muzzle))
		return;
	for (ANiagaraBulletTracer* Tracer : TracerPool)
		if (IsValid(Tracer) && Tracer->IsAvailable())
		{
			Tracer->ActivateActor(Muzzle.GetLocation(), Endpoint);
			return;
		}
}

void ARifle::ReloadAction_Implementation()
{
	if (IsValid(ResolvedMagazineWell))
		ResolvedMagazineWell->Eject();
}

void ARifle::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(ARifle, bHasChamberedRound);
	DOREPLIFETIME(ARifle, VirtualShots);
	DOREPLIFETIME_CONDITION(ARifle, bBurstActive, COND_InitialOnly);
	// Active peers start the visual stroke through ItemAction. A newly relevant peer needs its phase.
	DOREPLIFETIME_CONDITION(ARifle, ShotStartServerTime, COND_InitialOnly);
}

bool ARifle::CanFire() const
{
	return LifecycleState == EItemLifecycleState::Idle
		&& bHasChamberedRound
		&& bHasBoltSample
		&& BoltTravel <= HomeThreshold
		&& StrokeElapsed < 0.f
		&& IsValid(ReceiverMesh)
		&& ReceiverMesh->IsSimulatingPhysics(BoltBone);
}

bool ARifle::CanExecuteItemAction(bool bSecondary) const
{
	return bSecondary || CanFire();
}

void ARifle::ActionInput_Implementation(const FItemActionInput& Input)
{
	if (Input.bSecondary)
	{
		Super::ActionInput_Implementation(Input);
		return;
	}
	if (Input.bJustPressed)
		ServerSetTriggerHeld(Input.Point, Input.AttachmentId, true);
	if (CanFire())
		GetActionComponent()->ExecuteAction(Input);
}

void ARifle::OnActionInputReleased(UInteractionPoint* Point, uint32 AttachmentId)
{
	if (GetActionComponent()->IsPrimaryActionGrip(Point, AttachmentId))
		ServerSetTriggerHeld(Point, AttachmentId, false);
}

void ARifle::ServerSetTriggerHeld_Implementation(UInteractionPoint* Point, uint32 AttachmentId, bool bHeld)
{
	if (bHeld)
	{
		if (GetActionComponent()->IsPrimaryActionGrip(Point, AttachmentId))
		{
			TriggerGrip = Point;
			TriggerAttachmentId = AttachmentId;
		}
	}
	else if (TriggerGrip == Point && TriggerAttachmentId == AttachmentId)
	{
		TriggerGrip.Reset();
		SetBurstActive(false);
	}
}

void ARifle::SetBurstActive(bool bActive)
{
	if (bBurstActive == bActive)
		return;
	bBurstActive = bActive;
	MulticastSetBurstActive(bActive);
}

void ARifle::MulticastSetBurstActive_Implementation(bool bActive)
{
	bBurstActive = bActive;
	if (!bActive)
		UnconfirmedVisualShots = 0;
}

double ARifle::GetServerTime() const
{
	const AGameStateBase* GameState = GetWorld()->GetGameState();
	return GameState ? GameState->GetServerWorldTimeSeconds() : GetWorld()->GetTimeSeconds();
}

void ARifle::Action_Implementation(const FItemActionArgs& Args)
{
	if (HasAuthority())
	{
		if (!CanFire())
			return;
		bHasChamberedRound = false;
		++VirtualShots;
		LifecycleState = EItemLifecycleState::Cycling;
		ShotStartServerTime = GetServerTime();
		SetBurstActive(GetActionComponent()->IsPrimaryActionGrip(TriggerGrip.Get(), TriggerAttachmentId));
		ApplyShotImpact();
		ForceNetUpdate();
	}
	else if (!HasLocalNetOwner())
	{
		// Confirm an already displayed prediction before queuing another visual shot.
		if (UnconfirmedVisualShots > 0)
			--UnconfirmedVisualShots;
		else
			ObservedShots.Add(Args);
		return;
	}
	StartVisualShot(Args);
}

void ARifle::StartVisualShot(const FItemActionArgs& Args)
{
	StrokeElapsed = 0.f;
	if (Args.bHasEndpoint)
		PlayShotTracer(Args.Endpoint);
	ApplyRecoil();
}

void ARifle::ApplyRecoil()
{
	if (RecoilImpulse <= 0.f
		|| !IsValid(ReceiverMesh)
		|| RecoilSocketName.IsNone()
		|| !ReceiverMesh->DoesSocketExist(RecoilSocketName))
		return;

	const FConstraintInstance* Slide = ReceiverMesh->FindConstraintInstance(BoltSlide);
	const FName ReceiverBone = Slide ? Slide->ConstraintBone2 : NAME_None;
	if (!ReceiverMesh->IsSimulatingPhysics(ReceiverBone))
		return;

	const FTransform Socket = ReceiverMesh->GetSocketTransform(RecoilSocketName);
	ReceiverMesh->AddImpulseAtLocation(Socket.GetUnitAxis(EAxis::X) * RecoilImpulse, Socket.GetLocation(), ReceiverBone);
}

void ARifle::TickObservedFire()
{
	const double Now = GetWorld()->GetTimeSeconds();
	if (Now < NextObservedShotTime)
		return;

	FItemActionArgs Args;
	if (!ObservedShots.IsEmpty())
	{
		Args = ObservedShots[0];
		ObservedShots.RemoveAt(0, EAllowShrinking::No);
	}
	else
	{
		if (!bBurstActive || NextObservedShotTime < 0.)
			return;
		BuildActionArgs(Args);
		++UnconfirmedVisualShots;
	}

	StartVisualShot(Args);
	NextObservedShotTime = Now + GetShotInterval();
}

void ARifle::OnRep_ShotStart()
{
	const double Age = GetServerTime() - ShotStartServerTime;
	StrokeElapsed = ShotStartServerTime >= 0. && Age < GetShotInterval() ? FMath::Max(0., Age) : -1.f;
}

float ARifle::AdvanceAutomaticStroke(float DeltaSeconds)
{
	if (StrokeElapsed < 0.f)
		return -1.f;
	const float Duration = GetShotInterval();
	const float Midpoint = Duration * 0.5f;
	const float Previous = StrokeElapsed;
	StrokeElapsed += DeltaSeconds;
	// Preserve the turning point even when a frame spans both halves.
	if (Previous < Midpoint && StrokeElapsed >= Midpoint)
	{
		SampleBoltTravel(1.f);
		if (IsValid(BoltGrip) && BoltGrip->GetAttachmentState().MasterPoint)
		{
			StrokeElapsed = -1.f;
			return 1.f;
		}
	}
	const float Alpha = FMath::Clamp(StrokeElapsed / Duration, 0.f, 1.f);
	if (Alpha >= 1.f)
		StrokeElapsed = -1.f;
	return 1.f - FMath::Abs(2.f * Alpha - 1.f);
}

void ARifle::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	TickBolt(DeltaSeconds);
	if (HasAuthority())
	{
		if (TriggerGrip.IsValid() && !GetActionComponent()->IsPrimaryActionGrip(TriggerGrip.Get(), TriggerAttachmentId))
			TriggerGrip.Reset();
		if (bBurstActive && (!TriggerGrip.IsValid() || (StrokeElapsed < 0.f && !CanFire())))
			SetBurstActive(false);
	}
	else if (!HasLocalNetOwner())
		TickObservedFire();
}

void ARifle::TickBolt(float DeltaSeconds)
{
	if (!IsValid(ReceiverMesh))
		return;
	const float AnimatedTravel = AdvanceAutomaticStroke(DeltaSeconds);
	const FConstraintInstance* Slide = ReceiverMesh->FindConstraintInstance(BoltSlide);
	if (!Slide || !Slide->IsValidConstraintInstance() || !ReceiverMesh->IsSimulatingPhysics(BoltBone))
	{
		if (AnimatedTravel >= 0.f)
			SampleBoltTravel(AnimatedTravel);
		return;
	}

	FBodyInstance* Bolt = ReceiverMesh->GetBodyInstance(Slide->ConstraintBone1);
	const FBodyInstance* Receiver = ReceiverMesh->GetBodyInstance(Slide->ConstraintBone2);
	const float Scale = Slide->GetLastKnownScale();
	const float HalfTravel = Slide->GetLinearLimit() * (Slide->bScaleLinearLimits ? Scale : 1.f);
	if (!Bolt || !Receiver || HalfTravel <= UE_SMALL_NUMBER)
		return;
	const FTransform ReceiverPose = Receiver->GetUnrealWorldTransform();
	const FVector Axis = ReceiverPose.TransformVectorNoScale(Slide->PriAxis2);
	const FVector Center = ReceiverPose.TransformPositionNoScale(Slide->Pos2 * Scale);
	const FVector Slider = Bolt->GetUnrealWorldTransform().TransformPositionNoScale(Slide->Pos1 * Scale);
	const double Offset = FVector::DotProduct(Slider - Center, Axis);
	if (AnimatedTravel >= 0.f)
	{
		// Animate only the slider along its existing joint. The receiver and its hand stay dynamic.
		FTransform Pose = Bolt->GetUnrealWorldTransform();
		Pose.AddToTranslation(Axis * ((1. - 2. * AnimatedTravel) * HalfTravel - Offset));
		Bolt->SetBodyTransform(Pose, ETeleportType::TeleportPhysics);
		Bolt->SetLinearVelocity(Receiver->GetUnrealWorldVelocityAtPoint(Pose.GetLocation()), false);
		SampleBoltTravel(AnimatedTravel);
	}
	else
		SampleBoltTravel(FMath::Clamp(0.5 - Offset / (2. * HalfTravel), 0., 1.));
}

void ARifle::SampleBoltTravel(float Travel)
{
	BoltTravel = Travel;
	if (!bHasBoltSample)
	{
		bHasBoltSample = true;
		bLastEndWasRear = BoltTravel >= RearThreshold;
	}
	else if ((!bLastEndWasRear && BoltTravel >= RearThreshold) || (bLastEndWasRear && BoltTravel <= HomeThreshold))
	{
		bLastEndWasRear = !bLastEndWasRear;
		if (HasAuthority())
		{
			LifecycleState = bLastEndWasRear ? EItemLifecycleState::Cycling : EItemLifecycleState::Idle;
			if (bLastEndWasRear && !bHasChamberedRound && IsValid(ResolvedMagazineWell))
				if (ARifleMagazine* Magazine = ResolvedMagazineWell->GetSeatedMagazine())
					bHasChamberedRound = Magazine->TryTakeRound();
			ForceNetUpdate();
		}
		OnBoltEndReached(bLastEndWasRear);
	}
}
