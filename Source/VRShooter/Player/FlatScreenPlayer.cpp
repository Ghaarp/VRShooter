#include "Player/FlatScreenPlayer.h"

#include "Camera/CameraComponent.h"
#include "Components/InputComponent.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "InputCoreTypes.h"
#include "Player/Component/IK/FlatBodyMeshComponent.h"
#include "Player/Component/IK/HandsIKHelper.h"
#include "Player/Component/Locomotion/LocomotionComponent.h"
#include "Player/Component/Locomotion/PlayerMovementComponent.h"
#include "EnhancedInputComponent.h"
#include "InputAction.h"
#include "UObject/ConstructorHelpers.h"

void UFlatCameraBoomComponent::BeginPlay()
{
	Super::BeginPlay();
	const auto* Player = CastChecked<AFlatScreenPlayer>(GetOwner());
	AddTickPrerequisiteComponent(Player->GetMesh());
	InitialMeshRelativeZ = Player->GetBaseTranslationOffset().Z;
}

void UFlatCameraBoomComponent::UpdateDesiredArmLocation(bool bDoTrace, bool bDoLocationLag, bool bDoRotationLag, float DeltaTime)
{
	double RootDeltaZ = 0.;
	if (HasBegunPlay())
	{
		const auto* Player = CastChecked<AFlatScreenPlayer>(GetOwner());
		const double BaseZ = Player->GetActorLocation().Z + InitialMeshRelativeZ * Player->GetActorScale3D().Z;
		RootDeltaZ = Player->GetMesh()->GetSocketLocation(TEXT("root")).Z - BaseZ;
	}

	// Move the collision sweep with the published pose and preserve the authored offset between updates.
	TGuardValue<double> OffsetGuard(TargetOffset.Z, TargetOffset.Z + RootDeltaZ);
	Super::UpdateDesiredArmLocation(bDoTrace, bDoLocationLag, bDoRotationLag, DeltaTime);
}

AFlatScreenPlayer::AFlatScreenPlayer(const FObjectInitializer& ObjectInitializer)
	: ABasicPlayer(ObjectInitializer
		.SetDefaultSubobjectClass<UPlayerMovementComponent>(ACharacter::CharacterMovementComponentName)
		.SetDefaultSubobjectClass<UFlatBodyMeshComponent>(ACharacter::MeshComponentName))
{
	static ConstructorHelpers::FObjectFinder<UInputAction> KeyboardWalk(TEXT("/Game/Input/IA_KeyboardWalk.IA_KeyboardWalk"));
	static ConstructorHelpers::FObjectFinder<UInputAction> KeyboardSprint(TEXT("/Game/Input/IA_KeyboardSprint.IA_KeyboardSprint"));
	KeyboardWalkAction = KeyboardWalk.Object;
	KeyboardSprintAction = KeyboardSprint.Object;

	bUseControllerRotationYaw = true;
	bUseControllerRotationPitch = false;
	bUseControllerRotationRoll = false;
	GetCharacterMovement()->bOrientRotationToMovement = false;
	GetCharacterMovement()->bUseControllerDesiredRotation = false;

	CameraBoom = CreateDefaultSubobject<UFlatCameraBoomComponent>(TEXT("CameraBoom"));
	CameraBoom->SetupAttachment(GetRootComponent());
	CameraBoom->SetRelativeLocation(FVector(0., 0., 60.));
	CameraBoom->TargetArmLength = 300.f;
	CameraBoom->bUsePawnControlRotation = true;
	CameraBoom->bInheritRoll = false;

	CameraComponent->SetupAttachment(CameraBoom, USpringArmComponent::SocketName);
	CameraComponent->bUsePawnControlRotation = false;
	CameraComponent->bLockToHmd = false;

	// The Control Rig also checks IsTrackedIKEnabled before applying tracked IK.
	HandsIKHelper->SetAutoActivate(false);
	HandsIKHelper->PrimaryComponentTick.bStartWithTickEnabled = false;
}

void AFlatScreenPlayer::SetupPlayerInputComponent(UInputComponent* PlayerInputComponent)
{
	Super::SetupPlayerInputComponent(PlayerInputComponent);
	ResetMovementInput();
	if (auto* Input = Cast<UEnhancedInputComponent>(PlayerInputComponent))
	{
		Input->ClearBindingsForObject(this);
		if (const auto* WalkAction = LocomotionComponent->GetWalkAction())
			Input->BindAction(WalkAction, ETriggerEvent::Triggered, this, &AFlatScreenPlayer::CollectWalk);
		if (KeyboardWalkAction)
		{
			Input->BindAction(KeyboardWalkAction, ETriggerEvent::Triggered, this, &AFlatScreenPlayer::CollectKeyboardWalk);
			Input->BindAction(KeyboardWalkAction, ETriggerEvent::Canceled, this, &AFlatScreenPlayer::ResetMovementInput);
		}
		if (KeyboardSprintAction)
		{
			Input->BindAction(KeyboardSprintAction, ETriggerEvent::Started, this, &AFlatScreenPlayer::CollectSprintPress);
			Input->BindAction(KeyboardSprintAction, ETriggerEvent::Canceled, this, &AFlatScreenPlayer::ResetMovementInput);
		}
	}

	// Keep the controller's shared mapping contexts and locomotion action bindings.
	PlayerInputComponent->BindAxisKey(EKeys::MouseX, this, &AFlatScreenPlayer::LookYaw);
	PlayerInputComponent->BindAxisKey(EKeys::MouseY, this, &AFlatScreenPlayer::LookPitch);
}

void AFlatScreenPlayer::CollectWalk(const FInputActionValue& Value)
{
	WalkInput = Value.Get<FVector2D>();
}

void AFlatScreenPlayer::CollectKeyboardWalk(const FInputActionValue& Value)
{
	KeyboardWalkInput = Value.Get<FVector2D>();
}

void AFlatScreenPlayer::ResolveMovementInput()
{
	auto* Movement = CastChecked<UPlayerMovementComponent>(GetCharacterMovement());
	const bool bSprint = Movement->UpdateSprintInput(KeyboardWalkInput, KeyboardWalkInput, bSprintPressed);
	const FVector2D Input = bSprint ? KeyboardWalkInput : WalkInput;
	WalkInput = FVector2D::ZeroVector;
	KeyboardWalkInput = FVector2D::ZeroVector;
	bSprintPressed = false;
	LocomotionComponent->Walk(Input);
}

void AFlatScreenPlayer::ResetMovementInput()
{
	WalkInput = FVector2D::ZeroVector;
	KeyboardWalkInput = FVector2D::ZeroVector;
	bSprintPressed = false;
	CastChecked<UPlayerMovementComponent>(GetCharacterMovement())->StopSprint();
}

void AFlatScreenPlayer::LookYaw(float Value)
{
	AddControllerYawInput(Value * MouseSensitivity);
}

void AFlatScreenPlayer::LookPitch(float Value)
{
	AddControllerPitchInput(-Value * MouseSensitivity);
}
