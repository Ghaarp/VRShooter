#include "Tests/SupportTerrain.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Tests/AnchoredSlopeIK.h"
#include "Tests/BodySupportFixture.h"
#include "GameFramework/CharacterMovementComponent.h"

bool FSupportTerrain::Generate(double Limit, double Angle, int32 Speed)
{
	Tops.Reset();
	const auto In = [](FVector2D Range, double Low, double High)
	{
		return Range.X >= Low && Range.X <= Range.Y && Range.Y <= High;
	};
	const double Start = Speed * (4. / 3. + 1.);
	if (bHill && (bStairs
		|| !FMath::IsFinite(SectionLength)
		|| SectionLength <= 0.))
	{
		Error = TEXT("The hill requires a block course and a positive section length");
		return false;
	}
	if (Count < 1
		|| Count > 50
		|| !In(Depth, 5., 200.)
		|| !In(Height, 1., Limit)
		|| !In(Gap, 0., 500.)
		|| !In(Tilt, -Angle, Angle))
	{
		Error = FString::Printf(TEXT("Course bounds exceed the profile (height %.3f cm, pitch %.3f deg)"), Limit, Angle);
		return false;
	}
	if (bStairs)
	{
		if (Depth.X != Depth.Y || Height.X != Height.Y)
		{
			Error = TEXT("Each stair requires one height and one depth");
			return false;
		}
		const double Rise = bDown ? -Height.X : Height.X;
		double Z = bDown ? Count * Height.X : 0.;
		Tops.Add(FTop{-Start, Start, Z, 0., Z + Height.X});
		double X = Start;
		for (int32 I = 0; I < Count; ++I)
		{
			Z += Rise;
			Tops.Add(FTop{X, X + Depth.X, Z, 0., Z + Height.X});
			X += Depth.X;
		}
		EndX = X + Speed;
		Tops.Add(FTop{X, EndX + Start, Z, 0., Z + Height.X});
		return true;
	}

	// Restrict each draw to a feasible interval. Never discard and redraw a layout.
	const double HalfRise = FMath::Min3(Limit * .5, Limit - Height.X, Height.Y);
	const double MinTilt = FMath::Abs(FMath::Clamp(0., Tilt.X, Tilt.Y));
	const double MaxDepth = MinTilt > 0. ? FMath::Min(Depth.Y, 2. * HalfRise / FMath::Tan(FMath::DegreesToRadians(MinTilt))) : Depth.Y;
	if (MaxDepth < Depth.X)
	{
		Error = TEXT("Even the shallowest obstacle exceeds the allowed edge heights at this pitch");
		return false;
	}

	FRandomStream Random(Seed);
	const auto Draw = [&Random](double A, double B) { return FMath::Lerp(A, B, double(Random.FRand())); };
	double X = Start;
	for (int32 I = 0; I < Count; ++I)
	{
		const double Length = Draw(Depth.X, MaxDepth);
		const double MaxTilt = FMath::RadiansToDegrees(FMath::Atan2(2. * HalfRise, Length));
		const double Pitch = Draw(FMath::Max(Tilt.X, -MaxTilt), FMath::Min(Tilt.Y, MaxTilt));
		const double Radians = FMath::DegreesToRadians(Pitch);
		const double Slope = FMath::Tan(Radians);
		const double Delta = FMath::Abs(Slope) * Length * .5;
		const double Z = Draw(FMath::Max(Height.X, Delta), FMath::Min(Height.Y, Limit - Delta));
		const double High = Z + Delta;
		// Gap measures the clear span between boxes including the slanted end faces.
		const double Left = X + Draw(Gap.X, Gap.Y);
		const double Begin = Left + High * FMath::Max(-Slope, 0.);
		Tops.Add(FTop{Begin, Begin + Length, Z, Pitch, High / FMath::Cos(Radians)});
		X = Begin + Length + High * FMath::Max(Slope, 0.);
	}
	if (!bHill)
	{
		EndX = X + Speed;
		Tops.Insert(FTop{-Start, EndX + Start, 0., 0., Limit}, 0);
		return true;
	}

	// Each grade gets the same horizontal distance, including the flat summit.
	X += SectionLength;
	Tops.Insert(FTop{-Start, X, 0., 0., Limit}, 0);
	double Elevation = 0.;
	const auto AddSection = [&](double Pitch)
	{
		const double Rise = SectionLength * FMath::Tan(FMath::DegreesToRadians(Pitch));
		Tops.Add(FTop{X, X + SectionLength, Elevation + .5 * Rise, Pitch, Limit});
		X += SectionLength;
		Elevation += Rise;
	};
	for (int32 Pitch = 5; Pitch <= 45; Pitch += 5)
		AddSection(Pitch);
	AddSection(0.);
	for (int32 Pitch = -45; Pitch <= -5; Pitch += 5)
		AddSection(Pitch);
	EndX = X + SectionLength;
	Tops.Add(FTop{X, EndX + Start, 0., 0., Limit});
	return true;
}

