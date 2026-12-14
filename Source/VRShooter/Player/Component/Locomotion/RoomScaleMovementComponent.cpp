#include "Player/Component/Locomotion/RoomScaleMovementComponent.h"

#include "Animation/AnimationPoseData.h"
#include "Animation/AnimSequence.h"
#include "BonePose.h"
#include "Components/CapsuleComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Components/SceneComponent.h"
#include "GameFramework/PlayerController.h"
#include "Player/VRPlayer.h"
#include "Player/Component/IK/VRBodyMeshComponent.h"
#include "Player/Component/Locomotion/LocomotionComponent.h"
#include "Player/Component/VRController/XRRecenterComponent.h"
#include "Player/Component/VRController/VRRotationTrace.h"
#include "Net/UnrealNetwork.h"

namespace
{
class FNetworkPredictionData_Client_RoomScale : public FNetworkPredictionData_Client_Character
{
public:
	explicit FNetworkPredictionData_Client_RoomScale(const UCharacterMovementComponent& Movement)
		: FNetworkPredictionData_Client_Character(Movement) {}

	virtual FSavedMovePtr AllocateNewMove() override
	{
		return FSavedMovePtr(new FSavedMove_RoomScale());
	}
};

FVector QuantizeRoomScale(const FVector& Value)
{
	return FVector(FMath::RoundToDouble(Value.X * 100.) / 100., FMath::RoundToDouble(Value.Y * 100.) / 100., 0.);
}
}

void FSavedMove_RoomScale::Clear()
{
	Super::Clear();
	RoomScale = FRoomScaleMove();
}

void FSavedMove_RoomScale::SetMoveFor(ACharacter* Character, float InDeltaTime, const FVector& NewAcceleration,
	FNetworkPredictionData_Client_Character& ClientData)
{
	Super::SetMoveFor(Character, InDeltaTime, NewAcceleration, ClientData);
	const auto* Movement = CastChecked<URoomScaleMovementComponent>(Character->GetCharacterMovement());
	RoomScale = Movement->RoomScaleMove;
	// A displacement must never be applied once for two separate time slices.
	bForceNoCombine |= !RoomScale.Delta.IsNearlyZero();
}

void FSavedMove_RoomScale::PrepMoveFor(ACharacter* Character)
{
	Super::PrepMoveFor(Character);
	CastChecked<URoomScaleMovementComponent>(Character->GetCharacterMovement())->RoomScaleMove = RoomScale;
}

bool FSavedMove_RoomScale::CanCombineWith(const FSavedMovePtr& NewMove, ACharacter* Character, float MaxDelta) const
{
	const auto* Other = static_cast<const FSavedMove_RoomScale*>(NewMove.Get());
	if (RoomScale.Generation != Other->RoomScale.Generation
		|| RoomScale.bEnabled != Other->RoomScale.bEnabled
		|| RoomScale.Height != Other->RoomScale.Height
		|| RoomScale.bHeightTracked != Other->RoomScale.bHeightTracked
		|| !RoomScale.Delta.IsNearlyZero()
		|| !Other->RoomScale.Delta.IsNearlyZero()
		|| !FMath::IsNearlyEqual(RoomScale.Yaw, Other->RoomScale.Yaw))
		return false;
	return Super::CanCombineWith(NewMove, Character, MaxDelta);
}

bool FSavedMove_RoomScale::IsImportantMove(const FSavedMovePtr& LastAckedMove) const
{
	const auto* Acked = static_cast<const FSavedMove_RoomScale*>(LastAckedMove.Get());
	return !RoomScale.AccumulatedDelta.Equals(Acked->RoomScale.AccumulatedDelta)
		|| RoomScale.Generation != Acked->RoomScale.Generation
		|| RoomScale.bEnabled != Acked->RoomScale.bEnabled
		|| !FMath::IsNearlyEqual(RoomScale.Yaw, Acked->RoomScale.Yaw)
		|| Super::IsImportantMove(LastAckedMove);
}

void FRoomScaleNetworkMoveData::ClientFillNetworkMoveData(const FSavedMove_Character& ClientMove, ENetworkMoveType MoveType)
{
	Super::ClientFillNetworkMoveData(ClientMove, MoveType);
	RoomScale = static_cast<const FSavedMove_RoomScale&>(ClientMove).RoomScale;
}

