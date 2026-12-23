#pragma once

#include "ControlRig.h"
#include "Animation/UE5Skeleton/ControlRig/FullBodyCRStructs.h"
#include "Animation/UE5Skeleton/ControlRig/BodyRigSupport.h"
#include "Units/RigUnit.h"
#include "BodyControlRig.generated.h"

struct FIKParams;
struct FLegsIKData;
class UAnimInstance;

USTRUCT(meta = (DisplayName = "Center VR Body", Category = "VRShooter"))
struct VRSHOOTER_API FRigUnit_CenterVRBody : public FRigUnitMutable
{
	GENERATED_BODY()

	RIGVM_METHOD()
	virtual void Execute() override;

	UPROPERTY(meta = (Output))
	bool bCentered = false;
};

USTRUCT(meta = (DisplayName = "Limit Grounded Leg Effector", Category = "VRShooter"))
struct VRSHOOTER_API FRigUnit_LimitGroundedLegEffector : public FRigUnitMutable
{
	GENERATED_BODY()

	RIGVM_METHOD()
	virtual void Execute() override;

	UPROPERTY(meta = (Input))
	FRigElementKey Thigh;

	UPROPERTY(meta = (Input))
	FRigElementKey Calf;

	UPROPERTY(meta = (Input))
	FRigElementKey Foot;

	UPROPERTY(meta = (Input))
	FTransform Effector;

	UPROPERTY(meta = (Output))
	FTransform LimitedEffector;
};

struct FBodyViewSplit
{
	double EyeDeltaZ = 0.;
	double PelvisZ = 0.;

	double Resolve(double DeltaZ, double Remaining, const TOptional<FPelvisTravel>& Range, double ReleasedTorsoZ) const
	{
		// The root and view reference already include the old height. Split only the new part.
		const double Incoming = DeltaZ - Remaining * EyeDeltaZ;
		return Remaining * PelvisZ + (Range.IsSet() ? Range->Constrain(Incoming) : Incoming - ReleasedTorsoZ);
	}
};

UCLASS(Blueprintable)
class VRSHOOTER_API UBodyControlRig : public UControlRig
{
	GENERATED_BODY()

public:
	virtual void Initialize(bool bInitRigUnits = true) override;
	virtual bool Execute(const FName& InEventName) override;
	virtual TArray<FRigVMExternalVariable> GetExternalVariablesImpl(bool bFallbackToBlueprint) const override;
	uint64 GetLastSolveFrame() const { return LastSolveFrame; }
	TOptional<double> GetBoundedViewHeight() const { return Centering.BoundedViewHeight; }
	bool CenteredCurrentPose() const { return LastCenteredSolveFrame == GFrameCounter; }
#if WITH_DEV_AUTOMATION_TESTS
	const FVector& GetUncenteredViewLocation() const { return UncenteredViewLocation; }
	double GetReleasedTorsoZ() const { return Centering.ReleasedTorsoZ; }
	double GetAppliedTorsoZ() const { return Centering.TorsoZ; }
#endif

protected:
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Settings")
	bool bIsInEditor = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Settings")
	bool bEnableControlsDraggingInEditor = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Settings")
	float OwnerScaleRatio = 1.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Inputs")
	bool bUseLegsIK = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Inputs")
	bool bUseSpineIK = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Inputs")
	bool bUseHeadIK = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Inputs")
	FTransform LeftFootTransform;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Inputs")
	FTransform RightFootTransform;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Inputs")
	FTransform LeftCalfTransform;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Inputs")
	FTransform RightCalfTransform;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Inputs")
	FTransform RootTransform;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Inputs")
	FQuat SpineRotation = FQuat::Identity;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Inputs")
	FTransform AimPoint;

	UPROPERTY(BlueprintReadOnly, Category = "Inputs")
	bool bRunLegsBeforeSpine = true;

private:
	friend struct FRigUnit_CenterVRBody;
	friend struct FRigUnit_LimitGroundedLegEffector;

	struct FCentering
	{
		FName ViewBone;
		FTransform ViewSocket;
		FTransform MeshTransform;
		FVector2D Anchor = FVector2D::ZeroVector;
		FVector2D LeftFoot = FVector2D::ZeroVector;
		FVector2D RightFoot = FVector2D::ZeroVector;
		TOptional<double> EyeHeightAboveSupport;
		TOptional<double> BoundedViewHeight;
		TOptional<double> SupportZ;
		TOptional<FPelvisTravel> PelvisTravel;
		FBodyViewSplit ViewSplit;
		double TerrainRemaining = 0.;
		double ReleasedTorsoZ = 0.;
		double TorsoZ = 0.;
		bool bHasFootTargets = false;
		bool bApplied = false;
	};

	UPROPERTY(EditDefaultsOnly, Category = "Settings")
	bool bUseCenteredLegSweeps = false;

	UPROPERTY(EditDefaultsOnly, Category = "Custom")
	FName BodyBalanceCurveName = TEXT("BodyPosition");

	UPROPERTY(EditDefaultsOnly, Category = "Bones")
	FName LeftFootBone = TEXT("foot_l");

	UPROPERTY(EditDefaultsOnly, Category = "Bones")
	FName RightFootBone = TEXT("foot_r");

	UPROPERTY(EditDefaultsOnly, Category = "Bones")
	FName LeftCalfBone = TEXT("calf_l");

	UPROPERTY(EditDefaultsOnly, Category = "Bones")
	FName RightCalfBone = TEXT("calf_r");

	UPROPERTY(EditDefaultsOnly, Category = "Bones")
	FName LeftSoleBone = TEXT("ball_l");

	UPROPERTY(EditDefaultsOnly, Category = "Bones")
	FName RightSoleBone = TEXT("ball_r");

	UPROPERTY(EditDefaultsOnly, Category = "Bones")
	FName PelvisBone = TEXT("pelvis");

	FBodyRigLegReference LegReferences[2];
	TOptional<double> SolvedSoleZ[2];
	FIKParams PrepareLegsIKParams(const USkeletalMeshComponent& Mesh, float BodyBalance);
	void PrepareCenteredSweeps(FIKParams& Params, const USkeletalMeshComponent& Mesh, const FName& InEventName);
	TOptional<FVector> GetCenteringViewLocation() const;
	bool ApplyCentering();
	void ConstrainViewHeight(URigHierarchy& Hierarchy, double ViewHeight, int32 LeftControl, int32 RightControl);
	void SetLegTargets(const FLegsIKData& Legs);
	FCentering Centering;
	FBodyViewSplit PreviousViewSplit;
	FBodyViewSplit TransferStart;
	double PreviousTorsoZ = 0.;
	double SwingReachBand = 0.;
	TOptional<double> GroundedReachFraction;
	bool bResetLegInterpolation = true;
	uint64 LastSolveFrame = MAX_uint64;
	uint64 LastCenteredSolveFrame = MAX_uint64;
#if WITH_DEV_AUTOMATION_TESTS
	FVector UncenteredViewLocation = FVector::ZeroVector;
#endif
};
