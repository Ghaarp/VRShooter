#include "PalmEdit.h"

#include "PalmKeys.h"
#include "Animation/AnimData/IAnimationDataController.h"
#include "Animation/AnimData/IAnimationDataModel.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Editor.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "Engine/SimpleConstructionScript.h"
#include "Engine/SCS_Node.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/World.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "ScopedTransaction.h"

namespace
{
FString BindingText(const FPalmPose& Pose)
{
	FString Result;
	FPalmPose::StaticStruct()->ExportText(Result, &Pose, nullptr, nullptr, PPF_None, nullptr);
	return Result;
}

UInteractionPointSocket* ResolveSocket(AActor* Owner, const USCS_Node& Node)
{
	if (!IsValid(Owner))
		return nullptr;
	auto* Field = FindFProperty<FObjectPropertyBase>(Owner->GetClass(), Node.GetVariableName());
	auto* Socket = Field ? Cast<UInteractionPointSocket>(Field->GetObjectPropertyValue_InContainer(Owner)) : nullptr;
	return IsValid(Socket) && Socket->GetOwner() == Owner && Socket->GetWorld() == Owner->GetWorld() ? Socket : nullptr;
}
}

bool FPalmEdit::Fail(const FString& Reason)
{
	Status = Reason;
	return false;
}

bool FPalmEdit::Identify(UInteractionPointSocket* Selected)
{
	if (!IsValid(Selected))
		return false;
	auto* Owner = Selected->GetOwner();
	UClass* Class = Owner ? Owner->GetClass() : Selected->GetTypedOuter<UBlueprintGeneratedClass>();
	Blueprint = Class ? UBlueprint::GetBlueprintFromClass(Class) : nullptr;
	if (!Blueprint.IsValid() || !Blueprint->SimpleConstructionScript)
		return false;
	NodeId.Invalidate();
	for (auto* Entry : Blueprint->SimpleConstructionScript->GetAllNodes())
		if (Entry->ComponentTemplate == Selected || ResolveSocket(Owner, *Entry) == Selected)
		{
			if (NodeId.IsValid())
				return Fail(TEXT("Ambiguous socket selection"));
			NodeId = Entry->VariableGuid;
		}

	auto* Template = Socket();
	if (!Template || Template->GetHand() == InteractablePointHand::None || !Template->GetSkeletalMeshAsset())
		return Fail(TEXT("Select one Blueprint hand socket with a side and a preview mesh"));
	Mesh = Template->GetSkeletalMeshAsset();
	bLeft = Template->GetHand() == InteractablePointHand::Left;
	const auto& Skeleton = Mesh->GetRefSkeleton();
	for (int32 I = 0; I < Palm::BoneCount; ++I)
	{
		const int32 Index = Skeleton.FindBoneIndex(Palm::Bone(bLeft, I));
		if (Index == INDEX_NONE)
			return Fail(TEXT("The preview mesh is missing a finger chain"));
		Ref.Local[I] = Skeleton.GetRefBonePose()[Index].GetRotation();
	}
	Values.SetNum(Template->HandPose.Channels.Num());
	Touches.Init(false, Values.Num());
	return true;
}

USCS_Node* FPalmEdit::Node() const
{
	if (!Blueprint.IsValid() || !NodeId.IsValid() || !Blueprint->SimpleConstructionScript)
		return nullptr;
	USCS_Node* Match = nullptr;
	for (auto* Entry : Blueprint->SimpleConstructionScript->GetAllNodes())
		if (Entry->VariableGuid == NodeId)
		{
			if (Match)
				return nullptr;
			Match = Entry;
		}
	return Match;
}

UInteractionPointSocket* FPalmEdit::Socket() const
{
	auto* Entry = Node();
	return Entry ? Cast<UInteractionPointSocket>(Entry->ComponentTemplate) : nullptr;
}