bool FRoomScaleNetworkMoveData::Serialize(UCharacterMovementComponent& Movement, FArchive& Ar,
	UPackageMap* PackageMap, ENetworkMoveType MoveType)
{
	const bool bBaseSuccess = Super::Serialize(Movement, Ar, PackageMap, MoveType);
	uint8 Enabled = uint8(RoomScale.bEnabled) | (uint8(RoomScale.bHeightTracked) << 1);
	Ar.SerializeBits(&Enabled, 2);
	RoomScale.bEnabled = (Enabled & 1) != 0;
	RoomScale.bHeightTracked = (Enabled & 2) != 0;
	Ar << RoomScale.Generation;
	Ar << RoomScale.Height;
	FVector_NetQuantize100 Accumulated(RoomScale.AccumulatedDelta);
	bool bVectorSuccess = true;
	Accumulated.NetSerialize(Ar, PackageMap, bVectorSuccess);
	uint16 Yaw = FRotator::CompressAxisToShort(RoomScale.Yaw);
	Ar << Yaw;
	if (Ar.IsLoading())
	{
		RoomScale.AccumulatedDelta = Accumulated;
		RoomScale.Yaw = FRotator::DecompressAxisFromShort(Yaw);
		RoomScale.Delta = FVector::ZeroVector;
	}
	return bBaseSuccess
		&& bVectorSuccess
		&& !Ar.IsError()
		&& FMath::IsFinite(RoomScale.Height)
		&& !RoomScale.AccumulatedDelta.ContainsNaN();
}

FRoomScaleNetworkMoveDataContainer::FRoomScaleNetworkMoveDataContainer()
{
	NewMoveData = &Moves[0];
	PendingMoveData = &Moves[1];
	OldMoveData = &Moves[2];
}

void FRoomScaleMoveResponseDataContainer::ServerFillResponseData(const UCharacterMovementComponent& Movement,
	const FClientAdjustment& Adjustment)
{
	Super::ServerFillResponseData(Movement, Adjustment);
	const auto* RoomScale = CastChecked<URoomScaleMovementComponent>(&Movement);
	Generation = RoomScale->GetTrackingGeneration();
	CapsuleHalfHeight = RoomScale->CorrectionHalfHeight;
}

bool FRoomScaleMoveResponseDataContainer::Serialize(UCharacterMovementComponent& Movement, FArchive& Ar, UPackageMap* PackageMap)
{
	const bool bBaseSuccess = Super::Serialize(Movement, Ar, PackageMap);
	Ar << Generation;
	if (IsCorrection())
		Ar << CapsuleHalfHeight;
	return bBaseSuccess && !Ar.IsError();
}

URoomScaleMovementComponent::URoomScaleMovementComponent()
{
	SetNetworkMoveDataContainer(MoveDataContainer);
	SetMoveResponseDataContainer(MoveResponseContainer);
	SetIsReplicatedByDefault(true);
}

void URoomScaleMovementComponent::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(URoomScaleMovementComponent, TrackingState);
}

void URoomScaleMovementComponent::ResetTrackingStream(bool bResetHMDCache)
{
	RoomScaleMove = FRoomScaleMove();
	AccumulatedDelta = FVector::ZeroVector;
	ServerAccumulatedDelta = FVector::ZeroVector;
	RoomScaleVelocity = FVector::ZeroVector;
	ResetPresentationMotion();
	PendingTurn = 0.f;
	LocalGeneration = TrackingState.Generation;
	ResetPredictionData_Client();
	if (bResetHMDCache)
		if (AVRPlayer* Player = Cast<AVRPlayer>(CharacterOwner))
			Player->ResetHMDTrackingCache(TrackingState.Height);
}

void URoomScaleMovementComponent::BeginTrackingStream()
{
	if (!CharacterOwner || !CharacterOwner->HasAuthority())
		return;
	AdvanceTrackingGeneration(true);
}

void URoomScaleMovementComponent::AdvanceTrackingGeneration(bool bResetHMDCache)
{
	if (++TrackingState.Generation == 0)
		++TrackingState.Generation;
	ResetPredictionData_Server();
	ResetTrackingStream(bResetHMDCache);
}

