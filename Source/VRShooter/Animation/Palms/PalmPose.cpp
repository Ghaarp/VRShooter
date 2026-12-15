#include "Animation/Palms/PalmPose.h"

#include "Animation/AnimSequence.h"
#include "Animation/Skeleton.h"
#include "Engine/SkeletalMesh.h"
#include "InputAction.h"
#if WITH_EDITOR
#include "Animation/AnimData/IAnimationDataModel.h"
#endif

namespace Palm
{
FName Bone(bool bLeft, int32 Index)
{
	static const TCHAR* Names[] = {
		TEXT("thumb_01"), TEXT("thumb_02"), TEXT("thumb_03"),
		TEXT("index_metacarpal"), TEXT("index_01"), TEXT("index_02"), TEXT("index_03"),
		TEXT("middle_metacarpal"), TEXT("middle_01"), TEXT("middle_02"), TEXT("middle_03"),
		TEXT("ring_metacarpal"), TEXT("ring_01"), TEXT("ring_02"), TEXT("ring_03"),
		TEXT("pinky_metacarpal"), TEXT("pinky_01"), TEXT("pinky_02"), TEXT("pinky_03")
	};
	static_assert(UE_ARRAY_COUNT(Names) == BoneCount);
	return FName(*(FString(Names[Index]) + (bLeft ? TEXT("_l") : TEXT("_r"))));
}

int32 Finger(int32 Index)
{
	return 1 << ((Index + 1) / 4);
}

FRotations::FRotations()
{
	for (FQuat& Q : Local)
		Q = FQuat::Identity;
}

void FRotations::Blend(const FRotations& Target, double Alpha)
{
	for (int32 I = 0; I < BoneCount; ++I)
		Local[I] = FQuat::Slerp(Local[I], Target.Local[I], Alpha);
}

bool FClip::Bind(UAnimSequence* Asset, const USkeletalMesh* XR, bool bLeft, int32 Mask)
{
	Sequence.Reset();
	if (!IsValid(Asset)
		|| !IsValid(XR)
		|| !XR->GetSkeleton()
		|| Asset->GetSkeleton() != XR->GetSkeleton()
		|| Asset->IsValidAdditive())
		return false;

	const FReferenceSkeleton& Ref = Asset->GetSkeleton()->GetReferenceSkeleton();
	int32 Found = 0;
#if !WITH_EDITOR
	const auto Compressed = Asset->GetCompressedData();
#endif
	for (int32 I = 0; I < BoneCount; ++I)
	{
		Tracks[I] = INDEX_NONE;
		if (!(Mask & Finger(I)))
			continue;
		const FName Name = Bone(bLeft, I);
		const int32 Track = Ref.FindBoneIndex(Name);
		if (Track == INDEX_NONE)
			continue;
#if WITH_EDITOR
		if (!Asset->GetDataModel() || !Asset->GetDataModel()->IsValidBoneTrackName(Name))
			continue;
#else
		if (!Compressed.Get().CompressedTrackToSkeletonMapTable.ContainsByPredicate(
			[Track](const auto& Entry) { return Entry.BoneTreeIndex == Track; }))
			continue;
#endif
		Tracks[I] = Track;
		Found |= Finger(I);
	}
	if (!Found)
		return false;
	Sequence = Asset;
	return true;
}

void FClip::Sample(FRotations& Out, double Fraction) const
{
	const UAnimSequence* Asset = Sequence.Get();
	if (!Asset)
		return;
	const FAnimExtractContext Context(Fraction * Asset->GetPlayLength());
	for (int32 I = 0; I < BoneCount; ++I)
		if (Tracks[I] != INDEX_NONE)
		{
			FTransform Transform;
			Asset->GetBoneTransform(Transform, FSkeletonPoseBoneIndex(Tracks[I]), Context, WITH_EDITOR != 0);
			Out.Local[I] = Transform.GetRotation().GetNormalized();
		}
}

void FChannel::Apply(FRotations& Out, FSignal Input) const
{
	if (!Target.Sequence.IsValid())
		return;

	const double P = FMath::Clamp(Input.Pressure, 0.f, 1.f);
	const double C = FMath::Clamp(Input.Contact, 0.f, 1.f);
	const bool bContact = bClip || Touch.Sequence.IsValid();
	if ((bContact ? C : P) <= 0.)
		return;
	if (bClip)
	{
		FRotations Result = Out;
		Target.Sample(Result, P);
		Out.Blend(Result, C);
		return;
	}

	FRotations From = Out;
	Touch.Sample(From, 0.);
	FRotations To = From;
	Target.Sample(To, 1.);
	From.Blend(To, P);
	Out.Blend(From, bContact ? C : 1.);
}

bool FBinding::Bind(const FPalmPose& Pose, const USkeletalMesh* XR, bool bLeft, TArray<FString>* Diagnostics)
{
	Channels.Reset();
	if (!Base.Bind(Pose.BasePose, XR, bLeft, All))
	{
		if (Diagnostics && (Pose.BasePose || Pose.Channels.Num()))
			Diagnostics->Add(TEXT("Missing or incompatible base pose for this hand"));
		return false;
	}

	int32 Seen = 0, Conflict = 0;
	for (const FPalmChannel& C : Pose.Channels)
	{
		Conflict |= Seen & C.Fingers;
		Seen |= C.Fingers;
	}
	for (int32 I = 0; I < Pose.Channels.Num(); ++I)
	{
		const FPalmChannel& C = Pose.Channels[I];
		FChannel& Bound = Channels.AddDefaulted_GetRef();
		const auto Warn = [I, Diagnostics](const FString& Reason)
		{
			if (Diagnostics)
				Diagnostics->Add(FString::Printf(TEXT("Channel %d: %s"), I, *Reason));
		};
		const int32 Mask = C.Fingers & All & ~Conflict;
		if (Diagnostics)
			for (int32 J = 0; J < 5; ++J)
				if (C.Fingers & Conflict & (1 << J))
					Warn(TEXT("Overlapping finger ") + StaticEnum<EPalmFinger>()->GetNameStringByValue(J));
		if (!(C.Fingers & All))
			Warn(TEXT("Empty finger mask"));
		if (!Mask)
			continue;
		if (!C.InputAction
			|| (C.InputAction->ValueType != EInputActionValueType::Boolean && C.InputAction->ValueType != EInputActionValueType::Axis1D)
			|| (C.TouchAction && C.TouchAction->ValueType != EInputActionValueType::Boolean))
		{
			Warn(TEXT("Expected Boolean or Axis1D input and optional Boolean touch"));
			continue;
		}
		Bound.bClip = C.Mode == EPalmSampling::SequenceTime;
		if (!Bound.bClip && C.TouchPose && !Bound.Touch.Bind(C.TouchPose, XR, bLeft, Mask))
		{
			Warn(TEXT("Invalid touch pose"));
			continue;
		}
		if (!Bound.Target.Bind(C.Animation, XR, bLeft, Mask))
			Warn(TEXT("Missing or incompatible animation or finger tracks"));
	}
	return true;
}

bool FBinding::Evaluate(FRotations& Out, TConstArrayView<FSignal> Signals) const
{
	if (!Base.Sequence.IsValid())
		return false;
	Base.Sample(Out, 0.);
	for (int32 I = 0; I < FMath::Min(Signals.Num(), Channels.Num()); ++I)
		Channels[I].Apply(Out, Signals[I]);
	return true;
}
}
