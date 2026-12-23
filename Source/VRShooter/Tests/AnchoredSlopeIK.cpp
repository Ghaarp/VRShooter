#include "Tests/AnchoredSlopeIK.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Animation/AnimInstance.h"
#include "Animation/UE5Skeleton/ControlRig/BodyRigSupport.h"
#include "Misc/FileHelper.h"
#include "Components/BoxComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/World.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Tests/SupportTerrain.h"

bool FStepMarks::Read(const FString& Path, TMap<FString, FStepMarks>& Marks)
{
	TArray<FString> Rows;
	if (!FFileHelper::LoadFileToStringArray(Rows, *Path) || Rows.IsEmpty())
		return false;
	for (const FString& Row : Rows)
	{
		TArray<FString> Fields;
		Row.ParseIntoArray(Fields, TEXT(","), false);
		if (Fields.Num() != 6 || Fields[0].IsEmpty() || Marks.Contains(Fields[0]))
			return false;
		FStepMarks& Entry = Marks.Add(Fields[0]);
		double* Values[] = {&Entry.Stride, &Entry.Land[0], &Entry.Lift[0], &Entry.Land[1], &Entry.Lift[1]};
		for (int32 I = 0; I < 5; ++I)
			if (!LexTryParseString(*Values[I], *Fields[I + 1])
				|| !FMath::IsFinite(*Values[I])
				|| (I == 0 ? *Values[I] <= 0. : *Values[I] < 0. || *Values[I] >= 1.))
				return false;
		if (Entry.Land[0] == Entry.Lift[0] || Entry.Land[1] == Entry.Lift[1])
			return false;
	}
	return true;
}

bool FStepMarks::MainContact(int32 Start, int32 End, TFunctionRef<double(int32)> Height,
	TFunctionRef<bool(int32)> InBand, int32& Land, int32& Rise)
{
	// Select the main contact, ignoring brief secondary dips in the same swing.
	int32 Lowest = Start;
	for (int32 J = Start + 1; J <= End; ++J)
		if (Height(J) <= Height(Lowest))
			Lowest = J;
	if (Lowest == Start || Lowest == End || !InBand(Lowest))
		return false;
	Land = Lowest;
	while (Land > Start && InBand(Land - 1))
		--Land;
	Rise = Lowest + 1;
	while (Rise <= End && InBand(Rise))
		++Rise;
	if (Land == Start || Rise > End)
		return false;
	// As in anchor_marks.py, a low swing may already be in flight while rippling inside the contact band.
	if (Height(Lowest) <= 0.)
		while (Rise > Lowest + 1 && Height(Rise - 1) > 0.)
			--Rise;
	while (Rise > Land + 1 && Height(Rise - 1) > Height(Rise - 2))
		--Rise;
	return true;
}

bool FAnchoredSlopeTrial::Crossed(double Previous, double Current, double Mark)
{
	if (Previous < 0. || Current < 0.)
		return false;
	return Previous <= Current ? Previous < Mark && Mark <= Current : Previous < Mark || Mark <= Current;
}

bool FAnchoredSlopeTrial::OnSurface(const FLegSweep& Sweep) const
{
	return Surface
		&& Sweep.Bottom.IsSet()
		&& Sweep.Hit.GetComponent() == Surface
		&& Sweep.Hit.ImpactNormal.Equals(Surface->GetUpVector(), UE_KINDA_SMALL_NUMBER);
}

double FAnchoredSlopeTrial::Height(const FVector& Point) const
{
	return PlaneZ - ((Point.X - Center.X) * Normal.X + (Point.Y - Center.Y) * Normal.Y) / Normal.Z;
}

void FAnchoredSlopeTrial::Step(int32 Side)
{
	auto& Foot = Feet[Side];
	Foot.bLand = Crossed(PreviousPhase, Phase, Marks->Land[Side]);
	Foot.bLift = Crossed(PreviousPhase, Phase, Marks->Lift[Side]);
	if (Foot.bLand)
	{
		Foot.bStance = true;
		Foot.Anchor.Reset();
		Foot.InputAtLand = Foot.Ball;
		Foot.LandPhase = Phase;
		if (bContinuous)
			Foot.Anchor = FVector(FVector2D(Foot.Ball), Height(Foot.Ball));
	}
	if (Foot.bLift)
	{
		Foot.bStance = false;
		Foot.Anchor.Reset();
	}
}