void URoomScaleMovementComponent::SetStandingCalibration(float Ratio, float Height, bool bResized)
{
	TrackingState.StandingScaleRatio = Ratio;
	TrackingState.CapsuleHalfHeight = CharacterOwner->GetCapsuleComponent()->GetUnscaledCapsuleHalfHeight();
	TrackingState.Height = Height;
	if (bResized && CharacterOwner->HasActorBegunPlay())
		AdvanceTrackingGeneration(false);
	CharacterOwner->ForceNetUpdate();
}

void URoomScaleMovementComponent::OnRep_TrackingState()
{
	bool bResized = false;
	if (AVRPlayer* Player = Cast<AVRPlayer>(CharacterOwner))
		if (TrackingState.StandingScaleRatio > 0.f && Player->GetScaleRatio() != TrackingState.StandingScaleRatio)
		{
			// Simulated proxies receive the resized capsule center through character movement.
			const bool bPreserveBase = Player->HasActorBegunPlay() && Player->GetLocalRole() == ROLE_AutonomousProxy && LocalGeneration != 0;
			bResized = Player->ApplyStandingScale(TrackingState.StandingScaleRatio, bPreserveBase, false);
		}
	if (auto* Player = Cast<AVRPlayer>(CharacterOwner))
		if (Player->AuthoredCapsuleRadius > 0.f && Player->GetLocalRole() == ROLE_SimulatedProxy
			&& TrackingState.CapsuleHalfHeight > 0.f && Player->GetCapsuleComponent()->GetUnscaledCapsuleHalfHeight() != TrackingState.CapsuleHalfHeight)
			Player->ApplyCapsuleHeight(TrackingState.CapsuleHalfHeight, false);
	if (LocalGeneration != TrackingState.Generation)
		ResetTrackingStream(!bResized);
}

void URoomScaleMovementComponent::AddRoomScaleTurn(float Degrees)
{
	if (FMath::IsFinite(Degrees))
		PendingTurn += Degrees;
}

void URoomScaleMovementComponent::SetRoomScaleEnabled(bool bEnabled)
{
	bRoomScaleEnabled = bEnabled;
	if (!bEnabled)
	{
		PendingTurn = 0.f;
		RoomScaleVelocity = FVector::ZeroVector;
		ResetPresentationMotion();
	}
}

FVector URoomScaleMovementComponent::GetLocomotionVelocity() const
{
	// Simulated proxies receive the total velocity in the character movement snapshot.
	return CharacterOwner && CharacterOwner->GetLocalRole() == ROLE_SimulatedProxy
		? Velocity : Velocity + RoomScaleVelocity;
}

FVector URoomScaleMovementComponent::GetAnimationVelocity() const
{
	return CharacterOwner && CharacterOwner->IsLocallyControlled()
		? Velocity + PresentationRoomScaleVelocity : GetLocomotionVelocity();
}

void URoomScaleMovementComponent::ResetPresentationMotion()
{
	PresentationRoomScaleVelocity = FVector::ZeroVector;
	RecentRoomScaleDisplacement = FVector2D::ZeroVector;
	bPresentRoomScaleMovement = false;
}

FNetworkPredictionData_Client* URoomScaleMovementComponent::GetPredictionData_Client() const
{
	if (!ClientPredictionData)
		const_cast<URoomScaleMovementComponent*>(this)->ClientPredictionData = new FNetworkPredictionData_Client_RoomScale(*this);
	return ClientPredictionData;
}

