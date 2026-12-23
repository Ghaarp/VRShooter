// Fill out your copyright notice in the Description page of Project Settings.


#include "Player/VRPlayer.h"
#include "Player/Component/VRController/VRControllerComponent.h"
#include "Player/Component/VRController/VRViewCameraComponent.h"
#include "Player/Component/VRController/XRRecenterComponent.h"
#include "Player/Component/VRController/VRPoseReplicatorComponent.h"
#include "Player/Component/Locomotion/RoomScaleMovementComponent.h"
#include "Player/Component/Locomotion/LocomotionComponent.h"
#include "Common/Structs.h"
#include "Components/SceneComponent.h"
#include "Camera/CameraComponent.h"
#include "Engine/Engine.h"
#include "IXRTrackingSystem.h"
#include "Player/Component/VRController/VRRotationTrace.h"
#include "MotionControllerComponent.h"
#include "Components/CapsuleComponent.h"
#include "XRMotionControllerBase.h"
#include "PhysicsEngine/PhysicsConstraintComponent.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/WorldSettings.h"
#include "Engine/ScopedMovementUpdate.h"
#include "Components/StaticMeshComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "InteractiveSystem/Player/Component/HandSlot.h"
#include "Animation/Palms/PalmAnimator.h"
#include "DrawDebugHelpers.h"
#include "Player/Component/IK/HandsIKHelper.h"
#include "Player/Component/IK/VRBodyMeshComponent.h"
#include "PhysicsEngine/BodyInstance.h"
#include "InteractiveSystem/UI/InteractionUIComponent.h"
#include "InteractiveSystem/UI/InventoryInteractionUIComponent.h"
#include "InteractiveSystem/Player/Component/InventorySlot.h"
#include "InteractiveSystem/Physics/ChaosCollisionIgnoreSubsystem.h"
#include "InteractiveSystem/Physics/ItemCollisionIgnores.h"

DEFINE_LOG_CATEGORY(LogVRHandFrames);