static double MovementPhase(const ACharacter& Player)
{
	const auto* Group = Player.GetMesh()->GetAnimInstance()->GetSyncGroupMapRead().Find(TEXT("MovementSyncGroup"));
	return Group && Group->ActivePlayers.IsValidIndex(Group->GroupLeaderIndex) ? Group->AnimLengthRatio : -1.;
}

// Move the existing ankle sweep to the intended XY before issuing the single query.
void FAnchoredSlopeTrial::LocateBoxes(const FIKParams& Params, const ACharacter& Player, double FootAlpha, bool bReset)
{
	const double Current = Terrain ? -1. : MovementPhase(Player);
	if (PrepareContacts)
	{
		PrepareContacts(Params, Current, bReset);
		return;
	}
	for (int32 Side = 0; Side < 2; ++Side)
	{
		const auto& Leg = Side ? Params.RightFoot : Params.LeftFoot;
		const auto& Foot = Feet[Side];
		const FVector Ball = Leg.FootWorldTransform.GetLocation() + Leg.Geometry->AnkleToSole;
		FVector& Delta = SweepShift[Side];
		Delta = FVector::ZeroVector;
		if (bReset || bFollowPose)
			continue;
		if (Terrain)
			Delta = Terrain->BoxShift(*this, Side, Ball, FootAlpha);
		else if (Marks && Current >= 0. && !Crossed(Phase, Current, Marks->Land[Side]))
		{
			if (Foot.Anchor.IsSet() && !Crossed(Phase, Current, Marks->Lift[Side]))
				Delta = *Foot.Anchor - Ball;
			else if (bDirectXY)
				continue;
			else if (bSmoothTransfer && bApplied && Crossed(Phase, Current, Marks->Lift[Side]))
				Delta = Foot.LastBall - Ball;
			else
			{
				const double Swing = FMath::Fmod(1. + Marks->Land[Side] - Marks->Lift[Side], 1.);
				const double Remaining = FMath::Fmod(1. + Marks->Land[Side] - Current, 1.);
				Delta = Foot.Correction * (1. - FootAlpha) * FMath::SmoothStep(0., Swing, Remaining);
			}
		}
		Delta.Z = 0.;
	}
}

