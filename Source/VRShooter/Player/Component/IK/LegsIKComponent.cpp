#include "Player/Component/IK/LegsIKComponent.h"

#include "Animation/UE5Skeleton/ControlRig/BodyRigSupport.h"
#include "Animation/UE5Skeleton/Locomotion/LocomotionAnimation.h"
#include "Animation/UE5Skeleton/Locomotion/FootSupportBalance.h"
#include "Player/Component/Locomotion/VRLocomotionSettings.h"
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
#include "Tests/AnchoredSlopeIK.h"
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
		bool bPlanted = false;
		bool bReleased = false;
		double RequestedZ = 0.;
		double Share = 0.;
		FPelvisReach Range;

		FLegSample(const FSocketParams& In, double BaseZ, double Tolerance)
			: Pose(In), Ankle(In.FootWorldTransform.GetLocation()),
			  Lift(Ankle.Z + In.Geometry->AnkleToSole.Z - BaseZ), bContact(Lift <= Tolerance)
		{}
	};
}

bool ULegsIKComponent::FMovingFoot::UpdateContact(double Lift, double Share, double Band, double Delta, double Confirm)
{
	const bool bAbove = Lift > Band;
	const bool bUnloading = bStance && Lift > Height && Share < Load;
	RisingSeconds = bUnloading ? RisingSeconds + Delta : 0.;
	const bool bRelease = bStance && (bAbove || (bUnloading && RisingSeconds >= Confirm));
	if (bAbove)
		bArmed = true;
	if (bRelease)
		bStance = false;
	else if (bArmed && !bAbove && Lift <= Height)
	{
		bStance = true;
		bArmed = false;
	}
	Height = Lift;
	Load = Share;
	return bRelease;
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
#if WITH_DEV_AUTOMATION_TESTS
	if (SlopeTrial)
	{
		Sample.Start += SlopeTrial->SweepShift[Side];
		Sample.End += SlopeTrial->SweepShift[Side];
	}
	++Sample.SweepCount;
#endif
	GetWorld()->SweepSingleByChannel(Sample.Hit, Sample.Start, Sample.End, Sample.Rotation, ECC_Visibility,
		FCollisionShape::MakeBox(Sample.Extent), Query);
	const double Z = Sample.Hit.Location.Z - HalfZ;
	if (Sample.Hit.IsValidBlockingHit()
		&& Z >= Bottom - UE_KINDA_SMALL_NUMBER
		&& Z <= Top + UE_KINDA_SMALL_NUMBER)
	{
		Sample.Clearance = Z;
		if (Movement.IsWalkable(Sample.Hit))
			Sample.Bottom = Z;
	}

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
#if WITH_DEV_AUTOMATION_TESTS
	if (SlopeTrial && SlopeTrial->TraceMode != FAnchoredSlopeTrial::ETrace::Control)
	{
		const double Alpha = History.IsSet() ? FMath::Clamp(double(GetWorld()->GetDeltaSeconds()) * FeetInterpolationSpeed, 0., 1.) : 1.;
		SlopeTrial->LocateBoxes(Params, *Player, Alpha, !History.IsSet());
	}
#endif
	if (bGrounded)
	{
		Sweep(Params.LeftFoot, 0, Base.Z, Scale, *Movement, Samples[0]);
		Sweep(Params.RightFoot, 1, Base.Z, Scale, *Movement, Samples[1]);
	}

	const auto& Left = Samples[0].Bottom;
	const auto& Right = Samples[1].Bottom;
	const double Shorter = FMath::Min(Params.LeftFoot.Geometry->NominalTraceLength, Params.RightFoot.Geometry->NominalTraceLength);
	const auto* Locomotion = Cast<ILocomotionCompatible>(Player);
	const FVector Velocity = Locomotion ? Locomotion->GetLocomotionVelocity() : Player->GetVelocity();
	const double StationarySpeed = FootSupportStationarySpeed * Scale;
	const bool bTravelling = Velocity.SizeSquared2D() > FMath::Square(StationarySpeed);
	const bool bMoving = Params.bHasMovementPhase && bTravelling;
	const bool bPair = Samples[0].Clearance.IsSet() && Samples[1].Clearance.IsSet();
	Result.bTerrainSuspended = bPair && (bMoving || (Left.IsSet() && Right.IsSet()))
		&& ExceedsHeightLimit(*Samples[0].Clearance, *Samples[1].Clearance, Shorter * Scale, MaximumFootHeightDifferencePercent);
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
	const float Balance = FMath::IsFinite(Params.BodyBalance) ? FMath::Clamp(Params.BodyBalance, -1.f, 1.f) : 0.f;
	double Support = bActive ? FloorZ : Base.Z;
	if (bUseLeft && bUseRight)
	{
		Support = bMoving ? FMath::Lerp(*Left, *Right, (1. + Balance) / 2.) : FMath::Min(*Left, *Right);
		const double Preference = bMoving ? -Balance : *Right - *Left;
		if (Preference != 0.)
			State.bLeftPrimary = Preference > 0.;
	}
	else if (bUseLeft || bUseRight)
	{
		State.bLeftPrimary = bUseLeft;
		Support = bUseLeft ? *Left : *Right;
	}
	Result.Support.bLeftPrimary = State.bLeftPrimary;
	const double Delta = GetWorld()->GetDeltaSeconds();
	const double BodyAlpha = bInitial ? 1. : FMath::Clamp(Delta * PelvisInterpolationSpeed, 0., 1.);
	const double FootAlpha = FMath::Clamp(Delta * FeetInterpolationSpeed, 0., 1.);
	const double Travel = bGrounded ? 0. : Base.Z - State.BaseZ;
	State.BaseZ = Base.Z;

	// A side face can suspend the legs, but is never a second surface for the tracking reference.
	const bool bViewActive = bGrounded && !(Left.IsSet() && Right.IsSet() && Result.bTerrainSuspended);
	double ViewTarget = Support;
	if (bViewActive && Left.IsSet() && Right.IsSet() && bTravelling)
		ViewTarget = FMath::Lerp(*Left, *Right, (1. + Balance) / 2.);
	else if (bViewActive && !bActive)
		ViewTarget = Left.Get(Right.Get(FloorZ));
	const double PlaneTolerance = FootSupportSurfaceTolerance * Scale;
	if (bViewActive && (Left.IsSet() || Right.IsSet())
		&& bFloor
		&& !FMath::IsNearlyEqual(Floor.HitResult.ImpactNormal.Z, 1.)
		&& SharesRamp(Floor.HitResult, Samples[0], PlaneTolerance)
		&& SharesRamp(Floor.HitResult, Samples[1], PlaneTolerance))
		ViewTarget = FloorZ;
	State.ViewZ = FMath::Lerp(State.ViewZ + Travel, ViewTarget, BodyAlpha);
	Result.ViewSupportZ = State.ViewZ;

	// Keep the camera on the evaluated graph curve. Only the legs read normalized clip data.
	const bool bSolveMoving = bActive && bMoving && bPair;
	const bool bContinue = State.Moving.IsSet();
	// A side face still gives clearance. Only a missing pair or the height guard interrupts moving support.
	ETraceSupport Traces = ETraceSupport::None;
	if (!bGrounded)
		Traces = ETraceSupport::Air;
	else if (Result.bTerrainSuspended)
		Traces = ETraceSupport::Suspended;
	else if (bPair)
		Traces = ETraceSupport::Pair;
	else if (Samples[0].Clearance.IsSet())
		Traces = bUseLeft ? ETraceSupport::Left : ETraceSupport::LeftSide;
	else if (Samples[1].Clearance.IsSet())
		Traces = bUseRight ? ETraceSupport::Right : ETraceSupport::RightSide;

	Result.bRestartTerrainTransfer = bGrounded && State.Traces != ETraceSupport::Air
		&& (State.Traces != Traces || (State.Remaining > 0. && bSolveMoving != bContinue));
	State.Traces = Traces;
	if (Result.bRestartTerrainTransfer)
	{
		State.TransferStartZ = State.AppliedZ;
		State.Remaining = 1.;
		if (!bSolveMoving)
			State.BodyZ = State.AppliedZ;
	}
	else if (!bGrounded && State.Remaining > 0.)
	{
		State.BodyZ = State.AppliedZ;
		State.Remaining = 0.;
	}
	State.Remaining *= 1. - BodyAlpha;
	if (State.Remaining < UE_DOUBLE_SMALL_NUMBER)
		State.Remaining = 0.;
	Result.TerrainRemaining = State.Remaining;
	const double StrideOffset = FMath::IsFinite(Params.Stride) ? DefaultPelvisOffset * Scale * Params.Stride : 0.;
	const double StartShift = State.TransferStartZ - Base.Z + StrideOffset;
	const double Fraction = FMath::Clamp(MaximumLegIKReachPercent / 100., UE_SMALL_NUMBER, 1.);
	if (bGrounded)
		Result.GroundedReachFraction = Fraction;
	double Direct = Balance;
	double Shifted = Balance;
	double Shift = 0.;
	if (bSolveMoving)
	{
		if (!bContinue)
			State.Moving.Emplace();
		auto& Moving = *State.Moving;
		const auto& Settings = *GetDefault<UVRLocomotionSettings>();
		const double Angle = Left.IsSet() && Right.IsSet()
			? FootSupport::TravelAngle(Samples[0].Hit.ImpactPoint, Samples[1].Hit.ImpactPoint, Velocity) : 0.;
		const float Degrees = Settings.SupportDegreesPerFrame;
		const double TargetFrames = FootSupport::FrameOffset(Angle, 0.f, Degrees);
		Moving.TerrainOffsetFrames = bContinue && FMath::IsFinite(Degrees) && Degrees > 0.f
			? FMath::Lerp(Moving.TerrainOffsetFrames, TargetFrames, BodyAlpha) : TargetFrames;
		if (Params.SupportAnimation)
		{
			const float Offset = FootSupport::AddFrameOffset(Moving.TerrainOffsetFrames, Settings.SupportOffsetFrames);
			const auto Read = [&](float Frames)
			{
				return FMath::Clamp(Params.SupportAnimation->GetSupportBalanceAtOffset(Frames, Params.BodyBalance), -1.f, 1.f);
			};
			Direct = Read(0.f);
			Shifted = Offset == 0.f ? Direct : Read(Offset);
		}
		const double Confirm = FMath::IsFinite(Settings.SupportReleaseSeconds) ? FMath::Max(0.f, Settings.SupportReleaseSeconds) : 0.;
		Support = State.BodyZ = 0.;
		for (int32 Side = 0; Side < 2; ++Side)
		{
			auto& Foot = Moving.Feet[Side];
			auto& Leg = Legs[Side];
			const double Ground = Samples[Side].Bottom.Get(bContinue ? Foot.GroundZ : FloorZ);
			Foot.GroundZ = bContinue ? FMath::Lerp(Foot.GroundZ, Ground, BodyAlpha) : Ground;
			Leg.Share = .5 * (1. + (Side ? Shifted : -Shifted));
			Support += Leg.Share * Ground;
			State.BodyZ += Leg.Share * Foot.GroundZ;
			if (!bContinue)
				Foot.Height = Leg.Lift;
			const double Load = .5 * (1. + (Side ? Direct : -Direct));
			Leg.bReleased = Foot.UpdateContact(Leg.Lift, Load, ContactBand, Delta, Confirm);
			Leg.bPlanted = Foot.bStance && Samples[Side].Bottom.IsSet();
		}

		for (int32 Side = 0; Side < 2; ++Side)
		{
			auto& Foot = Moving.Feet[Side];
			auto& Leg = Legs[Side];
			const double FreeZ = State.BodyZ + FMath::Max(0., Leg.Lift);
			if (Foot.bStance || !bContinue)
				Foot.ReleaseZ = Foot.ReleaseBase = 0.;
			else
			{
				if (Leg.bReleased)
					Foot.ReleaseZ = Params.PreviousSoleZ[Side].Get(FreeZ) - FreeZ;
				else
					Foot.ReleaseZ = Moving.PelvisAdjust + (Foot.ReleaseZ - Foot.ReleaseBase) * (1. - FootAlpha);
				Foot.ReleaseBase = Moving.PelvisAdjust;
			}
			const double Surface = *Samples[Side].Clearance;
			Leg.RequestedZ = Leg.bPlanted ? Surface : FMath::Max(Surface, FreeZ + Foot.ReleaseZ);
		}
	}
	else
	{
		State.Moving.Reset();
		State.BodyZ = FMath::Lerp(State.BodyZ + Travel, Support, BodyAlpha);
		Shift = State.BodyZ - Base.Z + StrideOffset;
		for (int32 Side = 0; Side < 2; ++Side)
		{
			auto& Leg = Legs[Side];
			const auto& Sample = Samples[Side];
			Leg.bPlanted = bActive && Leg.bContact && Sample.Bottom.IsSet();
			const double FreeZ = State.BodyZ + Leg.Lift;
			Leg.RequestedZ = Leg.bPlanted ? *Sample.Bottom : bActive && Sample.Clearance.IsSet()
				? FMath::Max(FreeZ, *Sample.Clearance) : FreeZ;
		}
	}
	Result.RequestedSupportZ = Support;

	// One world-space filter after all target selection. Neither the rig nor reach limiting feeds it back.
	for (int32 Side = 0; Side < 2; ++Side)
	{
		auto& Leg = Legs[Side];
		const double SoleOffset = Leg.Pose.Geometry->AnkleToSole.Z;
		const double Previous = bInitial ? Leg.Ankle.Z + SoleOffset : State.SoleZ[Side];
		State.SoleZ[Side] = FMath::Lerp(Previous, Leg.RequestedZ, FootAlpha);
		Leg.Ankle.Z = State.SoleZ[Side] - SoleOffset;
		if (Leg.bPlanted)
			(Side ? Result.Support.RightAnkle : Result.Support.LeftAnkle) = Leg.Ankle;
	}
	if (bSolveMoving)
	{
		auto& Moving = *State.Moving;
		// Reach follows the same filtered ankles as the rig, even on the first frame over a new surface.
		for (int32 Side = 0; Side < 2; ++Side)
		{
			auto& Leg = Legs[Side];
			Leg.Range = BodyRigSupport::FindPelvisReach({Leg.Ankle, {}, true}, Leg.Pose.Geometry, {}, Fraction);
			Shift += Leg.Share * Leg.Range.ClampToPrimary(Moving.Feet[Side].GroundZ - Base.Z + StrideOffset);
		}
		double Desired = 0.;
		for (const FLegSample& Leg : Legs)
			if (Leg.bPlanted)
				Desired += (Leg.Range.ClampToPrimary(Shift) - Shift) * FMath::SmoothStep(0., .5, Leg.Share);
		Moving.PelvisRequest = FMath::Min(Desired, FMath::Lerp(Moving.PelvisRequest, Desired, BodyAlpha));
		Moving.PelvisAdjust = FMath::Lerp(Moving.PelvisAdjust, Moving.PelvisRequest, BodyAlpha);
		Shift += Moving.PelvisAdjust;
		if (State.Remaining > 0.)
			Shift = FMath::Lerp(Shift, StartShift, State.Remaining);
		Result.PelvisTravel = FPelvisTravel{0., 0., 1.};
	}
	else if (bGrounded)
	{
		const auto Reach = BodyRigSupport::FindPelvisReach(Result.Support, Params.LeftFoot.Geometry, Params.RightFoot.Geometry, Fraction);
		const auto& Range = Reach.Both.IsSet() ? Reach.Both : Reach.Primary;
		if (Range.IsSet())
		{
			// BodyZ is already filtering the new support. Ease only the bounds that could bypass it.
			const FVector2D Bounds = State.Remaining > 0.
				? FMath::Lerp(*Range, FVector2D(StartShift, StartShift), State.Remaining) : *Range;
			Shift = FMath::Clamp(Shift, Bounds.X, Bounds.Y);
			Result.PelvisTravel = FPelvisTravel{Bounds.X - Shift, Bounds.Y - Shift, 1.};
		}
	}
	State.AppliedZ = Base.Z + Shift - StrideOffset;

	const double LocalZ = Mesh.InverseTransformPosition(FVector(Base.X, Base.Y, RootZ + Shift)).Z;
	Result.RootTransform.SetLocation(FVector(0., 0., LocalZ));
#if WITH_DEV_AUTOMATION_TESTS
	LastPelvisOffset = StrideOffset;
#endif
	for (int32 Side = 0; Side < 2; ++Side)
	{
		auto& Leg = Legs[Side];
#if WITH_DEV_AUTOMATION_TESTS
		FLegSweep& Probe = LastSweeps[Side] = Samples[Side];
		Probe.AnimatedAnkle = Mesh.TransformPosition(Leg.Pose.FootLocalTransform.GetLocation());
		Probe.AnimatedBall = Probe.AnimatedAnkle + Leg.Pose.Geometry->AnkleToSole;
		Probe.AnkleTarget = Leg.Pose.FootWorldTransform.GetLocation();
		// Centered sweeps translate both the hip and ankle, leaving the animated knee in place.
		Probe.AnimatedHip = Leg.Pose.Geometry->Hip - (Probe.AnkleTarget - Probe.AnimatedAnkle);
		Probe.AnimatedKnee = Leg.Pose.CalfWorldTransform.GetLocation();
		Probe.SupportAnkle = Side == 0 ? Result.Support.LeftAnkle : Result.Support.RightAnkle;
		Probe.bAnimatedContact = Leg.bContact;
		Probe.bTerrainSuspended = Result.bTerrainSuspended;
		Probe.ShorterLeg = Shorter * Scale;
		Probe.FootAlpha = FootAlpha;
		Probe.BodyAlpha = BodyAlpha;
		Probe.RequestedBodyZ = Support;
		Probe.RequestedViewZ = ViewTarget;
		Probe.Lift = Leg.Lift;
		Probe.RequestedZ = Leg.RequestedZ;
		Probe.SmoothedZ = State.SoleZ[Side];
		Probe.ControlBall = Leg.Ankle + Leg.Pose.Geometry->AnkleToSole;
		Probe.PelvisOffset = Shift;
		Probe.bMovingSolve = bSolveMoving;
		Probe.Direct = Direct;
		Probe.Shifted = Shifted;
		if (State.Moving.IsSet())
		{
			const auto& Foot = State.Moving->Feet[Side];
			Probe.bStance = Foot.bStance;
			Probe.bReleased = Leg.bReleased;
			Probe.TerrainOffsetFrames = State.Moving->TerrainOffsetFrames;
			Probe.ReleaseZ = Foot.ReleaseZ;
			Probe.GroundZ = Foot.GroundZ;
			Probe.PelvisAdjust = State.Moving->PelvisAdjust;
			Probe.PelvisRequest = State.Moving->PelvisRequest;
		}
		Probe.LimitedZ = State.SoleZ[Side];
		if (bGrounded)
		{
			const auto& Geometry = *Leg.Pose.Geometry;
			const FVector Hip = Geometry.Hip + FVector::UpVector * Shift;
			const double Maximum = (Geometry.UpperLength + Geometry.LowerLength) * Fraction;
			Probe.LimitedZ = BodyRigSupport::LimitEffectorReach(FTransform(Leg.Ankle), Hip, Maximum).GetLocation().Z
				+ Geometry.AnkleToSole.Z;
		}
#endif
		// The rig centers XY later and interprets each foot control relative to the solved root.
		FTransform& Out = Side ? Result.RightFootTransform : Result.LeftFootTransform;
		FVector Local = Out.GetLocation();
		Local.Z = Mesh.InverseTransformPosition(Leg.Ankle).Z - LocalZ;
		Out.SetLocation(Local);
	}
#if WITH_DEV_AUTOMATION_TESTS
	if (SlopeTrial)
	{
		SlopeTrial->Update(Params, *Player, bInitial, LastSweeps, Result, StrideOffset);
		if (SlopeTrial->Terrain)
			State.ViewZ = *Result.ViewSupportZ;
		else if (SlopeTrial->bApplied)
		{
			State.BodyZ = SlopeTrial->Body;
			State.ViewZ = *Result.ViewSupportZ;
		}
	}
#endif
	OwnerIK->SetIKOffset(Result.RootTransform.GetLocation().Z);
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
