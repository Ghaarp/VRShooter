#include "Player/Component/IK/SpineIK.h"

FQuat FSpineIKSettings::UpdateRotation(FQuat PreviousRotation, const FTransform& MeshTransform,
	const FVector& LeftHand, const FVector& RightHand, float MeshToCapsuleYaw, float DeltaTime) const
{
	const float Alpha = FMath::Clamp(DeltaTime * InterpolationSpeed, 0.f, 1.f);
	FVector ForwardVector = MeshTransform.GetRotation().GetForwardVector();
	ForwardVector.Z = 0.f;
	if (SpineSections <= 0 || ForwardVector.IsNearlyZero())
		return FMath::Lerp(PreviousRotation, FQuat::Identity, Alpha).GetNormalized();

	const FVector HandsMidpoint = (LeftHand + RightHand) * 0.5f;
	FVector SpineDirection = MeshTransform.TransformPosition(HandsMidpoint) - MeshTransform.GetLocation();
	SpineDirection.Z = 0.f;

	const float ForwardYaw = ForwardVector.Rotation().Yaw + MeshToCapsuleYaw;
	float MidpointDegrees = 0.f;
	if (!SpineDirection.IsNearlyZero())
	{
		const float SpineDirectionYaw = SpineDirection.Rotation().Yaw;
		MidpointDegrees = FMath::Clamp(FMath::FindDeltaAngleDegrees(ForwardYaw, SpineDirectionYaw), -MaxSpineAngle, MaxSpineAngle);
	}

	float HandDifferenceDegrees = 0.f;
	if (MaxHandLength > KINDA_SMALL_NUMBER)
	{
		const FVector ForwardInMesh = MeshTransform.InverseTransformVectorNoScale(FRotator(0.f, ForwardYaw, 0.f).Vector());
		const float ForwardDifference = FVector::DotProduct(LeftHand - RightHand, ForwardInMesh);
		HandDifferenceDegrees = FMath::Clamp(ForwardDifference / (0.7 * MaxHandLength), -1.f, 1.f) * MaxSpineAngle;
	}

	const float ResultDegrees = (FMath::Abs(HandDifferenceDegrees) > FMath::Abs(MidpointDegrees)
		? HandDifferenceDegrees : MidpointDegrees) / SpineSections;
	const FQuat TargetRotation = FRotator(0.f, 0.f, -ResultDegrees).Quaternion();
	return FMath::Lerp(PreviousRotation, TargetRotation, Alpha).GetNormalized();
}
