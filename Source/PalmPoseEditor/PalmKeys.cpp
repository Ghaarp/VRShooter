#include "PalmKeys.h"

#include "Animation/AnimData/IAnimationDataController.h"
#include "Animation/AnimData/IAnimationDataModel.h"
#include "Animation/AnimSequence.h"
#include "Animation/Skeleton.h"
#include "Engine/SkeletalMesh.h"
#include "UObject/SavePackage.h"

namespace PalmKeys
{
UAnimSequence* Create(UObject* Outer, FName Name, USkeletalMesh* Mesh, int32 Frames, TOptional<FFrameRate> Rate)
{
	auto* Clip = NewObject<UAnimSequence>(Outer, Name, RF_Transactional);
	Clip->SetSkeleton(Mesh->GetSkeleton());
	Clip->SetPreviewMesh(Mesh);
	auto& Controller = Clip->GetController();
	Controller.InitializeModel();
	IAnimationDataController::FScopedBracket Scope(Controller, NSLOCTEXT("Palm", "New", "New hand animation"), false);
	if (Rate)
		Controller.SetFrameRate(*Rate, false);
	Controller.SetNumberOfFrames(FFrameNumber(Frames), false);
	Controller.NotifyPopulated();
	return Clip;
}

bool Write(UAnimSequence& Clip, FName Bone, int32 Frame, const FQuat& Rotation, bool bStatic, bool bTransact)
{
	const auto* Model = Clip.GetDataModel();
	const int32 Count = Model->GetNumberOfKeys();
	const auto& Ref = Clip.GetSkeleton()->GetReferenceSkeleton();
	const int32 Index = Ref.FindBoneIndex(Bone);
	if (Frame < 0 || Frame >= Count || Index == INDEX_NONE || !Rotation.IsNormalized())
		return false;

	TArray<FTransform> Keys;
	const bool bNew = !Model->IsValidBoneTrackName(Bone);
	if (bNew)
		Keys.Add(Ref.GetRefBonePose()[Index]);
	else
		Model->GetBoneTrackTransforms(Bone, Keys);
	if (Keys.Num() != Count && Keys.Num() != 1)
		return false;
	if (Keys.Num() == 1)
	{
		const FTransform First = Keys[0];
		Keys.Init(First, Count);
	}
	for (int32 I = 0; I < Count; ++I)
		if (bStatic || I == Frame)
			Keys[I].SetRotation(Rotation);
	return Update(Clip, Bone, Keys, bTransact);
}

bool Update(UAnimSequence& Clip, FName Bone, TConstArrayView<FTransform> Keys, bool bTransact)
{
	auto& Controller = Clip.GetController();
	const bool bNew = !Clip.GetDataModel()->IsValidBoneTrackName(Bone);
	if (Keys.IsEmpty())
		return bNew || Controller.RemoveBoneTrack(Bone, bTransact);
	TArray<FVector3f> Positions, Scales;
	TArray<FQuat4f> Rotations;
	for (const FTransform& Key : Keys)
	{
		Positions.Add(FVector3f(Key.GetTranslation()));
		Scales.Add(FVector3f(Key.GetScale3D()));
		Rotations.Add(FQuat4f(Key.GetRotation()));
	}
	if (bNew && !Controller.AddBoneCurve(Bone, bTransact))
		return false;
	return Controller.SetBoneTrackKeys(Bone, Positions, Rotations, Scales, bTransact);
}

bool Save(UAnimSequence& Clip)
{
	auto* Package = Clip.GetOutermost();
	if (!Package || Package == GetTransientPackage() || !FPackageName::IsValidLongPackageName(Package->GetName(), false))
		return false;
	const FString File = FPackageName::LongPackageNameToFilename(Package->GetName(), FPackageName::GetAssetPackageExtension());
	FSavePackageArgs SaveArgs;
	SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
	SaveArgs.SaveFlags = SAVE_NoError;
	return UPackage::SavePackage(Package, &Clip, *File, SaveArgs);
}
}
