// Fill out your copyright notice in the Description page of Project Settings.

#include "Player/Component/IK/BodyIKHelper.h"
#include "Player/Component/IK/Interface/BodyIKCompatible.h"
#include "Player/Component/IK/Interface/HandsIKCompatible.h"
#include "Player/Component/IK/HandsIKHelper.h"
#include "Player/Component/Locomotion/Interface/LocomotionCompatible.h"
#include "Animation/UE5Skeleton/ControlRig/FullBodyCRStructs.h"
#include "Kismet/KismetMathLibrary.h"
#include "Async/Async.h"
#include "DrawDebugHelpers.h"
#include "Engine/World.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"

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

	const auto* Character = Params.bConstrainViewHeight ? Cast<ACharacter>(ActorOwner) : nullptr;
	const auto* SupportMovement = Character ? Character->GetCharacterMovement() : nullptr;
	for (FIKData* Leg : LegsIKData)
	{
		Leg->bIsTraced = TryMakeTrace(MeshLocation, *Leg, Leg == &Right ? 1.f : -1.f, SupportMovement);
		Leg->Offset = CalculateTracedOffset(*Leg);
	}

#if WITH_DEV_AUTOMATION_TESTS
	LastSweeps[0].AnimatedAnkle = MeshTransform.TransformPosition(Left.SourceTransformLocal.GetLocation());
	LastSweeps[1].AnimatedAnkle = MeshTransform.TransformPosition(Right.SourceTransformLocal.GetLocation());
	++LegSolveCount;
#endif

	//disable calc if in air or 1 leg isn't traced
	if (!(Left.bIsTraced && Right.bIsTraced))
		CalculateTargetsNotTraced();
	else
		CalculateTargetsTraced(MeshLocation, Params.BodyBalance);

	InterpolateResults(MeshTransform);
	float ResultRootOffset = ConvertToLocalOffset(Pelvis.Offset, MeshLocation);

	for (FIKData* Leg : LegsIKData)
		FinalizeLegCalculationsByHeight(*Leg, ResultRootOffset, MeshTransform);

	Result.LeftFootTransform = Left.ResultTransformLocal;
	Result.LeftFootPole = Left.CalfDelta;
	Result.RightFootTransform = Right.ResultTransformLocal;
	Result.RightFootPole = Right.CalfDelta;
	if (Params.bConstrainViewHeight)
		CalculateLocalViewSupport(Params, Result);
	else
	{
		TerrainViewOffset = 0.;
		PreviousSupportReferenceZ.Reset();
	}

	MeshLocation.Z = ResultRootOffset;
	Result.RootTransform.SetLocation(MeshLocation);

	Owner->SetIKOffset(ResultRootOffset);

	return Result;
}

