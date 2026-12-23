#pragma once

#include "CoreMinimal.h"
#include "Player/VRPlayer.h"
#include "Player/Component/IK/VRBodyMeshComponent.h"
#include "Player/Component/Locomotion/RoomScaleMovementComponent.h"
#include "Player/Component/VRController/XRRecenterComponent.h"
#include "GameFramework/GameModeBase.h"
#include "Components/SceneComponent.h"
#include "UObject/UnrealType.h"
#include "RoomScaleTestTypes.generated.h"

// Only tracking is substituted; movement, saved moves, collision and transport are real.
UCLASS(Transient, NotBlueprintable)
class UXRRecenterTestComponent : public UXRRecenterComponent
{
	GENERATED_BODY()
public:
	FXRRecenterSnapshot Snapshot;
	bool bUseSystemBridge = false;
	bool bTestHMDPositionTracked = false;
	virtual FXRRecenterSnapshot GetTrackingSnapshot() const override
	{
		return bUseSystemBridge ? Super::GetTrackingSnapshot() : Snapshot;
	}
	virtual bool IsHMDPositionTracked() const override { return bTestHMDPositionTracked; }
};

UCLASS(Transient, NotBlueprintable)
class URoomScaleTestMovement : public URoomScaleMovementComponent
{
	GENERATED_BODY()
public:
	int32 ReplayCount = 0;
	int32 CorrectionCount = 0;
	virtual void ClientHandleMoveResponse(const FCharacterMoveResponseDataContainer& Response) override
	{
		CorrectionCount += Response.IsCorrection();
		Super::ClientHandleMoveResponse(Response);
	}
protected:
	virtual bool ClientUpdatePositionAfterServerUpdate() override
	{
		const bool bReplayed = Super::ClientUpdatePositionAfterServerUpdate();
		ReplayCount += bReplayed;
		return bReplayed;
	}
};

UCLASS(Transient, NotBlueprintable)
class ARoomScaleTestPlayer : public AVRPlayer
{
	GENERATED_BODY()

public:
	ARoomScaleTestPlayer(const FObjectInitializer& ObjectInitializer = FObjectInitializer::Get())
		: AVRPlayer(ObjectInitializer.SetDefaultSubobjectClass<URoomScaleTestMovement>(ACharacter::CharacterMovementComponentName)
			.SetDefaultSubobjectClass<UXRRecenterTestComponent>(TEXT("XRRecenter")))
	{
		bAlwaysRelevant = true;
	}
	FTransform TrackingPose = FTransform(FQuat::Identity, FVector(0., 0., 170.));
	FVector ViewOffset = FVector(0., 0., 170.);
	FQuat ViewRotation = FQuat::Identity;
	bool bTrackingValid = true;
	bool bUseMeshSocket = false;
	bool bTestHeightCalibration = false;
	mutable int32 TrackingReads = 0;
	TFunction<FTransform()> SampleTrackingPose;

	void ConfigureFromSavedVRPlayer(bool bUseBodyRig)
	{
		const auto* Asset = LoadClass<AVRPlayer>(nullptr, TEXT("/Game/Player/BP_VRPlayer.BP_VRPlayer_C"));
		if (!Asset)
			return;

		const auto* Defaults = Asset->GetDefaultObject<AVRPlayer>();
		FindFieldChecked<FFloatProperty>(AVRPlayer::StaticClass(), GET_MEMBER_NAME_CHECKED(ARoomScaleTestPlayer, StandingEyeHeightCm))
			->CopyCompleteValue_InContainer(this, Defaults);
		auto* BodyMesh = GetVRBodyMesh();
		auto* TemplateMesh = Defaults->GetVRBodyMesh();
		BodyMesh->SetRelativeTransform(TemplateMesh->GetRelativeTransform());
		BodyMesh->SetSkeletalMeshAsset(TemplateMesh->GetSkeletalMeshAsset());
		for (const FName Property : {FName(TEXT("StandingIdlePose")), FName(TEXT("CrouchingIdlePose"))})
			FindFProperty<FProperty>(URoomScaleMovementComponent::StaticClass(), Property)->CopyCompleteValue_InContainer(
				GetCharacterMovement(), Defaults->GetCharacterMovement());
		if (bUseBodyRig)
		{
			BodyMesh->SetAnimInstanceClass(TemplateMesh->GetAnimClass());
			BodyMesh->SetHandsRigClass(TemplateMesh->GetHandsRigClass());
			FindFProperty<FProperty>(BodyMesh->GetClass(), TEXT("BodyRigClass"))->CopyCompleteValue_InContainer(BodyMesh, TemplateMesh);
			bUseMeshSocket = true;
		}
	}

	virtual bool TryGetHMDTransform(FTransform& Transform) const override
	{
		++TrackingReads;
		Transform = SampleTrackingPose ? SampleTrackingPose() : TrackingPose;
		return bTrackingValid;
	}

	virtual FVRControllableSocketTransform GetVRViewPoint() override
	{
		if (bUseMeshSocket)
			return Super::GetVRViewPoint();
		return FVRControllableSocketTransform(true, FTransform(GetActorQuat() * ViewRotation, GetActorTransform().TransformPosition(ViewOffset)));
	}

void StartHandPhysics()
	{
		LeftHand.SetupPhysicsSettings();
		RightHand.SetupPhysicsSettings();
	}

protected:
	virtual void BeginPlay() override
	{
		if (GetNetMode() != NM_Standalone)
			ConfigureFromSavedVRPlayer(bTestHeightCalibration);
		if (bTestHeightCalibration)
			AVRPlayer::BeginPlay();
		else
			ABasicPlayer::BeginPlay();
	}
};

UCLASS(Transient, NotBlueprintable)
class ARoomScaleTestGameMode : public AGameModeBase
{
	GENERATED_BODY()
public:
	ARoomScaleTestGameMode() { DefaultPawnClass = ARoomScaleTestPlayer::StaticClass(); }
};

UCLASS(Transient, NotBlueprintable)
class ABodyMeshTestGameMode : public AGameModeBase
{
	GENERATED_BODY()
public:
	virtual void InitGame(const FString& MapName, const FString& Options, FString& ErrorMessage) override
	{
		DefaultPawnClass = LoadClass<APawn>(nullptr, TEXT("/Game/Player/BP_VRPlayer.BP_VRPlayer_C"));
		Super::InitGame(MapName, Options, ErrorMessage);
	}
};
