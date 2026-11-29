// Fill out your copyright notice in the Description page of Project Settings.


#include "Player/Component/IK/HandsIKHelper.h"
#include "Animation/UE5Skeleton/ControlRig/FullBodyCRStructs.h"
#include "Player/Component/IK/Interface/HandsIKCompatible.h"
#include "Curves/CurveFloat.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"

// Sets default values for this component's properties
UHandsIKHelper::UHandsIKHelper()
{
	PrimaryComponentTick.bCanEverTick = true;	
}


// Called when the game starts
void UHandsIKHelper::BeginPlay()
{
	Super::BeginPlay();

	FillPropertiesMap();

	ActorOwner = GetOwner();
	IHandsIKCompatible* OwnerInterface = Cast<IHandsIKCompatible>(ActorOwner);

	if (!OwnerInterface)
	{
		UE_LOG(LogTemp, Warning, TEXT("Unable to set up owner for Hands IK component."));
		return;
	}
	if (!OwnerInterface->IsTrackedIKEnabled())
		return;

	if (!ClavicleXFunction)
	{
		UE_LOG(LogTemp, Warning, TEXT("ClavicleXFunction curve is missing"));
	}
	
	if (!ClavicleYFunction)
	{
		UE_LOG(LogTemp, Warning, TEXT("ClavicleYFunction curve is missing"));
	}

	if (!ClavicleZFunction)
	{
		UE_LOG(LogTemp, Warning, TEXT("ClavicleZFunction curve is missing"));
	}

	Owner.SetObject(Cast<UObject>(ActorOwner));
	Owner.SetInterface(OwnerInterface);
	
	
}

void UHandsIKHelper::FillPropertiesMap()
{
	PropertiesMap.Add(FString("MaxHandLength"), MaxHandLength);
}

float UHandsIKHelper::GetScaledProperty(FString PropertyName)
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
void UHandsIKHelper::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);

	// ...
}

FHandsAndSpineIKData UHandsIKHelper::CalculateHandsAndSpineIK(FIKParams& IKParams)
{
	FHandsAndSpineIKData Result;

	if (!Owner.GetObject())
		return Result;
	
	UpdateHandsTransform(Result);
	InterpolatedSpineRotation = GetSpineIKSettings().UpdateRotation(
		InterpolatedSpineRotation, IKParams.MeshTransform, Result.LeftHandTransform.GetLocation(),
		Result.RightHandTransform.GetLocation(), Owner->GetMeshToCapsuleYawOffset(), GetWorld()->GetDeltaSeconds());
	Result.SpineRotation = InterpolatedSpineRotation;
	CalculateClaviclesRotation(IKParams, Result);

	return Result;
}

FHandsIKData UHandsIKHelper::CalculateHandsIK(FIKParams& IKParams)
{
	FHandsIKData Result;
	if (Owner.GetInterface())
	{
		UpdateHandsTransform(Result);
		CalculateClaviclesRotation(IKParams, Result);
	}
	return Result;
}

FSpineIKSettings UHandsIKHelper::GetSpineIKSettings()
{
	return { GetScaledProperty(FString("MaxHandLength")), MaxSpineAngle, SpineSections, SpineInterpolationSpeed };
}

void UHandsIKHelper::UpdateHandsTransform(FHandsIKData& Hands)
{
	Hands.LeftHandTransform = GetHandTargetTransform(true);
	Hands.RightHandTransform = GetHandTargetTransform(false);
}

FTransform UHandsIKHelper::GetHandTargetTransform(bool bLeftHand) const
{
	if (!Owner.GetInterface())
		return FTransform::Identity;
	return bLeftHand ? LeftHandOffset * Owner->GetLeftHandSimulatedTransform()
		: RightHandOffset * Owner->GetRightHandSimulatedTransform();
}

void UHandsIKHelper::CalculateClaviclesRotation(FIKParams& IKParams, FHandsIKData& Hands)
{
	Hands.LeftClavicleRotation = CalculateClavicleRotation(IKParams.LeftClavicleTransform, Hands.LeftHandTransform, LeftClavicleAxis, LeftClavicleDeltaAxis, InterpolatedLeftClavicleRotation);
	Hands.RightClavicleRotation = CalculateClavicleRotation(IKParams.RightClavicleTransform, Hands.RightHandTransform, RightClavicleAxis, RightClavicleDeltaAxis, InterpolatedRightClavicleRotation);
}

FQuat UHandsIKHelper::CalculateClavicleRotation(FTransform ClavicleTransform, FTransform HandTransform, FVector ClavicleAxis, FVector ClavicleDeltaAxis, FQuat& InterpolatedRotation)
{
	if (!ClavicleXFunction || !ClavicleYFunction || !ClavicleZFunction)
		return InterpolateRotation(InterpolatedRotation, FQuat::Identity, ClaviclesInterpolationSpeed);

	float pMaxHandLength = GetScaledProperty(FString("MaxHandLength"));
	FVector ClavicleLocation = ClavicleTransform.GetLocation();
	FVector HandLocation = HandTransform.GetLocation();

	FVector HandDelta = (HandLocation - ClavicleLocation) * ClavicleDeltaAxis;

	FVector Angles = FVector(
		ClavicleXFunction->GetFloatValue(HandDelta.X / pMaxHandLength),
		ClavicleYFunction->GetFloatValue(HandDelta.Y / pMaxHandLength) * ClavicleAxis.Y,
		ClavicleZFunction->GetFloatValue(HandDelta.Z / pMaxHandLength));

	float Yaw = FMath::Abs(Angles.X) > FMath::Abs(Angles.Y) ? Angles.X : Angles.Y;
	FRotator ClavicleRotation = FRotator::ZeroRotator;
	ClavicleRotation.Yaw = Yaw * ClavicleAxis.X;
	ClavicleRotation.Pitch = Angles.Z * ClavicleAxis.Z;

	return InterpolateRotation(InterpolatedRotation, ClavicleRotation.Quaternion(), ClaviclesInterpolationSpeed);
}

FQuat UHandsIKHelper::InterpolateRotation(FQuat& InterpolatedRotation, const FQuat& TargetRotation, float InterpolationSpeed) const
{
	const float Alpha = FMath::Clamp(GetWorld()->GetDeltaSeconds() * InterpolationSpeed, 0.f, 1.f);
	InterpolatedRotation = FMath::Lerp(InterpolatedRotation, TargetRotation, Alpha).GetNormalized();
	return InterpolatedRotation;
}