AVRPlayer::AVRPlayer(const FObjectInitializer& ObjectInitializer)
	: ABasicPlayer(ObjectInitializer
		.SetDefaultSubobjectClass<URoomScaleMovementComponent>(ACharacter::CharacterMovementComponentName)
		.SetDefaultSubobjectClass<UVRBodyMeshComponent>(ACharacter::MeshComponentName)
		.SetDefaultSubobjectClass<UVRViewCameraComponent>(TEXT("ActorCamera")))
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickGroup = TG_PostPhysics;
	bUseControllerRotationYaw = false;
	GetReplicatedMovement_Mutable().RotationQuantizationLevel = ERotatorQuantization::ShortComponents;

	VROrigin = CreateDefaultSubobject<USceneComponent>(TEXT("VRCameraRoot"));
	VROrigin->SetupAttachment(GetRootComponent());
	// OpenXR Stage poses are floor-relative and independent of the animated body.
	VROrigin->SetRelativeLocation(FVector(0., 0., -GetCapsuleComponent()->GetUnscaledCapsuleHalfHeight()));
	GetMesh()->SetRelativeLocation(VROrigin->GetRelativeLocation());
	if (CameraComponent)
		CameraComponent->SetupAttachment(VROrigin);
	//CameraRoot->SetupAttachment(PublicPlayerMesh, FName("VRCameraRoot"));
	
	VRControllerComponent = CreateDefaultSubobject<UVRControllerComponent>(TEXT("VR controller component"));
	VRControllerComponent->SetAutoActivate(true);
	XRRecenterComponent = CreateDefaultSubobject<UXRRecenterComponent>(TEXT("XRRecenter"));
	VRPoseReplicator = CreateDefaultSubobject<UVRPoseReplicatorComponent>(TEXT("VRPoseReplicator"));

	// VR Hands
	LeftMotionController = CreateDefaultSubobject<UMotionControllerComponent>(TEXT("LeftController"));
	LeftMotionControllerPosition = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("LeftControllerPhysicsPoint"));
	LeftConstraint = CreateDefaultSubobject<UPhysicsConstraintComponent>(TEXT("LeftControllerPhysicsConstraint"));
	LeftMotionControllerSimulated = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("LeftHandSimulated")); 

	RightMotionController = CreateDefaultSubobject<UMotionControllerComponent>(TEXT("RightController"));
	RightMotionControllerPosition = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("RightControllerPhysicsPoint"));
	RightConstraint = CreateDefaultSubobject<UPhysicsConstraintComponent>(TEXT("RightControllerPhysicsConstraint"));
	RightMotionControllerSimulated = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("RightHandSimulated"));

	LeftHand = InitPhysicsBasedHand(FXRMotionControllerBase::LeftHandSourceId, LeftMotionController, LeftMotionControllerPosition, LeftConstraint, LeftMotionControllerSimulated, GetCapsuleComponent());
	RightHand = InitPhysicsBasedHand(FXRMotionControllerBase::RightHandSourceId, RightMotionController, RightMotionControllerPosition, RightConstraint, RightMotionControllerSimulated, GetCapsuleComponent());

	CreateHandSlot(LeftHandSlot, TEXT("Left hand slot"), InteractablePointHand::Left, LeftMotionControllerSimulated);
	CreateHandSlot(RightHandSlot, TEXT("Right hand slot"), InteractablePointHand::Right, RightMotionControllerSimulated);
	LeftPalmAnimator = CreateDefaultSubobject<UPalmAnimator>(TEXT("LeftPalmAnimator"));
	RightPalmAnimator = CreateDefaultSubobject<UPalmAnimator>(TEXT("RightPalmAnimator"));
	LeftPalmAnimator->SetSlot(LeftHandSlot);
	RightPalmAnimator->SetSlot(RightHandSlot);

	LeftInteractionUI = CreateDefaultSubobject<UInteractionUIComponent>(TEXT("LeftInteractionUI"));
	RightInteractionUI = CreateDefaultSubobject<UInteractionUIComponent>(TEXT("RightInteractionUI"));
	LeftInteractionUI->bFollowHandSelection = true;
	RightInteractionUI->bFollowHandSelection = true;
	LeftSpineInteractionUI = CreateDefaultSubobject<UInventoryInteractionUIComponent>(TEXT("LeftSpineInteractionUI"));
	RightSpineInteractionUI = CreateDefaultSubobject<UInventoryInteractionUIComponent>(TEXT("RightSpineInteractionUI"));
	LeftBeltInteractionUI = CreateDefaultSubobject<UInventoryInteractionUIComponent>(TEXT("LeftBeltInteractionUI"));
	RightBeltInteractionUI = CreateDefaultSubobject<UInventoryInteractionUIComponent>(TEXT("RightBeltInteractionUI"));
	LeftSpineInteractionUI->SlotAnchor = EInventoryUIAnchor::LeftSpine;
	RightSpineInteractionUI->SlotAnchor = EInventoryUIAnchor::RightSpine;
	LeftBeltInteractionUI->SlotAnchor = EInventoryUIAnchor::LeftBelt;
	RightBeltInteractionUI->SlotAnchor = EInventoryUIAnchor::RightBelt;
}

void AVRPlayer::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	GetVRBodyMesh()->FinishSplitPose(DeltaTime);

#if ENABLE_DRAW_DEBUG
	if (!IsLocallyControlled() || GetNetMode() == NM_DedicatedServer)
		return;

	const auto DrawHandRay = [this](UHandSlot* Hand, const FColor& Color)
	{
		FVector Start, End;
		if (IsValid(Hand) && Hand->GetInteractionRay(Start, End))
			DrawDebugLine(GetWorld(), Start, End, Color, false, -1.f, 0, 0.2f);
	};

	DrawHandRay(LeftHandSlot, FColor::Cyan);
	DrawHandRay(RightHandSlot, FColor::Orange);
#endif
}

UVRBodyMeshComponent* AVRPlayer::GetVRBodyMesh() const
{
	return CastChecked<UVRBodyMeshComponent>(GetMesh());
}