bool FSupportTerrain::Build(ACharacter& Player, UBoxComponent& ExistingFloor, int32 Speed, double Y, bool bPreserveWalkableAngle)
{
	Error.Reset();
	View.Reset();
	Boxes.Reset();
	const auto* IK = Player.FindComponentByClass<ULegsIKComponent>();
	auto* Movement = Player.GetCharacterMovement();
	const double Length = IK ? IK->GetLastSweep(true).ShorterLeg : 0.;
	if (!Movement || Length <= 0.)
	{
		Error = TEXT("Missing calibrated movement or IK profile");
		return false;
	}
	Up = Length * IK->LegSweepUpPercent / 100.;
	Down = Length * IK->LegSweepDownPercent / 100.;
	Split = Length * IK->MaximumFootHeightDifferencePercent / 100.;
	const double Limit = FMath::Min(FMath::Min3(Up, Down, Split), double(Movement->MaxStepHeight));
	// The default movement threshold (0.71 normal Z) rejects a 45 degree top.
	constexpr float HillAngle = 45.f + UE_KINDA_SMALL_NUMBER;
	if (bHill && !bPreserveWalkableAngle && Movement->GetWalkableFloorAngle() < HillAngle)
	{
		UE_LOG(LogTemp, Display, TEXT("Support hill test pawn walkable angle %.5f -> %.5f"),
			Movement->GetWalkableFloorAngle(), HillAngle);
		Movement->SetWalkableFloorAngle(HillAngle);
	}
	if (bAnnotate)
	{
		Marks[0].Reset();
		Marks[1].Reset();
		if ((!bHill || Tops.IsEmpty()) && !Generate(Limit, Movement->GetWalkableFloorAngle(), Speed))
			return false;
	}
	if (Tops.IsEmpty())
	{
		Error = TEXT("No frozen terrain");
		return false;
	}

	ExistingFloor.SetCollisionEnabled(ECollisionEnabled::NoCollision);
	if (Y != 0.)
		BodySupportFixture::AddBox(Player, FVector(0., 0., -50.), FVector(200., 200., 50.), FRotator::ZeroRotator, ECC_Camera);

	double Last = -TNumericLimits<double>::Max();
	for (const FTop& Top : Tops)
	{
		const FRotator Rotation(Top.Pitch, 0., 0.);
		const FVector Axis = Rotation.RotateVector(FVector::ForwardVector);
		const FVector UpAxis = Rotation.RotateVector(FVector::UpVector);
		const FVector Extent((Top.End - Top.Start) / (2. * Axis.X), 200., Top.Thickness * .5);
		const FVector Center = FVector((Top.Start + Top.End) * .5, Y, Top.Z) - Extent.Z * UpAxis;
		auto* Box = BodySupportFixture::AddBox(Player, Center, Extent, Rotation, ECC_Camera);
		Boxes.Add(Box);
		if (!bStairs && Boxes.Num() == 1)
			continue;

		const FVector Half = Box->GetScaledBoxExtent();
		const double Span = Half.X * Axis.X + Half.Z * FMath::Abs(UpAxis.X);
		const double Rise = Half.X * FMath::Abs(Axis.Z);
		// Adjacent hill boxes overlap below their shared top edge.
		const bool bSection = bHill && Boxes.Num() > Count + 1;
		if ((!bSection && Center.X - Span < Last - UE_KINDA_SMALL_NUMBER)
			|| Top.Z < Rise - UE_KINDA_SMALL_NUMBER
			|| (!bStairs && !bSection && Top.Z + Rise > Limit + UE_KINDA_SMALL_NUMBER)
			|| (!(bSection && bPreserveWalkableAngle) && FMath::Abs(Top.Pitch) > Movement->GetWalkableFloorAngle()))
		{
			Error = TEXT("Overlapping boxes, incompatible tilt or out-of-range elevated edge");
			return false;
		}
		Last = Center.X + Span;
	}
	if (Tops[0].Z > 0.)
		Player.SetActorLocation(Player.GetActorLocation() + FVector::UpVector * Tops[0].Z, false, nullptr, ETeleportType::TeleportPhysics);
	return true;
}

