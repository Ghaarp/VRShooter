// Fill out your copyright notice in the Description page of Project Settings.

#pragma once

#include "CoreMinimal.h"
#include "UObject/Interface.h"
#include "BodyIKCompatible.generated.h"

// This class does not need to be modified.
UINTERFACE(MinimalAPI)
class UBodyIKCompatible : public UInterface
{
	GENERATED_BODY()
};

/**
 * 
 */
class VRSHOOTER_API IBodyIKCompatible
{
	GENERATED_BODY()

	// Add interface functions to this class. This is the class that will be inherited to implement this interface.
public:

	virtual float GetScaleRatio() const PURE_VIRTUAL(IBodyIKCompatible::GetScaleRatio, return 1.f;);
	virtual FVector GetVelocity() const PURE_VIRTUAL(IBodyIKCompatible::GetVelocity, return FVector::Zero(););
	virtual void SetIKOffset(float Offset) PURE_VIRTUAL(IBodyIKCompatible::SetIKOffset, );
};
