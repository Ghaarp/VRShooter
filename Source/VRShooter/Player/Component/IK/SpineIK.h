#pragma once

#include "CoreMinimal.h"

struct FSpineIKSettings
{
	float MaxHandLength;
	float MaxSpineAngle;
	int32 SpineSections;
	float InterpolationSpeed;

	FQuat UpdateRotation(FQuat PreviousRotation, const FTransform& MeshTransform,
		const FVector& LeftHand, const FVector& RightHand, float MeshToCapsuleYaw, float DeltaTime) const;
};
