#pragma once

#include "ControlRig.h"
#include "HandsControlRig.generated.h"

UCLASS(Blueprintable)
class VRSHOOTER_API UHandsControlRig : public UControlRig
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
	bool bUseHandsIK = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Inputs")
	bool bUseClavicleIK = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Inputs")
	FTransform LeftHandTransform;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Inputs")
	FTransform RightHandTransform;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Inputs")
	FQuat LeftClavicleRotation = FQuat::Identity;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Inputs")
	FQuat RightClavicleRotation = FQuat::Identity;

private:
	UPROPERTY(EditDefaultsOnly, Category = "Hierarchy")
	FName LeftUpperArm = TEXT("upperarm_l");

	UPROPERTY(EditDefaultsOnly, Category = "Hierarchy")
	FName RightUpperArm = TEXT("upperarm_r");

	uint64 LastSolveFrame = MAX_uint64;
};
