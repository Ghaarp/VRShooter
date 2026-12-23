#pragma once

#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS

#include "Animation/Palms/PalmPose.h"
#include "Animation/AnimData/IAnimationDataController.h"
#include "Animation/AnimSequence.h"
#include "Engine/SkeletalMesh.h"

namespace PalmFixture
{
inline USkeletalMesh* LeftPreview()
{
	return LoadObject<USkeletalMesh>(nullptr, TEXT("/Game/PlayerAnimation/Hands/SKM_MannyHand_Left.SKM_MannyHand_Left"));
}

// Use the actual controller bindings with independent, deliberately distinct test rotations.
inline UAnimSequence* Clip(USkeletalMesh* Mesh, bool bLeft, int32 Mask, double Start, double End)
{
	auto* Sequence = NewObject<UAnimSequence>();
	Sequence->SetSkeleton(Mesh->GetSkeleton());
	Sequence->SetPreviewMesh(Mesh);
	auto& Controller = Sequence->GetController();
	Controller.InitializeModel();
	IAnimationDataController::FScopedBracket Scope(Controller, FText::FromString("Temporary finger keys"), false);
	Controller.SetNumberOfFrames(FFrameNumber(1), false);
	const auto& Reference = Mesh->GetRefSkeleton();
	for (int32 I = 0; I < Palm::BoneCount; ++I)
	{
		if (!(Mask & Palm::Finger(I)))
			continue;
		const FName Bone = Palm::Bone(bLeft, I);
		const int32 Index = Reference.FindBoneIndex(Bone);
		if (Index == INDEX_NONE)
			return nullptr;
		const FTransform& Local = Reference.GetRefBonePose()[Index];
		const FVector3f Position(Local.GetTranslation());
		const FVector3f Scale(Local.GetScale3D());
		const auto Rotate = [&](double Angle)
		{
			return FQuat4f(Local.GetRotation() * FQuat(FVector::YAxisVector, Angle));
		};
		Controller.AddBoneCurve(Bone, false);
		Controller.SetBoneTrackKeys(Bone, {Position, Position}, {Rotate(Start), Rotate(End)}, {Scale, Scale}, false);
	}
	Controller.NotifyPopulated();
	return Sequence;
}

inline void Populate(FPalmPose& Pose, USkeletalMesh* Mesh, bool bLeft, bool bHeld)
{
	const double Base = bHeld ? .45 : 0.;
	Pose.BasePose = Clip(Mesh, bLeft, Palm::All, Base, Base);
	for (auto& Channel : Pose.Channels)
		Channel.Animation = Clip(Mesh, bLeft, Channel.Fingers, Base + .12, Base + .7);
}
}

#endif
