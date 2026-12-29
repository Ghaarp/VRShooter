// Fill out your copyright notice in the Description page of Project Settings.

#pragma once

#include "CoreMinimal.h"
#include "FullBodyCRStructs.generated.h"

struct FLegIKGeometry
{
	FVector Hip = FVector::ZeroVector;
	FVector AnkleToSole = FVector::ZeroVector;
	double UpperLength = 0.;
	double LowerLength = 0.;
	double NominalTraceLength = 0.;
};

struct FFootSupportTargets
{
	TOptional<FVector> LeftAnkle;
	TOptional<FVector> RightAnkle;
	bool bLeftPrimary = false;
};

USTRUCT(BlueprintType)
struct FSocketParams
{
	GENERATED_BODY()
public:

	UPROPERTY()
	FTransform FootLocalTransform;

	UPROPERTY()
	FTransform FootWorldTransform;

	UPROPERTY()
	FTransform CalfLocalTransform;

	UPROPERTY()
	FTransform CalfWorldTransform;

	TOptional<FLegIKGeometry> Geometry;
};

USTRUCT(BlueprintType)
struct FIKParams
{
	GENERATED_BODY()

public:

	UPROPERTY()
	FTransform MeshTransform;

	// Body IK
	UPROPERTY()
	FSocketParams LeftFoot;

	UPROPERTY()
	FSocketParams RightFoot;

	UPROPERTY()
	FTransform PelvisLocal;

	UPROPERTY()
	FTransform PelvisWorld;

	UPROPERTY()
	float BodyBalance = 0.f;

	float Stride = 0.f;
	// Valid only during the current mesh-owned pose evaluation.
	const class ULocomotionAnimation* SupportAnimation = nullptr;
	bool bHasMovementPhase = false;
	TOptional<double> PreviousSoleZ[2];
	bool bUseFlatBodyPolicy = false;
	bool bResetLegInterpolation = false;
	TOptional<double> AnimatedRootZ;

	// Hands IK
	UPROPERTY()
	FTransform LeftClavicleTransform;

	UPROPERTY()
	FTransform RightClavicleTransform;
};

struct FPelvisTravel
{
	double MinZ;
	double MaxZ;
	double Weight;
#if WITH_DEV_AUTOMATION_TESTS
	double RetainedTorsoZ = 0.;
#endif

	double Constrain(double DeltaZ, double Fraction = 1.) const
	{
#if WITH_DEV_AUTOMATION_TESTS
		DeltaZ -= RetainedTorsoZ;
#endif
		return FMath::Lerp(DeltaZ, FMath::Clamp(DeltaZ, MinZ * Fraction, MaxZ * Fraction), Weight);
	}
};

USTRUCT(BlueprintType)
struct FLegsIKData
{
	GENERATED_BODY()

public:
	UPROPERTY(BlueprintReadWrite)
	FTransform LeftFootTransform;

	UPROPERTY(BlueprintReadWrite)
	FTransform LeftFootPole;

	UPROPERTY(BlueprintReadWrite)
	FTransform RightFootTransform;

	UPROPERTY(BlueprintReadWrite)
	FTransform RightFootPole;

	UPROPERTY(BlueprintReadWrite)
	FTransform RootTransform;

	FFootSupportTargets Support;
	TOptional<double> GroundedReachFraction;
	TOptional<double> ViewSupportZ;
	TOptional<FPelvisTravel> PelvisTravel;
	double PreviousHeightWeight = 0.;
	// Fraction of the previous correction still fading after the dominant ankle released.
	double ReleaseFraction = 0.;
	double SwingReachBand = 0.;
	double RequestedSupportZ = 0.;
	bool bTerrainSuspended = false;
#if WITH_DEV_AUTOMATION_TESTS
	TOptional<FVector2D> AnchoredXY[2];
#endif
};

USTRUCT()
struct FHandsIKData
{
	GENERATED_BODY()

public:

	UPROPERTY()
	FTransform LeftHandTransform = FTransform::Identity;

	UPROPERTY()
	FTransform RightHandTransform = FTransform::Identity;

	UPROPERTY()
	FQuat LeftClavicleRotation = FQuat::Identity;

	UPROPERTY()
	FQuat RightClavicleRotation = FQuat::Identity;
};

USTRUCT()
struct FHandsAndSpineIKData : public FHandsIKData
{
	GENERATED_BODY()

	UPROPERTY()
	FQuat SpineRotation = FQuat::Identity;
};
