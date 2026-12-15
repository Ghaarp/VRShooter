#include "PalmEdit.h"

#include "PalmKeys.h"
#include "Animation/AnimData/IAnimationDataController.h"
#include "Animation/AnimData/IAnimationDataModel.h"
#include "AssetRegistry/AssetRegistryModule.h"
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
	Display();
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
	if (!S || S->GetSkeletalMeshAsset() != Mesh.Get() || !Mesh.IsValid() || S->HandPose.Channels.Num() != Values.Num())
		return false;
	auto* Field = Target(S->HandPose);
	return Field && *Field == Original.Get()
		&& (Channel == INDEX_NONE || Mask == (S->HandPose.Channels[Channel].Fingers & Palm::All))
		&& S->GetHand() == (bLeft ? InteractablePointHand::Left : InteractablePointHand::Right);
}

bool FPalmEdit::Select(int32 InChannel, bool bInTouch)
{
	auto* S = Socket();
	if (!S || !Mesh.IsValid() || (InChannel != INDEX_NONE && !S->HandPose.Channels.IsValidIndex(InChannel)))
		return Fail(TEXT("Missing socket or channel"));
	OriginalBinding = BindingText(S->HandPose);
	Pending.Reset();
	Channel = InChannel;
	bTouch = bInTouch;
	Frame = 0;
	bPreview = false;
	Keys.Reset();
	Working.Reset();
	Original.Reset();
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
	const bool bMotion = Channel != INDEX_NONE && !bTouch && S->HandPose.Channels[Channel].Mode == EPalmSampling::SequenceTime;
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
	NewFrames = 1;
	if (!bMotion && !bTouch && Channel != INDEX_NONE && Original.IsValid())
		Frame = Original->GetDataModel()->GetNumberOfFrames();
	return Rebuild();
}

bool FPalmEdit::Apply(UAnimSequence& Clip, TConstArrayView<FKey> Changes, bool bTransact) const
{
	IAnimationDataController::FScopedBracket Scope(Clip.GetController(), NSLOCTEXT("Palm", "Keys", "Set hand keys"), bTransact);
	for (const FKey& K : Changes)
	{
		if (!(Mask & Palm::Finger(K.Joint)))
			return false;
		const FName Name = Palm::Bone(bLeft, K.Joint);
		if (!bStatic && !Clip.GetDataModel()->IsValidBoneTrackName(Name))
		{
			// A previously absent track inherited the base at every other frame.
			Palm::FRotations Inherited = Ref;
			Palm::FClip Base;
			if (Channel != INDEX_NONE && Base.Bind(Socket()->HandPose.BasePose, Mesh.Get(), bLeft, Mask))
				Base.Sample(Inherited, 0.);
			if (!PalmKeys::Write(Clip, Name, 0, Inherited.Local[K.Joint], true, bTransact))
				return false;
		}
		if (!PalmKeys::Write(Clip, Name, K.Frame, K.Rotation, bStatic, bTransact))
			return false;
	}
	return true;
}

bool FPalmEdit::Rebuild()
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
		Working.Reset(PalmKeys::Create(GetTransientPackage(), NAME_None, Mesh.Get(), NewFrames));
		Palm::FRotations Initial = Ref;
		Palm::FClip Base;
		if (Channel != INDEX_NONE && Base.Bind(Socket()->HandPose.BasePose, Mesh.Get(), bLeft, Palm::All))
			Base.Sample(Initial, 0.);
		IAnimationDataController::FScopedBracket Scope(Working->GetController(), NSLOCTEXT("Palm", "Seed", "Initial hand pose"), false);
		for (int32 I = 0; I < Palm::BoneCount; ++I)
			if ((Mask & Palm::Finger(I)) && !PalmKeys::Write(*Working, Palm::Bone(bLeft, I), 0, Initial.Local[I], true))
				return Fail(TEXT("Cannot initialize the finger tracks"));
	}
	if (!Apply(*Working, Keys, false))
		return Fail(TEXT("Failed to rebuild the working animation"));
	Frame = FMath::Clamp(Frame, 0, LastFrame());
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
	if (!Hand.IsValid() || bPreview || !Working.IsValid())
		return;
	const int32 Index = Hand->GetBoneIndex(Bone());
	if (!Hand->BoneSpaceTransforms.IsValidIndex(Index))
		return;
	Pending = Value.GetNormalized();
	Hand->BoneSpaceTransforms[Index].SetRotation(*Pending);
	Hand->RefreshBoneTransforms();
	Hand->MarkRenderDynamicDataDirty();
	Status = TEXT("Set Key to keep this rotation or undo to discard it.");
}

bool FPalmEdit::Key(const FQuat& Value)
{
	if (!Working.IsValid() || bPreview || !Matches() || Joint < 0 || Joint >= Palm::BoneCount)
		return Fail(TEXT("No editable finger. Check the socket and edit mode."));
	const FKey Change{Frame, Joint, Value.GetNormalized()};
	if (!Apply(*Working, MakeArrayView(&Change, 1), false))
		return Fail(TEXT("Could not write this rotation"));
	Keys.Add(Change);
	Pending.Reset();
	Status = TEXT("Working copy changed");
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

bool FPalmEdit::Commit(const FString& NewPackage)
{
	if (Pending)
		return Fail(TEXT("Set or discard the pending rotation before saving."));
	if (!Working.IsValid()
		|| !Matches()
		|| !Item.IsValid()
		|| !Hand.IsValid()
		|| !ResolveSocket(Item.Get(), *Node())
		|| Blueprint->Status == BS_Error
		|| BindingText(Socket()->HandPose) != OriginalBinding)
		return Fail(TEXT("Socket changed or preview lost. Reopen before saving."));
	if (Original.IsValid() && Original->GetDataModel()->GenerateGuid() != OriginalData)
		return Fail(TEXT("Source animation changed. Reopen before saving."));
	if (NewPackage.IsEmpty())
	{
		if (!Original.IsValid() || Keys.IsEmpty())
			return Fail(TEXT("Choose Save As or set a key on an existing animation"));
		TMap<FName, TArray<FTransform>> Backup;
		const bool bDirty = Original->GetOutermost()->IsDirty();
		for (const FKey& K : Keys)
		{
			const FName Name = Palm::Bone(bLeft, K.Joint);
			if (Backup.Contains(Name))
				continue;
			auto& Samples = Backup.Add(Name);
			if (Original->GetDataModel()->IsValidBoneTrackName(Name))
				Original->GetDataModel()->GetBoneTrackTransforms(Name, Samples);
		}
		FScopedTransaction Transaction(NSLOCTEXT("Palm", "Update", "Update hand animation"));
		Original->Modify();
		if (!Apply(*Original, Keys, true) || !PalmKeys::Save(*Original))
		{
			Transaction.Cancel();
			for (const auto& Pair : Backup)
				PalmKeys::Update(*Original, Pair.Key, Pair.Value, false);
			Original->GetOutermost()->SetDirtyFlag(bDirty);
			return Fail(TEXT("Update failed. Check source control and write access."));
		}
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