void URoomScaleMovementComponent::PrepareRoomScaleMove()
{
	RoomScaleMove = FRoomScaleMove();
	RoomScaleMove.AccumulatedDelta = AccumulatedDelta;
	RoomScaleMove.Generation = TrackingState.Generation;
	AVRPlayer* Player = Cast<AVRPlayer>(CharacterOwner);
	const float Turn = FRotator::NormalizeAxis(PendingTurn);
	PendingTurn = 0.f;
	if (!Player)
		return;
	if (!Player->IsLocallyControlled())
	{
		ResetPresentationMotion();
		RoomScaleMove.Height = GetTrackingHeight();
		return;
	}

	FTransform Tracking;
	// Sampling also applies recentering and returns the held transform on tracking loss.
	const bool bTracked = Player->SampleHMDTransform(Tracking);
	RoomScaleMove.bHeightTracked = bTracked && Player->GetXRRecenterComponent()->IsHMDPositionTracked();
	const uint64 SpaceRevision = Player->GetXRRecenterComponent()->GetRenderState()->Revision.Load();
	USceneComponent* Origin = Player->GetVROrigin();
	const bool bCanMove = bRoomScaleEnabled && bTracked && Origin;
	if (VRRotationTrace::IsCapturing())
	{
		TRACE_BOOKMARK(TEXT("VRRotation Tracking frame=%llu valid=%d roomScale=%d stickYaw=%.4f hmd=%s"),
			GFrameCounter, int32(bTracked), int32(bCanMove), Turn, *Tracking.ToString());
	}
	RoomScaleMove.Height = Player->GetXRRecenterComponent()->GetTrackingHeight(Tracking);
	if (Player->HasAuthority())
		TrackingState.Height = RoomScaleMove.Height;
	if (!bCanMove || SpaceRevision != PresentationSpaceRevision || !FMath::IsNearlyZero(Turn))
		ResetPresentationMotion();
	PresentationSpaceRevision = SpaceRevision;
	if (!bCanMove)
		return;

	FTransform OriginTransform = Origin->GetComponentTransform();
	const FVector HeadPosition = OriginTransform.TransformPosition(Tracking.GetLocation());
	if (!FMath::IsNearlyZero(Turn))
	{
		const FQuat Rotation(FVector::UpVector, FMath::DegreesToRadians(Turn));
		OriginTransform.SetLocation(HeadPosition + Rotation.RotateVector(OriginTransform.GetLocation() - HeadPosition));
		OriginTransform.SetRotation(Rotation * OriginTransform.GetRotation());
		Origin->SetWorldTransform(OriginTransform);
	}
	RoomScaleMove.bEnabled = true;
	const float HeadYaw = OriginTransform.TransformRotation(Tracking.GetRotation()).Rotator().Yaw;
	// Use exactly the rotation precision the server will receive.
	RoomScaleMove.Yaw = FRotator::DecompressAxisFromShort(FRotator::CompressAxisToShort(HeadYaw));
	RoomScaleMove.Delta = QuantizeRoomScale(HeadPosition - Player->GetActorLocation());
	AccumulatedDelta = QuantizeRoomScale(AccumulatedDelta + RoomScaleMove.Delta);
	RoomScaleMove.AccumulatedDelta = AccumulatedDelta;
}

void URoomScaleMovementComponent::BeginPlay()
{
	Super::BeginPlay();
	const auto* Player = Cast<AVRPlayer>(CharacterOwner);
	const auto* Mesh = Player ? Player->GetVRBodyMesh() : nullptr;
	const auto* MeshAsset = Mesh ? Mesh->GetSkeletalMeshAsset() : nullptr;
	FTransform SocketLocal = FTransform::Identity;
	const int32 ViewBone = MeshAsset ? Mesh->ResolveViewSocket(Player->GetVRViewSocketName(), SocketLocal) : INDEX_NONE;

	if (ViewBone != INDEX_NONE && StandingIdlePose
		&& StandingIdlePose->GetSkeleton() == MeshAsset->GetSkeleton()
		&& !StandingIdlePose->IsValidAdditive())
	{
		const FMemMark Mark(FMemStack::Get());
		TArray<FBoneIndexType> RequiredBones;
		RequiredBones.SetNumUninitialized(MeshAsset->GetRefSkeleton().GetNum());
		for (int32 Index = 0; Index < RequiredBones.Num(); ++Index)
			RequiredBones[Index] = static_cast<FBoneIndexType>(Index);

		FBoneContainer Bones;
		Bones.InitializeTo(RequiredBones, UE::Anim::FCurveFilterSettings(), *MeshAsset);
		const UCapsuleComponent* Capsule = Player->GetCapsuleComponent();
		const FTransform MeshToCapsule = Mesh->GetComponentTransform().GetRelativeTransform(Capsule->GetComponentTransform());
		const auto Measure = [&](const UAnimSequence& Idle)
		{
			FCompactPose Pose;
			Pose.SetBoneContainer(&Bones);
			FBlendedCurve Curves;
			Curves.InitFrom(Bones);
			UE::Anim::FStackAttributeContainer Attributes;
			FAnimationPoseData PoseData(Pose, Curves, Attributes);
			Idle.GetAnimationPose(PoseData, FAnimExtractContext(0.0));

			FCSPose<FCompactPose> ComponentPose;
			ComponentPose.InitPose(Pose);
			const FTransform& Head = ComponentPose.GetComponentSpaceTransform(FCompactPoseBoneIndex(ViewBone));
			return Capsule->GetShapeScale()
				* ((SocketLocal * Head * MeshToCapsule).GetLocation().Z + Capsule->GetUnscaledCapsuleHalfHeight());
		};
		const double Standing = Measure(*StandingIdlePose);
		if (FMath::IsFinite(Standing) && Standing > UE_SMALL_NUMBER)
		{
			IdleViewHeights = FVector2D(Standing, Standing);
			if (CrouchingIdlePose && CrouchingIdlePose->GetSkeleton() == MeshAsset->GetSkeleton() && !CrouchingIdlePose->IsValidAdditive())
			{
				const double Crouching = Measure(*CrouchingIdlePose);
				if (FMath::IsFinite(Crouching) && Crouching > 0. && Standing - Crouching > UE_SMALL_NUMBER)
				{
					IdleViewHeights.X = Crouching;
					return;
				}
			}
		}
	}

	UE_LOG(LogTemp, Warning, TEXT("%s has invalid VR stance idle poses or view socket; using full Standing"), *GetNameSafe(Player));
}

