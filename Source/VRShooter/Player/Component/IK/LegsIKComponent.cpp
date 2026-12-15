#include "Player/Component/IK/LegsIKComponent.h"

#include "Animation/UE5Skeleton/ControlRig/BodyRigSupport.h"
#include "Components/BoxComponent.h"
#include "DrawDebugHelpers.h"
#include "Engine/World.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Player/Component/IK/HandsIKHelper.h"
#include "Player/Component/IK/Interface/BodyIKCompatible.h"
#include "Player/Component/IK/Interface/HandsIKCompatible.h"
#include "Player/Component/Locomotion/Interface/LocomotionCompatible.h"
#include "Player/Component/Locomotion/LocomotionComponent.h"

#if WITH_DEV_AUTOMATION_TESTS
DEFINE_LOG_CATEGORY_STATIC(LogLegsIK, Warning, All);
#endif

namespace
{
	double FloorHeight(const FHitResult& Floor, const FVector& Position)
	{
		return Position.Z - FVector::DotProduct(Floor.ImpactNormal, Position - Floor.ImpactPoint) / Floor.ImpactNormal.Z;
	}

	double BoxRadius(const FLegSweep& Foot, const FVector& Axis)
	{
		const FVector Projected = Foot.Rotation.UnrotateVector(Axis).GetAbs();
		return Projected | Foot.Extent;
	}

	bool SharesRamp(const FHitResult& Floor, const FLegSweep& Foot, double Tolerance)
	{
		if (!Foot.Bottom.IsSet())
			return true;
		// Chaos can return a contact point anywhere on a face. Compare the swept box to the plane itself.
		const FVector Normal = Floor.ImpactNormal;
		if ((Normal | Foot.Hit.ImpactNormal) < 1. - UE_KINDA_SMALL_NUMBER)
			return false;
		// Parallel outward normals on one convex box identify one face even when a sweep stops short.
		if (Floor.GetComponent() == Foot.Hit.GetComponent() && Cast<UBoxComponent>(Floor.GetComponent()))
			return true;
		const double Distance = Normal | (Foot.Hit.Location - Floor.ImpactPoint);
		return FMath::Abs(Distance - BoxRadius(Foot, Normal)) <= Tolerance
			|| FMath::Abs(Normal | (Foot.Hit.ImpactPoint - Floor.ImpactPoint)) <= Tolerance;
	}

	struct FLegSample
	{
		const FSocketParams& Pose;
		FVector Ankle;
		double Lift;
		bool bContact;

		FLegSample(const FSocketParams& In, double BaseZ, double Tolerance)
			: Pose(In), Ankle(In.FootWorldTransform.GetLocation()),
			  Lift(Ankle.Z + In.Geometry->AnkleToSole.Z - BaseZ), bContact(Lift <= Tolerance)
		{}
	};
}

bool ULegsIKComponent::ExceedsHeightLimit(double LeftZ, double RightZ, double ShorterLeg, double Percent)
{
	return FMath::Abs(LeftZ - RightZ) > ShorterLeg * Percent / 100.;
}

