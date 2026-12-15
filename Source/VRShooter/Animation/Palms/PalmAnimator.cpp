#include "Animation/Palms/PalmAnimator.h"

#include "Animation/AnimSequence.h"
#include "Engine/SkeletalMesh.h"
#include "EnhancedPlayerInput.h"
#include "EnhancedInputSubsystems.h"
#include "Engine/LocalPlayer.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "HeadMountedDisplayFunctionLibrary.h"
#include "InputAction.h"
#include "InteractiveSystem/Component/InteractionPoint.h"
#include "InteractiveSystem/Component/InteractionPointSocket.h"
#include "InteractiveSystem/Player/Component/ItemSlot.h"

void Palm::FFrame::Mix(const FFrame& Other, float Alpha)
{
	if (Alpha >= 1.f)
	{
		*this = Other;
		return;
	}
	const float Contribution = Other.Weight * Alpha;
	Weight = Weight * (1.f - Alpha) + Contribution;
	if (Contribution > 0.f)
		Pose.Blend(Other.Pose, Contribution / Weight);
}

void Palm::FTransition::Update(const FFrame& Free, const FFrame& Grip, bool bChange, float Progress,
	float DeltaTime, const UPalmSettings& Settings)
{
	const bool bNext = Grip.Weight > 0.f;
	if (bChange || bNext != bAttached)
	{
		bFromSnapshot = bAttached || Duration > Elapsed;
		bAttached = bNext;
		Start = Displayed;
		Elapsed = 0.f;
		Duration = bAttached ? (Progress < 1.f ? 0.f : Settings.InstantGripSeconds) : Settings.ReleaseSeconds;
		if (bAttached && Progress >= 1.f)
			bFromSnapshot = true;
	}
	Elapsed += DeltaTime;
	const float Alpha = Duration > Elapsed ? Elapsed / Duration : 1.f;
	if (bAttached)
	{
		Displayed = bFromSnapshot ? Start : Free;
		Displayed.Mix(Grip, FMath::Min(Progress, Alpha));
	}
	else if (Alpha < 1.f)
	{
		Displayed = Start;
		Displayed.Mix(Free, Alpha);
	}
	else
		Displayed = Free;
}

void Palm::FSet::Bind(const FPalmPose& Pose, const USkeletalMesh* XR, const USkeletalMesh* Body, bool bLeft)
{
	*this = {};
	FTransform XRHand, XRPalm, BodyHand, BodyPalm;
	if (!IsValid(Body)
		|| !Binding.Bind(Pose, XR, bLeft)
		|| !Frames(*XR, bLeft, XRHand, XRPalm)
		|| !Frames(*Body, bLeft, BodyHand, BodyPalm))
		return;

	WristBasis = BodyHand.GetRelativeTransform(BodyPalm).GetRotation().Inverse()
		* XRHand.GetRelativeTransform(XRPalm).GetRotation();
	for (int32 I = 0; I < BoneCount; ++I)
	{
		const int32 Index = XR->GetRefSkeleton().FindBoneIndex(Bone(bLeft, I));
		const int32 BodyIndex = Body->GetRefSkeleton().FindBoneIndex(Bone(bLeft, I));
		if (Index == INDEX_NONE || BodyIndex == INDEX_NONE)
			return;
		Base.Local[I] = XR->GetRefSkeleton().GetRefBonePose()[Index].GetRotation();
		// Each joint may use a different local axis convention in the two skeletons.
		const FQuat& Parent = I && Finger(I) == Finger(I - 1) ? Basis.Local[I - 1] : WristBasis;
		Basis.Local[I] = (Body->GetRefSkeleton().GetRefBonePose()[BodyIndex].GetRotation().Inverse()
			* Parent * Base.Local[I]).GetNormalized();
	}
	Binding.Base.Sample(Base, 0.);
	Signals.SetNum(Binding.Channels.Num());
	bValid = true;
}

Palm::FFrame Palm::FSet::Sample(bool bLocal) const
{
	FFrame Result;
	if (!bValid)
		return Result;
	Result.Pose = Base;
	if (bLocal)
		for (int32 I = 0; I < Signals.Num(); ++I)
			Binding.Channels[I].Apply(Result.Pose, Signals[I]);
	for (int32 I = 0; I < BoneCount; ++I)
	{
		const FQuat& Parent = I && Finger(I) == Finger(I - 1) ? Basis.Local[I - 1] : WristBasis;
		FQuat& Q = Result.Pose.Local[I];
		Q = (Parent * Q * Basis.Local[I].Inverse()).GetNormalized();
	}
	Result.Weight = 1.f;
	return Result;
}

void UPalmAnimator::SetSlot(UItemSlot* InSlot)
{
	Slot = InSlot;
	ResetPose();
}

void UPalmAnimator::ResetPose()
{
	LastMesh.Reset();
	Socket.Reset();
	GripId = 0;
	Free = {};
	Held = {};
	Transition = {};
}

