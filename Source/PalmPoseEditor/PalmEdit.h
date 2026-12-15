#pragma once

#include "InteractiveSystem/Component/InteractionPointSocket.h"
#include "Animation/AnimSequence.h"
#include "PreviewScene.h"
#include "Components/PoseableMeshComponent.h"

class USCS_Node;

struct FPalmEdit
{
	struct FKey
	{
		int32 Frame, Joint;
		FQuat Rotation;
	};

	TWeakObjectPtr<UBlueprint> Blueprint;
	FGuid NodeId;
	TWeakObjectPtr<AActor> Item;
	TWeakObjectPtr<UPoseableMeshComponent> Hand;
	TWeakObjectPtr<USkeletalMesh> Mesh;
	bool bLeft = false;
	bool bPreview = false;
	bool bStatic = true;
	int32 Channel = INDEX_NONE;
	bool bTouch = false;
	int32 Mask = Palm::All;
	int32 Joint = 0;
	int32 Frame = 0;
	int32 NewFrames = 1;
	TStrongObjectPtr<UAnimSequence> Original, Working;
	FGuid OriginalData;
	FString OriginalBinding;
	TOptional<FQuat> Pending;
	TArray<FKey> Keys;
	TArray<Palm::FSignal> Values;
	TArray<bool> Touches;
	FString Status;
	FString Diagnostics;
	Palm::FRotations Ref;

	bool Identify(UInteractionPointSocket* Selected);
	USCS_Node* Node() const;
	UInteractionPointSocket* Socket() const;
	bool Assemble(FPreviewScene& Scene);
	bool Select(int32 InChannel, bool bInTouch);
	bool Rebuild();
	void Display();
	bool Key(const FQuat& Rotation);
	void Rotate(const FQuat& Rotation);
	FQuat Rotation() const;
	int32 LastFrame() const;
	FName Bone() const { return Palm::Bone(bLeft, Joint); }
	bool Commit(const FString& NewPackage);
	bool Fail(const FString& Reason);
private:
	TObjectPtr<UAnimSequence>* Target(FPalmPose& Pose) const;
	bool Matches() const;
	bool Apply(UAnimSequence& Clip, TConstArrayView<FKey> Changes, bool bTransact) const;
};
