// Fill out your copyright notice in the Description page of Project Settings.

#include "Player/Component/IK/BodyIKHelper.h"
#include "Player/Component/IK/Interface/BodyIKCompatible.h"
#include "Player/Component/IK/Interface/HandsIKCompatible.h"
#include "Player/Component/IK/HandsIKHelper.h"
#include "Player/Component/Locomotion/Interface/LocomotionCompatible.h"
#include "Player/Component/Locomotion/VRLocomotionSettings.h"
#include "Player/FlatScreenPlayer.h"
#include "Animation/UE5Skeleton/ControlRig/BodyRigSupport.h"
#include "Animation/UE5Skeleton/ControlRig/FullBodyCRStructs.h"
#include "Kismet/KismetMathLibrary.h"
#include "Async/Async.h"
#include "DrawDebugHelpers.h"
#include "Engine/World.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"

namespace
{
	bool HasGroundSupport(const ACharacter* Character, const UCharacterMovementComponent* Movement)
	{
		if (!Movement)
			return false;
		if (Character->GetLocalRole() != ROLE_SimulatedProxy)
			return Movement->IsMovingOnGround();

		// Inferred movement on a proxy can temporarily disagree with the authoritative mode.
		TEnumAsByte<EMovementMode> Mode;
		TEnumAsByte<EMovementMode> GroundMode;
		uint8 CustomMode;
		Movement->UnpackNetworkMovementMode(Character->GetReplicatedMovementMode(), Mode, CustomMode, GroundMode);
		return Mode == MOVE_Walking || Mode == MOVE_NavWalking;
	}

	double ProjectSupportHeight(const FVector& Position, const FVector& Surface, const FVector& Normal)
	{
		return Position.Z - FVector::DotProduct(Normal, Position - Surface) / Normal.Z;
	}

	TOptional<FVector> FindWalkableAnkle(const FIKData& Foot, const FSocketParams& Source)
	{
		if (!Foot.bHasWalkableSupport || !Source.Geometry.IsSet() || Foot.SupportNormal.Z <= UE_SMALL_NUMBER)
			return {};

		const FVector Ankle = Foot.SourceTransformWorld.GetLocation();
		const double Reach = Source.Geometry->UpperLength + Source.Geometry->LowerLength;
		if (FVector::DistSquared2D(Source.Geometry->Hip, Ankle) > FMath::Square(Reach))
			return {};

		const FVector Sole = Ankle + Source.Geometry->AnkleToSole;
		FVector Target = Ankle;
		Target.Z = ProjectSupportHeight(Sole, Foot.TracedLocation, Foot.SupportNormal) - Source.Geometry->AnkleToSole.Z;
		return Target.ContainsNaN() ? TOptional<FVector>() : TOptional<FVector>(Target);
	}
}

// Sets default values for this component's properties
UBodyIKHelper::UBodyIKHelper()
{
	// Set this component to be initialized when the game starts, and to be ticked every frame.  You can turn these features
	// off to improve performance if you don't need them.
	PrimaryComponentTick.bCanEverTick = true;

	// ...
}

// Called when the game starts
void UBodyIKHelper::BeginPlay()
{
	Super::BeginPlay();

	ActorOwner = GetOwner();
	IBodyIKCompatible* OwnerInterface = Cast<IBodyIKCompatible>(ActorOwner);
	if (OwnerInterface)
	{
		Owner.SetObject(Cast<UObject>(ActorOwner));
		Owner.SetInterface(OwnerInterface);
	}

	FillPropertiesMap();

	LegsIKData.SetNum(2); 
	LegsIKData[0] = &Left;
	LegsIKData[1] = &Right;
}

void UBodyIKHelper::FillPropertiesMap()
{
	PropertiesMap.Add(FString("MaxFootOffset"), MaxFootOffset);
	PropertiesMap.Add(FString("MinimalFootHeight"), MinimalFootHeight);
	PropertiesMap.Add(FString("XSize"), XSize);
	PropertiesMap.Add(FString("YSize"), YSize);
	PropertiesMap.Add(FString("ZSize"), ZSize);
	PropertiesMap.Add(FString("TraceOffset"), TraceOffset);
}

float UBodyIKHelper::GetScaledProperty(FString PropertyName)
{
	if (PropertiesMap.Contains(PropertyName))
	{
		auto Value = PropertiesMap.Find(PropertyName);
		//log property name and value
		return *Value * OwnerScaleRatio;
	}

	return 0.0f;
}

// Called every frame
void UBodyIKHelper::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);

	// ...
}

