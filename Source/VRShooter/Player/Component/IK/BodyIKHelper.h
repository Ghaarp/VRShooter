// Fill out your copyright notice in the Description page of Project Settings.

#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "Animation/UE5Skeleton/ControlRig/Interface/BodyIKCalculator.h"
#include "BodyIKHelper.generated.h"

class IBodyIKCompatible;
class UCharacterMovementComponent;

#if WITH_DEV_AUTOMATION_TESTS
struct FBodyIKSweepSample
{
	FVector AnimatedAnkle;
	FVector AnkleTarget;
	FVector Start;
	FVector End;
	FVector Extent;
	FQuat Rotation;
	FHitResult Hit;
	TOptional<FVector> SupportAnkle;
};
#endif

USTRUCT()
struct FIKData
{
	GENERATED_BODY()

public:

	UPROPERTY()
	FTransform SourceTransformLocal;

	UPROPERTY()
	FTransform SourceTransformWorld;

	UPROPERTY()
	FTransform CalfDelta;

	UPROPERTY()
	float Offset = 0.f;

	UPROPERTY()
	float TargetOffset = 0.f;

	UPROPERTY()
	bool bIsTraced = false;

	bool bHasWalkableSupport = false;
	FVector SupportNormal = FVector::UpVector;
	TOptional<double> RampAnkleZ;

	UPROPERTY()
	FVector TracedLocation = FVector::ZeroVector;

	UPROPERTY()
	FTransform TargetFootTransform; // World 

	UPROPERTY()
	FTransform FootTransformInterpolated;

	UPROPERTY()
	float OffsetInterpolated = 0.f;

	UPROPERTY()
	FTransform ResultTransformLocal;
};


UCLASS( ClassGroup=(Custom), meta=(BlueprintSpawnableComponent) )
class VRSHOOTER_API UBodyIKHelper : public UActorComponent, public IBodyIKCalculator
{
	GENERATED_BODY()

public:	
	// Sets default values for this component's properties
	UBodyIKHelper();
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

	virtual void FillPropertiesMap();
	float GetScaledProperty(FString PropertyName);
	virtual FLegsIKData CalculateLegsIK(FIKParams& Params) override;
	virtual FQuat CalculateSpineIK(const FTransform& MeshTransform) override;

#if WITH_DEV_AUTOMATION_TESTS
	const FBodyIKSweepSample& GetLastSweep(bool bLeft) const { return LastSweeps[bLeft ? 0 : 1]; }
	const FBodyIKSweepSample& GetLastTerrainProbe(bool bLeft) const { return LastTerrainProbes[bLeft ? 0 : 1]; }
	int32 GetLegSolveCount() const { return LegSolveCount; }
#endif

protected:
	// Called when the game starts
	virtual void BeginPlay() override;

	//Common
	UPROPERTY()
	TScriptInterface<IBodyIKCompatible> Owner;
	
	UPROPERTY()
	AActor* ActorOwner;

	UPROPERTY()
	float OwnerScaleRatio = 1.f;

	UPROPERTY()
	TMap<FString, float> PropertiesMap;

	FQuat InterpolatedSpineRotation = FQuat::Identity;

	//IK Settings
	//Trace
	UPROPERTY(EditDefaultsOnly, Category = "Settings")
	float DefaultPelvisOffset = -2.f;

	UPROPERTY(EditDefaultsOnly, Category = "Settings")
	float MaxFootOffset = 80.f;

	UPROPERTY(EditDefaultsOnly, Category = "Settings")
	float MinimalFootHeight = 8.f;

	UPROPERTY(EditDefaultsOnly, Category = "Settings")
	float XSize = 0.5f;

	UPROPERTY(EditDefaultsOnly, Category = "Settings")
	float YSize = 14.5f;

	UPROPERTY(EditDefaultsOnly, Category = "Settings")
	float ZSize = 5.5f;

	UPROPERTY(EditDefaultsOnly, Category = "Settings")
	float TraceOffset = -8.5f;

	UPROPERTY(EditDefaultsOnly, Category = "Settings")
	bool bUseFootPitchAngle = true;

	UPROPERTY(EditDefaultsOnly, Category = "Settings")
	bool bUseFootYawAngle = true;