bool FPalmEdit::Assemble(FPreviewScene& Scene)
{
	if (Hand.IsValid())
		Scene.RemoveComponent(Hand.Get());
	Hand.Reset();
	if (Item.IsValid())
		Item->Destroy();
	auto* Entry = Node();
	if (!Entry || !Socket() || !Blueprint->GeneratedClass || Blueprint->Status == BS_Error)
		return Fail(TEXT("Socket unavailable. Recompile and reopen the editor."));
	FActorSpawnParameters Params;
	Params.ObjectFlags = RF_Transient;
	Params.bTemporaryEditorActor = true;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	Item = Scene.GetWorld()->SpawnActor<AActor>(Blueprint->GeneratedClass, FTransform::Identity, Params);
	auto* Instance = ResolveSocket(Item.Get(), *Entry);
	if (!Instance
		|| Instance->GetWorld() != Scene.GetWorld()
		|| Instance->GetSkeletalMeshAsset() != Mesh.Get()
		|| Instance->GetHand() != (bLeft ? InteractablePointHand::Left : InteractablePointHand::Right))
		return Fail(TEXT("The selected socket could not be resolved on the preview item."));
	for (auto* Other : TInlineComponentArray<UInteractionPointSocket*>(Item.Get()))
		Other->SetVisibility(false);
	auto* Overlay = NewObject<UPoseableMeshComponent>(GetTransientPackage(), NAME_None, RF_Transient);
	Overlay->SetSkinnedAssetAndUpdate(Mesh.Get());
	Overlay->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Scene.AddComponent(Overlay, Instance->GetPreviewTransform());
	Hand = Overlay;
	LastPlacement = Socket()->GetRelativeTransform();
	bPlacementLost = false;
	Display();
	return true;
}

bool FPalmEdit::RefreshPlacement()
{
	// Blueprint viewport deltas also send "finished" component moves. Wait for the transaction.
	if (!Working.IsValid() || GIsTransacting || (GEditor && GEditor->IsTransactionActive()))
		return false;
	auto* Entry = Node();
	auto* Instance = Entry ? ResolveSocket(Item.Get(), *Entry) : nullptr;
	auto* Template = Entry ? Cast<UInteractionPointSocket>(Entry->ComponentTemplate) : nullptr;
	bPlacementLost = !Instance
		|| !Hand.IsValid()
		|| !Matches()
		|| Instance->GetSkeletalMeshAsset() != Mesh.Get()
		|| Instance->GetHand() != Template->GetHand();
	if (bPlacementLost)
		return false;

	const auto Relative = Template->GetRelativeTransform();
	if (Relative.Equals(LastPlacement))
		return false;
	// Only the isolated item supplies the parent transform. The gizmo reads the overlay.
	Instance->SetRelativeTransform(Relative);
	Hand->SetWorldTransform(Instance->GetPreviewTransform());
	LastPlacement = Relative;
	return true;
}

TObjectPtr<UAnimSequence>* FPalmEdit::Target(FPalmPose& Pose) const
{
	if (Channel == INDEX_NONE)
		return &Pose.BasePose;
	if (!Pose.Channels.IsValidIndex(Channel))
		return nullptr;
	auto& C = Pose.Channels[Channel];
	if (bTouch && C.Mode != EPalmSampling::PoseWeight)
		return nullptr;
	return bTouch ? &C.TouchPose : &C.Animation;
}

bool FPalmEdit::Matches() const
{
	auto* S = Socket();
	if (!S
		|| S->GetSkeletalMeshAsset() != Mesh.Get()
		|| !Mesh.IsValid()
		|| S->HandPose.Channels.Num() != Values.Num())
		return false;
	auto* Field = Target(S->HandPose);
	return Field && *Field == Original.Get()
		&& bMotion == (Channel != INDEX_NONE && S->HandPose.Channels[Channel].Mode == EPalmSampling::SequenceTime)
		&& (Channel == INDEX_NONE || Mask == (S->HandPose.Channels[Channel].Fingers & Palm::All))
		&& S->GetHand() == (bLeft ? InteractablePointHand::Left : InteractablePointHand::Right);
}

