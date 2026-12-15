// Fill out your copyright notice in the Description page of Project Settings.


#include "InteractiveSystem/Component/InteractionPointSocket.h"
#include "Engine/SkeletalMesh.h"
#include "InteractiveSystem/Component/InteractionPoint.h"

bool Palm::Frames(const USkeletalMesh& Mesh, bool bLeft, FTransform& Wrist, FTransform& PalmFrame)
{
	const FReferenceSkeleton& Skeleton = Mesh.GetRefSkeleton();
	const int32 WristIndex = Skeleton.FindBoneIndex(bLeft ? TEXT("hand_l") : TEXT("hand_r"));
	const int32 MiddleIndex = Skeleton.FindBoneIndex(bLeft ? TEXT("middle_01_l") : TEXT("middle_01_r"));
	const int32 IndexIndex = Skeleton.FindBoneIndex(bLeft ? TEXT("index_01_l") : TEXT("index_01_r"));
	const int32 PinkyIndex = Skeleton.FindBoneIndex(bLeft ? TEXT("pinky_01_l") : TEXT("pinky_01_r"));
	if (WristIndex == INDEX_NONE
		|| MiddleIndex == INDEX_NONE
		|| IndexIndex == INDEX_NONE
		|| PinkyIndex == INDEX_NONE)
		return false;

	Wrist = Skeleton.GetBoneAbsoluteTransform(WristIndex);
	Wrist.SetScale3D(FVector::OneVector);
	const FVector AlongPalm = Skeleton.GetBoneAbsoluteTransform(MiddleIndex).GetLocation() - Wrist.GetLocation();
	const FVector AcrossPalm = Skeleton.GetBoneAbsoluteTransform(IndexIndex).GetLocation()
		- Skeleton.GetBoneAbsoluteTransform(PinkyIndex).GetLocation();
	if (FVector::CrossProduct(AlongPalm, AcrossPalm).IsNearlyZero())
		return false;

	PalmFrame = FTransform(FRotationMatrix::MakeFromXY(AlongPalm, AcrossPalm).ToQuat(), Wrist.GetLocation());
	return true;
}

const UPalmPreviewPlacement* UInteractionPointSocket::GetPlacement() const
{
	USkeletalMesh* Mesh = GetSkeletalMeshAsset();
	if (!IsValid(Mesh) || Mesh->IsCompiling())
		return nullptr;
	const auto* Placement = Cast<UPalmPreviewPlacement>(Mesh->GetAssetUserDataOfClass(UPalmPreviewPlacement::StaticClass()));
	return Placement && Placement->Side == Hand ? Placement : nullptr;
}

FTransform UPalmPreviewPlacement::MeshToWorld(const FTransform& Socket) const
{
	// A rotated preview under nonuniform scale must still pivot at the authored grip.
	FTransform Preview = MeshToSocket * Socket;
	const FVector Pivot = MeshToSocket.InverseTransformPosition(FVector::ZeroVector);
	Preview.SetLocation(Socket.GetLocation() - Preview.TransformVector(Pivot));
	return Preview;
}

FTransform UInteractionPointSocket::GetPreviewTransform() const
{
	const auto* Placement = GetPlacement();
	return Placement ? Placement->MeshToWorld(GetComponentTransform()) : GetComponentTransform();
}

#if WITH_EDITOR
FMatrix UInteractionPointSocket::GetRenderMatrix() const
{
	return GetPreviewTransform().ToMatrixWithScale();
}

void UInteractionPointSocket::UpdateBounds()
{
	Super::UpdateBounds();
	// Keep CalcBounds(Identity) in mesh space. The renderer applies the placement to local bounds.
	if (const auto* Placement = GetPlacement())
		Bounds = CalcBounds(Placement->MeshToWorld(GetComponentTransform()));
}
#endif

FTransform UInteractionPointSocket::GetGripInPreviewSpace(const USkeletalMesh* PlayerMesh) const
{
	const USkeletalMesh* PreviewMesh = GetSkeletalMeshAsset();
	if (!IsValid(PreviewMesh) || !IsValid(PlayerMesh) || (Hand != InteractablePointHand::Left && Hand != InteractablePointHand::Right))
		return FTransform::Identity;

	const bool bLeft = Hand == InteractablePointHand::Left;
	FTransform PreviewWrist, PreviewPalm, PlayerWrist, PlayerPalm;
	if (!Palm::Frames(*PreviewMesh, bLeft, PreviewWrist, PreviewPalm)
		|| !Palm::Frames(*PlayerMesh, bLeft, PlayerWrist, PlayerPalm))
		return FTransform::Identity;

	// Keep the preview wrist position and express the player's wrist axes in the preview palm frame.
	const FTransform Grip = PlayerWrist.GetRelativeTransform(PlayerPalm) * PreviewPalm;
	const auto* Placement = GetPlacement();
	return Placement ? Grip * Placement->MeshToSocket : Grip;
}

void UInteractionPointSocket::BeginPlay()
{
	Parent = Cast<UInteractionPoint>(GetAttachParent());
	Super::BeginPlay();
	SetHiddenInGame(true);
}

void UInteractionPointSocket::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	Parent = nullptr;
	Super::EndPlay(EndPlayReason);
}

