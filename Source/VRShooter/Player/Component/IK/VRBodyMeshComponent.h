#pragma once

#include "CoreMinimal.h"
#include "Components/SkeletalMeshComponent.h"
#include "VRBodyMeshComponent.generated.h"

class UBodyControlRig;
class UHandsControlRig;

UCLASS()
class VRSHOOTER_API UVRBodyMeshComponent : public USkeletalMeshComponent
{
	GENERATED_BODY()

public:
	bool UsesSplitBodyRig() const;
	TSubclassOf<UHandsControlRig> GetHandsRigClass() const { return HandsRigClass; }
	void SetHandsRigClass(TSubclassOf<UHandsControlRig> RigClass);
	void FinishSplitPose(float DeltaTime);
	UHandsControlRig* GetHandsRig() const { return HandsRig; }

#if WITH_DEV_AUTOMATION_TESTS
	uint64 GetBodyPoseFrame() const { return BodyPoseFrame; }
	const FVector& GetUncenteredBodyViewLocation() const { return UncenteredBodyViewLocation; }
	double GetHandTargetZ(bool bLeft) const { return HandTargetZ[bLeft ? 0 : 1]; }
	const FTransform& GetBodySpineTransform() const { return BodySpineTransform; }
#endif

protected:
	virtual void BeginPlay() override;
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;
	virtual void RefreshBoneTransforms(FActorComponentTickFunction* TickFunction = nullptr) override;
	virtual void FinalizeBoneTransform() override;

private:
	void CenterBodyOnCamera();
	void SolveHands(float DeltaTime);
	TOptional<FVector> GetBufferedViewLocation(FName ViewSocket) const;

	/** Forward Solve takes the finished Body pose. Assigned on the VR character mesh. */
	UPROPERTY(EditDefaultsOnly, Category = "VR Body IK")
	TSubclassOf<UHandsControlRig> HandsRigClass;

	UPROPERTY(Transient)
	TObjectPtr<UHandsControlRig> HandsRig;

	TWeakObjectPtr<USkeletalMesh> HandsRigMesh;
	TWeakObjectPtr<UBodyControlRig> BodyRig;
	bool bEvaluatingBodyPose = false;
	bool bPendingHandsSolve = false;

#if WITH_DEV_AUTOMATION_TESTS
	uint64 BodyPoseFrame = MAX_uint64;
	FVector UncenteredBodyViewLocation = FVector::ZeroVector;
	double HandTargetZ[2] = {};
	FTransform BodySpineTransform;
#endif
};