double AVRPlayer::GetHandPhysicsTargetZ(bool bLeft) const
{
	return (bLeft ? LeftHand : RightHand).MotionControllerPosition->GetComponentLocation().Z;
}

FRotator AVRPlayer::GetHandRayAngleOffset(InteractablePointHand Hand) const
{
	if (Hand == InteractablePointHand::Left)
		return LeftHandRayAngleOffset;
	if (Hand == InteractablePointHand::Right)
		return RightHandRayAngleOffset;
	return FRotator::ZeroRotator;
}

void AVRPlayer::CreateHandSlot(TObjectPtr<UHandSlot>& Slot, FName SlotName,
	InteractablePointHand Hand, UStaticMeshComponent* SimulatedHand)
{
	Slot = CreateDefaultSubobject<UHandSlot>(SlotName);
	Slot->SetPointType(InteractablePointType::Hand);
	Slot->SetPointHand(Hand);
	Slot->SetPhysicalHand(SimulatedHand);
	Slot->SetAutoActivate(true);
	Slot->SetupAttachment(SimulatedHand);
}

FPhysicsBasedHand AVRPlayer::InitPhysicsBasedHand( 
	FName MotionSource, 
	UMotionControllerComponent* MotionController, 
	UStaticMeshComponent* MotionControllerPosition, 
	UPhysicsConstraintComponent* Constraint, 
	UStaticMeshComponent* MotionControllerSimulated,
	UCapsuleComponent* Capsule)
{

	FPhysicsBasedHand Result(MotionController, MotionControllerPosition, Constraint, MotionControllerSimulated, Capsule);

	Result.MotionController->SetupAttachment(VROrigin);
	Result.MotionController->MotionSource = MotionSource;
	
	Result.MotionControllerPosition->SetupAttachment(Result.MotionController);

	Result.Constraint->SetupAttachment(Result.MotionController);

	Result.MotionControllerSimulated->SetMobility(EComponentMobility::Movable);
	Result.MotionControllerSimulated->SetupAttachment(Result.MotionController);

	Result.Constraint->SetLinearXLimit(ELinearConstraintMotion::LCM_Free, 0.f);
	Result.Constraint->SetLinearYLimit(ELinearConstraintMotion::LCM_Free, 0.f);
	Result.Constraint->SetLinearZLimit(ELinearConstraintMotion::LCM_Free, 0.f);

	Result.Constraint->SetAngularSwing1Limit(EAngularConstraintMotion::ACM_Free, 0.f);
	Result.Constraint->SetAngularSwing2Limit(EAngularConstraintMotion::ACM_Free, 0.f);
	Result.Constraint->SetAngularTwistLimit(EAngularConstraintMotion::ACM_Free, 0.f);

	Result.Constraint->SetLinearPositionDrive(true, true, true);
	Result.Constraint->SetLinearDriveParams(7000.f, 1000.f, 0.f);

	Result.Constraint->SetLinearPositionTarget(FVector::ZeroVector);
	Result.Constraint->SetAngularDriveMode(EAngularDriveMode::SLERP);
	Result.Constraint->SetOrientationDriveSLERP(true);
	Result.Constraint->SetAngularVelocityDriveSLERP(true);
	Result.Constraint->SetAngularOrientationTarget(FRotator::ZeroRotator);
	Result.Constraint->SetAngularVelocityTarget(FVector::ZeroVector);
	Result.Constraint->SetAngularDriveParams(7000.f, 1000.f, 0.f);

	return Result;
}

void FPhysicsBasedHand::SetupPhysicsSettings()
{

	MotionControllerSimulated->SetSimulatePhysics(true);
	// Applying mass queries physical materials, so defer it until BeginPlay.
	MotionControllerSimulated->SetMassOverrideInKg(NAME_None, 1.f, true);
	MotionControllerSimulated->BodyInstance.bUseCCD = true;

	if (UWorld* World = MotionControllerSimulated->GetWorld())
		if (UChaosCollisionIgnoreSubsystem* Registry = World->GetSubsystem<UChaosCollisionIgnoreSubsystem>())
			Registry->SetIgnored(MotionControllerSimulated->GetOwner(), Capsule, MotionControllerSimulated, true);

	Constraint->SetConstrainedComponents(MotionControllerPosition, NAME_None, MotionControllerSimulated, NAME_None);
	Constraint->SetDisableCollision(true);

}

