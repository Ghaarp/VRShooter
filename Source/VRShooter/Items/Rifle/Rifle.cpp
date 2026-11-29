#include "Items/Rifle/Rifle.h"
#include "Items/Rifle/MagazineWell.h"
#include "Items/Rifle/RifleMagazine.h"
#include "Components/SkeletalMeshComponent.h"
#include "InteractiveSystem/Component/InteractionPoint.h"
#include "PhysicsEngine/BodyInstance.h"
#include "PhysicsEngine/ConstraintInstance.h"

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

void ARifle::ReloadAction_Implementation()
{
	if (IsValid(ResolvedMagazineWell))
		ResolvedMagazineWell->Eject();
}

UItemSlot* ARifle::GetReadyRechargeMount() const
{
	UMagazineWell* Well = ResolvedMagazineWell;
	return IsValid(Well) && Well->IsInteractionEnabled() && Well->IsAvailableForInteraction() ? Well : nullptr;
}

bool ARifle::IsBoltReady() const
{
	return bHasBoltSample
		&& BoltTravel <= HomeThreshold
		&& StrokeElapsed < 0.f
		&& IsValid(ReceiverMesh)
		&& ReceiverMesh->IsSimulatingPhysics(BoltBone);
}

bool ARifle::TryFeedRound()
{
	ARifleMagazine* Magazine = ResolvedMagazineWell ? ResolvedMagazineWell->GetSeatedMagazine() : nullptr;
	return Magazine && Magazine->TryTakeRound();
}

void ARifle::ConfigureShotTrace(FCollisionQueryParams& Params) const
{
	Super::ConfigureShotTrace(Params);
	if (ResolvedMagazineWell)
		Params.AddIgnoredActor(ResolvedMagazineWell->GetSeatedMagazine());
}

FName ARifle::GetRecoilBody() const
{
	const FConstraintInstance* Slide = ReceiverMesh ? ReceiverMesh->FindConstraintInstance(BoltSlide) : nullptr;
	return Slide ? Slide->ConstraintBone2 : NAME_None;
}

float ARifle::AdvanceAutomaticStroke(float DeltaSeconds)
{
	if (StrokeElapsed < 0.f)
		return -1.f;
	const float Duration = GetShootComponent()->GetShotInterval();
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
		NotifyBoltEnd(bLastEndWasRear);
		OnBoltEndReached(bLastEndWasRear);
	}
}