//LEGS IK
FLegsIKData UBodyIKHelper::CalculateLegsIK(FIKParams& Params)
{
	FLegsIKData Result;
	if (!Owner.GetInterface() || !ActorOwner)
		return Result;

	const FTransform MeshTransform = Params.MeshTransform;
	FVector MeshLocation = MeshTransform.GetLocation();

	Pelvis.SourceTransformLocal = Params.PelvisLocal;
	SetupSocket(Left, Params.LeftFoot);
	SetupSocket(Right, Params.RightFoot);

	const auto* Character = Cast<ACharacter>(ActorOwner);
	const auto* SupportMovement = Character ? Character->GetCharacterMovement() : nullptr;
	const bool bGrounded = HasGroundSupport(Character, SupportMovement);
	if (bGrounded)
	{
		const double Percent = GetDefault<UVRLocomotionSettings>()->MaximumLegIKReachPercent;
		Result.GroundedReachFraction = FMath::IsFinite(Percent) && Percent > 0. ? FMath::Min(Percent / 100., 1.) : 1.;
	}
	const bool bDesktop = Cast<AFlatScreenPlayer>(Character) != nullptr;
	const bool bHasDesktopPose = bDesktop && Params.AnimatedRootZ.IsSet()
		&& Params.LeftFoot.Geometry.IsSet() && Params.RightFoot.Geometry.IsSet();
	const bool bLocalDesktopGround = bHasDesktopPose && bGrounded && Character->IsLocallyControlled();
	const bool bDesktopDiscontinuity = bDesktop && PreviousDesktopMeshLocation.IsSet()
		&& FVector::DistSquared(MeshLocation, *PreviousDesktopMeshLocation) > FMath::Square(Character->GetSimpleCollisionHalfHeight());
	if (bDesktop && (Params.bResetLegInterpolation || bDesktopDiscontinuity || !bHasDesktopPose || !DesktopRootCorrection.IsSet()))
	{
		DesktopRootCorrection.Reset();
		bDesktopWasGrounded = false;
		PrimarySupport = PendingSupport = ESupportFoot::None;
		StandingSurfaces.Reset();
	}
	if (!bLocalDesktopGround || !DesktopRootCorrection.IsSet())
	{
		PreviousDesktopFloor.Reset();
		DesktopTerrainResponseUntil = 0.;
	}

	for (FIKData* Leg : LegsIKData)
	{
		const bool bLeft = Leg == &Left;
		Leg->RampAnkleZ.Reset();
		if (bDesktop && !bGrounded)
		{
			Leg->bIsTraced = false;
			Leg->bHasWalkableSupport = false;
			Leg->TracedLocation = Leg->SourceTransformWorld.GetLocation();
			Leg->Offset = 0.f;
#if WITH_DEV_AUTOMATION_TESTS
			LastSweeps[bLeft ? 0 : 1] = {};
#endif
			continue;
		}

		const auto& Geometry = bLeft ? Params.LeftFoot.Geometry : Params.RightFoot.Geometry;
		Leg->bIsTraced = TryMakeTrace(MeshLocation, *Leg, bLeft ? -1.f : 1.f, SupportMovement,
			bGrounded ? Geometry : TOptional<FLegIKGeometry>());
		const double AnimatedHeight = bDesktop ? Leg->SourceTransformWorld.GetLocation().Z - MeshLocation.Z
			: Leg->SourceTransformLocal.GetLocation().Z * OwnerScaleRatio;
		Leg->Offset = CalculateTracedOffset(*Leg, AnimatedHeight);
	}

#if WITH_DEV_AUTOMATION_TESTS
	LastSweeps[0].AnimatedAnkle = MeshTransform.TransformPosition(Left.SourceTransformLocal.GetLocation());
	LastSweeps[1].AnimatedAnkle = MeshTransform.TransformPosition(Right.SourceTransformLocal.GetLocation());
	++LegSolveCount;
#endif

	TOptional<double> LevelFloorZ;
	TOptional<double> DesktopGaitFloorZ;
	if (bLocalDesktopGround)
	{
		const FFindFloorResult& Floor = SupportMovement->CurrentFloor;
		if (Floor.IsWalkableFloor() && FMath::IsNearlyEqual(Floor.HitResult.ImpactNormal.Z, 1.))
		{
			const double Height = Floor.HitResult.ImpactPoint.Z;
			const double Tolerance = GetDefault<UVRLocomotionSettings>()->FootSupportSurfaceTolerance;
			const auto MatchesLevel = [Height, Tolerance](const FIKData& Foot)
			{
				return !Foot.bHasWalkableSupport || (FMath::IsNearlyEqual(Foot.SupportNormal.Z, 1.)
					&& FMath::IsNearlyEqual(Foot.TracedLocation.Z, Height, Tolerance));
			};
			if (MatchesLevel(Left) && MatchesLevel(Right))
				LevelFloorZ = Height;
		}
		if (!LevelFloorZ.IsSet())
		{
			DesktopGaitFloorZ = MeshLocation.Z;
			if (Floor.IsWalkableFloor() && Floor.HitResult.ImpactNormal.Z > UE_SMALL_NUMBER)
				DesktopGaitFloorZ = ProjectSupportHeight(Character->GetActorLocation(), Floor.HitResult.ImpactPoint,
					Floor.HitResult.ImpactNormal);
		}
	}

	const TOptional<double> GaitRootZ = UpdateSupport(Params, bGrounded, DesktopGaitFloorZ, Result);
	if (!GaitRootZ.IsSet())
	{
		if (Left.bIsTraced && Right.bIsTraced)
			CalculateTargetsTraced(Params.BodyBalance);
		else
			CalculateTargetsNotTraced();
	}
#if WITH_DEV_AUTOMATION_TESTS
	LastSweeps[0].SupportAnkle = Result.Support.LeftAnkle;
	LastSweeps[1].SupportAnkle = Result.Support.RightAnkle;
#endif
	InterpolateResults(Params, Result, bDesktop, bGrounded, bLocalDesktopGround, LevelFloorZ, GaitRootZ);
	if (bHasDesktopPose)
	{
		PreviousDesktopMeshLocation = MeshLocation;
		DesktopRootCorrection = Pelvis.Offset - *Params.AnimatedRootZ;
		bDesktopWasGrounded = bGrounded;
	}

	const double ResultRootOffset = MeshTransform.InverseTransformPosition(FVector(MeshLocation.X, MeshLocation.Y, Pelvis.Offset)).Z;

	for (FIKData* Leg : LegsIKData)
		FinalizeLegCalculationsByHeight(*Leg, ResultRootOffset, MeshTransform);

	Result.LeftFootTransform = Left.ResultTransformLocal;
	Result.LeftFootPole = Left.CalfDelta;
	Result.RightFootTransform = Right.ResultTransformLocal;
	Result.RightFootPole = Right.CalfDelta;

	MeshLocation.Z = ResultRootOffset;
	Result.RootTransform.SetLocation(MeshLocation);

	Owner->SetIKOffset(ResultRootOffset);

	return Result;
}

