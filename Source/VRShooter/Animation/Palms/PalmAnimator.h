#pragma once

#include "Animation/Palms/PalmPose.h"
#include "Components/ActorComponent.h"
#include "Engine/DeveloperSettings.h"
#include "InputCoreTypes.h"
#include "PalmAnimator.generated.h"

class UItemSlot;
class UInteractionPointSocket;
class UEnhancedPlayerInput;

USTRUCT()
struct FPalmTouchProfile
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, Category="Input")
	FString Profile;

	UPROPERTY(EditAnywhere, Category="Input")
	FKey Left;

	UPROPERTY(EditAnywhere, Category="Input")
	FKey Right;
};

UCLASS(Config=Game, DefaultConfig, meta=(DisplayName="Hand Poses"))
class VRSHOOTER_API UPalmSettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:
	UPROPERTY(Config, EditAnywhere, Category="Transitions", meta=(ClampMin="0", Units="s"))
	float ApproachSeconds;

	UPROPERTY(Config, EditAnywhere, Category="Transitions", meta=(ClampMin="0", Units="s"))
	float WithdrawSeconds;

	UPROPERTY(Config, EditAnywhere, Category="Transitions", meta=(ClampMin="0", Units="s"))
	float InstantGripSeconds;

	UPROPERTY(Config, EditAnywhere, Category="Transitions", meta=(ClampMin="0", Units="s"))
	float ReleaseSeconds;

	UPROPERTY(Config, EditAnywhere, Category="Input")
	TArray<FPalmTouchProfile> StickTouchProfiles;
};

namespace Palm
{
	struct VRSHOOTER_API FFrame
	{
		FRotations Pose;
		float Weight = 0.f;
		void Mix(const FFrame& Other, float Alpha);
	};

	struct VRSHOOTER_API FTransition
	{
		FFrame Displayed;
		FFrame Start;
		float Elapsed = 0.f;
		float Duration = 0.f;
		bool bAttached = false;
		bool bFromSnapshot = false;

		void Update(const FFrame& Free, const FFrame& Grip, bool bChange, float Progress,
			float DeltaTime, const UPalmSettings& Settings);
	};

	struct FSet
	{
		FBinding Binding;
		TArray<FSignal> Signals;
		FQuat WristBasis = FQuat::Identity;
		FRotations Basis;
		FRotations Base;
		bool bValid = false;
		void Bind(const FPalmPose& Pose, const USkeletalMesh* XR, const USkeletalMesh* Body, bool bLeft);
		FFrame Sample(bool bLocal) const;
	};
}

UCLASS(ClassGroup=(VR), meta=(BlueprintSpawnableComponent))
class VRSHOOTER_API UPalmAnimator : public UActorComponent
{
	GENERATED_BODY()

public:
	UPROPERTY(EditDefaultsOnly, Category="Hand Pose")
	TObjectPtr<USkeletalMesh> PreviewHand;

	UPROPERTY(EditDefaultsOnly, Category="Hand Pose")
	FPalmPose FreeHand;

	/** Used only by the free thumb when its stick touch mapping is unavailable. */
	UPROPERTY(EditDefaultsOnly, Category="Hand Pose")
	TObjectPtr<UInputAction> ThumbGrabFallback;

	void SetSlot(UItemSlot* InSlot);
	const Palm::FFrame& Sample(USkeletalMesh* Body, float DeltaTime);
	void ResetPose();
	static bool HasStickTouch(const FString& Profile, bool bLeft, TConstArrayView<FKey> Mapped);
	static float ReadPressure(const UEnhancedPlayerInput* Input, const UInputAction* Action);

private:
	UPROPERTY()
	TObjectPtr<UItemSlot> Slot;

	TWeakObjectPtr<USkeletalMesh> LastMesh;
	TWeakObjectPtr<UInteractionPointSocket> Socket;
	uint32 GripId = 0;
	Palm::FSet Free, Held;
	Palm::FTransition Transition;
};