bool FPalmEdit::Select(int32 InChannel, bool bInTouch)
{
	++Generation;
	History.Reset();
	Tracks.Reset();
	Working.Reset();
	Original.Reset();
	OriginalKeys.Reset();
	Pending.Reset();
	bInvalidData = false;
	bMotion = false;
	bResizeBlocked = false;
	ResizeIssue.Reset();
	auto* S = Socket();
	if (!S || !Mesh.IsValid() || (InChannel != INDEX_NONE && !S->HandPose.Channels.IsValidIndex(InChannel)))
		return Fail(TEXT("Missing socket or channel"));
	OriginalBinding = BindingText(S->HandPose);
	Channel = InChannel;
	bTouch = bInTouch;
	Frame = 0;
	bPreview = false;
	Mask = Channel == INDEX_NONE ? Palm::All : S->HandPose.Channels[Channel].Fingers & Palm::All;
	auto* Field = Target(S->HandPose);
	if (!Mask || !Field)
		return Fail(TEXT("Choose a nonempty mask and a valid target"));
	Joint = 0;
	while (!(Palm::Finger(Joint) & Mask))
		++Joint;
	Original.Reset(Field->Get());
	if (Original.IsValid())
	{
		if (Original->GetSkeleton() != Mesh->GetSkeleton() || Original->IsValidAdditive() || !Original->GetDataModel())
			return Fail(TEXT("Select a non-additive animation on the preview mesh skeleton"));
		OriginalData = Original->GetDataModel()->GenerateGuid();
	}
	bMotion = Channel != INDEX_NONE && !bTouch && S->HandPose.Channels[Channel].Mode == EPalmSampling::SequenceTime;
	bStatic = !bMotion && (!Original.IsValid() || Original->GetDataModel()->GetNumberOfFrames() == 1);
	if (bStatic && Original.IsValid())
	{
		Palm::FClip Clip;
		Palm::FRotations First, Last;
		if (Clip.Bind(Original.Get(), Mesh.Get(), bLeft, Mask))
		{
			Clip.Sample(First, 0.);
			Clip.Sample(Last, 1.);
			for (int32 I = 0; I < Palm::BoneCount; ++I)
				if (!First.Local[I].Equals(Last.Local[I]))
					bStatic = false;
		}
	}
	bInterpolate = !Original.IsValid() && !bStatic;
	OriginalKeys.Reset(UPalmKeyData::Find(Original.Get()));
	if (OriginalKeys.IsValid())
	{
		bInvalidData = !OriginalKeys->Matches(*Original);
		if (!bInvalidData)
		{
			Tracks = OriginalKeys->Tracks;
			bStatic = OriginalKeys->bStatic && !bMotion;
			bInterpolate = OriginalKeys->bInterpolate;
		}
	}
	if (!bStatic && !bMotion && !bTouch && Channel != INDEX_NONE && Original.IsValid())
		Frame = Original->GetDataModel()->GetNumberOfFrames();
	return Rebuild();
}

bool FPalmEdit::Apply(const FChange& Change, FChange* Inverse, bool bSetKey)
{
	const auto* Model = Working->GetDataModel();
	const FName Name = Change.Bone;
	const int32 At = Change.Frame;
	if (At < 0 || At > End() || !Change.Rotation.IsNormalized())
		return false;
	const int32 Index = Mesh->GetRefSkeleton().FindBoneIndex(Name);
	if (Index == INDEX_NONE)
		return false;
	auto& Track = Tracks.FindOrAdd(Name);
	TArray<FTransform> Samples;
	if (Model->IsValidBoneTrackName(Name))
		Model->GetBoneTrackTransforms(Name, Samples);
	else
	{
		auto Local = Mesh->GetRefSkeleton().GetRefBonePose()[Index];
		if (!Track.bAdded)
		{
			Palm::FRotations Inherited = Ref;
			Palm::FClip Base;
			if (Channel != INDEX_NONE && Base.Bind(Socket()->HandPose.BasePose, Mesh.Get(), bLeft, Mask))
				Base.Sample(Inherited, 0.);
			Track.Seed = Inherited.Local[Joint];
			Track.bAdded = true;
		}
		Local.SetRotation(Track.Seed);
		Samples.Add(Local);
	}
	if (Samples.Num() == 1)
	{
		const auto First = Samples[0];
		Samples.Init(First, Model->GetNumberOfKeys());
	}
	if (Samples.Num() != Model->GetNumberOfKeys() || !Samples.IsValidIndex(At))
		return false;

	const FQuat Before = Samples[At].GetRotation();
	const auto* Old = Track.Previous.Find(At);
	const TOptional<FQuat> Prior = Old ? TOptional<FQuat>(*Old) : TOptional<FQuat>();
	if (Inverse)
		*Inverse = {Name, At, Before, Prior};
	auto Mark = [&](const TOptional<FQuat>& Value)
	{
		if (Value)
			Track.Previous.Add(At, *Value);
		else
			Track.Previous.Remove(At);
	};
	if (bSetKey)
		Track.Previous.FindOrAdd(At, Before);
	else
		Mark(Change.Previous);
	Samples[At].SetRotation(Change.Rotation);
	if (Track.bAdded && Track.Previous.IsEmpty())
		Samples.Reset();
	else if (bStatic)
	{
		for (auto& Sample : Samples)
			Sample.SetRotation(Change.Rotation);
	}
	else if (bInterpolate)
		Track.Interpolate(Samples);
	if (PalmKeys::Update(*Working, Name, Samples, false))
		return true;
	Mark(Prior);
	return false;
}