float URoomScaleMovementComponent::CalculateStandingFraction(float Height) const
{
	const auto* Player = Cast<AVRPlayer>(CharacterOwner);
	const double Scale = Player ? Player->GetScaleRatio() : 1.;
	const double Range = (IdleViewHeights.Y - IdleViewHeights.X) * Scale;
	return FMath::IsFinite(Height) && Range > UE_SMALL_NUMBER
		? FMath::Clamp((Height - IdleViewHeights.X * Scale) / Range, 0., 1.)
		: 1.f;
}

float URoomScaleMovementComponent::GetStandingFraction() const
{
	const auto* Player = Cast<AVRPlayer>(CharacterOwner);
	if (!Player)
		return Super::GetStandingFraction();

	const float Height = bUseMoveHeight ? RoomScaleMove.Height : Player->GetHeightValue().Height;
	return CalculateStandingFraction(Height);
}

void URoomScaleMovementComponent::ReplicateMoveToServer(float DeltaTime, const FVector& NewAcceleration)
{
	const APlayerController* Controller = Cast<APlayerController>(CharacterOwner->GetController());
	if (Controller && (Controller->AcknowledgedPawn != CharacterOwner || !Controller->Player))
		return;
	if (TrackingState.Generation == 0)
		return;
	// Corrections/replay have already run; capture the new input from the corrected transform.
	PrepareRoomScaleMove();
	const TGuardValue<bool> UseSavedHeight(bUseMoveHeight, true);
	Super::ReplicateMoveToServer(DeltaTime, NewAcceleration);
}

void URoomScaleMovementComponent::MoveAutonomous(float ClientTimeStamp, float DeltaTime, uint8 CompressedFlags,
	const FVector& NewAcceleration)
{
	if (const auto* MoveData = static_cast<const FRoomScaleNetworkMoveData*>(GetCurrentNetworkMoveData()))
	{
		if (MoveData->RoomScale.Generation != TrackingState.Generation)
			return;
		RoomScaleMove = MoveData->RoomScale;
		if (CharacterOwner->HasAuthority())
		{
			// Cumulative input also recovers displacement from lost/obsolete intermediate moves.
			RoomScaleMove.Delta = RoomScaleMove.AccumulatedDelta - ServerAccumulatedDelta;
			ServerAccumulatedDelta = RoomScaleMove.AccumulatedDelta;
			TrackingState.Height = RoomScaleMove.Height;
		}
	}
	const TGuardValue<bool> UseSavedHeight(bUseMoveHeight, true);
	Super::MoveAutonomous(ClientTimeStamp, DeltaTime, CompressedFlags, NewAcceleration);
}

void URoomScaleMovementComponent::ServerMove_PerformMovement(const FCharacterNetworkMoveData& MoveData)
{
	const FRoomScaleMove& Input = static_cast<const FRoomScaleNetworkMoveData&>(MoveData).RoomScale;
	// Reject before timestamp/error handling: obsolete owners must not affect this stream.
	if (Input.Generation != TrackingState.Generation || !FMath::IsFinite(Input.Height))
		return;
	Super::ServerMove_PerformMovement(MoveData);
}

