// Fill out your copyright notice in the Description page of Project Settings.

#pragma once

#include "CoreMinimal.h"
#include "UObject/Interface.h"
#include "Animation/UE5Skeleton/ControlRig/FullBodyCRStructs.h"
#include "HandsIKCalculator.generated.h"

// This class does not need to be modified.
UINTERFACE(MinimalAPI)
class UHandsIKCalculator : public UInterface
{
	GENERATED_BODY()
};

/**
 * 
 */
class VRSHOOTER_API IHandsIKCalculator
{
	GENERATED_BODY()

public:

	virtual FHandsAndSpineIKData CalculateHandsAndSpineIK(FIKParams& IKParams) PURE_VIRTUAL(IHandsIKCalculator::CalculateHandsAndSpineIK, return FHandsAndSpineIKData(); );
	virtual FHandsIKData CalculateHandsIK(FIKParams& IKParams) PURE_VIRTUAL(IHandsIKCalculator::CalculateHandsIK, return FHandsIKData(););

};