FLocomotionHeightValue AVRPlayer::GetHeightValue() const
{
	const auto* Movement = Cast<URoomScaleMovementComponent>(GetCharacterMovement());
	float Height = IsLocallyControlled() ? XRRecenterComponent->GetTrackingHeight(GetHMDTransform()) : (Movement ? Movement->GetTrackingHeight() : 170.f);
	FLocomotionHeightValue Result{};
	Result.bIsVR = true;
	Result.Height = Height;
	return Result;
}

void AVRPlayer::TracePublishedHandHeights() const
{
	const auto TraceHand = [this](const FPhysicsBasedHand& Hand, bool bLeft)
	{
		const FBodyInstance* Body = Hand.MotionControllerSimulated->GetBodyInstance();
		if (!Body || !Body->IsValidBodyInstance())
			return;
		const double TargetZ = (HandsIKHelper->GetHandTargetTransform(bLeft) * FullBodyMesh->GetComponentTransform()).GetLocation().Z;
		UE_LOG(LogVRHandFrames, VeryVerbose,
			TEXT("Published f=%llu pawn=%u local=%d mode=%d hand=%s target=%.6f component=%.6f chaos=%.6f wrist=%.6f controller=%.6f eye=%.6f"),
			GFrameCounter, GetUniqueID(), IsLocallyControlled(), int32(GetNetMode()), bLeft ? TEXT("L") : TEXT("R"),
			TargetZ, Hand.MotionControllerSimulated->GetComponentLocation().Z, Body->GetUnrealWorldTransform().GetLocation().Z,
			FullBodyMesh->GetSocketLocation(bLeft ? TEXT("hand_l") : TEXT("hand_r")).Z,
			Hand.MotionController->GetComponentLocation().Z, CameraComponent->GetComponentLocation().Z);
	};
	TraceHand(LeftHand, true);
	TraceHand(RightHand, false);
}

FTransform AVRPlayer::GetLeftHandSimulatedTransform() const
{
	return CalculateSimulatedHandTransform(LeftHand);
}

FTransform AVRPlayer::GetRightHandSimulatedTransform() const
{
	return CalculateSimulatedHandTransform(RightHand);
}

FTransform AVRPlayer::CalculateSimulatedHandTransform(const FPhysicsBasedHand& Hand) const
{
	UStaticMeshComponent* SimulatedHandComponent = Hand.MotionControllerSimulated;

	FTransform HandTransform = SimulatedHandComponent->GetComponentTransform();
	HandTransform.SetScale3D(FVector(1, 1, 1));

	FTransform BaseTransform = FullBodyMesh->GetComponentTransform();
	return HandTransform * BaseTransform.Inverse();
}

FTransform AVRPlayer::GetHMDTransform() const
{
	FTransform Transform;
	SampleHMDTransform(Transform);
	return Transform;
}

bool AVRPlayer::SampleHMDTransform(FTransform& Transform) const
{
	if (!IsLocallyControlled() && VRPoseReplicator->TryGetRemoteHMDTransform(Transform))
		return VRPoseReplicator->IsRemoteHMDTracked();
	bool bValid = IsLocallyControlled() && TryGetHMDTransform(Transform);
	if (IsLocallyControlled())
		bValid = XRRecenterComponent->PrepareTrackingSample(Transform, bValid, LastHMDTransform);
	if (bValid)
		LastHMDTransform = Transform;
	else
		Transform = LastHMDTransform;
	return bValid;
}

void AVRPlayer::ResetHMDTrackingCache(float Height)
{
	LastHMDTransform = FTransform(FQuat::Identity, FVector(0., 0., Height));
}