TOptional<double> UBodyIKHelper::UpdateSupport(const FIKParams& Params, bool bGrounded,
	const TOptional<double>& DesktopGaitFloorZ, FLegsIKData& Result)
{
	const auto LeftTarget = bGrounded ? FindWalkableAnkle(Left, Params.LeftFoot) : TOptional<FVector>();
	const auto RightTarget = bGrounded ? FindWalkableAnkle(Right, Params.RightFoot) : TOptional<FVector>();
	const bool bHasSupport = LeftTarget.IsSet() || RightTarget.IsSet();
	const auto* Settings = GetDefault<UVRLocomotionSettings>();
	const auto* Locomotion = Cast<ILocomotionCompatible>(ActorOwner);
	const FVector Velocity = Locomotion ? Locomotion->GetLocomotionVelocity() : ActorOwner->GetVelocity();
	const bool bStationary = Velocity.SizeSquared2D() <= FMath::Square(Settings->FootSupportStationarySpeed);
	if (DesktopGaitFloorZ.IsSet() && !bStationary)
	{
		PrimarySupport = PendingSupport = ESupportFoot::None;
		StandingSurfaces.Reset();
		return SolveDesktopGaitSupport(Params, LeftTarget, RightTarget, *DesktopGaitFloorZ, Result.Support);
	}

	const double Now = GetWorld()->GetTimeSeconds();
	const double Confirmation = Settings->FootSupportConfirmationTime;
	const double SurfaceTolerance = Settings->FootSupportSurfaceTolerance;
	bool bConfirmedStand = false;
	if (bStationary && bHasSupport)
	{
		const FVector2D Surfaces(LeftTarget.IsSet() ? Left.TracedLocation.Z : TNumericLimits<double>::Max(),
			RightTarget.IsSet() ? Right.TracedLocation.Z : TNumericLimits<double>::Max());
		if (!StandingSurfaces.IsSet() || !StandingSurfaces->Equals(Surfaces, SurfaceTolerance))
		{
			StandingSince = Now;
			StandingSurfaces = Surfaces;
		}
		bConfirmedStand = Now - StandingSince >= Confirmation;
	}
	else
		StandingSurfaces.Reset();

	const double Floor = Params.SupportReferenceZ.Get(Params.MeshTransform.GetLocation().Z);
	const double LeftLift = Left.SourceTransformWorld.GetLocation().Z - LeftTarget.Get(FVector::ZeroVector).Z;
	const double RightLift = Right.SourceTransformWorld.GetLocation().Z - RightTarget.Get(FVector::ZeroVector).Z;
	const double ContactBand = GetScaledProperty(TEXT("MinimalFootHeight"));
	const bool bLeftEligible = LeftTarget.IsSet() && (bStationary || LeftLift <= ContactBand);
	const bool bRightEligible = RightTarget.IsSet() && (bStationary || RightLift <= ContactBand);
	const double LeftScore = bStationary ? FMath::Abs(Left.TracedLocation.Z - Floor)
		: FMath::Abs(LeftLift);
	const double RightScore = bStationary ? FMath::Abs(Right.TracedLocation.Z - Floor)
		: FMath::Abs(RightLift);
	const bool bPreferLeft = bLeftEligible && (!bRightEligible || LeftScore <= RightScore);
	const ESupportFoot Preferred = bPreferLeft ? ESupportFoot::Left : (bRightEligible ? ESupportFoot::Right : ESupportFoot::None);
	const bool bPrimaryValid = (PrimarySupport == ESupportFoot::Left && bLeftEligible)
		|| (PrimarySupport == ESupportFoot::Right && bRightEligible);
	if (Preferred != PendingSupport)
	{
		PendingSupport = Preferred;
		PendingSupportSince = Now;
	}
	if (!bPrimaryValid || Now - PendingSupportSince >= Confirmation)
		PrimarySupport = Preferred;

	Result.Support.bLeftPrimary = PrimarySupport == ESupportFoot::Left;
	if (Result.Support.bLeftPrimary || bConfirmedStand)
		Result.Support.LeftAnkle = LeftTarget;
	if (PrimarySupport == ESupportFoot::Right || bConfirmedStand)
		Result.Support.RightAnkle = RightTarget;
	const auto* Character = Cast<ACharacter>(ActorOwner);
	UpdateViewSupport(Params, Character ? Character->GetCharacterMovement() : nullptr, bStationary, Result);
	return {};
}