bool FPalmEdit::Rebuild(int32 InitialIntervals)
{
	if (!Matches())
		return Fail(TEXT("Socket or channel changed. Reopen Edit Hand Pose."));
	if (Original.IsValid())
	{
		Working.Reset(DuplicateObject<UAnimSequence>(Original.Get(), GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), UAnimSequence::StaticClass(), TEXT("PalmWork"))));
		Working->ClearFlags(RF_Public | RF_Standalone);
	}
	else
	{
		Tracks.Reset();
		bInterpolate = !bStatic;
		Working.Reset(PalmKeys::Create(GetTransientPackage(), NAME_None, Mesh.Get(), InitialIntervals));
		Palm::FRotations Initial = Ref;
		Palm::FClip Base;
		if (Channel != INDEX_NONE && Base.Bind(Socket()->HandPose.BasePose, Mesh.Get(), bLeft, Palm::All))
			Base.Sample(Initial, 0.);
		IAnimationDataController::FScopedBracket Scope(Working->GetController(), NSLOCTEXT("Palm", "Seed", "Initial hand pose"), false);
		for (int32 I = 0; I < Palm::BoneCount; ++I)
			if (Mask & Palm::Finger(I))
			{
				const FName Name = Palm::Bone(bLeft, I);
				Tracks.Add(Name).Seed = Initial.Local[I];
				if (!PalmKeys::Write(*Working, Name, 0, Initial.Local[I], true))
					return Fail(TEXT("Cannot initialize the finger tracks"));
			}
	}
	Frame = FMath::Clamp(Frame, 0, End());
	TargetIntervals = LastFrame();
	ResizeIssue = bMotion ? CheckMotion(*Working) : FString();
	bResizeBlocked = !ResizeIssue.IsEmpty();
	Status.Reset();
	Display();
	return true;
}

int32 FPalmEdit::LastFrame() const
{
	return Working.IsValid() ? Working->GetDataModel()->GetNumberOfFrames() : 0;
}

FQuat FPalmEdit::Rotation() const
{
	if (Hand.IsValid())
	{
		const int32 Index = Hand->GetBoneIndex(Bone());
		if (Hand->BoneSpaceTransforms.IsValidIndex(Index))
			return Hand->BoneSpaceTransforms[Index].GetRotation();
	}
	return FQuat::Identity;
}

void FPalmEdit::Rotate(const FQuat& Value)
{
	if (!CanEdit() || Value.ContainsNaN())
		return;
	const int32 Index = Hand->GetBoneIndex(Bone());
	if (!Hand->BoneSpaceTransforms.IsValidIndex(Index))
		return;
	if (!Pending)
		RotationStart = Rotation();
	const auto Normalized = Value.GetNormalized();
	if (Normalized.Equals(RotationStart))
		Pending.Reset();
	else
		Pending = Normalized;
	Hand->BoneSpaceTransforms[Index].SetRotation(Normalized);
	Hand->RefreshBoneTransforms();
	Hand->MarkRenderDynamicDataDirty();
	Status = Pending ? TEXT("Rotation pending. Moving to another joint or frame sets a key.") : TEXT("");
}

