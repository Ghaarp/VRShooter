// Fill out your copyright notice in the Description page of Project Settings.

#pragma once

#include "CoreMinimal.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/AssetUserData.h"
#include "InteractiveSystem/Common/Enums.h"
#include "Animation/Palms/PalmPose.h"
#include "InteractionPointSocket.generated.h"

class UInteractionPoint;

/** Placement of a character-space hand mesh relative to the authored socket pivot. */
UCLASS()
class VRSHOOTER_API UPalmPreviewPlacement : public UAssetUserData
{
	GENERATED_BODY()

public:
	UPROPERTY()
	InteractablePointHand Side = InteractablePointHand::None;

	UPROPERTY()
	FTransform MeshToSocket = FTransform::Identity;

	FTransform MeshToWorld(const FTransform& Socket) const;
};

UCLASS(ClassGroup=(Custom), meta=(BlueprintSpawnableComponent))
class VRSHOOTER_API UInteractionPointSocket : public USkeletalMeshComponent
{
	GENERATED_BODY()

public:
	UPROPERTY(EditAnywhere, Category="Hand Pose", meta=(ShowOnlyInnerProperties))
	FPalmPose HandPose;

	InteractablePointHand GetHand() const { return Hand; }
	void SetHand(InteractablePointHand InHand) { Hand = InHand; }
	FTransform GetGripInPreviewSpace(const USkeletalMesh* PlayerMesh) const;
	FTransform GetPreviewTransform() const;
#if WITH_EDITOR
	virtual FMatrix GetRenderMatrix() const override;
	virtual void UpdateBounds() override;
#endif
	UInteractionPoint* GetParent() const { return Parent; }
	void SetParent(UInteractionPoint* InParent) { Parent = InParent; }

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

private:
	const UPalmPreviewPlacement* GetPlacement() const;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Interaction", meta = (AllowPrivateAccess = "true"))
	InteractablePointHand Hand = InteractablePointHand::None;

	UPROPERTY(Transient, BlueprintReadOnly, Category = "Interaction", meta = (AllowPrivateAccess = "true"))
	TObjectPtr<UInteractionPoint> Parent;
};
