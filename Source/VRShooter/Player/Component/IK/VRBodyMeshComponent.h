#pragma once

#include "CoreMinimal.h"
#include "Components/SkeletalMeshComponent.h"
#include "VRBodyMeshComponent.generated.h"

class UBodyControlRig;
class UHandsControlRig;
class UControlRig;

UCLASS()
class VRSHOOTER_API UVRBodyMeshComponent : public USkeletalMeshComponent
{
	GENERATED_BODY()

public:
	bool UsesSplitBodyRig() const;
	bool UsesMeshBodyRig() const;
	const UBodyControlRig* GetMeshBodyRig() const { return MeshBodyRig; }
	TSubclassOf<UHandsControlRig> GetHandsRigClass() const { return HandsRigClass; }
	void SetHandsRigClass(TSubclassOf<UHandsControlRig> RigClass);
	void FinishSplitPose(float DeltaTime);
	UHandsControlRig* GetHandsRig() const { return HandsRig; }
	bool GetBodyCenteringInputs(FVector2D& Anchor, FName& ViewBone, FTransform& SocketLocal) const;
	TOptional<double> GetTrackingViewHeight(TOptional<double>& SupportReferenceZ) const;
	int32 ResolveViewSocket(FName ViewSocket, FTransform& SocketLocal) const;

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
	using FFrameRigBones = TArray<int32, TInlineAllocator<256>>;

	void CenterBodyOnCamera();
	void SolveBody(float DeltaTime);
	void SolveHands(float DeltaTime);
	void EvaluatePoseRig(UControlRig& Rig, float DeltaTime, const FReferenceSkeleton& Skeleton, FFrameRigBones& RigBones);
	void InitializePoseRig(UControlRig& Rig, USkeletalMesh& MeshAsset);
	TOptional<FVector> GetBufferedViewLocation(FName ViewSocket) const;

	/** Forward Solve takes the finished Body pose. Assigned on the VR character mesh. */
	UPROPERTY(EditDefaultsOnly, Category = "VR Body IK")
	TSubclassOf<UHandsControlRig> HandsRigClass;

	UPROPERTY(EditDefaultsOnly, Category = "VR Body IK")
	TSubclassOf<UBodyControlRig> BodyRigClass;

	UPROPERTY(Transient)
	TObjectPtr<UBodyControlRig> MeshBodyRig;

	UPROPERTY(Transient)
	TObjectPtr<UHandsControlRig> HandsRig;

	TWeakObjectPtr<USkeletalMesh> HandsRigMesh;
	TWeakObjectPtr<USkeletalMesh> BodyRigMesh;
	TWeakObjectPtr<UBodyControlRig> BodyRig;
	bool bEvaluatingBodyPose = false;
	uint64 PendingHandsFrame = MAX_uint64;

#if WITH_DEV_AUTOMATION_TESTS
	uint64 BodyPoseFrame = MAX_uint64;
	FVector UncenteredBodyViewLocation = FVector::ZeroVector;
	double HandTargetZ[2] = {};
	FTransform BodySpineTransform;
#endif
};
