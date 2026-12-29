// Fill out your copyright notice in the Description page of Project Settings.

#include "Player/BasicPlayer.h"
#include "Player/Component/Locomotion/VRLocomotionSettings.h"
#include "Common/Structs.h"
#include "Player/Component/Locomotion/LocomotionComponent.h"
#include "Player/Component/Locomotion/PlayerMovementComponent.h"
#include "Player/Component/IK/LegsIKComponent.h"
#include "Player/Component/IK/HandsIKHelper.h"

#include "Components/CapsuleComponent.h"
#include "Camera/CameraComponent.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "InteractiveSystem/Player/Component/GrabManager.h"
#include "InteractiveSystem/Player/Component/InventorySlot.h"
#include "InteractiveSystem/Player/Component/ItemSlot.h"
#include "InteractiveSystem/Player/Component/RechargeSlot.h"
#include "Net/UnrealNetwork.h"


// Sets default values
ABasicPlayer::ABasicPlayer(const FObjectInitializer& ObjectInitializer) : ACharacter(ObjectInitializer)
{
 	// Set this pawn to call Tick() every frame.  You can turn this off to improve performance if you don't need it.
	PrimaryActorTick.bCanEverTick = true;

	// Keep ACharacter's mesh identity for movement smoothing and root motion.
	FullBodyMesh = GetMesh();
	FullBodyMesh->SetCollisionProfileName(TEXT("NoCollision"));
	FullBodyMesh->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
	
	CameraComponent = CreateDefaultSubobject<UCameraComponent>(TEXT("ActorCamera"));

	LocomotionComponent = CreateDefaultSubobject<ULocomotionComponent>(TEXT("Locomotion component"));
	LocomotionComponent->SetAutoActivate(true);

	BodyIKHelper = CreateDefaultSubobject<ULegsIKComponent>(TEXT("Legs IK"));
	BodyIKHelper->SetAutoActivate(true);

	HandsIKHelper = CreateDefaultSubobject<UHandsIKHelper>(TEXT("Upper body IK calculator"));
	HandsIKHelper->SetAutoActivate(true);

	GetCapsuleComponent()->InitCapsuleSize(GetDefault<UVRLocomotionSettings>()->DefaultCapsuleRadius, 96.f);
	
	UCharacterMovementComponent* Movement = GetCharacterMovement();
	LocomotionComponent->AddTickPrerequisiteComponent(Movement);
	FullBodyMesh->AddTickPrerequisiteComponent(Movement);
	FullBodyMesh->AddTickPrerequisiteComponent(LocomotionComponent);

	LocomotionComponent->SetTickGroup(TG_PrePhysics);
	FullBodyMesh->SetTickGroup(TG_PostPhysics);
	FullBodyMesh->PrimaryComponentTick.EndTickGroup = TG_PostPhysics;
	
	// Interactions
	CreateInteractionComponents();
}

FVector ABasicPlayer::GetMeshForwardVector() const
{
	return FullBodyMesh->GetForwardVector();
	//return GetActorForwardVector();
}

float ABasicPlayer::GetMeshToCapsuleYawOffset() const
{
	const float MeshYaw = FullBodyMesh->GetForwardVector().Rotation().Yaw;
	const float CapsuleYaw = GetCapsuleComponent()->GetForwardVector().Rotation().Yaw;
	return FMath::FindDeltaAngleDegrees(MeshYaw, CapsuleYaw);
}

FVector ABasicPlayer::GetAimPoint() const
{
	if (!CameraComponent)
		return FVector::ZeroVector;

	FVector CameraVector = CameraComponent->GetForwardVector();
	FVector CameraLocation = CameraComponent->GetComponentLocation();
	FTransform World = FTransform();
	World.SetLocation(CameraLocation + CameraVector * 300);

	return World.GetLocation();
}

// Called when the game starts or when spawned
void ABasicPlayer::BeginPlay()
{
	if (HasAuthority())
		for (const EAmmoType Type : { EAmmoType::Rifle, EAmmoType::Revolver })
		{
			const int32 Limit = FMath::Max(0, MaximumAmmo.Get(Type));
			MaximumAmmo.Set(Type, Limit);
			CurrentAmmo.Set(Type, FMath::Clamp(StartingAmmo.Get(Type), 0, Limit));
		}
	Super::BeginPlay();
	if (!GetCharacterMovement()->IsA<UPlayerMovementComponent>())
		UpdateWalkRun(false);
}