float UPalmAnimator::ReadPressure(const UEnhancedPlayerInput* Input, const UInputAction* Action)
{
	if (!Input || !IsValid(Action))
		return 0.f;
	const auto Value = Input->GetActionValue(Action);
	if (Action->ValueType == EInputActionValueType::Boolean)
		return Value.Get<bool>() ? 1.f : 0.f;
	if (Action->ValueType != EInputActionValueType::Axis1D)
		return 0.f;
	const float Scalar = Value.Get<float>();
	return FMath::IsFinite(Scalar) ? FMath::Clamp(Scalar, 0.f, 1.f) : 0.f;
}

bool UPalmAnimator::HasStickTouch(const FString& Profile, bool bLeft, TConstArrayView<FKey> Mapped)
{
	for (const auto& Entry : GetDefault<UPalmSettings>()->StickTouchProfiles)
		if (Profile == Entry.Profile && Mapped.Contains(bLeft ? Entry.Left : Entry.Right))
			return true;
	return false;
}

const Palm::FFrame& UPalmAnimator::Sample(USkeletalMesh* Body, float DeltaTime)
{
	const APawn* Pawn = Cast<APawn>(GetOwner());
	if (!Pawn || !IsValid(Body) || !IsValid(Slot))
	{
		ResetPose();
		return Transition.Displayed;
	}

	const bool bLeft = Slot->GetInteractablePointHand() == InteractablePointHand::Left;
	if (Body != LastMesh.Get())
	{
		ResetPose();
		LastMesh = Body;
		Free.Bind(FreeHand, PreviewHand, Body, bLeft);
	}
	auto* Requested = Slot->GetRequestedInteractionPoint();
	const auto* Point = Requested ? Cast<UInteractionPoint>(Requested->_getUObject()) : nullptr;
	float Progress = 0.f;
	auto* Active = IsValid(Point) ? Point->GetPalmSocket(*Slot, Progress) : nullptr;
	const uint32 Id = Active ? Point->GetAttachmentState().AttachmentId : 0;
	const bool bChange = Active != Socket.Get() || Id != GripId || Socket.IsStale();
	if (bChange)
	{
		Socket = Active;
		GripId = Id;
		Held = {};
		if (Active)
			Held.Bind(Active->HandPose, Active->GetSkeletalMeshAsset(), Body, bLeft);
	}

	const auto& Settings = *GetDefault<UPalmSettings>();
	const auto* PC = Pawn->IsLocallyControlled() ? Cast<APlayerController>(Pawn->GetController()) : nullptr;
	const auto* Input = PC ? Cast<UEnhancedPlayerInput>(PC->PlayerInput) : nullptr;
	TArray<TPair<const UInputAction*, float>, TInlineAllocator<12>> Values;
	const auto Read = [&Values, Input](const UInputAction* Action)
	{
		if (const auto* Cached = Values.FindByPredicate([Action](const auto& Pair) { return Pair.Key == Action; }))
			return Cached->Value;
		const float Pressure = ReadPressure(Input, Action);
		Values.Emplace(Action, Pressure);
		return Pressure;
	};

	const auto Update = [&](const FPalmPose& Pose, Palm::FSet& Set, bool bFree)
	{
		for (int32 I = 0; I < Set.Signals.Num(); ++I)
		{
			auto& Signal = Set.Signals[I];
			if (!Input || !Pose.Channels.IsValidIndex(I))
			{
				Signal = {};
				continue;
			}
			const FPalmChannel& C = Pose.Channels[I];
			const UInputAction* Action = C.InputAction;
			if (bFree && C.Fingers == 1 && ThumbGrabFallback && Action && Action->ValueType == EInputActionValueType::Boolean)
			{
				FString Profile;
				UHeadMountedDisplayFunctionLibrary::GetCurrentInteractionProfile(
					bLeft ? EControllerHand::Left : EControllerHand::Right, Profile);
				const auto* Subsystem = ULocalPlayer::GetSubsystem<UEnhancedInputLocalPlayerSubsystem>(PC->GetLocalPlayer());
				if (Profile.IsEmpty() || !Subsystem || !HasStickTouch(Profile, bLeft, Subsystem->QueryKeysMappedToAction(Action)))
					Action = ThumbGrabFallback;
			}
			Signal.Pressure = Read(Action);
			const bool bContact = Signal.Pressure > 0.f || Read(C.TouchAction) > 0.f;
			const float Duration = bContact ? Settings.ApproachSeconds : Settings.WithdrawSeconds;
			const float Goal = bContact ? 1.f : 0.f;
			Signal.Contact = Duration > 0.f ? FMath::FInterpConstantTo(Signal.Contact, Goal, DeltaTime, 1.f / Duration) : Goal;
		}
	};
	Update(FreeHand, Free, true);
	if (Active)
		Update(Active->HandPose, Held, false);
	const bool bNeedFree = !Held.bValid || Progress < 1.f;
	Transition.Update(bNeedFree ? Free.Sample(Input != nullptr) : Palm::FFrame{},
		Held.Sample(Input != nullptr), bChange && Held.bValid, Progress, DeltaTime, Settings);
	return Transition.Displayed;
}