void UBodyIKHelper::CalculateLocalViewSupport(const FIKParams& Params, FLegsIKData& Result)
{
	double TargetOffset = 0.;
	if (Params.SupportReferenceZ.IsSet())
	{
		const double Floor = *Params.SupportReferenceZ;
		const double LeftLift = Left.SourceTransformWorld.GetLocation().Z - Left.TracedLocation.Z;
		const double RightLift = Right.SourceTransformWorld.GetLocation().Z - Right.TracedLocation.Z;
		const double ContactBand = GetScaledProperty(TEXT("MinimalFootHeight"));
		Result.bLeftPlanted = Left.bHasWalkableSupport && (!Right.bHasWalkableSupport || LeftLift <= RightLift + ContactBand);
		Result.bRightPlanted = Right.bHasWalkableSupport && (!Left.bHasWalkableSupport || RightLift <= LeftLift + ContactBand);

		if (Result.bLeftPlanted || Result.bRightPlanted)
		{
			// Prefer the surface closest to the movement floor. Alternating gait weights must not move the camera.
			const double LeftOffset = Left.TracedLocation.Z - Floor;
			const double RightOffset = Right.TracedLocation.Z - Floor;
			TargetOffset = Result.bLeftPlanted && (!Result.bRightPlanted || FMath::Abs(LeftOffset) <= FMath::Abs(RightOffset))
				? LeftOffset : RightOffset;
		}

		if (PreviousSupportReferenceZ.IsSet())
		{
			const double FloorDelta = Floor - *PreviousSupportReferenceZ;
			if (FloorDelta * TerrainViewOffset > 0.)
				TerrainViewOffset -= FMath::Sign(FloorDelta) * FMath::Min(FMath::Abs(FloorDelta), FMath::Abs(TerrainViewOffset));
		}
	}

	PreviousSupportReferenceZ = Params.SupportReferenceZ;
	TerrainViewOffset = bInterpolate
		? FMath::FInterpTo(TerrainViewOffset, TargetOffset, GetWorld()->GetDeltaSeconds(), PelvisInterpolationSpeed)
		: TargetOffset;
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
	const UCharacterMovementComponent* SupportMovement)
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

	FVector TraceStart = FVector(BoneLocation.X, BoneLocation.Y, MeshLocation.Z + HalfOffset) +
		BoxRotation.GetRightVector() * GetScaledProperty(FString("TraceOffset")) * FootOrientation;

	FVector TraceEnd = FVector(BoneLocation.X, BoneLocation.Y, MeshLocation.Z - HalfOffset) +
		BoxRotation.GetRightVector() * GetScaledProperty(FString("TraceOffset")) * FootOrientation;

	FVector BoxSize = FVector(GetScaledProperty(FString("XSize")), GetScaledProperty(FString("YSize")), GetScaledProperty(FString("ZSize")));
	FCollisionShape Shape = FCollisionShape::MakeBox(BoxSize);

	FCollisionQueryParams Params = FCollisionQueryParams();
	Params.AddIgnoredActor(ActorOwner);

	FCollisionResponseParams ResponseParams;

	const bool bHit = GetWorld()->SweepSingleByChannel(Result, TraceStart, TraceEnd, BoxRotation, ECollisionChannel::ECC_Visibility, Shape, Params, ResponseParams);
	IKData.bHasWalkableSupport = bHit && SupportMovement && SupportMovement->IsWalkable(Result);
#if WITH_DEV_AUTOMATION_TESTS
	FBodyIKSweepSample& Sample = LastSweeps[&IKData == &Left ? 0 : 1];
	Sample = { FVector::ZeroVector, BoneLocation, TraceStart, TraceEnd, BoxSize, BoxRotation, Result };
#endif
	if (bDrawDebug)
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

void UBodyIKHelper::CalculateTargetsTraced(FVector MeshLocation, float BodyBalance)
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

void UBodyIKHelper::InterpolateResults(FTransform MeshTransform)
{
	float Delta = FMath::Clamp(GetWorld()->GetDeltaSeconds(), 0, 0.04);

	if (bInterpolate)
		Pelvis.Offset = FMath::Lerp(Pelvis.Offset, ConvertToGlobalOffset(Pelvis.TargetOffset, MeshTransform.GetLocation()), Delta * PelvisInterpolationSpeed);
	else
		Pelvis.Offset = ConvertToGlobalOffset(Pelvis.TargetOffset, MeshTransform.GetLocation());

	for (FIKData* Leg : LegsIKData)
	{
		Leg->Offset = ClampLegOffset(Leg->TargetOffset, 
			ConvertToLocalOffset(Pelvis.Offset, MeshTransform.GetLocation())
		);

		Leg->TargetFootTransform.AddToTranslation(FVector(0, 0, Leg->Offset));

		float TargetZ = Leg->TargetFootTransform.GetLocation().Z;
		
		if (bInterpolate)
			Leg->OffsetInterpolated = UKismetMathLibrary::Lerp(Leg->OffsetInterpolated, TargetZ, Delta * FootInterpolationSpeed);
		else
			Leg->OffsetInterpolated = TargetZ;
	}
}

void UBodyIKHelper::FinalizeLegCalculationsByHeight(FIKData& IKData, float ResultPelvisOffset, FTransform MeshTransform)
{
	float Height = ConvertToLocalOffset(IKData.OffsetInterpolated, MeshTransform.GetLocation()) - ResultPelvisOffset;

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

float UBodyIKHelper::CalculateTracedOffset(FIKData& IKData)
{
	FVector TracedLocation = IKData.TracedLocation;
	FVector BoneLocation = IKData.SourceTransformWorld.GetLocation();
	FVector BoneLocationLocal = IKData.SourceTransformLocal.GetLocation();

	return TracedLocation.Z - BoneLocation.Z + 
		FMath::Clamp(BoneLocationLocal.Z * OwnerScaleRatio, 
					 GetScaledProperty("MinimalFootHeight"), 
					 GetScaledProperty("MaxFootOffset"));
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