void FAnchoredSlopeTrial::Update(const FIKParams& Params, const ACharacter& Player, bool bReset, FLegSweep* Sweeps,
	FLegsIKData& Result, double StrideOffset)
{
	PreviousPhase = Phase;
	Phase = MovementPhase(Player);
	RayCount[0] = RayCount[1] = 0;
	if (ReadBalance)
		SelectedBalance = ReadBalance(Params.BodyBalance);
	if (bReset || (!Terrain && Phase < 0.))
	{
		PreviousPhase = -1.;
		Feet[0] = Feet[1] = {};
		bLeftPrimary = true;
		bApplied = false;
		Correction = 0.;
	}
	PelvisZ = Params.PelvisWorld.GetLocation().Z;
	BaseZ = Params.MeshTransform.GetLocation().Z;
	const auto& Floor = Player.GetCharacterMovement()->CurrentFloor;
	const FHitResult& Hit = Floor.HitResult;
	const auto* Box = Cast<UBoxComponent>(Hit.GetComponent());
	Normal = Hit.ImpactNormal;
	Center = Player.GetActorLocation();
	PlaneZ = Normal.Z > UE_SMALL_NUMBER ? Center.Z - ((Center - Hit.ImpactPoint) | Normal) / Normal.Z : BaseZ;
	// Parallel outward normals on the fixture's single convex box identify its top face.
	bContinuous = Box
		&& Box == Surface
		&& Floor.IsWalkableFloor()
		&& Normal.Equals(Box->GetUpVector(), UE_KINDA_SMALL_NUMBER);
	for (int32 Side = 0; Side < 2; ++Side)
	{
		const auto& Leg = Side ? Params.RightFoot : Params.LeftFoot;
		auto& Foot = Feet[Side];
		Foot.Geometry = *Leg.Geometry;
		Foot.Ball = Leg.FootWorldTransform.GetLocation() + Foot.Geometry.AnkleToSole;
		Foot.Rotation = Leg.FootWorldTransform.GetRotation();
		bContinuous &= OnSurface(Sweeps[Side]);
	}
	if (Marks && !Terrain)
		for (int32 Side = 0; Side < 2; ++Side)
			Step(Side);

	const bool bValid = Terrain ? Terrain->Prepare(*this, Player, bReset, Sweeps, Result)
		: (Marks || PrepareContacts) && bContinuous && Phase >= 0. && Result.GroundedReachFraction.IsSet();
	if (Mode != ESolve::Saved && bValid)
	{
		Solve(Params, Sweeps, Result, StrideOffset);
		bApplied = true;
	}
	else
	{
		bApplied = false;
		PelvisRequest = PelvisAdjust = 0.;
		for (auto& Foot : Feet)
			Foot.ReleaseBase = Foot.ReleaseZ = 0.;
	}

	const auto Root = Result.RootTransform.GetLocation();
	ControlShift = Params.MeshTransform.TransformPosition(Root).Z - Params.AnimatedRootZ.Get(BaseZ);
	const double Alpha = bFilterZ ? FMath::Clamp(FilterRate * Player.GetWorld()->GetDeltaSeconds(), 0., 1.) : 1.;
	for (int32 Side = 0; Side < 2; ++Side)
	{
		auto& Control = Side ? Result.RightFootTransform : Result.LeftFootTransform;
		auto& Foot = Feet[Side];
		Foot.ControlBall = Params.MeshTransform.TransformPosition(Root + Control.GetLocation()) + Foot.Geometry.AnkleToSole;
		// Local VR replaces the saved control XY with the centered ankle before solving the leg.
		if (!bApplied)
		{
			if (Terrain)
			{
				FreeShift = Shift = PreviousBodyOffset = 0.;
				Foot.Weight = Foot.PreviousGround = Foot.Ground = Foot.Free = Foot.Offset = 0.;
				Foot.bHasRange = false;
			}
			Foot.ControlBall.X = Foot.Ball.X;
			Foot.ControlBall.Y = Foot.Ball.Y;
		}
		// Filter the world-space sole after target selection, including fallback. Contact changes
		// and reach limits must never reseed the next frame from the solved bone.
		Foot.DesiredZ = Foot.ControlBall.Z;
		Foot.PreviousZ = LastControlZ[Side].Get(Foot.Ball.Z);
		if (bFilterZ)
		{
			Foot.ControlBall.Z = FMath::Lerp(Foot.PreviousZ, Foot.DesiredZ, Alpha);
			Control.AddToTranslation(Params.MeshTransform.InverseTransformVector(
				FVector::UpVector * (Foot.ControlBall.Z - Foot.DesiredZ)));
			Sweeps[Side].RequestedZ = Foot.DesiredZ;
			Sweeps[Side].SmoothedZ = Foot.ControlBall.Z;
			Sweeps[Side].LimitedZ = Foot.ControlBall.Z;
		}
		if ((bApplied || bFilterZ) && Result.GroundedReachFraction.IsSet())
		{
			const auto& Leg = Foot.Geometry;
			const FVector Hip = Leg.Hip + FVector::UpVector * (bApplied ? Shift : ControlShift);
			const auto Ankle = bFilterZ ? Foot.ControlBall - Leg.AnkleToSole : Foot.Target;
			const auto Limit = BodyRigSupport::LimitEffectorReach(FTransform(Ankle), Hip,
				*Result.GroundedReachFraction * (Leg.UpperLength + Leg.LowerLength));
			Sweeps[Side].LimitedZ = Limit.GetLocation().Z + Leg.AnkleToSole.Z;
		}
		LastControlZ[Side] = Foot.ControlBall.Z;
	}
}

void FAnchoredSlopeTrial::FilterGround(const FLegSweep* Sweeps, double RightWeight)
{
	const double Origin = Terrain ? 0. : PlaneZ;
	Body = Origin;
	for (int32 Side = 0; Side < 2; ++Side)
	{
		auto& Foot = Feet[Side];
		const double Ground = Terrain ? Terrain->SupportZ[Side] : *Sweeps[Side].Bottom - Origin;
		Foot.PreviousGround = bApplied ? Foot.Ground : Ground;
		Foot.Ground = FMath::Lerp(Foot.PreviousGround, Ground, Sweeps[Side].BodyAlpha);
		Foot.Weight = Side ? RightWeight : 1. - RightWeight;
		Body += Foot.Weight * Foot.Ground;
	}
}

