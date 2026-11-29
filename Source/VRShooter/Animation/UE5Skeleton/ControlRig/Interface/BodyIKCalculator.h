// Fill out your copyright notice in the Description page of Project Settings.

#pragma once

#include "CoreMinimal.h"
#include "UObject/Interface.h"
#include "Animation/UE5Skeleton/ControlRig/FullBodyCRStructs.h"
#include "BodyIKCalculator.generated.h"

struct FIKParams;
struct FLegsIKData;

// This class does not need to be modified.
UINTERFACE(MinimalAPI)
class UBodyIKCalculator : public UInterface
{
	GENERATED_BODY()
};

/**
 * 
 */
class VRSHOOTER_API IBodyIKCalculator
{
	GENERATED_BODY()

	// Add interface functions to this class. This is the class that will be inherited to implement this interface.
public:

	virtual FLegsIKData CalculateLegsIK(FIKParams& Params) PURE_VIRTUAL(IBodyIKCalculator::CalculateLegsIK, return FLegsIKData(););
	virtual FQuat CalculateSpineIK(const FTransform& MeshTransform) { return FQuat::Identity; }
};
