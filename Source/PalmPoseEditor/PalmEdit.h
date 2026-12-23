#pragma once

#include "InteractiveSystem/Component/InteractionPointSocket.h"
#include "Animation/AnimSequence.h"
#include "PreviewScene.h"
#include "Components/PoseableMeshComponent.h"
#include "PalmKeyData.h"

class USCS_Node;

struct FPalmEdit
{
	enum class EResize { Extend, Rescale };

	struct FBeforeResize
	{
		TStrongObjectPtr<UAnimSequence> Clip;
		TMap<FName, FPalmKeyTrack> Tracks;
		TOptional<FQuat> Pending;
		FQuat RotationStart;
		int32 Joint;
	};

	struct FChange
	{
		FName Bone;
		int32 Frame;
		FQuat Rotation;
		TOptional<FQuat> Previous;
		TSharedPtr<FBeforeResize> BeforeResize;
	};

	TWeakObjectPtr<UBlueprint> Blueprint;
	FGuid NodeId;
	TWeakObjectPtr<AActor> Item;
	TWeakObjectPtr<UPoseableMeshComponent> Hand;
	TWeakObjectPtr<USkeletalMesh> Mesh;
	FTransform LastPlacement;
	bool bPlacementLost = false;
	bool bLeft = false;
	bool bPreview = false;
	bool bStatic = true;
	int32 Channel = INDEX_NONE;
	bool bTouch = false;
	int32 Mask = Palm::All;
	int32 Joint = 0;
	int32 Frame = 0;
	int32 TargetIntervals = 1;
	bool bMotion = false;
	bool bResizeBlocked = false;
	FString ResizeIssue;
	TStrongObjectPtr<UAnimSequence> Original, Working;
	FGuid OriginalData;
	FString OriginalBinding;
	TOptional<FQuat> Pending;
	FQuat RotationStart = FQuat::Identity;
	TStrongObjectPtr<UPalmKeyData> OriginalKeys;
	TMap<FName, FPalmKeyTrack> Tracks;
	TArray<FChange> History;
	bool bInterpolate = false;
	bool bInvalidData = false;
	int32 Generation = 0;
	TArray<Palm::FSignal> Values;
	TArray<bool> Touches;
	FString Status;
	FString Diagnostics;
	Palm::FRotations Ref;

	bool Identify(UInteractionPointSocket* Selected);
	USCS_Node* Node() const;
	UInteractionPointSocket* Socket() const;
	bool Assemble(FPreviewScene& Scene);
	bool RefreshPlacement();
	bool Select(int32 InChannel, bool bInTouch);
	bool Rebuild(int32 InitialIntervals = 1);
	bool Resize(int32 Intervals, EResize Operation);
	void Display();
	bool Key(const FQuat& Rotation);
	bool DeleteKey();
	bool HasKey() const;
	void Undo();
	bool CanEdit() const;
	bool Move(int32 NewJoint, int32 NewFrame);
	bool Preview(bool bEnable);
	bool Changed() const { return Pending.IsSet() || !History.IsEmpty(); }
	bool CanUndo() const { return Changed() && CanEdit(); }
	int32 End() const { return bStatic ? 0 : LastFrame(); }
	void Rotate(const FQuat& Rotation);
	FQuat Rotation() const;
	int32 LastFrame() const;
	FName Bone() const { return Palm::Bone(bLeft, Joint); }
	FString SuggestedName() const;
	bool Commit(const FString& NewPackage);
	bool Fail(const FString& Reason);
private:
	TObjectPtr<UAnimSequence>* Target(FPalmPose& Pose) const;
	bool Matches() const;
	FString CheckMotion(const UAnimSequence& Clip) const;
	bool Flush();
	bool Apply(const FChange& Change, FChange* Inverse, bool bSetKey = false);
	void StoreKeys(UAnimSequence& Clip) const;
	bool UpdateOriginal(TFunctionRef<bool(UAnimSequence&)> Save);
	friend class FPalmSocketAsset;
};
