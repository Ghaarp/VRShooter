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

	double Constrain(double DeltaZ) const
	{
		return FMath::Lerp(DeltaZ, FMath::Clamp(DeltaZ, MinZ, MaxZ), Weight);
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
	double RequestedSupportZ = 0.;
	bool bTerrainSuspended = false;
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