void URoomScaleMovementComponent::ServerMoveHandleClientError(float TimeStamp, float DeltaTime, const FVector& Accel,
	const FVector& RelativeLocation, UPrimitiveComponent* Base, FName Bone, uint8 Mode)
{
	Super::ServerMoveHandleClientError(TimeStamp, DeltaTime, Accel, RelativeLocation, Base, Bone, Mode);
	const FClientAdjustment& Pending = GetPredictionData_Server_Character()->PendingAdjustment;
	if (!Pending.bAckGoodMove && Pending.TimeStamp == TimeStamp)
		CorrectionHalfHeight = CharacterOwner->GetCapsuleComponent()->GetUnscaledCapsuleHalfHeight();
}

void URoomScaleMovementComponent::OnClientCorrectionReceived(FNetworkPredictionData_Client_Character& Data, float TimeStamp,
	FVector Location, FVector NewVelocity, UPrimitiveComponent* Base, FName Bone, bool bHasBase, bool bRelative, uint8 Mode, FVector Gravity)
{
	Super::OnClientCorrectionReceived(Data, TimeStamp, Location, NewVelocity, Base, Bone, bHasBase, bRelative, Mode, Gravity);
	const float Height = MoveResponseContainer.CapsuleHalfHeight;
	auto* Player = CastChecked<AVRPlayer>(CharacterOwner);
	if (Player->AuthoredCapsuleRadius > 0.f && Height >= Player->AuthoredCapsuleRadius
		&& Height != Player->GetCapsuleComponent()->GetUnscaledCapsuleHalfHeight())
		Player->ApplyCapsuleHeight(Height, false);
}

void URoomScaleMovementComponent::ClientHandleMoveResponse(const FCharacterMoveResponseDataContainer& MoveResponse)
{
	// A late ack/correction can have the same timestamp as a move from the new stream.
	if (static_cast<const FRoomScaleMoveResponseDataContainer&>(MoveResponse).Generation != TrackingState.Generation)
		return;
	Super::ClientHandleMoveResponse(MoveResponse);
}

bool URoomScaleMovementComponent::ClientUpdatePositionAfterServerUpdate()
{
	const FRoomScaleMove PendingMove = RoomScaleMove;
	const bool bReplayed = Super::ClientUpdatePositionAfterServerUpdate();
	RoomScaleMove = PendingMove;
	return bReplayed;
}