double UBodyIKHelper::SolveDesktopGaitSupport(const FIKParams& Params, const TOptional<FVector>& LeftTarget,
	const TOptional<FVector>& RightTarget, double FloorZ, FFootSupportTargets& Support)
{
	const double MeshZ = Params.MeshTransform.GetLocation().Z;
	const double PoseRootZ = *Params.AnimatedRootZ;
	const auto SurfaceZ = [FloorZ](const TOptional<FVector>& Target, const FSocketParams& Foot)
	{
		return Target.IsSet() ? Target->Z + Foot.Geometry->AnkleToSole.Z : FloorZ;
	};
	const double LeftZ = SurfaceZ(LeftTarget, Params.LeftFoot);
	const double RightZ = SurfaceZ(RightTarget, Params.RightFoot);
	Left.TargetOffset = LeftTarget.IsSet() ? LeftZ - MeshZ : 0.;
	Right.TargetOffset = RightTarget.IsSet() ? RightZ - MeshZ : 0.;
	const auto& Floor = CastChecked<ACharacter>(ActorOwner)->GetCharacterMovement()->CurrentFloor;
	const FVector FloorNormal = Floor.HitResult.ImpactNormal;
	if (Floor.IsWalkableFloor() && !FMath::IsNearlyEqual(FloorNormal.Z, 1.))
	{
		const double SurfaceTolerance = GetDefault<UVRLocomotionSettings>()->FootSupportSurfaceTolerance;
		const auto KeepAboveRamp = [&](FIKData& Foot, const TOptional<FVector>& Target)
		{
			if (Target.IsSet() && Foot.SupportNormal.Equals(FloorNormal)
				&& FMath::Abs(FVector::DotProduct(FloorNormal, Foot.TracedLocation - Floor.HitResult.ImpactPoint)) <= SurfaceTolerance)
				Foot.RampAnkleZ = Target->Z;
		};
		KeepAboveRamp(Left, LeftTarget);
		KeepAboveRamp(Right, RightTarget);
	}

	const double Balance = FMath::IsFinite(Params.BodyBalance) ? FMath::Clamp(Params.BodyBalance, -1.f, 1.f) : 0.;
	const double RightWeight = RightTarget.IsSet() ? (LeftTarget.IsSet() ? (1. + Balance) / 2. : 1.) : 0.;
	const double PreferredRootZ = FMath::Lerp(LeftZ, RightZ, RightWeight) + DefaultPelvisOffset;
	Pelvis.TargetOffset = PreferredRootZ - MeshZ;
	const double PreferredShift = PreferredRootZ - PoseRootZ;
	const auto LeftReach = BodyRigSupport::FindPelvisReach({LeftTarget, {}, true}, Params.LeftFoot.Geometry, {});
	const auto RightReach = BodyRigSupport::FindPelvisReach({{}, RightTarget, false}, {}, Params.RightFoot.Geometry);

	// The projected surfaces inform the root throughout gait. Pin an ankle only when it is close to its contact.
	const double ContactBand = GetScaledProperty(TEXT("MinimalFootHeight"));
	const bool bLeftAtContact = LeftTarget.IsSet() && Left.SourceTransformWorld.GetLocation().Z - LeftTarget->Z <= ContactBand;
	const bool bRightAtContact = RightTarget.IsSet() && Right.SourceTransformWorld.GetLocation().Z - RightTarget->Z <= ContactBand;
	Support.bLeftPrimary = bLeftAtContact && (!bRightAtContact || RightWeight <= 0.5);
	if (Support.bLeftPrimary)
		Support.LeftAnkle = LeftTarget;
	else if (bRightAtContact)
		Support.RightAnkle = RightTarget;

	return PoseRootZ + FMath::Lerp(LeftReach.ClampToPrimary(PreferredShift), RightReach.ClampToPrimary(PreferredShift), RightWeight);
}

