#pragma once

#include "ControlRig.h"
#include "BodyControlRig.generated.h"

struct FIKParams;
class UAnimInstance;

UCLASS(Blueprintable)
class VRSHOOTER_API UBodyControlRig : public UControlRig
{
	GENERATED_BODY()

public:
	virtual bool Execute(const FName& InEventName) override;
	virtual TArray<FRigVMExternalVariable> GetExternalVariablesImpl(bool bFallbackToBlueprint) const override;
	uint64 GetLastSolveFrame() const { return LastSolveFrame; }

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

private:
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
	FName PelvisBone = TEXT("pelvis");

	FIKParams PrepareLegsIKParams(const USkeletalMeshComponent& Mesh, const UAnimInstance& AnimInstance) const;
	uint64 LastSolveFrame = MAX_uint64;
};