bool FPalmEdit::CanEdit() const
{
	return !bPreview && !bPlacementLost && Working.IsValid() && Hand.IsValid() && Matches()
		&& Joint >= 0 && Joint < Palm::BoneCount && (Mask & Palm::Finger(Joint));
}

bool FPalmEdit::HasKey() const
{
	const auto* Track = Tracks.Find(Bone());
	return Track && Track->Previous.Contains(Frame);
}

bool FPalmEdit::Key(const FQuat& Value)
{
	if (!CanEdit() || !Value.IsNormalized())
		return Fail(TEXT("No editable finger. Check the socket and edit mode."));
	FChange Inverse;
	if (!Apply({Bone(), Frame, Value, {}}, &Inverse, true))
		return Fail(TEXT("Could not write this rotation"));
	History.Add(Inverse);
	Pending.Reset();
	Status = TEXT("Key set in working copy");
	Display();
	return true;
}

bool FPalmEdit::DeleteKey()
{
	if (!CanEdit() || !HasKey() || Pending)
		return false;
	FChange Inverse;
	if (!Apply({Bone(), Frame, Tracks[Bone()].Previous[Frame], {}}, &Inverse))
		return Fail(TEXT("Could not remove this key"));
	History.Add(Inverse);
	Status = TEXT("Key removed from working copy");
	Display();
	return true;
}

void FPalmEdit::Undo()
{
	if (!CanUndo())
		return;
	if (!bResizeBlocked)
		ResizeIssue.Reset();
	if (Pending)
		Pending.Reset();
	else if (auto Before = History.Last().BeforeResize)
	{
		Working = MoveTemp(Before->Clip);
		Tracks = MoveTemp(Before->Tracks);
		Joint = Before->Joint;
		Pending = Before->Pending;
		RotationStart = Before->RotationStart;
		Frame = History.Pop().Frame;
		TargetIntervals = LastFrame();
	}
	else
	{
		if (!Apply(History.Last(), nullptr))
		{
			Fail(TEXT("Could not undo this key"));
			return;
		}
		History.Pop();
	}
	Status.Reset();
	Display();
}

bool FPalmEdit::Flush()
{
	return !Pending || Key(*Pending);
}

bool FPalmEdit::Move(int32 NewJoint, int32 NewFrame)
{
	if (!CanEdit()
		|| NewJoint < 0
		|| NewJoint >= Palm::BoneCount
		|| !(Mask & Palm::Finger(NewJoint))
		|| NewFrame < 0
		|| NewFrame > End())
		return false;
	if (NewJoint == Joint && NewFrame == Frame)
		return true;
	if (!Flush())
		return false;
	Joint = NewJoint;
	Frame = NewFrame;
	Display();
	return true;
}

bool FPalmEdit::Preview(bool bEnable)
{
	if (bPlacementLost
		|| !Working.IsValid()
		|| !Matches()
		|| (bEnable && !Flush()))
		return false;
	if (bEnable == bPreview)
		return true;
	bPreview = bEnable;
	Display();
	return true;
}