void ABasicPlayer::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (HasAuthority())
		URechargeSlot::CancelPendingIssues(*this);
	Super::EndPlay(EndPlayReason);
}

void ABasicPlayer::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME_CONDITION(ABasicPlayer, MaximumAmmo, COND_OwnerOnly);
	DOREPLIFETIME_CONDITION(ABasicPlayer, CurrentAmmo, COND_OwnerOnly);
}

template <typename TSlot>
void ABasicPlayer::CreateItemSlot(TObjectPtr<TSlot>& Slot,
	FName SlotName, InteractablePointType PointType,
	InteractablePointHand PointHand)
{
	Slot = CreateDefaultSubobject<TSlot>(SlotName);
	Slot->SetPointType(PointType);
	Slot->SetPointHand(PointHand);
	Slot->SetAutoActivate(true);
	Slot->SetupAttachment(FullBodyMesh);

}

void ABasicPlayer::CreateInteractionComponents()
{
	GrabManager = CreateDefaultSubobject<UGrabManager>(TEXT("Grab manager"));
	GrabManager->SetAutoActivate(true);

	CreateItemSlot(LeftBeltSlot, TEXT("Left belt slot"), InteractablePointType::Outer);
	CreateItemSlot(RightBeltSlot, TEXT("Right belt slot"), InteractablePointType::Outer);
	CreateItemSlot(LeftSpineSlot, TEXT("Left spine slot"), InteractablePointType::Outer);
	CreateItemSlot(RightSpineSlot, TEXT("Right spine slot"), InteractablePointType::Outer);
	CreateItemSlot(LeftRechargeSlot, TEXT("LeftRechargeSlot"), InteractablePointType::None);
	CreateItemSlot(RightRechargeSlot, TEXT("RightRechargeSlot"), InteractablePointType::None);
	LeftRechargeSlot->SetSocketName(TEXT("LeftRechargeSlot"));
	RightRechargeSlot->SetSocketName(TEXT("RightRechargeSlot"));
}

// Called every frame
void ABasicPlayer::TeleportSucceeded(bool bIsATest)
{
	Super::TeleportSucceeded(bIsATest);
	if (!bIsATest && BodyIKHelper)
		BodyIKHelper->ResetLegInterpolation();
	if (!bIsATest && LocomotionComponent)
		LocomotionComponent->ResetAfterTeleport();
}

void ABasicPlayer::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	if (HasAuthority())
		URechargeSlot::UpdatePlayer(*this);
}

// Called to bind functionality to input
void ABasicPlayer::SetupPlayerInputComponent(UInputComponent* PlayerInputComponent)
{
	Super::SetupPlayerInputComponent(PlayerInputComponent);

	LocomotionComponent->BindPlayerLocomotionInput(PlayerInputComponent, !UsesResolvedWalkInput());
}

FSocketTransformLocal ABasicPlayer::GetSocketTransform(FName Socket)
{
	return FSocketTransformLocal(FullBodyMesh, Socket);
}

UCharacterMovementComponent* ABasicPlayer::GetCharacterMovementComponent() const
{	
	return GetCharacterMovement();
}

float ABasicPlayer::GetMaxWalkingSpeed() const
{
	if (const auto* Movement = Cast<UPlayerMovementComponent>(GetCharacterMovement()))
		return Movement->MaxWalkSpeed;
	return MaxWalkingSpeed;
}

float ABasicPlayer::GetMaxRunningSpeed() const
{
	if (const auto* Movement = Cast<UPlayerMovementComponent>(GetCharacterMovement()))
		return Movement->MaxRunningSpeed;
	return MaxRunningSpeed;
}

void ABasicPlayer::UpdateWalkRun(bool bIsRunning) const
{
	GetCharacterMovement()->MaxWalkSpeed = bIsRunning ? GetMaxRunningSpeed() : GetMaxWalkingSpeed();
}

FLocomotionHeightValue ABasicPlayer::GetHeightValue() const
{
	FLocomotionHeightValue Result{};
	Result.CrouchDelta = bIsCrouched ? 1.f : CrouchAlpha;
	return Result;
}
