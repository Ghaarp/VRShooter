#include "Animation/Palms/PalmAnimInstance.h"

#include "Animation/AnimInstanceProxy.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/World.h"
#include "Player/VRPlayer.h"

UPalmAnimator* UPalmAnimInstance::ResolvePalm(bool& bLeft) const
{
	const auto* Player = Cast<AVRPlayer>(GetOwningActor());
	const UAnimInstance* Root = GetSkelMeshComponent()->GetAnimInstance();
	if (!Player || !Root)
		return nullptr;
	bLeft = Root->GetLinkedAnimGraphInstanceByTag(TEXT("LeftPalm")) == this;
	if (bLeft)
		return Player->LeftPalmAnimator;
	return Root->GetLinkedAnimGraphInstanceByTag(TEXT("RightPalm")) == this ? Player->RightPalmAnimator.Get() : nullptr;
}

void FAnimNode_ApplyPalm::PreUpdate(const UAnimInstance* Instance)
{
	const auto* Linked = Cast<UPalmAnimInstance>(Instance);
	auto* PalmAnimator = Linked ? Linked->ResolvePalm(bLeft) : nullptr;
	if (PalmAnimator && Instance->GetWorld())
		Frame = PalmAnimator->Sample(Instance->GetSkelMeshComponent()->GetSkeletalMeshAsset(), Instance->GetWorld()->GetDeltaSeconds());
	else
		Frame.Weight = 0.f;
}

void FAnimNode_ApplyPalm::Initialize_AnyThread(const FAnimationInitializeContext& Context)
{
	Source.Initialize(Context);
}

void FAnimNode_ApplyPalm::CacheBones_AnyThread(const FAnimationCacheBonesContext& Context)
{
	Source.CacheBones(Context);
	ResolveBones(Context.AnimInstanceProxy->GetRequiredBones());
}

void FAnimNode_ApplyPalm::ResolveBones(const FBoneContainer& Bones)
{
	for (int32 Side = 0; Side < 2; ++Side)
		for (int32 I = 0; I < Palm::BoneCount; ++I)
		{
			const int32 MeshIndex = Bones.GetReferenceSkeleton().FindBoneIndex(Palm::Bone(Side == 1, I));
			Indices[Side][I] = MeshIndex != INDEX_NONE
				? Bones.MakeCompactPoseIndex(FMeshPoseBoneIndex(MeshIndex)).GetInt() : INDEX_NONE;
		}
}

void FAnimNode_ApplyPalm::Update_AnyThread(const FAnimationUpdateContext& Context)
{
	Source.Update(Context);
}

void FAnimNode_ApplyPalm::Evaluate_AnyThread(FPoseContext& Output)
{
	Source.Evaluate(Output);
	Apply(Output.Pose);
}

void FAnimNode_ApplyPalm::Apply(FCompactPose& Pose) const
{
	if (Frame.Weight <= 0.f)
		return;
	for (int32 I = 0; I < Palm::BoneCount; ++I)
	{
		const FCompactPoseBoneIndex Index(Indices[bLeft][I]);
		if (!Pose.IsValidIndex(Index))
			continue;
		FTransform& Transform = Pose[Index];
		// Retargeted locomotion can shift the metacarpals by several millimetres.
		// Anchor posed joints to Manny's own rest offsets. Never copy XR translations.
		const auto& Reference = Pose.GetBoneContainer().GetRefPoseTransform(Index);
		Transform.SetTranslation(FMath::Lerp(Transform.GetTranslation(), Reference.GetTranslation(), Frame.Weight));
		Transform.SetRotation(FQuat::Slerp(Transform.GetRotation(), Frame.Pose.Local[I], Frame.Weight));
	}
}