FString FSupportTerrain::Layout() const
{
	TArray<FString> Rows;
	for (int32 I = 0; I < Boxes.Num(); ++I)
	{
		const auto& Box = *Boxes[I];
		const FVector Half = Box.GetScaledBoxExtent();
		const FVector Center = Box.GetComponentLocation();
		const FVector Top = Center + Box.GetUpVector() * Half.Z;
		const FVector Axis = Box.GetForwardVector() * Half.X;
		const double Width = Axis.X + Half.Z * FMath::Abs(Box.GetUpVector().X);
		Rows.Add(FString::Printf(TEXT("{\"id\":%d,\"x0\":%.12g,\"x1\":%.12g,\"z0\":%.12g,\"z1\":%.12g,")
			TEXT("\"left\":%.12g,\"right\":%.12g,\"y\":%.12g,\"pitch\":%.12g,\"extent\":[%.12g,%.12g,%.12g]}"),
			I, Top.X - Axis.X, Top.X + Axis.X, Top.Z - Axis.Z, Top.Z + Axis.Z, Center.X - Width, Center.X + Width,
			Top.Y, Box.GetComponentRotation().Pitch, Half.X, Half.Y, Half.Z));
	}
	return TEXT("[") + FString::Join(Rows, TEXT(",")) + TEXT("]");
}

void FSupportTerrain::Freeze()
{
	bAnnotate = false;
	for (auto& Leg : Marks)
	{
		int32 Land = INDEX_NONE;
		int32 Lift = INDEX_NONE;
		for (int32 I = 1; I < Leg.Num(); ++I)
		{
			if (Leg[I].bContact && !Leg[I-1].bContact)
			{
				Land = I;
				Leg[I].Event = 1;
				if (!bHill && Lift != INDEX_NONE)
					for (int32 J = Lift; J < I; ++J)
						Leg[J].Fade = FMath::SmoothStep(0., double(I - Lift), double(I - J));
			}
			else if (!Leg[I].bContact && Land != INDEX_NONE)
			{
				Lift = I;
				while (Lift > Land + 1 && Leg[Lift-1].Lift > Leg[Lift-2].Lift)
					--Lift;
				Leg[Lift].Event = 2;
				Land = INDEX_NONE;
			}
		}
		// On the mixed course, cadence varies across the route. Apply the isolated
		// slope rule per complete cycle. Keep the original events for clipped cycles.
		const int32 Begin = FMath::Max(0, -First);
		if (!bHill || !Leg.IsValidIndex(Begin))
			continue;
		int32 Peak = Begin;
		for (int32 I = Begin + 1; I < Leg.Num(); ++I)
			if (Leg[I].Lift > Leg[Peak].Lift)
				Peak = I;
		int32 Boundary = INDEX_NONE;
		for (int32 I = Begin + 1; I < Leg.Num(); ++I)
		{
			if (!FAnchoredSlopeTrial::Crossed(Leg[I - 1].Phase, Leg[I].Phase, Leg[Peak].Phase))
				continue;
			const int32 Start = Boundary;
			Boundary = I;
			if (Start == INDEX_NONE || Leg[Start].bContact || Leg[I].bContact)
				continue;
			if (!FStepMarks::MainContact(Start, I, [&](int32 J) { return Leg[J].Lift; },
				[&](int32 J) { return Leg[J].bContact; }, Land, Lift))
				continue;
			for (int32 J = Start + 1; J <= I; ++J)
				Leg[J].Event = J == Land ? 1 : J == Lift ? 2 : 0;
		}
	}
}