bool AVRPlayer::TryGetHMDTransform(FTransform& Transform) const
{
	if (!IsLocallyControlled() || !GEngine || !GEngine->XRSystem.IsValid())
		return false;
	FQuat Rotation = FQuat::Identity;
	FVector Position = FVector::ZeroVector;
	const bool bValid = GEngine->XRSystem->GetCurrentPose(IXRTrackingSystem::HMDDeviceId, Rotation, Position)
		&& !Rotation.ContainsNaN()
		&& !Position.ContainsNaN()
		&& Rotation.IsNormalized();
	if (VRRotationTrace::IsCapturing())
	{
		TRACE_BOOKMARK(TEXT("VRRotation RawHMD frame=%llu valid=%d position=%s orientation=%s"),
			GFrameCounter, int32(bValid), *Position.ToString(), *Rotation.ToString());
	}
	if (!bValid)
		return false;
	Transform = FTransform(Rotation, Position);
	return true;
}

FVector AVRPlayer::GetLocomotionVelocity() const
{
	const URoomScaleMovementComponent* Movement = Cast<URoomScaleMovementComponent>(GetCharacterMovement());
	return Movement ? Movement->GetAnimationVelocity() : GetVelocity();
}

void AVRPlayer::GatherCurrentMovement()
{
	Super::GatherCurrentMovement();
	if (IsReplicatingMovement())
	{
		const auto* Movement = Cast<URoomScaleMovementComponent>(GetCharacterMovement());
		GetReplicatedMovement_Mutable().LinearVelocity = Movement ? Movement->GetLocomotionVelocity() : GetVelocity();
	}
}

void AVRPlayer::InitializeLocalTracking()
{
	if (IsLocallyControlled()
		&& GEngine
		&& GEngine->XRSystem.IsValid()
		&& GEngine->XRSystem->IsHeadTrackingAllowed())
		GEngine->XRSystem->SetTrackingOrigin(EHMDTrackingOrigin::Stage);
}

void AVRPlayer::PawnClientRestart()
{
	Super::PawnClientRestart();
	if (auto* Movement = Cast<URoomScaleMovementComponent>(GetCharacterMovement()))
		Movement->ResetPresentationMotion();
	InitializeLocalTracking();
}

void AVRPlayer::PossessedBy(AController* NewController)
{
	Super::PossessedBy(NewController);
	if (auto* Movement = Cast<URoomScaleMovementComponent>(GetCharacterMovement()))
		Movement->BeginTrackingStream();
	InitializeLocalTracking();
}

void AVRPlayer::BeginPlay()
{
	GetCapsuleComponent()->GetUnscaledCapsuleSize(AuthoredCapsuleRadius, AuthoredCapsuleHalfHeight);
	AuthoredMeshTransform = GetMesh()->GetRelativeTransform();
	GetCapsuleComponent()->SetMoveIgnoreMask(GetCapsuleComponent()->GetMoveIgnoreMask() | InteractiveBodyQueryMask);
	Super::BeginPlay();

	if (HasAuthority())
		CommitStandingHeight(StandingEyeHeightCm * (GetWorld()->GetWorldSettings()->WorldToMeters / 100.f));
	else
		CastChecked<URoomScaleMovementComponent>(GetCharacterMovement())->OnRep_TrackingState();
	InitializeLocalTracking();

	LeftHand.SetupPhysicsSettings();
	RightHand.SetupPhysicsSettings();
	LeftInteractionUI->Initialize(LeftHandSlot, CameraComponent);
	RightInteractionUI->Initialize(RightHandSlot, CameraComponent);
	LeftSpineInteractionUI->InitializeSlot(LeftSpineSlot, CameraComponent);
	RightSpineInteractionUI->InitializeSlot(RightSpineSlot, CameraComponent);
	LeftBeltInteractionUI->InitializeSlot(LeftBeltSlot, CameraComponent);
	RightBeltInteractionUI->InitializeSlot(RightBeltSlot, CameraComponent);
}

void AVRPlayer::CalibrateFromTrackingHeight(float Height)
{
	if (!IsLocallyControlled() || !HasActorBegunPlay())
		return;
	if (HasAuthority())
		CommitStandingHeight(Height);
	else
		ServerCalibrateStandingHeight(Height);
}