void UBodyIKHelper::UpdateViewSupport(const FIKParams& Params, const UCharacterMovementComponent* Movement, bool bStationary,
	FLegsIKData& Result)
{
	if (!Params.bConstrainViewHeight)
	{
		TerrainViewOffset = 0.;
		TargetTerrainOffset = 0.;
		ViewStandingSurfaces.Reset();
		PreviousSupportReferenceZ.Reset();
		return;
	}

	const auto* Settings = GetDefault<UVRLocomotionSettings>();
	if (Params.SupportReferenceZ.IsSet() && PreviousSupportReferenceZ.IsSet())
	{
		const double FloorDelta = *Params.SupportReferenceZ - *PreviousSupportReferenceZ;
		if (FloorDelta * TerrainViewOffset > 0.)
			TerrainViewOffset -= FMath::Sign(FloorDelta) * FMath::Min(FMath::Abs(FloorDelta), FMath::Abs(TerrainViewOffset));
		if (FMath::Abs(FloorDelta) > Settings->FootSupportSurfaceTolerance)
		{
			TargetTerrainOffset = 0.;
			ViewStandingSurfaces.Reset();
		}
	}

	if (!Params.SupportReferenceZ.IsSet())
		TargetTerrainOffset = 0.;

	if (bStationary && Params.SupportReferenceZ.IsSet() && Params.ViewSupportPose.IsSet())
	{
		const auto& Feet = Params.ViewSupportPose->Feet;
		FIKData Probes[2];
		for (int32 Index = 0; Index < 2; ++Index)
		{
			Probes[Index].SourceTransformWorld = Feet[Index].FootWorldTransform;
			TryMakeTrace(Params.MeshTransform.GetLocation(), Probes[Index], Index == 0 ? -1.f : 1.f, Movement,
				Feet[Index].Geometry, true);
		}

		FFootSupportTargets Support;
		Support.LeftAnkle = FindWalkableAnkle(Probes[0], Feet[0]);
		Support.RightAnkle = FindWalkableAnkle(Probes[1], Feet[1]);
		const double Floor = *Params.SupportReferenceZ;
		const FVector2D Surfaces(Support.LeftAnkle.IsSet() ? Probes[0].TracedLocation.Z : TNumericLimits<double>::Max(),
			Support.RightAnkle.IsSet() ? Probes[1].TracedLocation.Z : TNumericLimits<double>::Max());
		const double Now = GetWorld()->GetTimeSeconds();
		if (!ViewStandingSurfaces.IsSet() || !ViewStandingSurfaces->Equals(Surfaces, Settings->FootSupportSurfaceTolerance))
		{
			ViewStandingSurfaces = Surfaces;
			ViewStandingSince = Now;
		}
		if (Now - ViewStandingSince >= Settings->FootSupportConfirmationTime)
		{
			const double LeftOffset = Surfaces.X - Floor;
			const double RightOffset = Surfaces.Y - Floor;
			Support.bLeftPrimary = Support.LeftAnkle.IsSet()
				&& (!Support.RightAnkle.IsSet() || FMath::Abs(LeftOffset) <= FMath::Abs(RightOffset));
			const double SurfaceOffset = Support.bLeftPrimary ? LeftOffset : (Support.RightAnkle.IsSet() ? RightOffset : 0.);
			const auto Reach = BodyRigSupport::FindPelvisReach(
				Support, Feet[0].Geometry, Feet[1].Geometry, Result.GroundedReachFraction.Get(1.));
			TargetTerrainOffset = Reach.ClampToSupport(SurfaceOffset);
		}
	}
	else
		ViewStandingSurfaces.Reset();

	PreviousSupportReferenceZ = Params.SupportReferenceZ;
	const double Delta = GetWorld()->GetDeltaSeconds();
	const double Step = FMath::Max(1.f, Settings->VRSupportHeightSpeed) * Delta;
	const double Alpha = FMath::Clamp(Delta * PelvisInterpolationSpeed, 0., 1.);
	TerrainViewOffset = bInterpolate
		? TerrainViewOffset + FMath::Clamp((TargetTerrainOffset - TerrainViewOffset) * Alpha, -Step, Step)
		: TargetTerrainOffset;
	Result.TerrainViewOffset = TerrainViewOffset;
}

