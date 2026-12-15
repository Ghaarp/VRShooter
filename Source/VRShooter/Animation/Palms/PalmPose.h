#pragma once

#include "CoreMinimal.h"
#include "PalmPose.generated.h"

class UInputAction;
class UAnimSequence;
class USkeletalMesh;

UENUM(BlueprintType, meta=(Bitflags))
enum class EPalmFinger : uint8
{
	Thumb, Index, Middle, Ring, Little
};

UENUM(BlueprintType)
enum class EPalmSampling : uint8
{
	PoseWeight, SequenceTime
};

USTRUCT(BlueprintType)
struct VRSHOOTER_API FPalmChannel
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, Category="Channel", meta=(Bitmask, BitmaskEnum="/Script/VRShooter.EPalmFinger"))
	int32 Fingers = 0;

	UPROPERTY(EditAnywhere, Category="Channel")
	TObjectPtr<UInputAction> InputAction;

	UPROPERTY(EditAnywhere, Category="Channel")
	TObjectPtr<UInputAction> TouchAction;

	UPROPERTY(EditAnywhere, Category="Channel")
	EPalmSampling Mode = EPalmSampling::PoseWeight;

	UPROPERTY(EditAnywhere, Category="Channel")
	TObjectPtr<UAnimSequence> Animation;

	UPROPERTY(EditAnywhere, Category="Channel", meta=(EditCondition="Mode == EPalmSampling::PoseWeight", EditConditionHides))
	TObjectPtr<UAnimSequence> TouchPose;
};

USTRUCT(BlueprintType)
struct VRSHOOTER_API FPalmPose
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, Category="Pose")
	TObjectPtr<UAnimSequence> BasePose;

	UPROPERTY(EditAnywhere, Category="Pose", meta=(TitleProperty="InputAction"))
	TArray<FPalmChannel> Channels;
};

namespace Palm
{
	constexpr int32 BoneCount = 19;
	constexpr int32 All = 31;
	VRSHOOTER_API FName Bone(bool bLeft, int32 Index);
	VRSHOOTER_API int32 Finger(int32 Index);
	VRSHOOTER_API bool Frames(const USkeletalMesh& Mesh, bool bLeft, FTransform& Wrist, FTransform& PalmFrame);

	struct VRSHOOTER_API FRotations
	{
		FQuat Local[BoneCount];
		FRotations();
		void Blend(const FRotations& Target, double Alpha);
	};

	struct FSignal
	{
		float Pressure = 0;
		float Contact = 0;
	};

	struct VRSHOOTER_API FClip
	{
		TWeakObjectPtr<UAnimSequence> Sequence;
		int32 Tracks[BoneCount];
		bool Bind(UAnimSequence* Asset, const USkeletalMesh* XR, bool bLeft, int32 Mask);
		void Sample(FRotations& Out, double Fraction) const;
	};

	struct VRSHOOTER_API FChannel
	{
		FClip Target, Touch;
		bool bClip = false;
		void Apply(FRotations& Out, FSignal Input) const;
	};

	struct VRSHOOTER_API FBinding
	{
		FClip Base;
		TArray<FChannel> Channels;
		bool Bind(const FPalmPose& Pose, const USkeletalMesh* XR, bool bLeft, TArray<FString>* Diagnostics = nullptr);
		bool Evaluate(FRotations& Out, TConstArrayView<FSignal> Signals) const;
	};
}