void AVRPlayer::ServerCalibrateStandingHeight_Implementation(float Height)
{
	if (IsPlayerControlled() && HasActorBegunPlay())
		CommitStandingHeight(Height);
}

void AVRPlayer::CommitStandingHeight(float Height)
{
	auto* Movement = CastChecked<URoomScaleMovementComponent>(GetCharacterMovement());
	const double AuthoredHeight = Movement->GetAuthoredStandingViewHeight();
	if (!FMath::IsFinite(Height) || Height <= UE_SMALL_NUMBER || AuthoredHeight <= UE_SMALL_NUMBER)
		return;

	const float Ratio = Height / AuthoredHeight;
	const float PreviousRatio = PlayerScaleRatio;
	if (!ApplyStandingScale(Ratio, true, true))
		return;

	Movement->SetStandingCalibration(PlayerScaleRatio, Height, PlayerScaleRatio != PreviousRatio);
	if (!HasActorBegunPlay())
		ResetHMDTrackingCache(Height);
}

double AVRPlayer::GetStandingEyeHeight() const
{
	return CastChecked<URoomScaleMovementComponent>(GetCharacterMovement())->GetAuthoredStandingViewHeight() * PlayerScaleRatio;
}

double AVRPlayer::GetViewCeilingZ() const
{
	const auto* Capsule = GetCapsuleComponent();
	const double StandingEye = GetStandingEyeHeight();
	const double StandingHalf = FMath::Max(AuthoredCapsuleRadius, AuthoredCapsuleHalfHeight * PlayerScaleRatio);
	const double Clearance = StandingEye > 0. && StandingHalf > 0.
		? FMath::Max(0., 2. * StandingHalf * Capsule->GetShapeScale() - StandingEye) : 0.;
	return Capsule->GetComponentLocation().Z + Capsule->GetScaledCapsuleHalfHeight() - Clearance;
}

bool AVRPlayer::ApplyStandingScale(float Ratio, bool bPreserveCapsuleBase, bool bCheckCollision)
{
	auto* Capsule = GetCapsuleComponent();
	const float Radius = AuthoredCapsuleRadius;
	const float HalfHeight = FMath::Max(Radius, AuthoredCapsuleHalfHeight * Ratio);
	const float ShapeScale = Capsule->GetShapeScale();
	if (!FMath::IsFinite(Ratio) || Ratio <= UE_SMALL_NUMBER
		|| !FMath::IsFinite(Radius) || Radius * ShapeScale <= UE_KINDA_SMALL_NUMBER
		|| !FMath::IsFinite(HalfHeight) || HalfHeight * ShapeScale >= HALF_WORLD_MAX)
		return false;
	if (FMath::IsNearlyEqual(PlayerScaleRatio, Ratio))
		return true;

	if (bCheckCollision && GetClearHalfHeight(HalfHeight) < HalfHeight)
		return false;
	PlayerScaleRatio = Ratio;
	ApplyCapsuleHeight(HalfHeight, bPreserveCapsuleBase, ETeleportType::TeleportPhysics);
	return true;
}

float AVRPlayer::GetPostureHalfHeight(float EyeHeight, double StandingEyeHeight) const
{
	const float Standing = FMath::Max(AuthoredCapsuleRadius, AuthoredCapsuleHalfHeight * PlayerScaleRatio);
	const double EyeDelta = EyeHeight - StandingEyeHeight * PlayerScaleRatio;
	return FMath::Clamp(Standing + EyeDelta / (2. * GetCapsuleComponent()->GetShapeScale()), double(AuthoredCapsuleRadius), double(Standing));
}