void FAnchoredSlopeTrial::BlendPelvis(FLegsIKData& Result, double StrideOffset, double BodyAlpha)
{
	const double Origin = Terrain ? 0. : PlaneZ;
	Shift = 0.;
	FPelvisReach Ranges[2];
	for (int32 Side = 0; Side < 2; ++Side)
	{
		auto& Foot = Feet[Side];
		Foot.Free = Origin + Foot.Ground - BaseZ + StrideOffset;
		// A swinging ankle contributes to the pelvis without becoming a planted target.
		auto& Reach = Ranges[Side];
		Reach = BodyRigSupport::FindPelvisReach({Foot.Target, {}, true}, Foot.Geometry, {},
			*Result.GroundedReachFraction);
		Foot.bHasRange = Reach.Primary.IsSet();
		Foot.Offset = Reach.ClampToPrimary(Foot.Free);
		Shift += Foot.Weight * Foot.Offset;
	}
	FreeShift = Body - BaseZ + StrideOffset;
	if (bSmoothTransfer)
	{
		// Project the mixed height toward each loaded anchor's feasible interval.
		// A leg carries its full constraint by equal load. Fade the correction itself on release.
		double Desired = 0.;
		for (int32 Side = 0; Side < 2; ++Side)
		{
			const auto& Foot = Feet[Side];
			if (Foot.Anchor.IsSet())
				Desired += (Ranges[Side].ClampToPrimary(Shift) - Shift) * FMath::SmoothStep(0., .5, Foot.Weight);
		}
		// Take up a tighter upper limit immediately, but ease it out when the anchor disappears.
		PelvisRequest = FMath::Min(Desired, FMath::Lerp(PelvisRequest, Desired, BodyAlpha));
		PelvisAdjust = FMath::Lerp(PelvisAdjust, PelvisRequest, BodyAlpha);
		Shift += PelvisAdjust;
	}
	// All additional vertical eye alignment belongs to the torso in this trial.
	Result.PelvisTravel = FPelvisTravel{0., 0., 1.};
	Result.ReleaseFraction = 0.;
}