void FPalmEdit::Display()
{
	if (!Hand.IsValid() || !Working.IsValid() || !Matches())
		return;
	FPalmPose Pose = Socket()->HandPose;
	*Target(Pose) = Working.Get();
	Palm::FRotations Result = Ref;
	Palm::FBinding Binding;
	TArray<FString> Warnings;
	Binding.Bind(Pose, Mesh.Get(), bLeft, &Warnings);
	Diagnostics = FString::Join(Warnings, TEXT("\n"));
	if (bInvalidData)
		Diagnostics = TEXT("Invalid or outdated hand keys. Use Save As for a frame-local copy.\n") + Diagnostics;
	if (bPreview)
	{
		for (int32 I = 0; I < Values.Num(); ++I)
			Values[I].Contact = Touches[I] || Values[I].Pressure > 0.f ? 1.f : 0.f;
		Binding.Evaluate(Result, Values);
	}
	else
	{
		if (Channel != INDEX_NONE)
			Binding.Base.Sample(Result, 0.);
		Palm::FClip Edit;
		if (Edit.Bind(Working.Get(), Mesh.Get(), bLeft, Mask))
			Edit.Sample(Result, LastFrame() ? double(Frame) / LastFrame() : 0.);
		if (Pending)
			Result.Local[Joint] = *Pending;
	}
	for (int32 I = 0; I < Palm::BoneCount; ++I)
	{
		const int32 Index = Hand->GetBoneIndex(Palm::Bone(bLeft, I));
		if (Hand->BoneSpaceTransforms.IsValidIndex(Index))
			Hand->BoneSpaceTransforms[Index].SetRotation(Result.Local[I]);
	}
	Hand->RefreshBoneTransforms();
	Hand->MarkRenderDynamicDataDirty();
}

void FPalmEdit::StoreKeys(UAnimSequence& Clip) const
{
	auto* Data = NewObject<UPalmKeyData>(&Clip, NAME_None, RF_Transactional);
	Data->Model = Clip.GetDataModel()->GenerateGuid();
	Data->bInterpolate = bInterpolate;
	Data->bStatic = bStatic;
	for (const auto& Pair : Tracks)
		if (Clip.GetDataModel()->IsValidBoneTrackName(Pair.Key))
			Data->Tracks.Add(Pair.Key, Pair.Value);
	Clip.AddAssetUserData(Data);
}

bool FPalmEdit::UpdateOriginal(TFunctionRef<bool(UAnimSequence&)> Save)
{
	if (bInvalidData || !Original.IsValid() || History.IsEmpty())
		return Fail(TEXT("Choose Save As or edit a key on a valid animation"));
	const auto* Package = Original->GetOutermost();
	if (Package == GetTransientPackage() || !FPackageName::IsValidLongPackageName(Package->GetName(), false))
		return Fail(TEXT("The source is not a writable content package. Use Save As."));
	TMap<FName, TArray<FTransform>> Backup;
	const bool bDirty = Original->GetOutermost()->IsDirty();
	const int32 OriginalEnd = Original->GetDataModel()->GetNumberOfFrames();
	// A second resize can return to the same duration with different key times.
	const bool bResized = History.ContainsByPredicate([](const FChange& Change) { return Change.BeforeResize.IsValid(); });
	if (bResized)
	{
		if (!CheckMotion(*Original).IsEmpty())
			return Fail(TEXT("Source motion changed. Reopen before updating."));
		for (const auto& Pair : Tracks)
			Backup.Add(Pair.Key);
	}
	else
		for (const auto& Change : History)
			Backup.FindOrAdd(Change.Bone);
	for (auto& Pair : Backup)
		if (Original->GetDataModel()->IsValidBoneTrackName(Pair.Key))
			Original->GetDataModel()->GetBoneTrackTransforms(Pair.Key, Pair.Value);
	FScopedTransaction Transaction(NSLOCTEXT("Palm", "Update", "Update hand animation"));
	Original->Modify();
	bool bOk = true;
	{
		IAnimationDataController::FScopedBracket Scope(Original->GetController(), NSLOCTEXT("Palm", "Keys", "Set hand keys"), true);
		if (OriginalEnd != LastFrame())
			Original->GetController().SetNumberOfFrames(FFrameNumber(LastFrame()), true);
		bOk = Original->GetDataModel()->GetNumberOfFrames() == LastFrame();
		for (const auto& Pair : Backup)
		{
			if (!bOk)
				break;
			TArray<FTransform> Samples;
			if (Working->GetDataModel()->IsValidBoneTrackName(Pair.Key))
				Working->GetDataModel()->GetBoneTrackTransforms(Pair.Key, Samples);
			if (!PalmKeys::Update(*Original, Pair.Key, Samples, true))
			{
				bOk = false;
				break;
			}
		}
	}
	if (bOk)
	{
		StoreKeys(*Original);
		if (Save(*Original))
			return true;
	}
	Transaction.Cancel();
	if (Original->GetDataModel()->GetNumberOfFrames() != OriginalEnd)
		Original->GetController().SetNumberOfFrames(FFrameNumber(OriginalEnd), false);
	for (const auto& Pair : Backup)
		if (!PalmKeys::Update(*Original, Pair.Key, Pair.Value, false))
			return Fail(TEXT("Could not restore a source track. Reload the animation from disk."));
	Original->RemoveUserDataOfClass(UPalmKeyData::StaticClass());
	// Sequencer can re-encode identical rotations with a different model hash.
	OriginalData = Original->GetDataModel()->GenerateGuid();
	if (OriginalKeys.IsValid())
	{
		OriginalKeys->Model = OriginalData;
		Original->AddAssetUserData(OriginalKeys.Get());
	}
	Original->GetOutermost()->SetDirtyFlag(bDirty);
	return Fail(TEXT("Update failed. Check source control and write access."));
}