void ULegsIKComponent::Sweep(const FSocketParams& Foot, int32 Side, double BaseZ, double Scale,
	const UCharacterMovementComponent& Movement, FLegSweep& Sample) const
{
	const double Length = Foot.Geometry->NominalTraceLength * Scale;
	const double Top = BaseZ + Length * LegSweepUpPercent / 100.;
	const double Bottom = BaseZ - Length * LegSweepDownPercent / 100.;
	if (!FMath::IsFinite(Top) || !FMath::IsFinite(Bottom) || Top <= Bottom || BoxExtent.GetMin() <= 0.)
		return;

	FRotator Rotation = Foot.FootWorldTransform.Rotator();
	if (!bUseFootPitchAngle)
		Rotation.Pitch = 0.;
	if (!bUseFootRollAngle)
		Rotation.Roll = 0.;
	if (!bUseFootYawAngle)
		Rotation.Yaw = 0.;
	Sample.Rotation = Rotation.Quaternion();
	Sample.Extent = BoxExtent * Scale;
	const FVector SideAxis = Sample.Rotation.GetAxisY();
	const double HalfZ = BoxRadius(Sample, FVector::UpVector);
	const FVector Center = Foot.FootWorldTransform.GetLocation() + SideAxis * (TraceOffset * Scale * (Side ? 1. : -1.));
	Sample.Start = FVector(Center.X, Center.Y, Top + HalfZ);
	Sample.End = FVector(Center.X, Center.Y, Bottom + HalfZ);
	const FCollisionQueryParams Query(SCENE_QUERY_STAT(LegsIK), false, GetOwner());
	GetWorld()->SweepSingleByChannel(Sample.Hit, Sample.Start, Sample.End, Sample.Rotation, ECC_Visibility,
		FCollisionShape::MakeBox(Sample.Extent), Query);
	const double Z = Sample.Hit.Location.Z - HalfZ;
	if (Sample.Hit.IsValidBlockingHit() && Movement.IsWalkable(Sample.Hit)
		&& Z >= Bottom - UE_KINDA_SMALL_NUMBER
		&& Z <= Top + UE_KINDA_SMALL_NUMBER)
		Sample.Bottom = Z;

#if ENABLE_DRAW_DEBUG
	if (bDrawDebug)
	{
		const FColor Color = Sample.Bottom.IsSet() ? FColor::Yellow : FColor::Red;
		DrawDebugLine(GetWorld(), Sample.Start, Sample.End, Color);
		DrawDebugBox(GetWorld(), Sample.Hit.bBlockingHit ? Sample.Hit.Location : Sample.End, Sample.Extent, Sample.Rotation, Color);
	}
#endif
}