float AVRPlayer::GetClearHalfHeight(float Target) const
{
	auto* Capsule = GetCapsuleComponent();
	const float Current = Capsule->GetUnscaledCapsuleHalfHeight();
	if (Target <= Current || !Capsule->IsQueryCollisionEnabled())
		return Target;
	// Growing a floor-anchored capsule sweeps its upper hemisphere vertically.
	const float Scale = Capsule->GetShapeScale();
	const float Radius = Capsule->GetScaledCapsuleRadius();
	const FVector Start = Capsule->GetComponentLocation() + FVector::UpVector * (Current * Scale - Radius);
	const FVector End = Start + FVector::UpVector * (2. * (Target - Current) * Scale);
	FCollisionQueryParams Query(SCENE_QUERY_STAT(ResizeVRCapsule), false, this);
	FCollisionResponseParams Response;
	Capsule->InitSweepCollisionParams(Query, Response);
	FHitResult Hit;
	if (GetWorld()->SweepSingleByChannel(Hit, Start, End, Capsule->GetComponentQuat(), Capsule->GetCollisionObjectType(),
		FCollisionShape::MakeSphere(Radius), Query, Response))
		return FMath::Lerp(Current, Target, Hit.Time);
	return Target;
}

void AVRPlayer::ApplyCapsuleHeight(float HalfHeight, bool bPreserveCapsuleBase, ETeleportType Teleport)
{
	auto* Capsule = GetCapsuleComponent();
	const double BaseShift = HalfHeight * Capsule->GetShapeScale() - Capsule->GetScaledCapsuleHalfHeight();
	const FVector Center = Capsule->GetComponentLocation() + FVector::UpVector * BaseShift;
	const FScopedMovementUpdate ScopedMovement(Capsule, EScopedUpdate::DeferredUpdates);
	Capsule->SetCapsuleSize(AuthoredCapsuleRadius, HalfHeight, false);
	if (bPreserveCapsuleBase)
	{
		// Teleporting during continuous posture changes clears the controller targets' velocity in Chaos.
		SetActorLocation(Center, false, nullptr, Teleport);
		// Relative setters compare against the child world transform, which is stale inside the scope.
		Capsule->UpdateChildTransforms(EUpdateTransformFlags::None, Teleport);
	}

	// Keep the room-scale tracking anchor at the capsule base while changing collision height.
	VROrigin->AddRelativeLocation(Capsule->GetComponentTransform().InverseTransformVector(FVector::DownVector * BaseShift));
	FTransform MeshTransform = AuthoredMeshTransform;
	MeshTransform.ScaleTranslation(PlayerScaleRatio);
	const double OffsetFromStanding = (AuthoredCapsuleHalfHeight * PlayerScaleRatio - HalfHeight) * Capsule->GetShapeScale();
	MeshTransform.AddToTranslation(Capsule->GetComponentTransform().InverseTransformVector(FVector::UpVector * OffsetFromStanding));
	MeshTransform.SetScale3D(AuthoredMeshTransform.GetScale3D() * PlayerScaleRatio);
	GetMesh()->SetRelativeTransform(MeshTransform);
	CacheInitialMeshOffset(MeshTransform.GetLocation(), MeshTransform.Rotator());
	GetCharacterMovement()->bForceNextFloorCheck = true;
	Capsule->UpdateOverlaps();
}

void AVRPlayer::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (UWorld* World = GetWorld())
		if (UChaosCollisionIgnoreSubsystem* Registry = World->GetSubsystem<UChaosCollisionIgnoreSubsystem>())
			Registry->RemoveOwner(this);
	Super::EndPlay(EndPlayReason);
}

// Called to bind functionality to input
void AVRPlayer::SetupPlayerInputComponent(UInputComponent* PlayerInputComponent)
{
	Super::SetupPlayerInputComponent(PlayerInputComponent);
	VRControllerComponent->OnLeftStickInput.RemoveAll(LocomotionComponent.Get());
	VRControllerComponent->OnLeftStickInput.AddUObject(LocomotionComponent.Get(), &ULocomotionComponent::Walk);
	VRControllerComponent->BindPlayerInput(PlayerInputComponent, LocomotionComponent->GetWalkAction());
}

// IVRLocomotionControllable interface ----------------------------------

FVRControllableSocketTransform AVRPlayer::GetVRViewPoint()
{
	FSocketTransformLocal result = GetSocketTransform(VRViewSocketName);
	return FVRControllableSocketTransform(result.bIsSocketFound, result.SocketTransform);
}