FString FPalmEdit::SuggestedName() const
{
	const auto* Entry = Node();
	if (!Entry
		|| bPlacementLost
		|| !Working.IsValid()
		|| !Matches())
		return {};
	const FString Name = Entry->GetVariableName().ToString();
	if (Channel == INDEX_NONE)
		return FString::Printf(TEXT("AS_%s_BasePose"), *Name);
	return FString::Printf(TEXT("AS_%s_Channel%d%sPose"), *Name, Channel, bTouch ? TEXT("Touch") : TEXT(""));
}

bool FPalmEdit::Commit(const FString& NewPackage)
{
	RefreshPlacement();
	if (!Working.IsValid()
		|| bPlacementLost
		|| !Matches()
		|| !Item.IsValid()
		|| !Hand.IsValid()
		|| !ResolveSocket(Item.Get(), *Node())
		|| Blueprint->Status == BS_Error
		|| BindingText(Socket()->HandPose) != OriginalBinding)
		return Fail(TEXT("Socket changed or preview lost. Reopen before saving."));
	if (Original.IsValid() && (!Original->GetDataModel()
		|| Original->GetDataModel()->GenerateGuid() != OriginalData
		|| OriginalKeys.Get() != UPalmKeyData::Find(Original.Get())))
		return Fail(TEXT("Source animation changed. Reopen before saving."));
	if (!Flush())
		return false;
	if (NewPackage.IsEmpty())
	{
		if (!UpdateOriginal(PalmKeys::Save))
			return false;
	}
	else
	{
		if (!FPackageName::IsValidLongPackageName(NewPackage, false)
			|| FPackageName::DoesPackageExist(NewPackage) || FindPackage(nullptr, *NewPackage))
			return Fail(TEXT("Choose an unused content path"));
		auto* Copy = DuplicateObject<UAnimSequence>(Working.Get(), CreatePackage(*NewPackage),
			*FPackageName::GetLongPackageAssetName(NewPackage));
		Copy->ClearFlags(RF_Transient);
		Copy->SetFlags(RF_Public | RF_Standalone | RF_Transactional);
		StoreKeys(*Copy);
		if (!PalmKeys::Save(*Copy))
		{
			Copy->ClearFlags(RF_Public | RF_Standalone);
			Copy->MarkAsGarbage();
			return Fail(TEXT("Save As failed. No binding changed."));
		}
		FAssetRegistryModule::AssetCreated(Copy);
		if (!Matches())
			return Fail(TEXT("Copy saved but the original socket changed. Assign manually."));
		FScopedTransaction Transaction(NSLOCTEXT("Palm", "Bind", "Assign hand animation"));
		auto* S = Socket();
		Blueprint->Modify();
		S->Modify();
		*Target(S->HandPose) = Copy;
		S->PostEditChange();
		FBlueprintEditorUtils::MarkBlueprintAsModified(Blueprint.Get());
	}
	if (!Select(Channel, bTouch))
		return false;
	Status = NewPackage.IsEmpty() ? TEXT("Animation updated") : TEXT("Copy assigned. Save the item Blueprint.");
	return true;
}