FVector FSupportTerrain::BoxShift(const FAnchoredSlopeTrial& Trial, int32 Side, const FVector& Ball, double Alpha) const
{
	if (Trial.Frame == MIN_int32 || bAnnotate || !Marks[Side].IsValidIndex(Trial.Frame - First))
		return FVector::ZeroVector;
	const auto& Mark = Marks[Side][Trial.Frame - First];
	const auto& Foot = Trial.Feet[Side];
	if (Mark.Event == 1)
		return FVector::ZeroVector;
	if (Foot.bStance && Mark.Event != 2)
		return Foot.InputAtLand - Ball;
	if (Trial.bDirectXY)
		return FVector::ZeroVector;
	if (Trial.bSmoothTransfer && Trial.bApplied && Mark.Event == 2)
		return Foot.LastBall - Ball;
	return Foot.Correction * (1. - Alpha) * Mark.Fade;
}

int32 FSupportTerrain::Trace(const ACharacter& Player, const FVector& XY, double Base, double& Z, int32& Edge) const
{
	Edge = INDEX_NONE;
	FHitResult Hit;
	const FCollisionQueryParams Query(SCENE_QUERY_STAT(SupportTerrain), false, &Player);
	if (!Player.GetWorld()->LineTraceSingleByChannel(Hit, FVector(XY.X, XY.Y, Base + Up),
		FVector(XY.X, XY.Y, Base - Down), ECC_Visibility, Query))
		return INDEX_NONE;
	const int32 ID = Boxes.IndexOfByKey(Cast<UBoxComponent>(Hit.GetComponent()));
	if (ID == INDEX_NONE || !Hit.IsValidBlockingHit())
		return INDEX_NONE;
	if (Hit.ImpactNormal.Equals(Boxes[ID]->GetUpVector(), UE_KINDA_SMALL_NUMBER)
		&& Player.GetCharacterMovement()->IsWalkable(Hit))
	{
		Z = Hit.ImpactPoint.Z;
		return ID;
	}
	// A tilted end can occlude the floor. Its height is useful for swing clearance only.
	if (Hit.ImpactNormal.Z > UE_SMALL_NUMBER
		&& FMath::Abs(Hit.ImpactNormal | Boxes[ID]->GetForwardVector()) >= 1. - UE_KINDA_SMALL_NUMBER)
	{
		Edge = ID;
		Z = Hit.ImpactPoint.Z;
	}
	return INDEX_NONE;
}

