#pragma once

#include "Animation/AnimInstance.h"
#include "Animation/AnimNodeBase.h"
#include "Animation/Palms/PalmAnimator.h"
#include "PalmAnimInstance.generated.h"

UCLASS(Transient, Blueprintable)
class VRSHOOTER_API UPalmAnimInstance : public UAnimInstance
{
	GENERATED_BODY()

public:
	UPalmAnimator* ResolvePalm(bool& bLeft) const;
};

USTRUCT(BlueprintInternalUseOnly)
struct VRSHOOTER_API FAnimNode_ApplyPalm : public FAnimNode_Base
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, Category="Links")
	FPoseLink Source;

	bool HasPreUpdate() const override { return true; }
	void PreUpdate(const UAnimInstance* Instance) override;
	void Initialize_AnyThread(const FAnimationInitializeContext& Context) override;
	void CacheBones_AnyThread(const FAnimationCacheBonesContext& Context) override;
	void Update_AnyThread(const FAnimationUpdateContext& Context) override;
	void Evaluate_AnyThread(FPoseContext& Output) override;

private:
	friend class FPalmLODTest;
	void ResolveBones(const FBoneContainer& Bones);
	void Apply(FCompactPose& Pose) const;
	Palm::FFrame Frame;
	int32 Indices[2][Palm::BoneCount];
	bool bLeft = false;
};