void FAnchoredSlopeTrial::Solve(const FIKParams& Params, FLegSweep* Sweeps, FLegsIKData& Result, double StrideOffset)
{
	const double Raw = ReadBalance && Mode == ESolve::Weighted ? SelectedBalance : Params.BodyBalance;
	const double Balance = FMath::IsFinite(Raw) ? FMath::Clamp(Raw, -1., 1.) : 0.;
	if (Mode != ESolve::Weighted && Balance != 0.)
		bLeftPrimary = Balance < 0.;
	Result.Support = {};
	Result.Support.bLeftPrimary = bLeftPrimary;
	Result.bTerrainSuspended = false;
	Result.SwingReachBand = 0.;
	if (!Terrain)
		Result.ViewSupportZ = PlaneZ;
	const double BodyAlpha = Sweeps[0].BodyAlpha;
	const double FootAlpha = Sweeps[0].FootAlpha;
	const double RightWeight = (1. + Balance) / 2.;
	const double Desired = Terrain ? FMath::Lerp(Terrain->SupportZ[0], Terrain->SupportZ[1], RightWeight)
		: FMath::Lerp(*Sweeps[0].Bottom, *Sweeps[1].Bottom, RightWeight);
	PreviousBodyOffset = bApplied ? Body - LastPlaneZ : Desired - PlaneZ;
	LastPlaneZ = PlaneZ;
	Result.RequestedSupportZ = Desired;
	if (Mode == ESolve::Weighted)
		FilterGround(Sweeps, RightWeight);

	for (int32 Side = 0; Side < 2; ++Side)
	{
		auto& Foot = Feet[Side];
		auto& Sample = Sweeps[Side];
		const double Lift = FMath::Max(0., Sample.Lift);
		FVector Aim = Foot.Ball;
		if (TraceMode != ETrace::Control)
		{
			if (Foot.bStance || !bApplied)
				Foot.ReleaseBase = Foot.ReleaseZ = 0.;
			if (!Terrain)
			{
				Foot.BoxFloor = *Sample.Bottom;
				if (bFollowPose && Foot.bStance)
					Foot.Anchor = FVector(FVector2D(Foot.Ball), Foot.BoxFloor);
				else if (Foot.bLand && Foot.Anchor.IsSet())
					Foot.Anchor->Z = Foot.BoxFloor;
			}
			Aim += SweepShift[Side];
			if (Foot.Anchor.IsSet())
			{
				Aim = *Foot.Anchor;
				Foot.Correction = Aim - Foot.Ball;
				Foot.Correction.Z = 0.;
			}
			else
			{
				if (bSmoothTransfer && bApplied && !Foot.bStance)
				{
					// Fade relative to the last corrected body height so ankle and hip recover together.
					if (Foot.bLift)
					{
						Foot.Correction = SweepShift[Side];
						Foot.ReleaseZ = Foot.LastBall.Z - (Body + Lift);
					}
					else
					{
						if (!bDirectXY)
							Foot.Correction *= 1. - FootAlpha;
						Foot.ReleaseZ = PelvisAdjust + (Foot.ReleaseZ - Foot.ReleaseBase) * (1. - FootAlpha);
					}
					Foot.ReleaseBase = PelvisAdjust;
				}
				else if (!bDirectXY)
					Foot.Correction *= 1. - FootAlpha;
				Aim.Z = TraceMode == ETrace::BoxMax ? FMath::Max(Foot.BoxFloor, Body + Lift + Foot.ReleaseZ) : Foot.BoxFloor + Lift;
			}
		}
		else if (Terrain)
			Aim = Foot.Target + Foot.Geometry.AnkleToSole;
		else if (Foot.Anchor.IsSet())
		{
			Aim = *Foot.Anchor;
			Foot.Correction = Aim - Foot.Ball;
			Foot.Correction.Z = -Lift;
		}
		else
		{
			// Fade the last displacement in the moving animation frame, including across phase zero.
			const double Swing = FMath::Fmod(1. + Marks->Land[Side] - Marks->Lift[Side], 1.);
			const double Remaining = FMath::Fmod(1. + Marks->Land[Side] - Phase, 1.);
			Foot.Correction *= 1. - FootAlpha;
			Aim += Foot.Correction * FMath::SmoothStep(0., Swing, Remaining);
			const double Gap = Sample.bAnimatedContact ? FMath::Max(0., Lift + Foot.Correction.Z) : Lift;
			Aim.Z = Height(Aim) + Gap;
		}
		Foot.Target = Aim - Foot.Geometry.AnkleToSole;
		Sample.SupportAnkle.Reset();
		if (Foot.Anchor.IsSet())
		{
			Sample.SupportAnkle = Foot.Target;
			(Side ? Result.Support.RightAnkle : Result.Support.LeftAnkle) = Foot.Target;
		}
		Sample.bTerrainSuspended = false;
		Sample.RequestedBodyZ = Desired;
		Sample.RequestedViewZ = PlaneZ;
		Sample.RequestedZ = Terrain || Foot.Anchor.IsSet() || TraceMode != ETrace::Control ? Aim.Z : Height(Foot.Ball) + Lift;
		Sample.SmoothedZ = Aim.Z;
	}

	const double Fraction = *Result.GroundedReachFraction;
	if (Mode == ESolve::Weighted)
		BlendPelvis(Result, StrideOffset, BodyAlpha);
	else
	{
		Body = PlaneZ + FMath::Lerp(PreviousBodyOffset, Desired - PlaneZ, BodyAlpha);
		const FPelvisReach Reach = BodyRigSupport::FindPelvisReach(Result.Support, Params.LeftFoot.Geometry,
			Params.RightFoot.Geometry, Fraction);
		FreeShift = Body - BaseZ + StrideOffset;
		const auto& Range = Reach.Both.IsSet() ? Reach.Both : Reach.Primary;
		// When one of two anchors releases, only the remaining range is hard.
		const double Recovery = bApplied ? 1. - BodyAlpha : 0.;
		RecoveryShift = Correction * Recovery;
		Shift = Reach.ClampToSupport(FreeShift + RecoveryShift);
		Correction = Shift - FreeShift;
		Result.PelvisTravel.Reset();
		Result.ReleaseFraction = Recovery;
		if (Range.IsSet())
			Result.PelvisTravel = FPelvisTravel{Range->X - Shift, Range->Y - Shift, 1.};
	}

	const auto& Mesh = Params.MeshTransform;
	const double LocalZ = Mesh.InverseTransformPosition(FVector(Mesh.GetLocation().X, Mesh.GetLocation().Y,
		Params.AnimatedRootZ.Get(BaseZ) + Shift)).Z;
	Result.RootTransform.SetLocation(FVector(0., 0., LocalZ));
	for (int32 Side = 0; Side < 2; ++Side)
	{
		const auto& Foot = Feet[Side];
		Result.AnchoredXY[Side] = FVector2D(Foot.Target);
		FVector Local = Mesh.InverseTransformPosition(Foot.Target);
		Local.Z -= LocalZ;
		(Side ? Result.RightFootTransform : Result.LeftFootTransform).SetLocation(Local);
	}
}