bool FSupportTerrain::Prepare(FAnchoredSlopeTrial& Trial, const ACharacter& Player, bool bReset, FLegSweep* Sweeps, FLegsIKData& Result)
{
	const auto& Floor = Player.GetCharacterMovement()->CurrentFloor;
	FloorID = Boxes.IndexOfByKey(Cast<UBoxComponent>(Floor.HitResult.GetComponent()));
	const bool bFloor = Floor.IsWalkableFloor() && FloorID != INDEX_NONE;
	bGrounded = Result.GroundedReachFraction.IsSet();
	Trial.PlaneZ = bFloor ? Floor.HitResult.ImpactPoint.Z : Trial.BaseZ;
	const double Travel = bGrounded ? 0. : Trial.BaseZ - LastBase;
	View = bReset || !View.IsSet() ? Trial.PlaneZ : FMath::Lerp(*View + Travel, Trial.PlaneZ, Sweeps[0].BodyAlpha);
	LastBase = Trial.BaseZ;
	Result.ViewSupportZ = *View;
	Sweeps[0].RequestedViewZ = Sweeps[1].RequestedViewZ = Trial.PlaneZ;
	Index = INDEX_NONE;
	Reason = 1;
	if (Trial.Frame == MIN_int32)
		return false;
	if (bAnnotate)
	{
		if (Marks[0].IsEmpty())
			First = Trial.Frame;
		for (int32 Side = 0; Side < 2; ++Side)
			Marks[Side].Add(FMark{Sweeps[Side].Lift, Sweeps[Side].bAnimatedContact, 0, 1., Trial.Phase});
		Reason = 8;
		return false;
	}

	Index = Trial.Frame - First;
	if (!Marks[0].IsValidIndex(Index))
		return false;
	Reason = !bGrounded || !bFloor ? 3 : Trial.Phase < 0. ? 2 : 0;
	for (int32 Side = 0; Side < 2; ++Side)
	{
		const auto& Mark = Marks[Side][Index];
		auto& Foot = Trial.Feet[Side];
		auto& Sweep = Sweeps[Side];
		SweepID[Side] = Boxes.IndexOfByKey(Cast<UBoxComponent>(Sweep.Hit.GetComponent()));
		SweepNormalZ[Side] = Sweep.Hit.ImpactNormal.Z;
		if (!Sweep.Hit.bBlockingHit)
			SweepState[Side] = ESweep::Miss;
		else if (Sweep.Hit.bStartPenetrating)
			SweepState[Side] = ESweep::Overlap;
		else if (SweepID[Side] == INDEX_NONE)
			SweepState[Side] = ESweep::UnknownBox;
		else if (!Player.GetCharacterMovement()->IsWalkable(Sweep.Hit))
			SweepState[Side] = ESweep::Unwalkable;
		else
			SweepState[Side] = Sweep.Bottom.IsSet() ? ESweep::Accepted : ESweep::OutsideRange;
		Foot.bLand = Mark.Event == 1;
		Foot.bLift = Mark.Event == 2;
		if (Foot.bLand || Foot.bLift)
		{
			Foot.Anchor.Reset();
			Foot.bStance = Foot.bLand;
		}
		if (Foot.bLand)
		{
			Foot.InputAtLand = Foot.Ball;
			Foot.LandPhase = Trial.Phase;
		}
		if (Trial.TraceMode != FAnchoredSlopeTrial::ETrace::Control)
		{
			// A side hit supplies clearance only. Keep the last filtered load while it occludes the floor.
			const bool bTop = SweepState[Side] == ESweep::Accepted;
			const bool bEdge = SweepState[Side] == ESweep::Unwalkable;
			Surface[Side] = bTop ? SweepID[Side] : INDEX_NONE;
			EdgeID[Side] = bEdge ? SweepID[Side] : INDEX_NONE;
			const double HalfZ = Sweep.Rotation.UnrotateVector(FVector::UpVector).GetAbs() | Sweep.Extent;
			SurfaceZ[Side] = bEdge ? Sweep.Hit.Location.Z - HalfZ : Sweep.Bottom.Get(0.);
			SupportZ[Side] = bTop ? SurfaceZ[Side] : (Trial.bApplied ? Foot.Ground : Trial.PlaneZ);
			Foot.BoxFloor = SurfaceZ[Side];
			// Keep the stance and reach rules in both trials. Only the locked foot retains a world point.
			if (Trial.bFollowPose)
				Foot.Anchor.Reset();
			if (Foot.bStance && !Foot.Anchor.IsSet() && bTop && bGrounded)
				Foot.Anchor = FVector(FVector2D(Trial.bFollowPose ? Foot.Ball : Foot.InputAtLand), Foot.BoxFloor);
			if (!Reason && !bTop && !bEdge)
				Reason = 4;
			continue;
		}
		FVector Aim = Foot.Anchor.Get(Foot.Ball);
		if (!Foot.bStance)
		{
			Foot.Correction *= 1. - Sweep.FootAlpha;
			Aim += Foot.Correction * Mark.Fade;
		}
		SurfaceZ[Side] = 0.;
		++Trial.RayCount[Side];
		Surface[Side] = Trace(Player, Aim, Trial.BaseZ, SurfaceZ[Side], EdgeID[Side]);
		const bool bSwingEdge = EdgeID[Side] != INDEX_NONE && !Foot.bStance && Trial.bApplied;
		SupportZ[Side] = bSwingEdge ? Foot.Ground : SurfaceZ[Side];
		if (Surface[Side] != INDEX_NONE && Foot.bLand && bGrounded)
			Foot.Anchor = FVector(Aim.X, Aim.Y, SurfaceZ[Side]);
		if (Foot.Anchor.IsSet())
		{
			Aim = *Foot.Anchor;
			Foot.Correction = Aim - Foot.Ball;
			Foot.Correction.Z = 0.;
		}
		else
			Aim.Z = SurfaceZ[Side] + FMath::Max(0., Sweep.Lift);
		Foot.Target = Aim - Foot.Geometry.AnkleToSole;
		if (!Reason)
		{
			// A corner can catch the ankle box beside a valid sole or a stationary world anchor.
			// Only the vertical trace at Aim can supply that point's walkable height.
			if (SweepState[Side] != ESweep::Accepted && SweepState[Side] != ESweep::Unwalkable)
				Reason = 4;
			else if (Surface[Side] == INDEX_NONE && !bSwingEdge)
				Reason = 5;
			else if (Foot.bStance && !Foot.Anchor.IsSet())
				Reason = 7;
		}
	}
	if (!Reason && (Result.bTerrainSuspended || FMath::Abs(SurfaceZ[0] - SurfaceZ[1]) > Split))
		Reason = 6;
	return Reason == 0;
}