	UPROPERTY(EditDefaultsOnly, Category = "Settings")
	bool bUseFootRollAngle = true;

	UPROPERTY(EditDefaultsOnly, Category = "Settings")
	bool bDrawDebug = true;


	//IKInterpolation
	UPROPERTY(EditDefaultsOnly, Category = "Interpolation")
	bool bInterpolate = true;

	UPROPERTY(EditDefaultsOnly, Category = "Interpolation")
	float FootInterpolationSpeed = 10.f;

	UPROPERTY(EditDefaultsOnly, Category = "Interpolation")
	float PelvisInterpolationSpeed = 15.f;

	//Leg IK Calculations
	TArray<FIKData*> LegsIKData;

	UPROPERTY()
	FIKData Pelvis;

	UPROPERTY()
	FIKData Left;

	UPROPERTY()
	FIKData Right;

	void SetupSocket(FIKData& IKData, FSocketParams& Params);
	bool TryMakeTrace(FVector MeshLocation, FIKData& IKData, float FootOrientation,
		const UCharacterMovementComponent* SupportMovement, const TOptional<FLegIKGeometry>& Geometry, bool bTerrainProbe = false);
	float ConvertToLocalOffset(float Offset, FVector MeshLocation);
	float ConvertToGlobalOffset(float Offset, FVector MeshLocation);
	float CalculateTracedOffset(const FIKData& IKData, double AnimatedHeight);
	float ClampLegOffset(float Value, float PelvisOffsetValue);
	void InterpolateResults(const FIKParams& Params, const FLegsIKData& Result, bool bDesktop, bool bGrounded,
		bool bLocalDesktopGround, const TOptional<double>& LevelFloorZ, const TOptional<double>& GaitRootZ);
	double InterpolateDesktopRoot(double TargetWorldZ, double Delta, double Alpha);
	void InterpolateDesktopFeet(const FFootSupportTargets& Support, double MeshZ, double Alpha, bool bGrounded);
	void CalculateTargetsNotTraced();
	void CalculateTargetsTraced(float BodyBalance);
	void FinalizeLegCalculationsByHeight(FIKData& IKData, double RootHeight, const FTransform& MeshTransform);
	TOptional<double> UpdateSupport(const FIKParams& Params, bool bGrounded, const TOptional<double>& DesktopGaitFloorZ, FLegsIKData& Result);
	double SolveDesktopGaitSupport(const FIKParams& Params, const TOptional<FVector>& LeftTarget,
		const TOptional<FVector>& RightTarget, double FloorZ, FFootSupportTargets& Support);
	void UpdateViewSupport(const FIKParams& Params, const UCharacterMovementComponent* Movement, bool bStationary, FLegsIKData& Result);

	enum class ESupportFoot : uint8 { None, Left, Right };
	ESupportFoot PrimarySupport = ESupportFoot::None;
	ESupportFoot PendingSupport = ESupportFoot::None;
	double PendingSupportSince = 0.;
	TOptional<FVector2D> StandingSurfaces;
	double StandingSince = 0.;
	double TerrainViewOffset = 0.;
	double TargetTerrainOffset = 0.;
	TOptional<FVector2D> ViewStandingSurfaces;
	double ViewStandingSince = 0.;
	TOptional<double> PreviousSupportReferenceZ;

	struct FDesktopFootState
	{
		double AppliedWorldZ = 0.;
		double PoseCorrection = 0.;
		double ContactCorrection = 0.;
		double HandoffWeight = 1.;
		bool bHasContact = false;
	};

	FDesktopFootState DesktopFeet[2];
	TOptional<double> DesktopRootCorrection;
	TOptional<FVector> PreviousDesktopMeshLocation;
	TOptional<FPlane> PreviousDesktopFloor;
	FVector PreviousDesktopFloorSample = FVector::ZeroVector;
	double DesktopTerrainResponseUntil = 0.;
	bool bDesktopWasGrounded = false;

#if WITH_DEV_AUTOMATION_TESTS
	FBodyIKSweepSample LastSweeps[2];
	FBodyIKSweepSample LastTerrainProbes[2];
	int32 LegSolveCount = 0;
#endif

public:	
		
};
