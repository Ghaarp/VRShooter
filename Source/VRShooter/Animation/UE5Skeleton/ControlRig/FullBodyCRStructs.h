// Fill out your copyright notice in the Description page of Project Settings.

#pragma once

#include "CoreMinimal.h"
#include "FullBodyCRStructs.generated.h"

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

	bool bConstrainViewHeight = false;
	TOptional<double> SupportReferenceZ;

	// Hands IK
	UPROPERTY()
	FTransform LeftClavicleTransform;

	UPROPERTY()
	FTransform RightClavicleTransform;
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

	double TerrainViewOffset = 0.;
	bool bLeftPlanted = false;
	bool bRightPlanted = false;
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