FQuat UBodyIKHelper::CalculateSpineIK(const FTransform& MeshTransform)
{
	const auto* IKOwner = Cast<IHandsIKCompatible>(ActorOwner);
	if (!IKOwner || !IKOwner->IsTrackedIKEnabled())
		return FQuat::Identity;

	// Existing character assets author spine settings and hand offsets on this component.
	auto* HandSource = ActorOwner->FindComponentByClass<UHandsIKHelper>();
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

void UBodyIKHelper::SetupSocket(FIKData& IKData, FSocketParams& Params)
{
	IKData.SourceTransformWorld = Params.FootWorldTransform;
	IKData.SourceTransformLocal = Params.FootLocalTransform;
	IKData.TargetFootTransform = IKData.SourceTransformWorld;

	IKData.CalfDelta = Params.CalfLocalTransform.GetRelativeTransform(Params.FootLocalTransform);
}

bool UBodyIKHelper::TryMakeTrace(FVector MeshLocation, FIKData& IKData, float FootOrientation,
	const UCharacterMovementComponent* SupportMovement, const TOptional<FLegIKGeometry>& Geometry, bool bTerrainProbe)
{
	FHitResult Result;
	float HalfOffset = GetScaledProperty(FString("MaxFootOffset")) / 2;

	FVector BoneLocation = IKData.SourceTransformWorld.GetLocation();
	FRotator BoxRotationRotator = IKData.SourceTransformWorld.GetRotation().Rotator();

	if (!bUseFootPitchAngle)
		BoxRotationRotator.Pitch = 0.f;
	if (!bUseFootRollAngle)
		BoxRotationRotator.Roll = 0.f;
	if (!bUseFootYawAngle)
		BoxRotationRotator.Yaw = 0.f;

	FQuat BoxRotation = BoxRotationRotator.Quaternion();

	const FVector LateralOffset = bTerrainProbe ? FVector::ZeroVector
		: BoxRotation.GetRightVector() * GetScaledProperty(TEXT("TraceOffset")) * FootOrientation;
	const FVector TraceStart = FVector(BoneLocation.X, BoneLocation.Y, MeshLocation.Z + HalfOffset) + LateralOffset;

	// Lower contacts can become reachable by lowering the pelvis while the capsule stays on the upper surface.
	const double DownwardReach = Geometry.IsSet()
		? FMath::Max(double(HalfOffset), Geometry->UpperLength + Geometry->LowerLength) : HalfOffset;
	const FVector TraceEnd = FVector(BoneLocation.X, BoneLocation.Y, MeshLocation.Z - DownwardReach) + LateralOffset;

	FVector BoxSize = FVector(GetScaledProperty(FString("XSize")), GetScaledProperty(FString("YSize")), GetScaledProperty(FString("ZSize")));
	FCollisionShape Shape = FCollisionShape::MakeBox(BoxSize);

	FCollisionQueryParams Params = FCollisionQueryParams();
	Params.AddIgnoredActor(ActorOwner);

	FCollisionResponseParams ResponseParams;

	// A fixed terrain sample should resolve the surface directly below each reference ankle at a ledge.
	const bool bHit = bTerrainProbe
		? GetWorld()->LineTraceSingleByChannel(Result, TraceStart, TraceEnd, ECC_Visibility, Params, ResponseParams)
		: GetWorld()->SweepSingleByChannel(Result, TraceStart, TraceEnd, BoxRotation, ECC_Visibility, Shape, Params, ResponseParams);
	IKData.bHasWalkableSupport = bHit && SupportMovement && SupportMovement->IsWalkable(Result);
	IKData.SupportNormal = Result.ImpactNormal;
#if WITH_DEV_AUTOMATION_TESTS
	FBodyIKSweepSample& Sample = bTerrainProbe ? LastTerrainProbes[FootOrientation < 0.f ? 0 : 1] : LastSweeps[&IKData == &Left ? 0 : 1];
	Sample = { FVector::ZeroVector, BoneLocation, TraceStart, TraceEnd, bTerrainProbe ? FVector::ZeroVector : BoxSize, BoxRotation, Result };
#endif
	if (bDrawDebug && !bTerrainProbe)
	{
		// Control Rig evaluates on animation workers; line batch buffers belong to the game thread.
		auto DrawTrace = [World = TWeakObjectPtr<UWorld>(GetWorld()), TraceStart, TraceEnd, BoxRotation,
			BoxExtent = Shape.GetBox(), BoxCenter = bHit ? Result.Location : TraceEnd,
			bHit, ImpactPoint = Result.ImpactPoint]()
		{
			if (UWorld* DebugWorld = World.Get(); DebugWorld && !DebugWorld->bIsTearingDown)
			{
				DrawDebugLine(DebugWorld, TraceStart, TraceEnd, FColor::Yellow, false, 0.05f, 0, 0.25f);
				DrawDebugBox(DebugWorld, BoxCenter, BoxExtent, BoxRotation, FColor::Yellow, false, 0.05f, 0, 0.25f);
				if (bHit)
					DrawDebugPoint(DebugWorld, ImpactPoint, 8.f, FColor::Orange, false, 0.05f);
			}
		};
		if (IsInGameThread())
			DrawTrace();
		else
			AsyncTask(ENamedThreads::GameThread, MoveTemp(DrawTrace));
	}
	if (bHit)
	{
		IKData.TracedLocation = Result.ImpactPoint;
		return true;
	}

	IKData.TracedLocation = BoneLocation;

	return false;
}

void UBodyIKHelper::CalculateTargetsNotTraced()
{
	float Offset = 0.f;
	if (Left.bIsTraced)
		Offset = Left.Offset;

	if (Right.bIsTraced)
		Offset = Right.Offset;

	Pelvis.TargetOffset = DefaultPelvisOffset + Offset;

	for (FIKData* Leg : LegsIKData)
	{
		Leg->TargetOffset = Offset;
	}
}

void UBodyIKHelper::CalculateTargetsTraced(float BodyBalance)
{

	float LeftTracedOffset = Left.Offset;
	float RightTracedOffset = Right.Offset;

	const ILocomotionCompatible* Locomotion = Cast<ILocomotionCompatible>(ActorOwner);
	const FVector Velocity = Locomotion ? Locomotion->GetLocomotionVelocity() : ActorOwner->GetVelocity();
	if (Velocity.IsNearlyZero())
		BodyBalance = RightTracedOffset < LeftTracedOffset ? 1.f : -1.f;

	float* MainLegOffsetPointer, * SecondaryLegOffsetPointer, * MainTracedOffset, * SecondaryTracedOffset;

	if (BodyBalance > 0)
	{
		MainLegOffsetPointer = &Right.TargetOffset;
		SecondaryLegOffsetPointer = &Left.TargetOffset;
		MainTracedOffset = &RightTracedOffset;
		SecondaryTracedOffset = &LeftTracedOffset;
	}
	else
	{
		MainLegOffsetPointer = &Left.TargetOffset;
		SecondaryLegOffsetPointer = &Right.TargetOffset;
		MainTracedOffset = &LeftTracedOffset;
		SecondaryTracedOffset = &RightTracedOffset;
	}

	float AbsBodyValue = FMath::Abs(BodyBalance);
	float HalfWay = (*MainTracedOffset + *SecondaryTracedOffset) / 2;
	float PelvisOffsetTemp = (*MainTracedOffset * AbsBodyValue) + (HalfWay * (1.f - AbsBodyValue));
	Pelvis.TargetOffset = DefaultPelvisOffset + PelvisOffsetTemp;

	*MainLegOffsetPointer = *MainTracedOffset;
	*SecondaryLegOffsetPointer = *SecondaryTracedOffset;
}

void UBodyIKHelper::InterpolateResults(const FIKParams& Params, const FLegsIKData& Result, bool bDesktop, bool bGrounded,
	bool bLocalDesktopGround, const TOptional<double>& LevelFloorZ, const TOptional<double>& GaitRootZ)
{
	const FFootSupportTargets& Support = Result.Support;
	const FVector MeshLocation = Params.MeshTransform.GetLocation();
	const float Delta = FMath::Clamp(GetWorld()->GetDeltaSeconds(), 0.f, 0.04f);
	const double PelvisAlpha = bInterpolate ? FMath::Clamp(Delta * PelvisInterpolationSpeed, 0.f, 1.f) : 1.;
	const double PreferredRootZ = ConvertToGlobalOffset(Pelvis.TargetOffset, MeshLocation);

	if (bDesktop && !bGrounded)
	{
		const double PoseRootZ = Params.AnimatedRootZ.Get(MeshLocation.Z);
		Pelvis.Offset = PoseRootZ + FMath::Lerp(DesktopRootCorrection.Get(0.), 0., PelvisAlpha);
	}
	else if (bLocalDesktopGround)
	{
		double TargetZ = PreferredRootZ;
		if (GaitRootZ.IsSet())
			TargetZ = *GaitRootZ;
		else if (LevelFloorZ.IsSet())
			TargetZ = *LevelFloorZ + DefaultPelvisOffset;
		else
		{
			const double PoseRootZ = *Params.AnimatedRootZ;
			const auto Reach = BodyRigSupport::FindPelvisReach(Support, Params.LeftFoot.Geometry, Params.RightFoot.Geometry);
			TargetZ = PoseRootZ + Reach.ClampToSupport(TargetZ - PoseRootZ);
		}
		Pelvis.Offset = InterpolateDesktopRoot(TargetZ, Delta, PelvisAlpha);
	}
	else if (!Params.bConstrainViewHeight && Params.AnimatedRootZ.IsSet())
	{
		const double PoseRootZ = *Params.AnimatedRootZ;
		const double ReachFraction = ActorOwner->GetLocalRole() == ROLE_SimulatedProxy ? Result.GroundedReachFraction.Get(1.) : 1.;
		const auto Reach = BodyRigSupport::FindPelvisReach(Support, Params.LeftFoot.Geometry, Params.RightFoot.Geometry, ReachFraction);
		const double TargetShift = Reach.ClampToSupport(PreferredRootZ - PoseRootZ);
		double FromShift = Pelvis.Offset - PoseRootZ;
		if (bDesktop && !bDesktopWasGrounded)
			FromShift = DesktopRootCorrection.Get(TargetShift);
		const double Shift = FMath::Lerp(FromShift, TargetShift, PelvisAlpha);
		Pelvis.Offset = PoseRootZ + Reach.ClampToPrimary(Shift);
	}
	else
		Pelvis.Offset = FMath::Lerp(double(Pelvis.Offset), PreferredRootZ, PelvisAlpha);

	if (bDesktop)
	{
		const double FootAlpha = bInterpolate ? FMath::Clamp(Delta * FootInterpolationSpeed, 0.f, 1.f) : 1.;
		InterpolateDesktopFeet(Support, MeshLocation.Z, FootAlpha, bGrounded);
		return;
	}

	for (FIKData* Leg : LegsIKData)
	{
		const auto& Contact = Leg == &Left ? Support.LeftAnkle : Support.RightAnkle;
		if (Contact.IsSet())
		{
			Leg->TargetFootTransform.SetLocation(*Contact);
			Leg->OffsetInterpolated = Contact->Z;
			continue;
		}

		Leg->Offset = ClampLegOffset(Leg->TargetOffset, ConvertToLocalOffset(Pelvis.Offset, MeshLocation));
		Leg->TargetFootTransform.AddToTranslation(FVector(0, 0, Leg->Offset));

		float TargetZ = Leg->TargetFootTransform.GetLocation().Z;
		
		if (bInterpolate)
			Leg->OffsetInterpolated = UKismetMathLibrary::Lerp(Leg->OffsetInterpolated, TargetZ, Delta * FootInterpolationSpeed);
		else
			Leg->OffsetInterpolated = TargetZ;
	}
}

double UBodyIKHelper::InterpolateDesktopRoot(double TargetWorldZ, double Delta, double Alpha)
{
	const auto* Character = CastChecked<ACharacter>(ActorOwner);
	const auto& Floor = Character->GetCharacterMovement()->CurrentFloor;
	const auto& Hit = Floor.HitResult;
	const auto* Settings = GetDefault<UVRLocomotionSettings>();
	const double Now = GetWorld()->GetTimeSeconds();
	const double Tolerance = Settings->FootSupportSurfaceTolerance;
	double TerrainDeltaZ = 0.;
	if (Floor.IsWalkableFloor() && Hit.ImpactNormal.Z > UE_SMALL_NUMBER)
	{
		const FVector Sample = Character->GetActorLocation();
		const FVector Normal = Hit.ImpactNormal;
		if (PreviousDesktopFloor.IsSet())
		{
			if (Normal.Equals(PreviousDesktopFloor->GetNormal()) && FMath::Abs(PreviousDesktopFloor->PlaneDot(Hit.ImpactPoint)) <= Tolerance)
				TerrainDeltaZ = ProjectSupportHeight(Sample, Hit.ImpactPoint, Normal)
					- ProjectSupportHeight(PreviousDesktopFloorSample, Hit.ImpactPoint, Normal);
			else
				DesktopTerrainResponseUntil = Now + Settings->FootSupportConfirmationTime;
		}
		PreviousDesktopFloor = FPlane(Hit.ImpactPoint, Normal);
		PreviousDesktopFloorSample = Sample;
	}

	if (!DesktopRootCorrection.IsSet() || Alpha >= 1.)
		return TargetWorldZ;

	// Carry physical travel along a continuous plane separately from pose-driven correction.
	const double FromWorldZ = Pelvis.Offset + TerrainDeltaZ;
	const double Step = (TargetWorldZ - FromWorldZ) * Alpha;
	if (Now < DesktopTerrainResponseUntil)
		return FromWorldZ + Step;
	const double MaxStep = FMath::Max(1.f, Settings->DesktopSupportHeightSpeed) * Delta;
	return FromWorldZ + FMath::Clamp(Step, -MaxStep, MaxStep);
}

void UBodyIKHelper::InterpolateDesktopFeet(const FFootSupportTargets& Support, double MeshZ, double Alpha, bool bGrounded)
{
	for (int32 Index = 0; Index < LegsIKData.Num(); ++Index)
	{
		FIKData& Foot = *LegsIKData[Index];
		FDesktopFootState& State = DesktopFeet[Index];
		const FVector Animated = Foot.SourceTransformWorld.GetLocation();
		const auto& Contact = Index == 0 ? Support.LeftAnkle : Support.RightAnkle;
		const bool bHasContact = Contact.IsSet();

		FVector Target = Contact.Get(Animated);
		if (bGrounded && !bHasContact && Foot.bHasWalkableSupport)
		{
			const double MinimumWorldZ = Pelvis.Offset + DefaultPelvisOffset + (Animated.Z - MeshZ);
			Target.Z = FMath::Max(Animated.Z + Foot.TargetOffset, MinimumWorldZ);
			Foot.Offset = Target.Z - Animated.Z;
		}

		const double TargetWorldZ = Target.Z;
		if (!DesktopRootCorrection.IsSet() || Alpha >= 1.)
		{
			State = {};
			State.AppliedWorldZ = TargetWorldZ;
		}
		else if (!bGrounded)
		{
			State.PoseCorrection = FMath::Lerp(State.PoseCorrection, 0., Alpha);
			State.AppliedWorldZ = TargetWorldZ + State.PoseCorrection;
			State.ContactCorrection = 0.;
		}
		else if (bHasContact != State.bHasContact || !bDesktopWasGrounded)
		{
			State.ContactCorrection = bHasContact ? State.AppliedWorldZ - TargetWorldZ : 0.;
			State.HandoffWeight = 0.;
		}
		else
		{
			// Ramp the response so the first interpolation step after a handoff stays continuous.
			State.HandoffWeight = FMath::Lerp(State.HandoffWeight, 1., Alpha);
			const double Response = Alpha * State.HandoffWeight;
			if (bHasContact)
			{
				State.ContactCorrection = FMath::Lerp(State.ContactCorrection, 0., Response);
				State.AppliedWorldZ = TargetWorldZ + State.ContactCorrection;
			}
			else
				State.AppliedWorldZ = FMath::Lerp(State.AppliedWorldZ, TargetWorldZ, Response);
		}

		State.bHasContact = bHasContact;
		if (Foot.RampAnkleZ.IsSet())
			State.AppliedWorldZ = FMath::Max(State.AppliedWorldZ, *Foot.RampAnkleZ);
		State.PoseCorrection = State.AppliedWorldZ - Animated.Z;
		Foot.TargetFootTransform.SetLocation(Target);
		Foot.OffsetInterpolated = State.AppliedWorldZ;
	}
}

void UBodyIKHelper::FinalizeLegCalculationsByHeight(FIKData& IKData, double RootHeight, const FTransform& MeshTransform)
{
	FVector Target = IKData.TargetFootTransform.GetLocation();
	Target.Z = IKData.OffsetInterpolated;
	const double Height = MeshTransform.InverseTransformPosition(Target).Z - RootHeight;

	FTransform FootLocalTransform = IKData.SourceTransformLocal;
	FVector NewSocketLocation = FootLocalTransform.GetLocation();
	NewSocketLocation.Z = Height;

	FootLocalTransform.SetLocation(NewSocketLocation);
	IKData.ResultTransformLocal = FootLocalTransform;
}

float UBodyIKHelper::ConvertToLocalOffset(float Offset, FVector MeshLocation)
{
	return Offset - MeshLocation.Z;
}

float UBodyIKHelper::ConvertToGlobalOffset(float Offset, FVector MeshLocation)
{
	return MeshLocation.Z + Offset;
}

float UBodyIKHelper::CalculateTracedOffset(const FIKData& IKData, double AnimatedHeight)
{
	return IKData.TracedLocation.Z - IKData.SourceTransformWorld.GetLocation().Z
		+ FMath::Clamp(AnimatedHeight, GetScaledProperty(TEXT("MinimalFootHeight")), GetScaledProperty(TEXT("MaxFootOffset")));
}

float UBodyIKHelper::ClampLegOffset(float Value, float PelvisOffsetValue)
{
	if (Value >= (PelvisOffsetValue + DefaultPelvisOffset))
	{
		return Value;
	}

	return PelvisOffsetValue + DefaultPelvisOffset;

}

//~LEGS IK