FLegsIKData ULegsIKComponent::CalculateLegsIK(FIKParams& Params)
{
	check(IsInGameThread());
	FLegsIKData Result;
	const auto* Player = Cast<ACharacter>(GetOwner());
	auto* OwnerIK = Cast<IBodyIKCompatible>(GetOwner());
	const auto* Movement = Player ? Player->GetCharacterMovement() : nullptr;
	const FTransform& Mesh = Params.MeshTransform;
	const FVector Base = Mesh.GetLocation();
	const double RootZ = Params.AnimatedRootZ.Get(Base.Z);
	Result.LeftFootTransform = Params.LeftFoot.FootLocalTransform;
	Result.RightFootTransform = Params.RightFoot.FootLocalTransform;
	Result.LeftFootPole = Params.LeftFoot.CalfLocalTransform.GetRelativeTransform(Result.LeftFootTransform);
	Result.RightFootPole = Params.RightFoot.CalfLocalTransform.GetRelativeTransform(Result.RightFootTransform);
#if WITH_DEV_AUTOMATION_TESTS
	++LegSolveCount;
	LastBodyBalance = Params.BodyBalance;
	LastPelvisOffset = 0.f;
	LastSweeps[0] = LastSweeps[1] = {};
#endif
	if (!Movement || !OwnerIK || !Params.LeftFoot.Geometry.IsSet() || !Params.RightFoot.Geometry.IsSet())
	{
		History.Reset();
		if (OwnerIK)
			OwnerIK->SetIKOffset(0.f);
		return Result;
	}

	const float Ratio = OwnerIK->GetScaleRatio();
	const float Scale = FMath::IsFinite(Ratio) && Ratio > UE_SMALL_NUMBER ? Ratio : 1.f;
	if (Params.bResetLegInterpolation || !FMath::IsNearlyEqual(PreviousScale, Scale)
		|| FVector::DistSquared(Base, PreviousMesh) > FMath::Square(Player->GetSimpleCollisionHalfHeight()))
		History.Reset();
	PreviousScale = Scale;
	PreviousMesh = Base;
	const bool bGrounded = ULocomotionComponent::IsGroundedForAnimation(*Player, *Movement);
	const double ContactBand = AnimatedSoleContactTolerance * Scale;
	FLegSample Legs[] = {{Params.LeftFoot, Base.Z, ContactBand}, {Params.RightFoot, Base.Z, ContactBand}};
	FLegSweep Samples[2];
	if (bGrounded)
	{
		Sweep(Params.LeftFoot, 0, Base.Z, Scale, *Movement, Samples[0]);
		Sweep(Params.RightFoot, 1, Base.Z, Scale, *Movement, Samples[1]);
	}

	const auto& Left = Samples[0].Bottom;
	const auto& Right = Samples[1].Bottom;
	const double Shorter = FMath::Min(Params.LeftFoot.Geometry->NominalTraceLength, Params.RightFoot.Geometry->NominalTraceLength);
	Result.bTerrainSuspended = Left.IsSet() && Right.IsSet()
		&& ExceedsHeightLimit(*Left, *Right, Shorter * Scale, MaximumFootHeightDifferencePercent);
	const bool bActive = bGrounded && !Result.bTerrainSuspended;
	const bool bUseLeft = bActive && Left.IsSet();
	const bool bUseRight = bActive && Right.IsSet();
	const bool bInitial = !History.IsSet();
	if (bInitial)
		History.Emplace();
	FHistory& State = *History;

	const auto& Floor = Movement->CurrentFloor;
	const bool bFloor = Floor.IsWalkableFloor() && Floor.HitResult.ImpactNormal.Z > UE_SMALL_NUMBER;
	const double FloorZ = bFloor ? FloorHeight(Floor.HitResult, Player->GetActorLocation()) : Base.Z;
	double Support = bActive ? FloorZ : Base.Z;
	bool bPrioritizeHeavierFoot = false;
	double ReachWeight = 1.;
	if (bUseLeft && bUseRight)
	{
		const auto* Locomotion = Cast<ILocomotionCompatible>(Player);
		const FVector Velocity = Locomotion ? Locomotion->GetLocomotionVelocity() : Player->GetVelocity();
		const bool bStill = Velocity.SizeSquared2D() <= FMath::Square(FootSupportStationarySpeed * Scale);
		const double Balance = FMath::IsFinite(Params.BodyBalance) ? FMath::Clamp(Params.BodyBalance, -1.f, 1.f) : 0.;
		Support = bStill ? FMath::Min(*Left, *Right) : FMath::Lerp(*Left, *Right, (1. + Balance) / 2.);
		bPrioritizeHeavierFoot = !bStill;
		if (!bStill)
			ReachWeight = FMath::SmoothStep(0., 1., FMath::Abs(Balance));
		const double Preference = bStill ? *Right - *Left : -Balance;
		if (Preference != 0.)
			State.bLeftPrimary = Preference > 0.;
	}
	else if (bUseLeft || bUseRight)
	{
		State.bLeftPrimary = bUseLeft;
		Support = bUseLeft ? *Left : *Right;
	}
	Result.RequestedSupportZ = Support;
	Result.Support.bLeftPrimary = State.bLeftPrimary;
	const double Delta = GetWorld()->GetDeltaSeconds();
	const double BodyAlpha = bInitial ? 1. : FMath::Clamp(Delta * PelvisInterpolationSpeed, 0., 1.);
	const double FootAlpha = bInitial ? 1. : FMath::Clamp(Delta * FeetInterpolationSpeed, 0., 1.);
	const double Travel = bGrounded ? 0. : Base.Z - State.BaseZ;
	State.BodyZ = FMath::Lerp(State.BodyZ + Travel, Support, BodyAlpha);
	State.BaseZ = Base.Z;

	double ViewTarget = Support;
	const double PlaneTolerance = FootSupportSurfaceTolerance * Scale;
	if (bActive && (Left.IsSet() || Right.IsSet())
		&& bFloor
		&& !FMath::IsNearlyEqual(Floor.HitResult.ImpactNormal.Z, 1.)
		&& SharesRamp(Floor.HitResult, Samples[0], PlaneTolerance)
		&& SharesRamp(Floor.HitResult, Samples[1], PlaneTolerance))
		ViewTarget = FloorZ;
	State.ViewZ = FMath::Lerp(State.ViewZ + Travel, ViewTarget, BodyAlpha);
	Result.ViewSupportZ = State.ViewZ;
#if WITH_DEV_AUTOMATION_TESTS
	UE_LOG(LogLegsIK, VeryVerbose, TEXT("%s dt=%.7f balance=%.5f valid=%d,%d contact=%d,%d boxes=%.5f,%.5f support=%.5f body=%.5f"),
		*Player->GetPathName(), Delta, Params.BodyBalance, bUseLeft, bUseRight, Legs[0].bContact, Legs[1].bContact,
		Left.Get(0.), Right.Get(0.), Support, State.BodyZ);
#endif

	for (int32 Side = 0; Side < 2; ++Side)
	{
		FLegSample& Leg = Legs[Side];
		const auto& Surface = Samples[Side].Bottom;
		const double FreeZ = State.BodyZ + Leg.Lift;
		const bool bTraced = bActive && Surface.IsSet();
		const bool bPlanted = bTraced && Leg.bContact;
		const double Target = bPlanted ? *Surface : (bTraced ? FMath::Max(FreeZ, *Surface) : FreeZ);
		if (bTraced)
		{
			State.SoleZ[Side] = FMath::Lerp(State.SoleZ[Side], Target, FootAlpha);
			if (!bPlanted)
				State.SoleZ[Side] = FMath::Max(State.SoleZ[Side], FreeZ);
		}
		else
		{
			const double Residual = State.SoleZ[Side] - State.FreeZ[Side];
			State.SoleZ[Side] = FreeZ + Residual * (1. - FootAlpha);
		}
		State.FreeZ[Side] = FreeZ;
		Leg.Ankle.Z = State.SoleZ[Side] - Leg.Pose.Geometry->AnkleToSole.Z;
		if (bPlanted)
			(Side == 0 ? Result.Support.LeftAnkle : Result.Support.RightAnkle) = Leg.Ankle;
#if WITH_DEV_AUTOMATION_TESTS
		FLegSweep& Probe = LastSweeps[Side] = Samples[Side];
		Probe.AnimatedAnkle = Mesh.TransformPosition(Leg.Pose.FootLocalTransform.GetLocation());
		Probe.AnkleTarget = Leg.Pose.FootWorldTransform.GetLocation();
		Probe.SupportAnkle = Side == 0 ? Result.Support.LeftAnkle : Result.Support.RightAnkle;
		Probe.Lift = Leg.Lift;
		Probe.RequestedZ = Target;
		Probe.SmoothedZ = State.SoleZ[Side];
#endif
	}

	const double StrideOffset = FMath::IsFinite(Params.Stride) ? DefaultPelvisOffset * Scale * Params.Stride : 0.;
	double Shift = State.BodyZ - Base.Z + StrideOffset;
	if (bGrounded)
	{
		const double Fraction = FMath::Clamp(MaximumLegIKReachPercent / 100., UE_SMALL_NUMBER, 1.);
		Result.GroundedReachFraction = Fraction;
		// The lighter foot still targets its box. Only the heavier planted foot can constrain the moving pelvis.
		FFootSupportTargets PelvisTargets = Result.Support;
		if (bPrioritizeHeavierFoot)
			(State.bLeftPrimary ? PelvisTargets.RightAnkle : PelvisTargets.LeftAnkle).Reset();
		const FPelvisReach Reach = BodyRigSupport::FindPelvisReach(PelvisTargets, Params.LeftFoot.Geometry,
			Params.RightFoot.Geometry, Fraction);
		const double Constrained = Reach.ClampToSupport(Shift);
#if WITH_DEV_AUTOMATION_TESTS
		UE_LOG(LogLegsIK, VeryVerbose, TEXT("%s reach=%.6f,%.6f,%.6f"), *Player->GetPathName(), Shift, Constrained, ReachWeight);
#endif
		Shift = FMath::Lerp(Shift, Constrained, ReachWeight);
		const auto& Range = Reach.Both.IsSet() ? Reach.Both : Reach.Primary;
		// A partial release can leave the pelvis outside the strict range. Zero view motion must keep that pose.
		if (Range.IsSet() && ReachWeight > 0.)
			Result.PelvisTravel = FPelvisTravel{FMath::Min(0., Range->X - Shift), FMath::Max(0., Range->Y - Shift), ReachWeight};
	}

	const double LocalZ = Mesh.InverseTransformPosition(FVector(Base.X, Base.Y, RootZ + Shift)).Z;
	Result.RootTransform.SetLocation(FVector(0., 0., LocalZ));
	OwnerIK->SetIKOffset(LocalZ);
#if WITH_DEV_AUTOMATION_TESTS
	LastPelvisOffset = StrideOffset;
#endif
	for (int32 Side = 0; Side < 2; ++Side)
	{
		auto& Leg = Legs[Side];
		if (Result.GroundedReachFraction.IsSet())
		{
			const auto& Geometry = *Leg.Pose.Geometry;
			const double Maximum = (Geometry.UpperLength + Geometry.LowerLength) * *Result.GroundedReachFraction;
			const FVector Hip = Geometry.Hip + FVector::UpVector * Shift;
			if (bPrioritizeHeavierFoot
				&& ReachWeight > 0.
				&& Leg.bContact
				&& Side == (State.bLeftPrimary ? 1 : 0)
				&& *Samples[Side].Bottom < *Samples[1 - Side].Bottom)
			{
				// Test reach at the box itself. The interpolated ankle can still be high after a previous step.
				FVector BoxAnkle = Leg.Ankle;
				BoxAnkle.Z = *Samples[Side].Bottom - Geometry.AnkleToSole.Z;
				const double ReachZ = BodyRigSupport::LimitEffectorReach(FTransform(BoxAnkle), Hip, Maximum).GetLocation().Z;
				const double BodyAnkleZ = State.BodyZ - Geometry.AnkleToSole.Z;
				if (ReachZ > BoxAnkle.Z && ReachZ < BodyAnkleZ)
					Leg.Ankle.Z = FMath::Max(Leg.Ankle.Z, FMath::Lerp(ReachZ, BodyAnkleZ, ReachWeight));
			}
			const FVector Limited = BodyRigSupport::LimitEffectorReach(FTransform(Leg.Ankle), Hip, Maximum).GetLocation();
			State.SoleZ[Side] = Limited.Z + Geometry.AnkleToSole.Z;
		}
#if WITH_DEV_AUTOMATION_TESTS
		LastSweeps[Side].LimitedZ = State.SoleZ[Side];
#endif
		// The rig centers XY later and interprets each foot control relative to the solved root.
		FTransform& Out = Side ? Result.RightFootTransform : Result.LeftFootTransform;
		FVector Local = Out.GetLocation();
		Local.Z = Mesh.InverseTransformPosition(Leg.Ankle).Z - LocalZ;
		Out.SetLocation(Local);
	}
	return Result;
}

FQuat ULegsIKComponent::CalculateSpineIK(const FTransform& MeshTransform)
{
	const auto* IKOwner = Cast<IHandsIKCompatible>(GetOwner());
	if (!IKOwner || !IKOwner->IsTrackedIKEnabled())
		return FQuat::Identity;

	auto* HandSource = GetOwner()->FindComponentByClass<UHandsIKHelper>();
	if (!HandSource)
		return FQuat::Identity;

	// The Body solve reads the last completed physics hand poses.
	const FVector LeftHand = HandSource->GetHandTargetTransform(true).GetLocation();
	const FVector RightHand = HandSource->GetHandTargetTransform(false).GetLocation();
	InterpolatedSpineRotation = HandSource->GetSpineIKSettings().UpdateRotation(
		InterpolatedSpineRotation, MeshTransform, LeftHand, RightHand, IKOwner->GetMeshToCapsuleYawOffset(),
		GetWorld()->GetDeltaSeconds());
	return InterpolatedSpineRotation;
}