FString FSupportTerrain::Columns()
{
	return TEXT(",surface,surfacez,sweepid,floorid,reason,reference,annotation,grounded,sweepstate,sweepnz,edgeid");
}

FString FSupportTerrain::Sample(int32 Side) const
{
	const auto& Leg = Marks[Side];
	const FMark Mark = Leg.IsValidIndex(Index) ? Leg[Index] : FMark{};
	return FString::Printf(TEXT(",%d,%.9f,%d,%d,%d,%.17g,%d,%d,%d,%.9f,%d"),
		Surface[Side], SurfaceZ[Side], SweepID[Side], FloorID, Reason, Mark.Lift, Mark.Event, int32(bGrounded),
		int32(SweepState[Side]), SweepNormalZ[Side], EdgeID[Side]);
}

bool FSupportTerrain::Check(FAutomationTestBase& Test)
{
	FSupportTerrain Course;
	Course.Count = 12;
	Course.Height = FVector2D(5., 35.);
	Course.Depth = FVector2D(30., 70.);
	Course.Gap = FVector2D(10., 90.);
	Course.Tilt = FVector2D(-30., 30.);
	Test.TestTrue(TEXT("Seeded obstacle bounds"), Course.Generate(45., 44., 150));
	const auto Initial = Course.Tops;
	Course.Generate(45., 44., 150);
	bool Positive = false;
	bool Negative = false;
	for (int32 I = 1; I < Course.Tops.Num(); ++I)
	{
		const auto& Top = Course.Tops[I];
		Positive |= Top.Pitch > 0.;
		Negative |= Top.Pitch < 0.;
		const double Rise = (Top.End - Top.Start) * .5 * FMath::Abs(FMath::Tan(FMath::DegreesToRadians(Top.Pitch)));
		Test.TestTrue(TEXT("Both top edges within allowed span"), Top.Z >= Rise && Top.Z + Rise <= 45.);
		Test.TestEqual(TEXT("Same seed and gap"), Top.Start, Initial[I].Start);
	}
	Test.TestTrue(TEXT("Signed surfaces"), Positive && Negative);
	FSupportTerrain Hill = Course;
	Hill.bHill = true;
	// A secondary contact and an in-band ripple must not create another stance.
	const double Heights[] = {2., 4., .8, 2., .7, -1., .4, .3, .7, 2., 3., .2};
	for (int32 I = 0; I < UE_ARRAY_COUNT(Heights); ++I)
		Hill.Marks[0].Add({Heights[I], Heights[I] <= 1., 0, 1., (I % 9) / 9.});
	Hill.Freeze();
	for (int32 I = 1; I < Hill.Marks[0].Num(); ++I)
		Test.TestEqual(TEXT("One main contact and a low swing"), Hill.Marks[0][I].Event,
			I == 4 || I == 11 ? 1 : I == 6 ? 2 : 0);
	Test.TestFalse(TEXT("Reject empty hill sections"), Hill.Generate(45., 45., 150));
	Hill.SectionLength = 300.;
	if (!Test.TestTrue(TEXT("Generated hill and level exit"), Hill.Generate(45., 45., 150)
		&& Hill.Tops.Num() == Hill.Count + 21))
		return false;
	for (int32 I = 1; I <= Hill.Count; ++I)
		Test.TestEqual(TEXT("Same obstacles before the hill"), Hill.Tops[I].Start, Initial[I].Start);
	double X = Hill.Tops[0].End;
	double Elevation = 0.;
	for (int32 I = 0; I < 19; ++I)
	{
		const auto& Top = Hill.Tops[Hill.Count + 1 + I];
		const int32 Pitch = I < 9 ? 5 * (I + 1) : I == 9 ? 0 : 5 * (I - 19);
		const double Rise = Hill.SectionLength * FMath::Tan(FMath::DegreesToRadians(double(Pitch)));
		Test.TestTrue(TEXT("Continuous hill grade"), Top.Pitch == Pitch
			&& Top.Start == X
			&& Top.End == X + Hill.SectionLength
			&& FMath::IsNearlyEqual(Top.Z - .5 * Rise, Elevation));
		X = Top.End;
		Elevation = Top.Z + .5 * Rise;
	}
	Test.TestTrue(TEXT("Return to the starting elevation"), FMath::IsNearlyZero(Elevation)
		&& Hill.Tops.Last().Start == X
		&& Hill.Tops.Last().Z == 0.
		&& Hill.EndX == X + Hill.SectionLength);
	++Course.Seed;
	Test.TestTrue(TEXT("Different seed changes course"), Course.Generate(45., 44., 150)
		&& Course.Tops[1].Start != Initial[1].Start);
	Course.Tilt = FVector2D(44., 44.);
	Course.Depth = FVector2D(90., 90.);
	Test.TestFalse(TEXT("Reject impossible tilted edge"), Course.Generate(45., 44., 150));
	Course.Tilt = FVector2D::ZeroVector;
	Course.Height = FVector2D(45., 45.);
	Test.TestTrue(TEXT("Allow inclusive height"), Course.Generate(45., 44., 150));
	Test.TestFalse(TEXT("Reject exceeding step height"), Course.Generate(44.99, 44., 150));
	Course.bStairs = true;
	Course.bDown = true;
	Test.TestTrue(TEXT("Descending entry above level exit"), Course.Generate(45., 44., 150)
		&& Course.Tops[0].Z == 45. * Course.Count && Course.Tops.Last().Z == 0.);

	auto& Leg = Course.Marks[0];
	for (double Z : {0., 2., 0.8, 0., 0.1, 0.9, 2., 3., 0.4})
		Leg.Add(FMark{Z, Z <= 1.});
	Course.Freeze();
	Test.TestTrue(TEXT("Ignore clipped entry, land, release at first rise, fade to the next landing"),
		Leg[1].Event == 0
		&& Leg[2].Event == 1
		&& Leg[4].Event == 2
		&& Leg[6].Fade == .5
		&& Leg[8].Event == 1);
	return !Test.HasAnyErrors();
}

#endif
