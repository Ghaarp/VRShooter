#pragma once

#include "CoreMinimal.h"
#include "Player/Component/Locomotion/PlayerMovementComponent.h"
#include "GameFramework/CharacterMovementReplication.h"
#include "RoomScaleMovementComponent.generated.h"

class UAnimSequence;

// World-space movement input, captured once and reused by prediction/server/replay.
struct FRoomScaleMove
{
	FVector Delta = FVector::ZeroVector;
	FVector AccumulatedDelta = FVector::ZeroVector;
	float Yaw = 0.f;
	bool bEnabled = false;
	bool bHeightTracked = false;
	uint32 Generation = 0;
	float Height = 170.f;
};

USTRUCT()
struct FRoomScaleTrackingState
{
	GENERATED_BODY()
	UPROPERTY()
	uint32 Generation = 0;
	UPROPERTY()
	float Height = 170.f;
	UPROPERTY()
	float StandingScaleRatio = 0.f;
	UPROPERTY()
	float CapsuleHalfHeight = 0.f;
};

class FSavedMove_RoomScale : public FSavedMove_Player
{
public:
	using Super = FSavedMove_Player;
	FRoomScaleMove RoomScale;
	virtual void Clear() override;
	virtual void SetMoveFor(ACharacter* Character, float InDeltaTime, const FVector& NewAcceleration,
		FNetworkPredictionData_Client_Character& ClientData) override;
	virtual void PrepMoveFor(ACharacter* Character) override;
	virtual bool CanCombineWith(const FSavedMovePtr& NewMove, ACharacter* Character, float MaxDelta) const override;
	virtual bool IsImportantMove(const FSavedMovePtr& LastAckedMove) const override;
};

struct FRoomScaleNetworkMoveData : public FCharacterNetworkMoveData
{
	using Super = FCharacterNetworkMoveData;
	FRoomScaleMove RoomScale;
	virtual void ClientFillNetworkMoveData(const FSavedMove_Character& ClientMove, ENetworkMoveType MoveType) override;
	virtual bool Serialize(UCharacterMovementComponent& Movement, FArchive& Ar, UPackageMap* PackageMap,
		ENetworkMoveType MoveType) override;
};

struct FRoomScaleNetworkMoveDataContainer : public FCharacterNetworkMoveDataContainer
{
	FRoomScaleNetworkMoveDataContainer();
	FRoomScaleNetworkMoveData Moves[3];
};

struct FRoomScaleMoveResponseDataContainer : public FCharacterMoveResponseDataContainer
{
	using Super = FCharacterMoveResponseDataContainer;
	uint32 Generation = 0;
	float CapsuleHalfHeight = 0.f;
	virtual void ServerFillResponseData(const UCharacterMovementComponent& Movement, const FClientAdjustment& Adjustment) override;
	virtual bool Serialize(UCharacterMovementComponent& Movement, FArchive& Ar, UPackageMap* PackageMap) override;
};

UCLASS()
class VRSHOOTER_API URoomScaleMovementComponent : public UPlayerMovementComponent
{
	GENERATED_BODY()

public:
	URoomScaleMovementComponent();
	void AddRoomScaleTurn(float Degrees);
	void SetRoomScaleEnabled(bool bEnabled);
	void BeginTrackingStream();
	float GetTrackingHeight() const { return TrackingState.Height; }
	double GetAuthoredStandingViewHeight() const { return IdleViewHeights.Y; }
	virtual float GetStandingFraction() const override;
	float CalculateStandingFraction(float Height) const;
	uint32 GetTrackingGeneration() const { return TrackingState.Generation; }
	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;
	virtual void ServerMove_PerformMovement(const FCharacterNetworkMoveData& MoveData) override;
	virtual void ClientHandleMoveResponse(const FCharacterMoveResponseDataContainer& MoveResponse) override;
	FVector GetLocomotionVelocity() const;
	FVector GetAnimationVelocity() const;
	void ResetPresentationMotion();
	FVector GetRoomScaleVelocity() const { return RoomScaleVelocity; }
	virtual FNetworkPredictionData_Client* GetPredictionData_Client() const override;
	virtual void ReplicateMoveToServer(float DeltaTime, const FVector& NewAcceleration) override;
	virtual void MoveAutonomous(float ClientTimeStamp, float DeltaTime, uint8 CompressedFlags, const FVector& NewAcceleration) override;
	virtual void TickCharacterPose(float DeltaTime) override;

protected:
	virtual void BeginPlay() override;
	virtual void PerformMovement(float DeltaTime) override;
	virtual bool ClientUpdatePositionAfterServerUpdate() override;
	virtual void ServerMoveHandleClientError(float TimeStamp, float DeltaTime, const FVector& Accel, const FVector& RelativeLocation,
		UPrimitiveComponent* Base, FName Bone, uint8 Mode) override;
	virtual void OnClientCorrectionReceived(FNetworkPredictionData_Client_Character& Data, float TimeStamp, FVector Location,
		FVector NewVelocity, UPrimitiveComponent* Base, FName Bone, bool bHasBase, bool bRelative, uint8 Mode, FVector Gravity) override;
	void PrepareRoomScaleMove();
	void ApplyRoomScaleMove(float DeltaTime);

	FRoomScaleMove RoomScaleMove;

private:
	friend class AVRPlayer;
	friend class FSavedMove_RoomScale;
	friend struct FRoomScaleMoveResponseDataContainer;
	float CorrectionHalfHeight = 0.f;
	friend struct FRoomScaleMovementTestAccess;

	// Absolute neutral poses sampled at their first frame before procedural IK.
	UPROPERTY(EditDefaultsOnly, Category = "VR Posture")
	TObjectPtr<UAnimSequence> StandingIdlePose;

	UPROPERTY(EditDefaultsOnly, Category = "VR Posture")
	TObjectPtr<UAnimSequence> CrouchingIdlePose;

	FVector2D IdleViewHeights = FVector2D::ZeroVector;
	FRoomScaleNetworkMoveDataContainer MoveDataContainer;
	FRoomScaleMoveResponseDataContainer MoveResponseContainer;
	FVector AccumulatedDelta = FVector::ZeroVector;
	FVector ServerAccumulatedDelta = FVector::ZeroVector;
	FVector RoomScaleVelocity = FVector::ZeroVector;
	FVector PresentationRoomScaleVelocity = FVector::ZeroVector;
	FVector2D RecentRoomScaleDisplacement = FVector2D::ZeroVector;
	uint64 PresentationSpaceRevision = 0;
	bool bPresentRoomScaleMovement = false;
	float PendingTurn = 0.f;
	bool bRoomScaleEnabled = true;
	bool bUseMoveHeight = false;
	uint32 LocalGeneration = 0;
	UPROPERTY(ReplicatedUsing=OnRep_TrackingState)
	FRoomScaleTrackingState TrackingState;
	UFUNCTION()
	void OnRep_TrackingState();
	void SetStandingCalibration(float Ratio, float Height, bool bResized);
	void AdvanceTrackingGeneration(bool bResetHMDCache);
	void ResetTrackingStream(bool bResetHMDCache);
};