void URoomScaleMovementComponent::ApplyRoomScaleMove(float DeltaTime)
{
	RoomScaleVelocity = FVector::ZeroVector;
	AVRPlayer* Player = Cast<AVRPlayer>(CharacterOwner);
	const bool bPresentLocalMove = Player && Player->IsLocallyControlled() && !Player->bClientUpdating;
	if (!RoomScaleMove.bEnabled
		|| DeltaTime < MIN_TICK_TIME
		|| MovementMode == MOVE_None
		|| RoomScaleMove.Delta.ContainsNaN()
		|| !FMath::IsFinite(RoomScaleMove.Yaw))
	{
		if (bPresentLocalMove)
			ResetPresentationMotion();
		return;
	}

	// Replay moves the body only. Re-applying origin compensation/turn would apply tracking twice.
	USceneComponent* Origin = bPresentLocalMove ? Player->GetVROrigin() : nullptr;
	FTransform SavedOrigin = Origin ? Origin->GetComponentTransform() : FTransform::Identity;
	const bool bTraceRotation = Origin && VRRotationTrace::IsCapturing();
	if (bTraceRotation)
	{
		TRACE_BOOKMARK(TEXT("VRRotation BeforeMove frame=%llu capsule=%s origin=%s"),
			GFrameCounter, *UpdatedComponent->GetComponentTransform().ToString(), *SavedOrigin.ToString());
	}
	const FQuat Rotation = FRotator(0.f, RoomScaleMove.Yaw, 0.f).Quaternion();
	FHitResult Hit;
	SafeMoveUpdatedComponent(FVector::ZeroVector, Rotation, true, Hit);
	const FVector Start = UpdatedComponent->GetComponentLocation();
	FVector Delta = RoomScaleMove.Delta;
	Delta.Z = 0.;
	const FVector SavedVelocity = Velocity;
	if (IsMovingOnGround())
		FindFloor(Start, CurrentFloor, false);
	if (IsMovingOnGround() && CurrentFloor.IsWalkableFloor())
		MoveAlongFloor(Delta / DeltaTime, DeltaTime);
	else
	{
		SafeMoveUpdatedComponent(Delta, Rotation, true, Hit);
		if (Hit.IsValidBlockingHit())
		{
			HandleImpact(Hit, DeltaTime, Delta);
			SlideAlongSurface(Delta, 1.f - Hit.Time, Hit.Normal, Hit, true);
		}
	}
	Velocity = SavedVelocity;
	const FVector ActualDelta = UpdatedComponent->GetComponentLocation() - Start;
	RoomScaleVelocity = FVector(ActualDelta.X, ActualDelta.Y, 0.) / DeltaTime;
	bForceNextFloorCheck |= !ActualDelta.IsNearlyZero();
	if (Origin)
	{
		// Net travel over a short interval separates steps from alternating sub-centimeter samples.
		constexpr double DisplacementDecaySeconds = 0.18;
		constexpr double BeginMotionCm = 0.5;
		constexpr double EndMotionCm = 0.25;
		RecentRoomScaleDisplacement = RecentRoomScaleDisplacement * FMath::Exp(-DeltaTime / DisplacementDecaySeconds)
			+ FVector2D(ActualDelta);
		const double Threshold = bPresentRoomScaleMovement ? EndMotionCm : BeginMotionCm;
		bPresentRoomScaleMovement = RecentRoomScaleDisplacement.SizeSquared() >= FMath::Square(Threshold);
		PresentationRoomScaleVelocity = bPresentRoomScaleMovement ? RoomScaleVelocity : FVector::ZeroVector;

		// Rebase rejected tracking displacement: sliding and immediately stepping away
		// remain possible without first returning through accumulated blocked motion.
		// Follow capsule step height while compensating horizontal tracking displacement.
		SavedOrigin.AddToTranslation(ActualDelta - Delta);
		Origin->SetWorldTransform(SavedOrigin);
		if (bTraceRotation)
		{
			TRACE_BOOKMARK(TEXT("VRRotation AfterMove frame=%llu capsule=%s origin=%s"),
				GFrameCounter, *UpdatedComponent->GetComponentTransform().ToString(), *Origin->GetComponentTransform().ToString());
		}
	}
}

void URoomScaleMovementComponent::TickCharacterPose(float DeltaTime)
{
	// CMC can tick the standard mesh inside a server move, before the component tick.
	if (CharacterOwner)
		if (auto* Locomotion = CharacterOwner->FindComponentByClass<ULocomotionComponent>())
			Locomotion->RefreshAnimationState();
	Super::TickCharacterPose(DeltaTime);
}

void URoomScaleMovementComponent::PerformMovement(float DeltaTime)
{
	const bool bCaptureMove = HasValidData()
		&& CharacterOwner->HasAuthority()
		&& CharacterOwner->IsLocallyControlled()
		&& !CharacterOwner->bClientUpdating;
	if (bCaptureMove)
		PrepareRoomScaleMove();
	const bool bReplayingMove = CharacterOwner && CharacterOwner->bClientUpdating;
	const TGuardValue<bool> UseSavedHeight(bUseMoveHeight, bUseMoveHeight || bCaptureMove || bReplayingMove);
	if (HasValidData() && !UpdatedComponent->IsSimulatingPhysics())
	{
		auto* Player = CastChecked<AVRPlayer>(CharacterOwner);
		if (RoomScaleMove.bHeightTracked && IdleViewHeights.Y > 0. && Player->AuthoredCapsuleRadius > 0.f)
		{
			const float Target = Player->GetPostureHalfHeight(RoomScaleMove.Height, IdleViewHeights.Y);
			const float Height = Player->GetClearHalfHeight(Target);
			if (!FMath::IsNearlyEqual(Height, Player->GetCapsuleComponent()->GetUnscaledCapsuleHalfHeight()))
				Player->ApplyCapsuleHeight(Height, true);
			if (Player->HasAuthority())
				TrackingState.CapsuleHalfHeight = Height;
		}
		ApplyRoomScaleMove(DeltaTime);
	}
	// Server ForcePositionUpdate must not consume the last tracking displacement again.
	RoomScaleMove.Delta = FVector::ZeroVector;
	Super::PerformMovement(DeltaTime);
}