FString FAnchoredSlopeTrial::PelvisSample(int32 Side, double Balance, double StrideOffset, double AppliedTorso) const
{
	const auto& Foot = Feet[Side];
	const FVector Ball = Foot.ControlBall;
	return FString::Printf(TEXT(",%.17g,%.17g,%.9f,%.9f,%.9f,%.9f,%.9f,%d,%.9f,%.9f,%.9f,%.9f,%.9f"),
		Balance, Foot.Weight, StrideOffset, Foot.PreviousGround, Foot.Ground, Foot.Free, Foot.Offset,
		int32(Foot.bHasRange), ControlShift, AppliedTorso, Ball.X, Ball.Y, Ball.Z);
}

FString FAnchoredSlopeTrial::Columns()
{
	return TEXT(",sync,inputlift,cx,cy,cz,dx,dy,dz,hx,hy,hz0,upper,lower,base,inputpelvis,normalx,normaly,normalz,plane,continuous,")
		TEXT("y,hipy,kneey,footy,rotationerror,eyex,eyey,socketx,sockety,socketz,markland,marklift,prevphase,land,rise,hold,")
		TEXT("anchored,anchorx,anchory,anchorz,landphase,landx,landy,landz,applied,primary,targetx,targety,targetz,")
		TEXT("freeshift,shift,previousbody,eyedelta,retained,torso");
}

FString FAnchoredSlopeTrial::Sample(int32 Side, const ACharacter& Player, const FVector& Eye, const FVector& View,
	double EyeDelta, double Torso) const
{
	const auto& Foot = Feet[Side];
	const FVector Ball = Foot.Ball;
	const auto& Leg = Foot.Geometry;
	const FVector D = Leg.AnkleToSole;
	const auto* Mesh = Player.GetMesh();
	const FTransform Ankle = Mesh->GetSocketTransform(Side ? TEXT("foot_r") : TEXT("foot_l"));
	FString Values = FString::Printf(TEXT(",%.17g,%.17g,%.9f,%.9f,%.9f,%.9f,%.9f,%.9f,%.9f,%.9f,%.9f,%.9f,%.9f,%.9f,%.9f,")
		TEXT("%.12f,%.12f,%.12f,%.9f,%d,%.9f,%.9f,%.9f,%.9f,%.9f,%.9f,%.9f,%.9f,%.9f,%.9f"),
		Phase, Ball.Z - BaseZ, Ball.X, Ball.Y, Ball.Z, D.X, D.Y, D.Z, Leg.Hip.X, Leg.Hip.Y, Leg.Hip.Z,
		Leg.UpperLength, Leg.LowerLength, BaseZ, PelvisZ, Normal.X, Normal.Y, Normal.Z, PlaneZ, int32(bContinuous),
		Player.GetActorLocation().Y, Mesh->GetSocketLocation(Side ? TEXT("thigh_r") : TEXT("thigh_l")).Y,
		Mesh->GetSocketLocation(Side ? TEXT("calf_r") : TEXT("calf_l")).Y, Ankle.GetLocation().Y,
		FMath::RadiansToDegrees(Foot.Rotation.GetNormalized().AngularDistance(Ankle.GetRotation().GetNormalized())),
		Eye.X, Eye.Y, View.X, View.Y, View.Z);
	const FVector Anchor = Foot.Anchor.Get(FVector::ZeroVector);
	return Values + FString::Printf(TEXT(",%.17g,%.17g,%.17g,%d,%d,%d,%d,%.9f,%.9f,%.9f,%.17g,%.9f,%.9f,%.9f,%d,%d,")
		TEXT("%.9f,%.9f,%.9f,%.9f,%.9f,%.9f,%.9f,%.9f,%.9f"), Marks ? Marks->Land[Side] : -1., Marks ? Marks->Lift[Side] : -1.,
		PreviousPhase, int32(Foot.bLand), int32(Foot.bLift), int32(Foot.bStance), int32(Foot.Anchor.IsSet()),
		Anchor.X, Anchor.Y, Anchor.Z, Foot.LandPhase, Foot.InputAtLand.X, Foot.InputAtLand.Y, Foot.InputAtLand.Z,
		int32(bApplied), int32(bLeftPrimary), Foot.Target.X, Foot.Target.Y, Foot.Target.Z, FreeShift, Shift,
		PreviousBodyOffset, EyeDelta, RecoveryShift, Torso);
}

#endif
