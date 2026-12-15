#include "Tests/RechargeSlotTestTypes.h"

#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "InteractiveSystem/Component/InteractionPoint.h"
#include "InteractiveSystem/Player/Component/HandSlot.h"
#include "UObject/ConstructorHelpers.h"
#include "UObject/UnrealType.h"

ARechargeTestPawn::ARechargeTestPawn()
{
	bAlwaysRelevant = true;
	GetCapsuleComponent()->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	GetCharacterMovement()->GravityScale = 0.f;
	static ConstructorHelpers::FObjectFinder<USkeletalMesh> MannyMesh(
		TEXT("/Game/LocomotionPack/Demo/Characters/Mannequins/Meshes/SKM_Manny.SKM_Manny"));
	GetMesh()->SetSkeletalMeshAsset(MannyMesh.Object);
	GetMesh()->SetRelativeRotation(FRotator(0., -90., 0.));
	auto* Starting = FindFProperty<FStructProperty>(ABasicPlayer::StaticClass(), TEXT("StartingAmmo"));
	auto* Maximum = FindFProperty<FStructProperty>(ABasicPlayer::StaticClass(), TEXT("MaximumAmmo"));
	Starting->ContainerPtrToValuePtr<FAmmoReserve>(this)->Rifle = 30;
	Maximum->ContainerPtrToValuePtr<FAmmoReserve>(this)->Rifle = 50;

	static ConstructorHelpers::FObjectFinder<UStaticMesh> Cube(TEXT("/Engine/BasicShapes/Cube.Cube"));
	auto CreateHand = [&](FName Name, FName BodyName, InteractablePointHand Side, double SideOffset)
	{
		auto* Body = CreateDefaultSubobject<UStaticMeshComponent>(BodyName);
		Body->SetupAttachment(GetRootComponent());
		Body->SetStaticMesh(Cube.Object);
		Body->SetRelativeLocation(FVector(35., SideOffset, 60.));
		Body->SetRelativeScale3D(FVector(0.1));
		Body->SetCollisionEnabled(ECollisionEnabled::PhysicsOnly);
		Body->SetEnableGravity(false);
		Body->SetSimulatePhysics(true);
		auto* Hand = CreateDefaultSubobject<UHandSlot>(Name);
		Hand->SetupAttachment(GetRootComponent());
		Hand->SetRelativeLocation(FVector(35., SideOffset, 60.));
		Hand->SetPointType(InteractablePointType::Hand);
		Hand->SetPointHand(Side);
		Hand->SetAutoActivate(true);
		Hand->SetPhysicalHand(Body);
		return Hand;
	};
	LeftHand = CreateHand(TEXT("LeftHand"), TEXT("LeftHandBody"), InteractablePointHand::Left, -40.);
	RightHand = CreateHand(TEXT("RightHand"), TEXT("RightHandBody"), InteractablePointHand::Right, 40.);
}

ARechargeTestMagazine::ARechargeTestMagazine()
{
	static ConstructorHelpers::FObjectFinder<UStaticMesh> Cube(TEXT("/Engine/BasicShapes/Cube.Cube"));
	auto* Body = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Root"));
	SetRootComponent(Body);
	Body->SetStaticMesh(Cube.Object);
	Body->SetRelativeScale3D(FVector(0.1));
	Body->SetCollisionProfileName(TEXT("PhysicsActor"));
	Body->SetSimulatePhysics(true);
	auto* Grip = CreateDefaultSubobject<UInteractionPoint>(TEXT("Grip"));
	Grip->SetupAttachment(Body);
	Grip->SetPointType(InteractablePointType::Hand);
	Grip->SetMainPoint(true);
}

#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS

#include "Camera/CameraComponent.h"
#include "Components/BoxComponent.h"
#include "Editor.h"
#include "EnhancedInputComponent.h"
#include "EnhancedInputSubsystemInterface.h"
#include "EnhancedPlayerInput.h"
#include "Engine/Engine.h"
#include "Engine/NetDriver.h"
#include "Engine/OverlapResult.h"
#include "Engine/SkeletalMeshSocket.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerState.h"
#include "GameFramework/WorldSettings.h"
#include "InteractiveSystem/Player/Component/GrabManager.h"
#include "InteractiveSystem/Player/Component/RechargeSlot.h"
#include "InteractiveSystem/UI/InteractionUIComponent.h"
#include "Items/Revolver/BasicRevolver.h"
#include "Items/Revolver/ColtCartridge.h"
#include "Items/Revolver/ColtChamber.h"
#include "Items/Revolver/ColtSpentCasing.h"
#include "Items/Revolver/RevolverMechanismAnimInstance.h"
#include "Items/Rifle/MagazineWell.h"
#include "Items/Rifle/Rifle.h"
#include "Misc/AutomationTest.h"
#include "InputAction.h"
#include "InputKeyEventArgs.h"
#include "InputMappingContext.h"
#include "PhysicsEngine/BodyInstance.h"
#include "Player/Component/VRController/VRControllerComponent.h"
#include "Player/VRController.h"
#include "Player/VRPlayer.h"
#include "Tests/AutomationEditorCommon.h"
#include "Tests/ScopedPIESettings.h"

namespace
{
UClass* RifleClass()
{
	return LoadClass<ARifle>(nullptr, TEXT("/Game/Items/Weapons/BlockoutRifle/BP_Rifle.BP_Rifle_C"));
}

UClass* MagazineClass()
{
	return LoadClass<ARifleMagazine>(nullptr, TEXT("/Game/Items/Weapons/BlockoutRifle/BP_RifleMagazine.BP_RifleMagazine_C"));
}

void SetReserve(ABasicPlayer& Player, int32 Count, EAmmoType Type = EAmmoType::Rifle)
{
	auto* Current = FindFProperty<FStructProperty>(ABasicPlayer::StaticClass(), TEXT("CurrentAmmo"));
	Current->ContainerPtrToValuePtr<FAmmoReserve>(&Player)->Set(Type, Count);
	Player.ForceNetUpdate();
}

void SetCarrierClass(AFirearm& Firearm, UClass* Class)
{
	auto* Property = FindFProperty<FClassProperty>(AFirearm::StaticClass(), TEXT("RechargerClass"));
	Property->SetObjectPropertyValue_InContainer(&Firearm, Class);
}

void EnableDirect(AFirearm& Firearm, bool bEnable)
{
	auto* Property = FindFProperty<FBoolProperty>(AFirearm::StaticClass(), TEXT("bEnableDirectRecharge"));
	Property->SetPropertyValue_InContainer(&Firearm, bEnable);
}

void MoveItem(AActor& Item, const FVector& Location)
{
	Item.SetActorLocation(Location, false, nullptr, ETeleportType::TeleportPhysics);
}

void MoveMount(ARifle& Weapon, const FVector& Location)
{
	MoveItem(Weapon, Weapon.GetActorLocation() + Location - Weapon.GetMagazineWell()->GetPointLocation());
}

void GripInstant(UHandSlot& Hand, AInteractableActor& Item)
{
	Hand.SetRequestedInteractionPoint(TScriptInterface<IInteractableSlavePoint>(
		Cast<UInteractionPoint>(Item.GetMainPoint()->_getUObject())), true);
}

ARifleMagazine* HeldMagazine(const UHandSlot& Hand)
{
	const IInteractableSlavePoint* Point = Hand.GetRequestedInteractionPoint();
	return Point && Hand.IsWeldedTo(Point) ? Cast<ARifleMagazine>(Point->GetPointOwner()) : nullptr;
}

UClass* ColtLoadingClass()
{
	return LoadClass<ABasicRevolver>(nullptr, TEXT("/Game/Items/Weapons/Colt/BP_SemiAutoRevoler.BP_SemiAutoRevoler_C"));
}

AColtCartridge* HeldCartridge(const UHandSlot& Hand)
{
	const IInteractableSlavePoint* Point = Hand.GetRequestedInteractionPoint();
	return Point && Hand.IsWeldedTo(Point) ? Cast<AColtCartridge>(Point->GetPointOwner()) : nullptr;
}

void ArmRevolverReserve(ARechargeTestPawn& Player, int32 Count)
{
	auto* Maximum = FindFProperty<FStructProperty>(ABasicPlayer::StaticClass(), TEXT("MaximumAmmo"));
	Maximum->ContainerPtrToValuePtr<FAmmoReserve>(&Player)->Revolver = 12;
	SetReserve(Player, Count, EAmmoType::Revolver);
}

bool AimCartridge(AColtCartridge& Round, UColtChamber& Chamber, double RollDegrees = 0., bool bReverse = false,
	double Gap = 0.8, const FVector2D& Lateral = FVector2D::ZeroVector)
{
	UInteractionPoint* Anchor = Round.GetRechargeAttachmentPoint(Chamber);
	FVector Nose;
	if (!Anchor || !Round.GetNosePosition(Nose))
		return false;
	const FTransform Frame = Chamber.GetComponentTransform();
	const FQuat Direction = bReverse ? FQuat(FVector::RightVector, PI) : FQuat(FVector::ForwardVector, FMath::DegreesToRadians(RollDegrees));
	if (Round.GetMountParent())
		return false;
	const FQuat Rotation = Frame.GetRotation() * Direction;
	const FVector NoseOffset = Anchor->GetComponentQuat().UnrotateVector(Nose - Anchor->GetComponentLocation());
	const FVector AnchorOffset = Round.GetActorQuat().UnrotateVector(Anchor->GetComponentLocation() - Round.GetActorLocation());
	const FVector Tip = Frame.TransformPosition(FVector(-Gap, Lateral.X, Lateral.Y));
	Round.SetActorLocationAndRotation(Tip - Rotation.RotateVector(AnchorOffset + NoseOffset), Rotation,
		false, nullptr, ETeleportType::TeleportPhysics);
	return true;
}

AColtCartridge* SeatedCartridge(const UColtChamber& Chamber)
{
	IInteractableSlavePoint* Point = Chamber.GetRequestedInteractionPoint();
	return Point && Chamber.IsWeldedTo(Point) ? Cast<AColtCartridge>(Point->GetPointOwner()) : nullptr;
}

AColtCartridge* LoadTestChamber(ABasicRevolver& Colt, FName Name)
{
	auto* Chamber = FindObjectFast<UColtChamber>(&Colt, Name);
	if (!Chamber || !Colt.GetRechargerClass())
		return nullptr;
	FActorSpawnParameters Spawn;
	Spawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	auto* Round = Colt.GetWorld()->SpawnActor<AColtCartridge>(Colt.GetRechargerClass(), Chamber->GetComponentTransform(), Spawn);
	if (!Round)
		return nullptr;
	Chamber->SetRequestedInteractionPoint(TScriptInterface<IInteractableSlavePoint>(Round->GetRechargeAttachmentPoint(*Chamber)), true);
	return Chamber->GetSeatedCartridge();
}

int32 CountCasings(UWorld& World)
{
	int32 Count = 0;
	for (AColtSpentCasing* Casing : TActorRange<AColtSpentCasing>(&World))
		if (IsValid(Casing))
			++Count;
	return Count;
}

FTransform SliderHomeWorld(const USkeletalMeshComponent& Mesh, FName Socket)
{
	const USkeletalMeshSocket* Landmark = Mesh.GetSocketByName(Socket);
	check(Landmark);
	FTransform Local = Landmark->GetSocketLocalTransform();
	Local.ScaleTranslation(Mesh.GetComponentScale());
	return Local * Mesh.GetBodyInstance(Landmark->BoneName)->GetUnrealWorldTransform();
}

void TiltColtForLoading(ABasicRevolver& Colt, UHandSlot& Grip)
{
	auto& Mesh = *CastChecked<USkeletalMeshComponent>(Colt.GetRootComponent());
	auto* Hand = Grip.GetPhysicalHand();
	Hand->SetMassOverrideInKg(NAME_None, 10.f);
	const FTransform Frame = Mesh.GetBodyInstance(TEXT("Frame1"))->GetUnrealWorldTransform();
	const FTransform Closed = SliderHomeWorld(Mesh, TEXT("CraneClosed"));
	const FVector Axis = Closed.GetUnitAxis(EAxis::X);
	const FVector Arm = Mesh.GetBodyInstance(TEXT("Crane"))->GetCOMPosition() - Closed.GetLocation();
	const FVector MidSwingArm = FQuat(Axis, -PI / 4.).RotateVector(Arm);
	const FVector OpeningTorqueDirection = FVector::CrossProduct(MidSwingArm, Axis).GetSafeNormal();
	const FQuat Tilt = FQuat::FindBetweenNormals(OpeningTorqueDirection, FVector::DownVector);
	const FTransform TiltedFrame(Tilt * Frame.GetRotation(), Frame.GetLocation());
	for (FBodyInstance* Body : {Mesh.GetBodyInstance(TEXT("Frame1")), Mesh.GetBodyInstance(TEXT("Recoil")),
		Mesh.GetBodyInstance(TEXT("Crane")), Mesh.GetBodyInstance(TEXT("Ejector")), Hand->GetBodyInstance()})
	{
		Body->SetBodyTransform(Body->GetUnrealWorldTransform().GetRelativeTransform(Frame) * TiltedFrame, ETeleportType::TeleportPhysics);
		Body->SetLinearVelocity(FVector::ZeroVector, false);
		Body->SetAngularVelocityInRadians(FVector::ZeroVector, false);
	}
}

void SetEjectorTravel(USkeletalMeshComponent& Mesh, double WorldTravel)
{
	FTransform Pose = SliderHomeWorld(Mesh, TEXT("EjectorHome"));
	Pose.AddToTranslation(Pose.GetUnitAxis(EAxis::X) * WorldTravel);
	Mesh.GetBodyInstance(TEXT("Ejector"))->SetBodyTransform(Pose, ETeleportType::TeleportPhysics);
}

void SetColtTilt(ABasicRevolver& Colt, double Degrees)
{
	const auto* Slot = FindObjectFast<UColtChamber>(&Colt, TEXT("Chamber02"));
	const FQuat Rotation = FRotator(Degrees, 32., 75.).Quaternion() * Slot->GetComponentQuat().Inverse();
	Colt.SetActorRotation(Rotation * Colt.GetActorQuat(), ETeleportType::TeleportPhysics);
}

double SlideDistance(const UColtChamber& Slot, const AColtCartridge& Item)
{
	const auto* Mesh = Item.FindComponentByClass<UStaticMeshComponent>();
	return -Slot.GetComponentTransform().InverseTransformPosition(Mesh->GetComponentLocation()).X;
}

struct FRechargeWorld
{
	UWorld* World;
	ARechargeTestPawn* Player;

	FRechargeWorld()
	{
		const FName Name = MakeUniqueObjectName(GetTransientPackage(), UWorld::StaticClass());
		const auto Settings = UWorld::InitializationValues().CreatePhysicsScene(true).ShouldSimulatePhysics(true)
			.EnableTraceCollision(true).CreateNavigation(false).CreateAISystem(false);
		World = UWorld::CreateWorld(EWorldType::Game, false, Name, nullptr, true, ERHIFeatureLevel::Num, &Settings);
		GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
		World->InitializeActorsForPlay(FURL());
		Player = World->SpawnActor<ARechargeTestPawn>();
		auto* Controller = World->SpawnActor<APlayerController>();
		Controller->SetAsLocalPlayerController();
		Controller->Possess(Player);
		World->GetWorldSettings()->NotifyBeginPlay();
	}

	~FRechargeWorld()
	{
		World->EndPlay(EEndPlayReason::Quit);
		World->DestroyWorld(false);
		GEngine->DestroyWorldContext(World);
	}

	template <typename T>
	T* Spawn(UClass* Class)
	{
		FActorSpawnParameters Spawn;
		Spawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		return World->SpawnActor<T>(Class, FVector(450., 0., 100.), FRotator::ZeroRotator, Spawn);
	}
};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FColtTiltReleaseTest, "VRShooter.Interaction.Firearm.ColtTiltReleaseLocal",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FColtTiltReleaseTest::RunTest(const FString& Parameters)
{
	UClass* Class = ColtLoadingClass();
	if (!TestNotNull(TEXT("Saved Colt Blueprint"), Class))
		return false;
	for (const float Scale : {1.f, 1.5f})
	{
		FRechargeWorld Scene;
		auto& Player = *Scene.Player;
		FindFProperty<FFloatProperty>(ABasicPlayer::StaticClass(), TEXT("PlayerScaleRatio"))->SetPropertyValue_InContainer(&Player, Scale);
		auto* Colt = Scene.Spawn<ABasicRevolver>(Class);
		if (!TestNotNull(TEXT("Colt spawned"), Colt))
			return false;
		auto* Start = FindFProperty<FFloatProperty>(Class, TEXT("SlideStartAngle"));
		auto* Slow = FindFProperty<FFloatProperty>(Class, TEXT("SlideTimeAtThreshold"));
		auto* Fast = FindFProperty<FFloatProperty>(Class, TEXT("SlideTimeAtVertical"));
		if (!TestTrue(TEXT("Saved slide defaults"), Start
			&& Slow
			&& Fast
			&& Start->GetPropertyValue_InContainer(Colt) == 60.f
			&& Slow->GetPropertyValue_InContainer(Colt) == .35f
			&& Fast->GetPropertyValue_InContainer(Colt) == .15f))
			return false;
		auto* Mesh = CastChecked<USkeletalMeshComponent>(Colt->GetRootComponent());
		auto* LiveSlot = FindObjectFast<UColtChamber>(Colt, TEXT("Chamber02"));
		auto* SpentSlot = FindObjectFast<UColtChamber>(Colt, TEXT("Chamber04"));
		auto* Live = LoadTestChamber(*Colt, TEXT("Chamber02"));
		auto* Spent = LoadTestChamber(*Colt, TEXT("Chamber04"));
		if (!TestTrue(TEXT("Mixed load ready"), Live && Spent && Colt->GetSpentCasingMesh()))
			return false;
		Spent->MarkSpent();
		GripInstant(*Player.RightHand, *Colt);
		auto* Crane = Mesh->GetBodyInstance(TEXT("Crane"));
		auto Pose = [&](double Tilt, double Opening, float Seconds)
		{
			SetColtTilt(*Colt, Tilt);
			FTransform Swing = SliderHomeWorld(*Mesh, TEXT("CraneClosed"));
			Swing.ConcatenateRotation(FQuat(Swing.GetUnitAxis(EAxis::X), -FMath::DegreesToRadians(Opening)));
			Crane->SetBodyTransform(Swing, ETeleportType::TeleportPhysics);
			Colt->Tick(Seconds);
		};
		auto Seated = [&]()
		{
			return LiveSlot->GetSeatedCartridge() == Live && SpentSlot->GetSeatedCartridge() == Spent
				&& FMath::IsNearlyZero(SlideDistance(*LiveSlot, *Live), .001)
				&& FMath::IsNearlyZero(SlideDistance(*SpentSlot, *Spent), .001)
				&& !CountCasings(*Scene.World);
		};
		Pose(90., 0., .4f);
		TestTrue(TEXT("No release when latched"), Seated());
		Player.RightHand->ReloadAction();
		Colt->Tick(.2f);
		Pose(90., 30., .4f);
		TestTrue(TEXT("Unlock alone is insufficient"), Colt->IsCylinderOpen() && !Colt->AreChambersExposed() && Seated());
		for (double Tilt : {-90., 0., 59.99, 60.})
		{
			Pose(Tilt, 90., .4f);
			if (!TestTrue(FString::Printf(TEXT("Exposed and retained at %.2f"), Tilt), Colt->AreChambersExposed() && Seated()))
				return false;
		}
		Pose(60.01, 90., .02f);
		TestTrue(TEXT("Just above the threshold starts a slide"), SlideDistance(*LiveSlot, *Live) > 0.);
		Pose(60.01, 30., .4f);
		TestTrue(TEXT("Losing access cancels before the latch closes"), Colt->IsCylinderOpen() && Seated());
		Start->SetPropertyValue_InContainer(Colt, 90.f);
		Pose(90., 90., .4f);
		TestTrue(TEXT("A vertical threshold disables automatic release"), Seated());
		Start->SetPropertyValue_InContainer(Colt, 80.f);
		Pose(75., 90., .4f);
		TestTrue(TEXT("Custom threshold applies"), Seated());
		Start->SetPropertyValue_InContainer(Colt, 60.f);
		Fast->SetPropertyValue_InContainer(Colt, .5f);
		Pose(90., 90., .6f);
		TestTrue(TEXT("Inverted timing disables automatic release"), Seated());
		Fast->SetPropertyValue_InContainer(Colt, .15f);
		const auto* CasingClass = FindFProperty<FClassProperty>(Class, TEXT("SpentCasingClass"));
		auto* SavedClass = CasingClass->GetObjectPropertyValue_InContainer(Colt);
		CasingClass->SetObjectPropertyValue_InContainer(Colt, nullptr);
		Pose(90., 90., .2f);
		TestTrue(TEXT("Missing casing preserves the entire load"), Seated());
		CasingClass->SetObjectPropertyValue_InContainer(Colt, SavedClass);
		auto* LiveVisual = Live->FindComponentByClass<UStaticMeshComponent>();
		auto* SpentVisual = Spent->FindComponentByClass<UStaticMeshComponent>();
		const double Length = LiveVisual->GetStaticMesh()->GetBoundingBox().Max.X;
		const double CasingLength = Colt->GetSpentCasingMesh()->GetBoundingBox().Max.X;
		Pose(90., 90., .075f);
		TestTrue(TEXT("Different visuals advance halfway at vertical while still reserved"),
			SpentVisual->GetStaticMesh() == Colt->GetSpentCasingMesh()
			&& FMath::IsNearlyEqual(SlideDistance(*LiveSlot, *Live), Length * .5, .001)
			&& FMath::IsNearlyEqual(SlideDistance(*SpentSlot, *Spent), CasingLength * .5, .001)
			&& !Live->FindComponentByClass<UColtCartridgeGrip>()->IsInteractionEnabled()
			&& LiveSlot->GetSeatedCartridge() == Live && SpentSlot->GetSeatedCartridge() == Spent);
		Pose(90., 0., .2f);
		if (!TestTrue(TEXT("Closing restores both original seats"), !Colt->IsCylinderOpen() && Seated()
			&& SpentVisual->GetStaticMesh() == LiveVisual->GetStaticMesh()))
			return false;
		Player.RightHand->ReloadAction();
		Colt->Tick(.2f);
		Pose(75., 90., .0525f);
		TestTrue(TEXT("Mid-angle interpolates speed"), FMath::IsNearlyEqual(SlideDistance(*LiveSlot, *Live), Length * .25, .001));
		Pose(90., 90., .0375f);
		TestTrue(TEXT("Steeper tilt accelerates an active slide"), FMath::IsNearlyEqual(SlideDistance(*LiveSlot, *Live), Length * .5, .001));
		Pose(0., 90., .17f);
		if (!TestTrue(TEXT("Below threshold travel continues at the slow rate"), LiveSlot->GetSeatedCartridge() == Live
			&& FMath::IsNearlyEqual(SlideDistance(*LiveSlot, *Live), Length * (.5 + .17 / .35), .001)))
			return false;
		const FVector Exit = LiveSlot->GetComponentTransform().TransformPosition(FVector(-Length, 0., 0.));
		const FVector SpentExit = SpentSlot->GetComponentTransform().TransformPosition(FVector(-CasingLength, 0., 0.));
		Colt->Tick(.006f);
		if (!TestTrue(TEXT("Live cartridge detaches exactly at the exit"), Live->IsFreeForInteraction()
			&& Live->IsLive()
			&& LiveVisual->GetComponentLocation().Equals(Exit, .001)
			&& !LiveSlot->GetSeatedCartridge()
			&& !SpentSlot->GetSeatedCartridge()))
			return false;
		auto CheckSpeed = [&](AActor& Item, double Travel)
		{
			auto* Body = CastChecked<UPrimitiveComponent>(Item.GetRootComponent());
			const FVector Relative = Body->GetPhysicsLinearVelocity() - Crane->GetUnrealWorldVelocityAtPoint(Item.GetActorLocation());
			TestTrue(TEXT("Release carries the scaled slide velocity"), Relative.Equals(-LiveSlot->GetForwardVector() * (Travel * Scale / .35), .01));
		};
		CheckSpeed(*Live, Length);
		for (auto* Casing : TActorRange<AColtSpentCasing>(Scene.World))
		{
			TestTrue(TEXT("Casing starts at its visible exit"), Casing->GetActorLocation().Equals(SpentExit, .001));
			CheckSpeed(*Casing, CasingLength);
		}
		GripInstant(*Player.LeftHand, *Live);
		AimCartridge(*Live, *LiveSlot);
		Live->Tick(0.f);
		Pose(61., 90., .05f);
		if (!TestTrue(TEXT("Reseated cartridge starts a fresh slide"), LiveSlot->GetSeatedCartridge() == Live
			&& FMath::IsNearlyEqual(LiveSlot->GetSlideProgress(), .05f * (29.f / .35f + 1.f / .15f) / 30.f, .001f)))
			return false;
		auto* Later = LoadTestChamber(*Colt, TEXT("Chamber05"));
		Colt->Tick(.02f);
		TestTrue(TEXT("Later arrival starts from its own seat"), Later && SlideDistance(*LiveSlot, *Live)
			> SlideDistance(*FindObjectFast<UColtChamber>(Colt, TEXT("Chamber05")), *Later));
		auto* Point = Colt->FindComponentByClass<URevolverEjectorPoint>();
		Player.LeftHand->SetRequestedInteractionPoint(TScriptInterface<IInteractableSlavePoint>(Point), true);
		SetEjectorTravel(*Mesh, 0.);
		Colt->Tick(0.f);
		const FVector BeforeStroke = LiveVisual->GetComponentLocation();
		const auto* Slider = FindFProperty<FStructProperty>(Class, TEXT("EjectorSlider"));
		SetEjectorTravel(*Mesh, Slider->ContainerPtrToValuePtr<FRevolverSliderSettings>(Colt)->Travel * Scale);
		Colt->Tick(.4f);
		TestTrue(TEXT("Manual completion wins at current pose"), Live->IsFreeForInteraction()
			&& Later
			&& Later->IsFreeForInteraction()
			&& LiveVisual->GetComponentLocation().Equals(BeforeStroke, .001));
		const double Speed = FindFProperty<FFloatProperty>(Class, TEXT("EjectionSpeed"))->GetPropertyValue_InContainer(Colt);
		const FVector Velocity = CastChecked<UPrimitiveComponent>(Live->GetRootComponent())->GetPhysicsLinearVelocity();
		TestTrue(TEXT("Manual stroke retains its impulse"), (Velocity - Crane->GetUnrealWorldVelocityAtPoint(Live->GetActorLocation()))
			.Equals(-LiveSlot->GetForwardVector() * Speed * Scale, .01));
		Colt->Tick(.4f);
		TestEqual(TEXT("Exactly one loose casing survives"), CountCasings(*Scene.World), 1);
		Player.LeftHand->ForceRelease();
		Player.RightHand->ForceRelease();
		auto* FreeLoad = LoadTestChamber(*Colt, TEXT("Chamber02"));
		if (!TestNotNull(TEXT("Free Colt accepts another round"), FreeLoad))
			return false;
		Pose(90., 90., .149f);
		TestTrue(TEXT("Vertical slide remains mounted before 0.15 s"), LiveSlot->GetSeatedCartridge() == FreeLoad);
		Colt->Tick(.002f);
		TestTrue(TEXT("Vertical slide finishes at 0.15 s without a grip"), FreeLoad->IsFreeForInteraction());
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FColtEjectionTest, "VRShooter.Interaction.Firearm.ColtEjectionLocal",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FColtEjectionTest::RunTest(const FString& Parameters)
{
	UClass* Class = ColtLoadingClass();
	if (!TestNotNull(TEXT("Saved Colt Blueprint"), Class))
		return false;
	const auto* TravelProperty = FindFProperty<FStructProperty>(ABasicRevolver::StaticClass(), TEXT("EjectorSlider"));
	for (const float Scale : {1.f, 1.5f})
	{
		FRechargeWorld Scene;
		auto& Player = *Scene.Player;
		FindFProperty<FFloatProperty>(ABasicPlayer::StaticClass(), TEXT("PlayerScaleRatio"))->SetPropertyValue_InContainer(&Player, Scale);
		ArmRevolverReserve(Player, 0);
		auto* Colt = Scene.Spawn<ABasicRevolver>(Class);
		if (!TestNotNull(TEXT("Colt spawned"), Colt))
			return false;
		auto* LiveChamber = FindObjectFast<UColtChamber>(Colt, TEXT("Chamber02"));
		auto* SpentChamber = FindObjectFast<UColtChamber>(Colt, TEXT("Chamber04"));
		auto* Live = LoadTestChamber(*Colt, TEXT("Chamber02"));
		auto* Spent = LoadTestChamber(*Colt, TEXT("Chamber04"));
		auto* Point = Colt->FindComponentByClass<URevolverEjectorPoint>();
		auto* Mesh = CastChecked<USkeletalMeshComponent>(Colt->GetRootComponent());
		auto* Joint = Mesh->FindConstraintInstance(TEXT("EjectorConstraint"));
		if (!TestTrue(TEXT("Saved chambers, ejector body, joint and grip exist"), Live && Spent && Point && Joint
			&& Mesh->GetBodyInstance(TEXT("Ejector")) && Mesh->GetSocketByName(TEXT("EjectorHome"))))
			return false;
		Spent->MarkSpent();
		TestFalse(TEXT("A latched cylinder disables the ejector grip"), Point->IsInteractionEnabled());
		TestEqual(TEXT("Ejector grip uses the authored socket"), Point->GetAttachSocketName(), FName(TEXT("EjectorSocket")));
		TestEqual(TEXT("Ejector has previews for both hands"), Point->GetSockets().Num(), 2);
		TestEqual(TEXT("Ejector starts physically locked"), Joint->GetLinearXMotion(), LCM_Locked);
		GripInstant(*Player.RightHand, *Colt);
		TiltColtForLoading(*Colt, *Player.RightHand);
		UHandSlot& Pull = *Player.LeftHand;
		Pull.GetPhysicalHand()->SetCollisionResponseToAllChannels(ECR_Ignore);
		const double Travel = TravelProperty->ContainerPtrToValuePtr<FRevolverSliderSettings>(Colt)->Travel * Scale;
		TGuardValue<uint64> FrameCounterGuard(GFrameCounter, GFrameCounter);
		auto Step = [&]() { ++GFrameCounter; Scene.World->Tick(LEVELTICK_All, 1.f / 90.f); };
		auto Open = [&]()
		{
			Player.RightHand->ReloadAction();
			for (int32 Index = 0; Index < 120 && !Point->IsInteractionEnabled(); ++Index)
				Step();
			return Point->IsInteractionEnabled();
		};
		auto GripEjector = [&]()
		{
			Pull.SetRequestedInteractionPoint(TScriptInterface<IInteractableSlavePoint>(Point), true);
			Colt->Tick(0.f);
			return Point->GetAttachmentState().IsWeld && Joint->GetLinearXMotion() == LCM_Limited;
		};
		auto SpringHome = [&]()
		{
			for (int32 Index = 0; Index < 90 && Joint->GetLinearXMotion() != LCM_Locked; ++Index)
				Step();
			return Joint->GetLinearXMotion() == LCM_Locked
				&& Mesh->GetBodyInstance(TEXT("Ejector"))->GetUnrealWorldTransform().Equals(SliderHomeWorld(*Mesh, TEXT("EjectorHome")), .05);
		};
		if (!TestTrue(TEXT("Opening exposes the physical ejector"), Open()) || !TestTrue(TEXT("A confirmed hand unlocks the ejector"), GripEjector()))
			return false;
		TestTrue(TEXT("Configured ejector limit scales with the revolver"), FMath::IsNearlyEqual(Joint->GetLinearLimit() *
			(Joint->bScaleLinearLimits ? Joint->GetLastKnownScale() : 1.f) * 2., Travel, .002));
		TestTrue(TEXT("The spring stays active under the confirmed grip"), Joint->ProfileInstance.LinearDrive.XDrive.bEnablePositionDrive);
		SetEjectorTravel(*Mesh, Travel * 0.5);
		Colt->Tick(0.f);
		Pull.ForceRelease();
		TestTrue(TEXT("Releasing a partial stroke returns the ejector home under its spring"), SpringHome());
		TestTrue(TEXT("A partial stroke keeps both types of rounds seated"), LiveChamber->GetSeatedCartridge() == Live
			&& SpentChamber->GetSeatedCartridge() == Spent && CountCasings(*Scene.World) == 0);
		if (Scale == 1.f)
		{
			if (!TestTrue(TEXT("Ejector can be held for an invalid-configuration check"), GripEjector()))
				return false;
			const auto* ClassProperty = FindFProperty<FClassProperty>(ABasicRevolver::StaticClass(), TEXT("SpentCasingClass"));
			UObject* SavedClass = ClassProperty->GetObjectPropertyValue_InContainer(Colt);
			ClassProperty->SetObjectPropertyValue_InContainer(Colt, nullptr);
			SetEjectorTravel(*Mesh, Travel);
			Colt->Tick(0.f);
			TestTrue(TEXT("A missing casing asset preserves the entire mixed load"), LiveChamber->GetSeatedCartridge() == Live
				&& SpentChamber->GetSeatedCartridge() == Spent && CountCasings(*Scene.World) == 0);
			ClassProperty->SetObjectPropertyValue_InContainer(Colt, SavedClass);
			Pull.ForceRelease();
			if (!TestTrue(TEXT("A failed stroke can be retried after return"), SpringHome()))
				return false;
		}
		if (!TestTrue(TEXT("Ejector can be held again after returning home"), GripEjector()))
			return false;
		SetEjectorTravel(*Mesh, Travel * 0.5);
		Mesh->GetBodyInstance(TEXT("Crane"))->SetBodyTransform(SliderHomeWorld(*Mesh, TEXT("CraneClosed")), ETeleportType::TeleportPhysics);
		Colt->Tick(0.f);
		TestTrue(TEXT("Closing during a partial stroke forces release and preserves rounds"), !Colt->IsCylinderOpen()
			&& !Pull.GetRequestedInteractionPoint() && !Point->IsInteractionEnabled() && SpentChamber->GetSeatedCartridge() == Spent);
		TestTrue(TEXT("Forced release also returns the ejector home"), SpringHome());
		if (!TestTrue(TEXT("Ejector is usable after closing and reopening"), Open() && GripEjector()))
			return false;
		for (int32 Index = 0; Index < 30 && Live->GetMountParent(); ++Index)
		{
			Pull.GetPhysicalHand()->AddForce(SliderHomeWorld(*Mesh, TEXT("EjectorHome")).GetUnitAxis(EAxis::X) * 1200.);
			Step();
		}
		TestTrue(TEXT("Moving the physical hand through the full stroke empties both chambers"), !LiveChamber->GetSeatedCartridge()
			&& !SpentChamber->GetSeatedCartridge() && IsValid(Live) && Live->IsLive() && !Live->GetMountParent());
		TestEqual(TEXT("Exactly one spent casing replaces the mounted empty round"), CountCasings(*Scene.World), 1);
		auto MovesOutward = [Mesh](const AActor& Item, const UColtChamber& Chamber)
		{
			auto* Body = CastChecked<UPrimitiveComponent>(Item.GetRootComponent());
			const FVector RelativeVelocity = Body->GetPhysicsLinearVelocity()
				- Mesh->GetBodyInstance(TEXT("Crane"))->GetUnrealWorldVelocityAtPoint(Item.GetActorLocation());
			return FVector::DotProduct(RelativeVelocity, -Chamber.GetForwardVector()) > 0.;
		};
		TestTrue(TEXT("Live round leaves through the back of its chamber"), MovesOutward(*Live, *LiveChamber));
		for (AColtSpentCasing* Casing : TActorRange<AColtSpentCasing>(Scene.World))
		{
			const auto* Visual = CastChecked<UStaticMeshComponent>(Casing->GetRootComponent());
			TestTrue(TEXT("Casing has a separate physical mesh and no grip or ammo interface"), Casing->HasCasingMesh()
				&& Visual->IsSimulatingPhysics() && !Casing->FindComponentByClass<UInteractionPoint>() && !Cast<IRecharger>(Casing));
			TestTrue(TEXT("Casing leaves through the back of its chamber"), MovesOutward(*Casing, *SpentChamber));
		}
		SetEjectorTravel(*Mesh, Travel);
		Colt->Tick(0.f);
		TestEqual(TEXT("Holding at the endpoint produces no extra casing"), CountCasings(*Scene.World), 1);
		Pull.ForceRelease();
		if (!TestTrue(TEXT("Mixed stroke rearms after the spring returns home"), SpringHome()) || !IsValid(Live) || Live->GetMountParent())
			return false;
		GripInstant(Pull, *Live);
		TestTrue(TEXT("The ejected live cartridge can be held again"), HeldCartridge(Pull) == Live);
		AimCartridge(*Live, *LiveChamber);
		Live->Tick(0.f);
		if (!TestTrue(TEXT("The same cartridge can be reseated"), LiveChamber->GetSeatedCartridge() == Live && GripEjector()))
			return false;
		SetEjectorTravel(*Mesh, Travel);
		Colt->Tick(0.f);
		TestTrue(TEXT("A new full stroke ejects the reseated item"), !Live->GetMountParent());
		Pull.ForceRelease();
		MoveItem(*Live, Player.GetLeftSlot()->GetPointLocation());
		Player.Tick(0.f);
		TestTrue(TEXT("Belt accepts the actual live round exactly once"), Live->IsActorBeingDestroyed()
			&& Player.GetCurrentAmmo(EAmmoType::Revolver) == 1 && CountCasings(*Scene.World) == 1);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FColtAnalogFiringTest, "VRShooter.Interaction.Firearm.ColtAnalogFiring",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FColtAnalogFiringTest::RunTest(const FString& Parameters)
{
	const auto* Mapping = LoadObject<UInputMappingContext>(nullptr, TEXT("/Game/Input/IMC_VR.IMC_VR"));
	if (!TestNotNull(TEXT("Saved VR input context"), Mapping))
		return false;
	int32 ThumbstickMappings = 0;
	int32 TriggerMappings = 0;
	for (const auto& Entry : Mapping->GetMappings())
		if (const auto* Action = Entry.Action.Get())
		{
			const bool bThumbstickY = Action->GetName().StartsWith(TEXT("IA_ThumbstickY"));
			if (bThumbstickY || Action->GetName().StartsWith(TEXT("IA_ThumbstickClick")))
			{
				++ThumbstickMappings;
				TestTrue(TEXT("Thumbstick input uses the correct key without consuming ordinary input"),
					!Action->bConsumeInput && Entry.Key.GetFName().ToString().EndsWith(bThumbstickY ? TEXT("_Y") : TEXT("_Click")));
				TestEqual(TEXT("Thumbstick bindings preserve their value types"), Action->ValueType,
					bThumbstickY ? EInputActionValueType::Axis1D : EInputActionValueType::Boolean);
			}
			else if (Action->GetName() == TEXT("IA_ActionLeft") || Action->GetName() == TEXT("IA_ActionRight"))
			{
				++TriggerMappings;
				TestEqual(TEXT("Existing trigger mappings deliver Axis1D"), Action->ValueType, EInputActionValueType::Axis1D);
				TestTrue(TEXT("Trigger has no action or mapping threshold before grip routing"), Action->Triggers.IsEmpty() && Entry.Triggers.IsEmpty());
			}
		}
	TestEqual(TEXT("Both hands have axis and click mappings for all supported layouts"), ThumbstickMappings, 12);
	TestTrue(TEXT("VR context preserves both Trigger bindings"), TriggerMappings >= 2);

	FRechargeWorld Scene;
	auto* Colt = Scene.Spawn<ABasicRevolver>(ColtLoadingClass());
	if (!TestNotNull(TEXT("Saved Colt Blueprint"), Colt) || !TestNotNull(TEXT("Initial chamber"), Colt->GetIndexedChamber()))
		return false;
	TestEqual(TEXT("Chamber aligned with the barrel at rest"), Colt->GetIndexedChamber()->GetFName(), FName(TEXT("Chamber01")));
	auto* First = LoadTestChamber(*Colt, TEXT("Chamber02"));
	auto* Second = LoadTestChamber(*Colt, TEXT("Chamber03"));
	if (!TestTrue(TEXT("Next two chamber mounts start with live test rounds"), First && First->IsLive() && Second && Second->IsLive()))
		return false;
	auto* Mesh = CastChecked<USkeletalMeshComponent>(Colt->GetRootComponent());
	TestNotNull(TEXT("Saved Colt uses the mechanism animation instance"), Cast<URevolverMechanismAnimInstance>(Mesh->GetAnimInstance()));
	UHandSlot& Hand = *Scene.Player->RightHand;
	GripInstant(Hand, *Colt);
	Mesh->SetEnableGravity(false);
	TGuardValue<uint64> FrameCounterGuard(GFrameCounter, GFrameCounter);
	auto Step = [&]() { ++GFrameCounter; Scene.World->Tick(LEVELTICK_All, 1.f / 90.f); };
	auto Input = [&Hand](float Trigger, float Hammer = 0.f) { Hand.AnalogActionInput(Trigger, Hammer, Hammer > 0.f); };
	Input(0.f);
	Step();
	const FQuat TriggerRest = Mesh->GetSocketTransform(TEXT("Trigger"), RTS_ParentBoneSpace).GetRotation();
	const FQuat HammerRest = Mesh->GetSocketTransform(TEXT("Hammer"), RTS_ParentBoneSpace).GetRotation();
	const FVector ChamberAtRest = First->GetActorLocation();
	Input(0.275f);
	TestTrue(TEXT("Threshold 10 maps 27.5 percent raw to 25 percent"), FMath::IsNearlyEqual(Colt->GetMechanismPose().Trigger, 0.25f, .0001f));
	TestTrue(TEXT("All three axes advance together"), FMath::IsNearlyEqual(Colt->GetMechanismPose().CylinderDegrees, 30.f, 0.02f)
		&& FMath::IsNearlyEqual(Colt->GetMechanismPose().Hammer, 1.f / 3.f, .0001f));
	Step();
	Step();
	TestFalse(TEXT("Trigger bone actually rotates"), TriggerRest.Equals(Mesh->GetSocketTransform(TEXT("Trigger"), RTS_ParentBoneSpace).GetRotation()));
	TestFalse(TEXT("Hammer bone actually rotates"), HammerRest.Equals(Mesh->GetSocketTransform(TEXT("Hammer"), RTS_ParentBoneSpace).GetRotation()));
	TestFalse(TEXT("Seated cartridge follows the rotating cylinder"), First->GetActorLocation().Equals(ChamberAtRest, 0.25));
	Input(0.f);
	Input(0.15f);
	TestTrue(TEXT("Partial release retains the cylinder peak"), FMath::IsNearlyEqual(Colt->GetMechanismPose().CylinderDegrees, 30.f, 0.02f));
	Input(0.5f, 0.60f);
	TestTrue(TEXT("Cylinder locks on 0.5 and the stronger manual input wins the hammer pose"), Colt->GetMechanismState().bIndexed
		&& FMath::IsNearlyEqual(Colt->GetMechanismPose().Hammer, 0.8f));
	TestEqual(TEXT("One indexed step selects the next chamber"), Colt->GetIndexedChamber()->GetFName(), FName(TEXT("Chamber02")));
	Step();
	Step();
	const FTransform Muzzle = Mesh->GetSocketTransform(TEXT("Muzzle"));
	const FVector ChamberOffset = Colt->GetIndexedChamber()->GetComponentLocation() - Muzzle.GetLocation();
	TestTrue(TEXT("Selected chamber physically aligns with the bore"), FVector::CrossProduct(ChamberOffset, Muzzle.GetUnitAxis(EAxis::X)).Length() < .12);
	Input(0.725f);
	TestTrue(TEXT("Hammer cocks at 0.75"), Colt->GetMechanismState().bHammerLatched);
	Input(0.f);
	TestTrue(TEXT("A cocked hammer and indexed cylinder survive a partial release"), Colt->GetMechanismState().bHammerLatched
		&& Colt->GetMechanismState().IndexedSteps == 1);
	Input(0.95f);
	TestEqual(TEXT("The end of the live stroke fires without a timer"), Colt->GetVirtualShots(), 1);
	TestTrue(TEXT("Only the indexed cartridge is spent and remains in the chamber"), !First->IsLive() && First->GetMountParent() == Colt && Second->IsLive());
	Input(1.f);
	TestEqual(TEXT("Holding Trigger produces no automatic repeat"), Colt->GetVirtualShots(), 1);

	Input(0.f);
	FindFProperty<FBoolProperty>(ABasicRevolver::StaticClass(), TEXT("bTriggerCocksHammer"))->SetPropertyValue_InContainer(Colt, false);
	FindFProperty<FFloatProperty>(ABasicRevolver::StaticClass(), TEXT("Threshold"))->SetPropertyValue_InContainer(Colt, 20.f);
	Input(0.1f);
	TestEqual(TEXT("Threshold 20 trims the bottom 10 percent"), Colt->GetMechanismPose().Trigger, 0.f);
	Input(0.9f);
	TestEqual(TEXT("Threshold 20 trims the top 10 percent"), Colt->GetMechanismPose().Trigger, 1.f);
	TestEqual(TEXT("Manual-only Hammer remains forward with Trigger at 1"), Colt->GetMechanismPose().Hammer, 0.f);
	TestEqual(TEXT("Full trigger without cocked hammer does not fire"), Colt->GetVirtualShots(), 1);
	Input(0.9f, 0.6f);
	Input(0.9f);
	TestEqual(TEXT("A partial manual release does not fire"), Colt->GetVirtualShots(), 1);
	Input(0.9f, 1.f);
	TestEqual(TEXT("Clicked pull moves the hammer without firing yet"), Colt->GetMechanismPose().Hammer, 1.f);
	Input(0.9f);
	TestEqual(TEXT("Manual release on held Trigger fires the second round"), Colt->GetVirtualShots(), 2);
	Input(0.9f, 1.f);
	Input(0.9f);
	TestEqual(TEXT("Repeating manual release on the same spent round gives one click"), Colt->GetDryFireCount(), 1);
	TestTrue(TEXT("Manual repetition keeps the same index and both spent rounds mounted"), Colt->GetMechanismState().IndexedSteps == 2
		&& !Second->IsLive() && Second->GetMountParent() == Colt);
	Input(0.f, 1.f);
	Input(0.f);
	TestTrue(TEXT("A manual pull at rest latches the hammer"), Colt->GetMechanismState().bHammerLatched);
	Input(0.30f);
	Hand.ReloadAction();
	Colt->Tick(1.f);
	Input(1.f);
	TestTrue(TEXT("Opening cancels incomplete cylinder travel and the cocked Hammer"), Colt->IsCylinderOpen()
		&& Colt->GetMechanismState().IndexedSteps == 2 && !Colt->GetMechanismState().bHammerLatched);
	TestEqual(TEXT("Opening prevents firing"), Colt->GetVirtualShots(), 2);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVRStickInputRoutingTest, "VRShooter.Input.VRStickRouting",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FVRStickInputRoutingTest::RunTest(const FString& Parameters)
{
	struct FGestureEvent
	{
		InteractablePointHand Hand;
		float Value;
		ETriggerEvent Phase;
	};
	TArray<FGestureEvent> Gestures;
	FVector2D LeftStick = FVector2D::ZeroVector;
	FVector2D RightStick = FVector2D::ZeroVector;
	FRechargeWorld Scene;
	auto* Player = Scene.Spawn<AVRPlayer>(LoadClass<AVRPlayer>(nullptr, TEXT("/Game/Player/BP_VRPlayer.BP_VRPlayer_C")));
	auto* Controller = Scene.World->SpawnActor<AVRController>();
	const auto* Mapping = LoadObject<UInputMappingContext>(nullptr, TEXT("/Game/Input/IMC_VR.IMC_VR"));
	if (!TestTrue(TEXT("VR pawn, player controller and mapping context loaded"), Player && Controller && Mapping))
		return false;

	Controller->SetAsLocalPlayerController();
	Controller->Possess(Player);
	auto* Input = NewObject<UEnhancedInputComponent>(Player);
	auto* PlayerInput = NewObject<UEnhancedPlayerInput>(Controller);
	Controller->PlayerInput = PlayerInput;
	Player->SetupPlayerInputComponent(Input);
	auto* StickInput = Player->GetVRControllerComponent();
	StickInput->OnLeftStickInput.AddLambda([&LeftStick](const FVector2D& Value) { LeftStick = Value; });
	StickInput->OnRightStickInput.AddLambda([&RightStick](const FVector2D& Value) { RightStick = Value; });
	StickInput->OnClickedDownInput.AddLambda([&Gestures](InteractablePointHand Hand, float Value, ETriggerEvent Phase)
	{
		Gestures.Add({Hand, Value, Phase});
	});

	const auto FindAction = [Mapping](const TCHAR* Name) -> const UInputAction*
	{
		const auto* Entry = Mapping->GetMappings().FindByPredicate([Name](const FEnhancedActionKeyMapping& Candidate)
		{
			return Candidate.Action && Candidate.Action->GetFName() == FName(Name);
		});
		return Entry ? Entry->Action.Get() : nullptr;
	};
	const auto* Walk = FindAction(TEXT("IA_Walk"));
	const auto* Turn = FindAction(TEXT("IA_Turn"));
	const auto* Jump = FindAction(TEXT("IA_Jump"));
	const auto* LeftAxis = FindAction(TEXT("IA_ThumbstickYLeft"));
	const auto* RightAxis = FindAction(TEXT("IA_ThumbstickYRight"));
	const auto* LeftClick = FindAction(TEXT("IA_ThumbstickClickLeft"));
	const auto* RightClick = FindAction(TEXT("IA_ThumbstickClickRight"));
	const auto* RightTrigger = FindAction(TEXT("IA_ActionRight"));
	if (!TestTrue(TEXT("All tested actions exist in the saved mapping context"),
		Walk && Turn && Jump && LeftAxis && RightAxis && LeftClick && RightClick && RightTrigger))
		return false;

	const auto CountBindings = [](const UEnhancedInputComponent& Component, const UInputAction* Action, ETriggerEvent Phase)
	{
		int32 Count = 0;
		for (const auto& Binding : Component.GetActionEventBindings())
			if (Binding->GetAction() == Action && Binding->GetTriggerEvent() == Phase)
				++Count;
		return Count;
	};
	TestEqual(TEXT("VR has one walk binding"), CountBindings(*Input, Walk, ETriggerEvent::Triggered), 1);
	TestEqual(TEXT("VR keeps its jump binding"), CountBindings(*Input, Jump, ETriggerEvent::Started), 1);

	constexpr float Step = 1.f / 90.f;
	const auto Process = [&]()
	{
		Player->ConsumeMovementInputVector();
		PlayerInput->ProcessInputStack({Input}, Step, false);
		StickInput->SecondaryTick(Step);
		return Player->ConsumeMovementInputVector();
	};
	const auto PushLeft = [&](const FVector2D& Vector, float Down)
	{
		PlayerInput->InjectInputForAction(Walk, Vector);
		PlayerInput->InjectInputForAction(LeftAxis, -Down);
	};
	const auto PushRight = [&](const FVector2D& Vector, float Down)
	{
		PlayerInput->InjectInputForAction(Turn, Vector);
		PlayerInput->InjectInputForAction(RightAxis, -Down);
	};
	const auto ExpectGesture = [&](const TCHAR* What, InteractablePointHand Hand, ETriggerEvent Phase, float Value)
	{
		TestTrue(What, !Gestures.IsEmpty() && Gestures.Last().Hand == Hand && Gestures.Last().Phase == Phase
			&& FMath::IsNearlyEqual(Gestures.Last().Value, Value));
	};

	const FVector2D Down(0., -0.75);
	const FVector2D DiagonalDown(0.25, -0.75);
	PushLeft(Down, 0.75f);
	TestFalse(TEXT("Unclicked down reaches locomotion"), Process().IsZero());
	TestEqual(TEXT("Unclicked axis retains ordinary negative Y"), LeftStick, Down);
	TestTrue(TEXT("Unclicked down emits no combination"), Gestures.IsEmpty());

	PushLeft(DiagonalDown, 0.75f);
	PlayerInput->InjectInputForAction(LeftClick, true);
	PlayerInput->InjectInputForAction(Turn, Down);
	PlayerInput->InjectInputForAction(RightAxis, -0.75f);
	Process();
	TestEqual(TEXT("Axis and click in the same update preserve X and consume Y"), LeftStick, FVector2D(0.25, 0.));
	TestEqual(TEXT("Left click leaves right ordinary down intact"), RightStick, Down);
	ExpectGesture(TEXT("Combination begins with analog magnitude and empty hands"),
		InteractablePointHand::Left, ETriggerEvent::Started, 0.75f);

	PlayerInput->InjectInputForAction(LeftClick, true);
	PushLeft(Down, 0.5f);
	TestTrue(TEXT("The empty hand combination produces no backward locomotion"), Process().IsZero());
	ExpectGesture(TEXT("Held click updates analog magnitude"), InteractablePointHand::Left, ETriggerEvent::Triggered, 0.5f);

	PushLeft(Down, 0.75f);
	PlayerInput->InjectInputForAction(LeftClick, false);
	TestFalse(TEXT("Releasing click while down restores movement in the same update"), Process().IsZero());
	ExpectGesture(TEXT("Click release ends the combination"), InteractablePointHand::Left, ETriggerEvent::Completed, 0.f);
	const int32 GestureCount = Gestures.Num();
	const auto* CancelClick = Input->GetActionEventBindings().FindByPredicate([LeftClick](const auto& Binding)
	{
		return Binding->GetAction() == LeftClick && Binding->GetTriggerEvent() == ETriggerEvent::Canceled;
	});
	if (!TestNotNull(TEXT("Click cancellation binding"), CancelClick))
		return false;
	(*CancelClick)->Execute(FInputActionInstance(LeftClick));
	PushLeft(Down, 0.75f);
	Process();
	TestEqual(TEXT("A canceled inactive click preserves the ordinary down input"), LeftStick, Down);
	TestEqual(TEXT("Release is emitted once and inactive cancellation emits no gesture"), Gestures.Num(), GestureCount);

	PlayerInput->InjectInputForAction(RightClick, true);
	PushRight(DiagonalDown, 0.75f);
	Process();
	TestEqual(TEXT("Right click resolves negative Y while retaining yaw input"), RightStick, FVector2D(0.25, 0.));
	ExpectGesture(TEXT("Right combination starts with the click injected first"),
		InteractablePointHand::Right, ETriggerEvent::Started, 0.75f);

	PlayerInput->InjectInputForAction(RightClick, true);
	PlayerInput->InjectInputForAction(Turn, FVector2D(0.25, 0.5));
	PlayerInput->InjectInputForAction(RightAxis, 0.5f);
	Process();
	TestEqual(TEXT("Clicked positive Y preserves both ordinary axes"), RightStick, FVector2D(0.25, 0.5));
	ExpectGesture(TEXT("Returning through center with click held releases"), InteractablePointHand::Right, ETriggerEvent::Completed, 0.f);
	PlayerInput->InjectInputForAction(RightClick, true);
	PushRight(Down, 0.75f);
	Process();
	ExpectGesture(TEXT("Click stays active for a new downward stroke"), InteractablePointHand::Right, ETriggerEvent::Started, 0.75f);

	Input = NewObject<UEnhancedInputComponent>(Player);
	Player->SetupPlayerInputComponent(Input);
	ExpectGesture(TEXT("Rebinding cancels an active chord"), InteractablePointHand::Right, ETriggerEvent::Canceled, 0.f);
	Process();
	TestTrue(TEXT("Rebinding clears the old ordinary vectors"), LeftStick.IsZero() && RightStick.IsZero());

	auto* Hand = Player->GetGrabManager()->FindHandSlot(InteractablePointHand::Right);
	auto* Magazine = Scene.Spawn<ARifleMagazine>(MagazineClass());
	auto* Colt = Scene.Spawn<ABasicRevolver>(ColtLoadingClass());
	if (!TestTrue(TEXT("Grip and both test items are available"), Hand && Magazine && Colt))
		return false;

	// Give the simulated hand a deterministic collision body in the headset-free world.
	auto* HandBody = Cast<UStaticMeshComponent>(Hand->GetAttachParent());
	auto* Cube = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
	if (!TestTrue(TEXT("The test can configure the physical hand body"), HandBody && Cube))
		return false;
	HandBody->SetStaticMesh(Cube);
	HandBody->SetCollisionEnabled(ECollisionEnabled::PhysicsOnly);
	HandBody->SetSimulatePhysics(true);
	if (!TestTrue(TEXT("The hand has a live weld endpoint"), HandBody->IsSimulatingPhysics() && Hand->IsInteractionEnabled()))
		return false;

	GripInstant(*Hand, *Magazine);
	TestTrue(TEXT("Magazine has a confirmed grip without analog actions"), !Hand->IsHandFree() && !Hand->HasAnalogActionGrip());
	PlayerInput->InjectInputForAction(RightClick, true);
	PushRight(Down, 0.75f);
	Process();
	TestTrue(TEXT("A non-analog grip receives the same ordinary vector"), RightStick.IsZero());
	ExpectGesture(TEXT("A non-analog grip produces the same combination"),
		InteractablePointHand::Right, ETriggerEvent::Started, 0.75f);
	Process();
	Hand->ForceRelease();

	GripInstant(*Hand, *Colt);
	if (!TestTrue(TEXT("Colt has a confirmed analog grip"), Hand->HasAnalogActionGrip()))
		return false;
	FindFProperty<FBoolProperty>(ABasicRevolver::StaticClass(), TEXT("bTriggerCocksHammer"))->SetPropertyValue_InContainer(Colt, false);
	Process();
	PlayerInput->InjectInputForAction(RightTrigger, 1.f);
	Process();
	PlayerInput->InjectInputForAction(RightTrigger, 1.f);
	PlayerInput->InjectInputForAction(RightClick, true);
	PushRight(Down, 1.f);
	Process();
	TestTrue(TEXT("Closed Colt leaves ordinary downward input suppressed"), RightStick.IsZero());
	ExpectGesture(TEXT("Closed Colt receives the same combination"), InteractablePointHand::Right, ETriggerEvent::Started, 1.f);
	TestEqual(TEXT("Analog combination reaches the Colt"), Colt->GetMechanismPose().Hammer, 1.f);

	Controller->FlushPressedKeys();
	PlayerInput->InjectInputForAction(RightTrigger, 1.f);
	Process();
	ExpectGesture(TEXT("Flushing keys cancels the chord"), InteractablePointHand::Right, ETriggerEvent::Canceled, 0.f);
	TestEqual(TEXT("Cancellation with trigger held causes no hammer fall"), Colt->GetDryFireCount(), 0);

	Process();
	PlayerInput->InjectInputForAction(RightTrigger, 1.f);
	Process();
	PlayerInput->InjectInputForAction(RightTrigger, 1.f);
	PlayerInput->InjectInputForAction(RightClick, true);
	PushRight(Down, 1.f);
	Process();
	PlayerInput->InjectInputForAction(RightTrigger, 1.f);
	PushRight(Down, 1.f);
	Process();
	TestEqual(TEXT("Ordinary release still reaches the analog grip"), Colt->GetDryFireCount(), 1);

	Hand->ReloadAction();
	Colt->Tick(1.f);
	TestTrue(TEXT("Colt cylinder is open"), Colt->IsCylinderOpen());
	PlayerInput->InjectInputForAction(RightClick, true);
	PushRight(Down, 1.f);
	Process();
	TestTrue(TEXT("Open cylinder leaves the same ordinary output"), RightStick.IsZero());
	ExpectGesture(TEXT("Open cylinder leaves the same combination"), InteractablePointHand::Right, ETriggerEvent::Started, 1.f);
	Hand->ForceRelease();

	auto* Desktop = Scene.Spawn<ABasicPlayer>(LoadClass<ABasicPlayer>(nullptr, TEXT("/Game/Player/BP_FlatScreenPlayer.BP_FlatScreenPlayer_C")));
	if (!TestNotNull(TEXT("Desktop player Blueprint"), Desktop))
		return false;
	Controller->Possess(Desktop);
	auto* DesktopInput = NewObject<UEnhancedInputComponent>(Desktop);
	Desktop->SetupPlayerInputComponent(DesktopInput);
	TestEqual(TEXT("Desktop keeps one ordinary walk binding"), CountBindings(*DesktopInput, Walk, ETriggerEvent::Triggered), 1);
	TestEqual(TEXT("Desktop keeps its jump binding"), CountBindings(*DesktopInput, Jump, ETriggerEvent::Started), 1);
	Desktop->ConsumeMovementInputVector();
	PushLeft(Down, 0.75f);
	PlayerInput->InjectInputForAction(LeftClick, true);
	PlayerInput->ProcessInputStack({DesktopInput}, Step, false);
	TestFalse(TEXT("Desktop walk uses the ordinary input"), Desktop->ConsumeMovementInputVector().IsZero());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVRJumpDirectionTest, "VRShooter.Input.VRJumpDirection",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FVRJumpDirectionTest::RunTest(const FString& Parameters)
{
	struct FTestInputSubsystem : IEnhancedInputSubsystemInterface
	{
		UEnhancedPlayerInput* PlayerInput = nullptr;
		TMap<TObjectPtr<const UInputAction>, FInjectedInput> ContinuousInputs;

		virtual UEnhancedPlayerInput* GetPlayerInput() const override { return PlayerInput; }
		virtual TMap<TObjectPtr<const UInputAction>, FInjectedInput>& GetContinuouslyInjectedInputs() override
		{
			return ContinuousInputs;
		}
	};

	const auto* Context = LoadObject<UInputMappingContext>(nullptr, TEXT("/Game/Input/IMC_VR.IMC_VR"));
	const auto* Jump = LoadObject<UInputAction>(nullptr, TEXT("/Game/Input/IA_Jump.IA_Jump"));
	if (!TestTrue(TEXT("The saved input context and jump action exist"), Context && Jump))
		return false;

	FRechargeWorld Scene;
	auto* PlayerInput = NewObject<UEnhancedPlayerInput>(Scene.World->GetFirstPlayerController());
	FTestInputSubsystem Subsystem;
	Subsystem.PlayerInput = PlayerInput;
	FModifyContextOptions Options;
	Options.bForceImmediately = true;
	Subsystem.AddMappingContext(Context, 0, Options);

	auto* Input = NewObject<UEnhancedInputComponent>();
	int32 JumpRequests = 0;
	Input->BindActionInstanceLambda(Jump, ETriggerEvent::Started, [&JumpRequests](const FInputActionInstance&) { ++JumpRequests; });
	constexpr float Step = 1.f / 90.f;
	const auto SendKey = [&](const FKey& Key, EInputEvent Event, float Value)
	{
		PlayerInput->InputKey(FInputKeyEventArgs::CreateSimulated(Key, Event, Value));
	};
	const auto SendStick = [&](float Y)
	{
		SendKey(EKeys::OculusTouch_Right_Thumbstick_Y, IE_Axis, Y);
		PlayerInput->ProcessInputStack({Input}, Step, false);
	};

	SendStick(-1.f);
	TestEqual(TEXT("Right stick down does not request jump"), JumpRequests, 0);
	SendStick(0.f);
	SendKey(EKeys::OculusTouch_Right_Thumbstick_Click, IE_Pressed, 1.f);
	SendStick(-1.f);
	TestEqual(TEXT("Clicked right stick down does not request jump"), JumpRequests, 0);
	SendKey(EKeys::OculusTouch_Right_Thumbstick_Click, IE_Released, 0.f);
	SendStick(1.f);
	TestEqual(TEXT("Reversing directly to full positive Y requests one jump"), JumpRequests, 1);
	SendStick(1.f);
	TestEqual(TEXT("Holding positive Y does not repeat the request"), JumpRequests, 1);
	SendStick(0.59f);
	TestEqual(TEXT("Positive Y below 0.6 does not request jump"), JumpRequests, 1);
	SendStick(0.6f);
	TestEqual(TEXT("Crossing the existing 0.6 threshold requests jump again"), JumpRequests, 2);
	SendStick(-1.f);
	SendKey(EKeys::SpaceBar, IE_Pressed, 1.f);
	SendStick(-1.f);
	TestEqual(TEXT("Space Bar still requests jump with the right stick down"), JumpRequests, 3);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FColtManualLoadingTest, "VRShooter.Interaction.Firearm.ColtManualLoading",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FColtManualLoadingTest::RunTest(const FString& Parameters)
{
	UClass* Class = ColtLoadingClass();
	if (!TestNotNull(TEXT("Shipped Colt Blueprint"), Class))
		return false;
	for (const float Scale : {1.f, 1.5f})
	{
		FRechargeWorld Scene;
		ARechargeTestPawn& Player = *Scene.Player;
		FindFProperty<FFloatProperty>(ABasicPlayer::StaticClass(), TEXT("PlayerScaleRatio"))->SetPropertyValue_InContainer(&Player, Scale);
		ArmRevolverReserve(Player, 7);
		auto* Colt = Scene.Spawn<ABasicRevolver>(Class);
		if (!TestNotNull(TEXT("Colt is spawned"), Colt))
			return false;
		TestTrue(TEXT("Shipped Colt selects the one-round holder and keeps direct recharge off"),
			Colt->GetRechargerClass() && Colt->GetRechargerClass()->IsChildOf(AColtCartridge::StaticClass()) && !Colt->IsDirectRechargeEnabled());
		GripInstant(*Player.RightHand, *Colt);
		auto* Mesh = CastChecked<USkeletalMeshComponent>(Colt->GetRootComponent());
		TiltColtForLoading(*Colt, *Player.RightHand);
		TInlineComponentArray<UColtChamber*> Chambers(Colt);
		Chambers.Sort([](const UColtChamber& A, const UColtChamber& B) { return A.GetFName().LexicalLess(B.GetFName()); });
		if (!TestEqual(TEXT("Exactly six chambers"), Chambers.Num(), 6))
			return false;
		for (const UColtChamber* Chamber : Chambers)
			TestTrue(TEXT("Every saved chamber is socket-bound, empty and at the holder's scale"), Chamber->IsInteractionEnabled()
				&& Chamber->IsAvailableForInteraction() && Chamber->GetComponentScale().Equals(FVector(Scale)));

		auto& Hand = *Player.LeftHand;
		auto* Waist = Player.GetLeftSlot();
		auto Draw = [&]()
		{
			Hand.SetWorldLocation(Waist->GetPointLocation());
			Player.GetGrabManager()->RefreshNearbyInteractionPoints();
			Hand.TickComponent(0.f, LEVELTICK_All, nullptr);
			Hand.Grab();
			return HeldCartridge(Hand);
		};
		auto* Loose = Draw();
		if (!TestNotNull(TEXT("Normal Grip issues a physical cartridge"), Loose))
			return false;
		TestEqual(TEXT("One round per draw"), Player.GetCurrentAmmo(EAmmoType::Revolver), 6);
		AimCartridge(*Loose, *Chambers[0]);
		Loose->Tick(0.f);
		TestTrue(TEXT("Aiming into a closed Colt keeps the round in hand"), HeldCartridge(Hand) == Loose);
		Chambers[0]->RequestInteraction(Loose->GetRechargeAttachmentPoint(*Chambers[0]));
		TestTrue(TEXT("A raw slot request cannot bypass the capture path"), Chambers[0]->IsAvailableForInteraction());
		Hand.ForceRelease();
		MoveItem(*Loose, Waist->GetPointLocation());
		Player.Tick(0.f);
		TestTrue(TEXT("Returning one loose round credits and removes it"), Loose->IsActorBeingDestroyed()
			&& Player.GetCurrentAmmo(EAmmoType::Revolver) == 7);

		FBodyInstance* Crane = Mesh->GetBodyInstance(TEXT("Crane"));
		const auto* Frame = Mesh->GetBodyInstance(TEXT("Frame1"));
		const FTransform Closed = Crane->GetUnrealWorldTransform().GetRelativeTransform(Frame->GetUnrealWorldTransform());
		TGuardValue<uint64> FrameCounterGuard(GFrameCounter, GFrameCounter);
		auto Step = [&]() { ++GFrameCounter; Scene.World->Tick(LEVELTICK_All, 1.f / 90.f); };
		auto Open = [&]()
		{
			Player.RightHand->ReloadAction();
			for (int32 FrameIndex = 0; FrameIndex < 120 && !Colt->AreChambersExposed(); ++FrameIndex)
				Step();
			return Colt->AreChambersExposed();
		};
		if (!TestTrue(TEXT("Physical reload exposes the chamber mouths"), Open()))
			return false;
		for (int32 Index = 0; Index < 60; ++Index)
			Step();

		for (int32 Index = 0; Index < Chambers.Num(); ++Index)
		{
			auto* Round = Draw();
			if (!TestNotNull(TEXT("A new one-round carrier reaches the hand"), Round))
				return false;
			if (Index == 0)
			{
				AimCartridge(*Round, *Chambers[0], 0., true);
				Round->Tick(0.f);
				TestTrue(TEXT("Wrong nose direction is rejected"), HeldCartridge(Hand) == Round);
				AimCartridge(*Round, *Chambers[0], 0., false, 5.);
				Round->Tick(0.f);
				TestTrue(TEXT("An aligned round outside capture depth is rejected"), HeldCartridge(Hand) == Round);
				auto* Pending = Scene.Spawn<AColtCartridge>(Colt->GetRechargerClass());
				auto* PendingAnchor = Pending->GetRechargeAttachmentPoint(*Chambers[0]);
				Chambers[0]->SetRequestedInteractionPoint(TScriptInterface<IInteractableSlavePoint>(PendingAnchor));
				TestTrue(TEXT("The chamber is reserved before the pending weld commits"),
					!Chambers[0]->IsAvailableForInteraction() && !Chambers[0]->IsWeldedTo(PendingAnchor));
				AimCartridge(*Round, *Chambers[0]);
				Round->Tick(0.f);
				TestTrue(TEXT("A competing round stays held while the chamber is reserved"), HeldCartridge(Hand) == Round);
				Chambers[0]->ForceRelease();
				Pending->Destroy();
			}
			if (Index == 1)
			{
				AimCartridge(*Round, *Chambers[0]);
				Round->Tick(0.f);
				TestTrue(TEXT("Occupied chamber leaves a competing round in hand"), HeldCartridge(Hand) == Round);
				TestTrue(TEXT("No redirection to the neighbor"), Chambers[1]->IsAvailableForInteraction());
			}
			const auto* Box = CastChecked<UBoxComponent>(Round->GetRootComponent());
			const FVector2D EntryOffsets[] = {{0., 0.}, {0.45, 0.}, {-0.45, 0.}, {0., 0.45}, {0., -0.45}};
			bool bClearEntry = false;
			for (const FVector2D& Offset : EntryOffsets)
			{
				AimCartridge(*Round, *Chambers[Index], 110., false, 1.2, Offset);
				TArray<FOverlapResult> Overlaps;
				Scene.World->OverlapMultiByObjectType(Overlaps, Box->GetComponentLocation(), Box->GetComponentQuat(),
					FCollisionObjectQueryParams::AllObjects, FCollisionShape::MakeBox(Box->GetScaledBoxExtent()));
				if (!Overlaps.ContainsByPredicate([Colt](const FOverlapResult& Hit) { return Hit.GetActor() == Colt; }))
				{
					bClearEntry = true;
					break;
				}
			}
			TestTrue(FString::Printf(TEXT("Chamber %d has a collision-free position inside capture range"), Index + 1), bClearEntry);
			Round->Tick(0.f);
			if (!TestTrue(TEXT("Round seats in precisely the aimed chamber with arbitrary roll"), SeatedCartridge(*Chambers[Index]) == Round))
				return false;
			const auto* Anchor = Round->GetRechargeAttachmentPoint(*Chambers[Index]);
			TestTrue(TEXT("Cartridge base and scale match the authored seat"),
				Anchor->GetComponentTransform().Equals(Chambers[Index]->GetComponentTransform(), 0.002));
			TestFalse(TEXT("Mounted round cannot be picked up"), Round->FindComponentByClass<UColtCartridgeGrip>()->IsInteractionEnabled());
			TestEqual(TEXT("Seating does not debit again"), Player.GetCurrentAmmo(EAmmoType::Revolver), 6 - Index);
		}
		Crane->SetBodyTransform(Closed * Frame->GetUnrealWorldTransform(), ETeleportType::TeleportPhysics);
		Colt->Tick(0.f);
		TestFalse(TEXT("Loaded cylinder relatches"), Colt->IsCylinderOpen());
		Step();
		if (!TestTrue(TEXT("Loaded cylinder reopens"), Open()))
			return false;
		for (UColtChamber* Chamber : Chambers)
			if (auto* Round = SeatedCartridge(*Chamber); TestNotNull(TEXT("Seat survives closing and reopening"), Round))
				TestTrue(TEXT("Round follows the moving socket"), Round->GetRechargeAttachmentPoint(*Chamber)->GetComponentTransform()
					.Equals(Chamber->GetComponentTransform(), 0.002));
		SetReserve(Player, 0, EAmmoType::Revolver);
		TestNull(TEXT("Empty reserve issues nothing"), Draw());
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FRechargeGripReturnTest, "VRShooter.Interaction.RechargeSlot.GripAndReturn",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FRechargeGripReturnTest::RunTest(const FString& Parameters)
{
	FRechargeWorld Scene;
	ARechargeTestPawn& Player = *Scene.Player;
	auto* Rifle = Scene.Spawn<ARifle>(RifleClass());
	auto* Left = Player.GetLeftSlot();
	auto* Right = Player.GetRightSlot();
	const FProperty* Radius = FindFProperty<FProperty>(URechargeSlot::StaticClass(), TEXT("DirectRechargeRadius"));
	TestTrue(TEXT("The radius is editable in slot defaults independently of firearm settings"),
		Radius && Radius->HasAllPropertyFlags(CPF_Edit | CPF_DisableEditOnInstance)
		&& !Radius->HasMetaData(TEXT("EditCondition")));
	TestNull(TEXT("The direct recharge flag is absent from slot defaults"),
		FindFProperty<FBoolProperty>(URechargeSlot::StaticClass(), TEXT("bEnableDirectRecharge")));
	if (!TestTrue(TEXT("Both sockets and Rifle are available"), Left->IsInteractionEnabled() && Right->IsInteractionEnabled() && Rifle))
		return false;
	TestEqual(TEXT("The production Rifle selects the magazine Blueprint"), Rifle->GetRechargerClass().Get(), MagazineClass());
	TestFalse(TEXT("Grip withdrawal is exercised with direct recharge off"), Rifle->IsDirectRechargeEnabled());
	TestEqual(TEXT("The player initializes the reserve on authority"), Player.GetCurrentAmmo(EAmmoType::Rifle), 30);
	UHandSlot& Hand = *Player.LeftHand;
	GripInstant(*Player.RightHand, *Rifle);
	Hand.SetWorldLocation(Right->GetPointLocation());
	auto Select = [&]()
	{
		Player.GetGrabManager()->RefreshNearbyInteractionPoints();
		Hand.TickComponent(0.f, LEVELTICK_All, nullptr);
		return Hand.GetCachedInteractionResult().Point.GetObject();
	};
	TestEqual(TEXT("The left hand selects the nearer right slot"), Select(), static_cast<UObject*>(Right));
	TestEqual(TEXT("The label reads shared reserve"), Right->GetAmmoLabel(Hand).ToString(), FString(TEXT("Rifle (30/50)")));
	auto* UI = NewObject<UInteractionUIComponent>(&Player);
	UI->RegisterComponent();
	UI->bFollowHandSelection = true;
	UI->Initialize(&Hand, Player.GetCamera());
	UI->TickComponent(0.01f, LEVELTICK_All, nullptr);
	TestTrue(TEXT("The hand's existing UI draws the ammo Leash"), UI->IsCalloutVisible());
	TestEqual(TEXT("The right slot uses the left hand's anchor"), UI->GetSelectedAnchorIndex(), 1);

	auto* NearbyItem = Scene.Spawn<ARechargeTestMagazine>(ARechargeTestMagazine::StaticClass());
	Hand.SetWorldLocation(Right->GetPointLocation() + FVector(4., 0., 0.));
	MoveItem(*NearbyItem, Hand.GetPointLocation());
	TestEqual(TEXT("The nearer loose item wins normal hand selection"), Select(), NearbyItem->GetMainPoint()->_getUObject());
	NearbyItem->Destroy();
	Hand.SetWorldLocation(Right->GetPointLocation());
	Select();

	Hand.Grab();
	auto* Full = HeldMagazine(Hand);
	if (!TestNotNull(TEXT("Grip creates a magazine and welds immediately"), Full))
		return false;
	TestEqual(TEXT("First issue loads a full magazine"), Full->GetRoundsRemaining(), 25);
	TestTrue(TEXT("The grip has the replicated instant flag"), CastChecked<UInteractionPoint>(
		Hand.GetRequestedInteractionPoint()->_getUObject())->GetAttachmentState().bIsInstant);
	TestEqual(TEXT("Confirmed Grip debits 25"), Player.GetCurrentAmmo(EAmmoType::Rifle), 5);
	Player.Tick(0.f);
	TestTrue(TEXT("A held carrier cannot be returned"), IsValid(Full));
	Hand.ForceRelease();
	MoveItem(*Full, FVector(400., 100., 200.));
	Select();
	Hand.Grab();
	auto* Partial = HeldMagazine(Hand);
	if (!TestNotNull(TEXT("A nonzero low reserve issues a partial magazine"), Partial))
		return false;
	TestEqual(TEXT("The low reserve loads just five rounds"), Partial->GetRoundsRemaining(), 5);
	TestEqual(TEXT("Partial withdrawal consumes only the loaded rounds"), Player.GetCurrentAmmo(EAmmoType::Rifle), 0);
	Hand.ForceRelease();
	MoveItem(*Partial, FVector(400., -100., 200.));
	Select();
	Hand.Grab();
	TestTrue(TEXT("Zero reserve leaves the hand free"), Hand.IsHandFree());

	SetReserve(Player, 46);
	const FVector Between = (Left->GetPointLocation() + Right->GetPointLocation()) * 0.5;
	MoveItem(*Full, Between);
	Player.Tick(0.f);
	TestEqual(TEXT("Both slots share one capped reserve"), Player.GetCurrentAmmo(EAmmoType::Rifle), 50);
	TestEqual(TEXT("Partial return leaves excess in the same actor"), Full->GetRoundsRemaining(), 21);
	MoveItem(*Full, FVector(400., 100., 200.));
	Player.Tick(0.f);
	SetReserve(Player, 20);
	MoveItem(*Full, Right->GetPointLocation());
	Player.Tick(0.f);
	TestTrue(TEXT("A later full return destroys the magazine"), Full->IsActorBeingDestroyed());
	TestEqual(TEXT("The second contact credits exactly the remainder"), Player.GetCurrentAmmo(EAmmoType::Rifle), 41);

	SetCarrierClass(*Rifle, RifleClass());
	Select();
	Hand.Grab();
	TestTrue(TEXT("An incompatible carrier class leaves the hand free"), Hand.IsHandFree());
	TestEqual(TEXT("An incompatible class leaves the reserve intact"), Player.GetCurrentAmmo(EAmmoType::Rifle), 41);
	SetCarrierClass(*Rifle, ARechargeTestMagazine::StaticClass());
	Select();
	Hand.Grab();
	auto* Alternate = Cast<ARechargeTestMagazine>(HeldMagazine(Hand));
	if (!TestNotNull(TEXT("Changing the weapon's class changes the issued subtype"), Alternate))
		return false;
	TestEqual(TEXT("The alternate carrier uses its own capacity"), Alternate->GetRoundsRemaining(), 10);
	TestEqual(TEXT("The alternate carrier debits the same reserve"), Player.GetCurrentAmmo(EAmmoType::Rifle), 31);
	Player.RightHand->ForceRelease();
	MoveItem(*Alternate, Left->GetPointLocation());
	Player.Tick(0.f);
	TestEqual(TEXT("A carrier already touching the slot stays held"), Player.GetCurrentAmmo(EAmmoType::Rifle), 31);
	Hand.ForceRelease();
	Player.Tick(0.f);
	TestTrue(TEXT("Generic return works without a held weapon"), Alternate->IsActorBeingDestroyed());
	TestEqual(TEXT("Generic return restores the count"), Player.GetCurrentAmmo(EAmmoType::Rifle), 41);

	auto* Empty = Scene.Spawn<ARifleMagazine>(MagazineClass());
	Empty->SetRoundsRemaining(0);
	MoveItem(*Empty, Right->GetPointLocation());
	Player.Tick(0.f);
	TestTrue(TEXT("An empty carrier is removed on contact"), Empty->IsActorBeingDestroyed());
	TestEqual(TEXT("Returning an empty carrier adds zero rounds"), Player.GetCurrentAmmo(EAmmoType::Rifle), 41);

	GripInstant(Hand, *Rifle);
	UHandSlot& OtherHand = *Player.RightHand;
	OtherHand.SetWorldLocation(Left->GetPointLocation());
	Player.GetGrabManager()->RefreshNearbyInteractionPoints();
	OtherHand.TickComponent(0.f, LEVELTICK_All, nullptr);
	UI->Initialize(&OtherHand, Player.GetCamera());
	UI->TickComponent(0.01f, LEVELTICK_All, nullptr);
	TestTrue(TEXT("The right hand selects the left slot"), OtherHand.GetCachedInteractionResult().Point.GetObject() == Left);
	TestEqual(TEXT("The left slot uses the right hand's anchor"), UI->GetSelectedAnchorIndex(), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDirectRechargeTest, "VRShooter.Interaction.RechargeSlot.Direct",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FDirectRechargeTest::RunTest(const FString& Parameters)
{
	FRechargeWorld Scene;
	ARechargeTestPawn& Player = *Scene.Player;
	auto* First = Scene.Spawn<ARifle>(RifleClass());
	auto* Second = Scene.Spawn<ARifle>(RifleClass());
	if (!TestTrue(TEXT("Both Rifles load"), First && Second))
		return false;
	auto* Left = Player.GetLeftSlot();
	auto* Right = Player.GetRightSlot();
	GripInstant(*Player.LeftHand, *First);
	GripInstant(*Player.RightHand, *Second);
	MoveMount(*First, Right->GetPointLocation() + FVector(2., 0., 0.));
	MoveMount(*Second, Right->GetPointLocation() + FVector(9., 0., 0.));
	EnableDirect(*Second, true);
	Player.Tick(0.f);
	TestNull(TEXT("The closer opted-out Rifle stays empty"), First->GetMagazineWell()->GetRequestedInteractionPoint());
	auto* OptedInMagazine = Second->GetMagazineWell()->GetSeatedMagazine();
	if (!TestNotNull(TEXT("The same slot serves the opted-in Rifle"), OptedInMagazine))
		return false;
	TestEqual(TEXT("Only the opted-in Rifle spends reserve"), Player.GetCurrentAmmo(EAmmoType::Rifle), 5);

	Second->GetMagazineWell()->Eject();
	MoveItem(*OptedInMagazine, FVector(400., 100., 200.));
	SetReserve(Player, 30);
	EnableDirect(*First, true);
	MoveMount(*First, Left->GetPointLocation() + FVector(9., 0., 0.));
	MoveMount(*Second, Right->GetPointLocation() + FVector(4., 0., 0.));
	Player.Tick(0.f);
	auto* Near = Second->GetMagazineWell()->GetSeatedMagazine();
	auto* Far = First->GetMagazineWell()->GetSeatedMagazine();
	if (!TestTrue(TEXT("Direct recharge seats both held weapons"), Near && Far))
		return false;
	TestEqual(TEXT("The closer mount is served first"), Near->GetRoundsRemaining(), 25);
	TestEqual(TEXT("The farther mount receives the remaining five"), Far->GetRoundsRemaining(), 5);
	TestTrue(TEXT("The aligned insertion point is seated at the mount"),
		Near->GetInsertionPoint()->GetPointTransform().Equals(Second->GetMagazineWell()->GetPointTransform(), 0.01));
	TestEqual(TEXT("The two successful mounts spend the shared reserve"), Player.GetCurrentAmmo(EAmmoType::Rifle), 0);
	Player.Tick(0.f);
	TestTrue(TEXT("Mounted carriers are unaffected by return checks"), IsValid(Far) && IsValid(Near));
	Second->GetMagazineWell()->Eject();
	MoveItem(*Near, FVector(400., 100., 200.));
	Player.Tick(0.f);
	TestNull(TEXT("A ready mount cannot issue at zero reserve"), Second->GetMagazineWell()->GetRequestedInteractionPoint());
	SetReserve(Player, 17);
	MoveMount(*Second, Right->GetPointLocation() + FVector(18., 0., 0.));
	Player.Tick(0.f);
	TestNull(TEXT("A ready mount outside both direct radii remains empty"), Second->GetMagazineWell()->GetRequestedInteractionPoint());
	const FVector Between = (Left->GetPointLocation() + Right->GetPointLocation()) * 0.5;
	MoveMount(*Second, Between);
	Player.Tick(0.f);
	auto* InBoth = Second->GetMagazineWell()->GetSeatedMagazine();
	if (!TestNotNull(TEXT("A mount within both radii seats one magazine"), InBoth))
		return false;
	TestEqual(TEXT("Overlapping direct slots charge once"), InBoth->GetRoundsRemaining(), 17);
	TestEqual(TEXT("The overlapping issue spends only its partial load"), Player.GetCurrentAmmo(EAmmoType::Rifle), 0);
	Second->GetMagazineWell()->Eject();
	MoveItem(*InBoth, FVector(400., 100., 200.));
	SetReserve(Player, 9);
	SetCarrierClass(*Second, ARechargeTestMagazine::StaticClass());
	Player.Tick(0.f);
	TestNull(TEXT("A carrier without a mount point cannot seat"), Second->GetMagazineWell()->GetRequestedInteractionPoint());
	TestEqual(TEXT("Failed seating preserves all reserved rounds"), Player.GetCurrentAmmo(EAmmoType::Rifle), 9);
	for (TActorIterator<ARechargeTestMagazine> Item(Scene.World); Item; ++Item)
		TestTrue(TEXT("A failed seating attempt leaves no carrier in the world"), Item->IsActorBeingDestroyed());
	return true;
}

namespace
{
struct FRechargePIEState
{
	TOptional<FScopedPIESettings> Settings;
	int32 Stage = 0;
	double Deadline = FPlatformTime::Seconds() + 60.;
	TWeakObjectPtr<UWorld> OwnerWorld;
	TWeakObjectPtr<ARifle> ServerRifle;
	TWeakObjectPtr<ARifleMagazine> ServerHandMagazine;
	TWeakObjectPtr<ARifleMagazine> OwnerHandMagazine;
	TWeakObjectPtr<ARifleMagazine> ObserverHandMagazine;
};

ARechargeTestPawn* FindPlayer(UWorld& World, int32 PlayerId)
{
	for (TActorIterator<ARechargeTestPawn> Pawn(&World); Pawn; ++Pawn)
		if (Pawn->GetPlayerState() && Pawn->GetPlayerState()->GetPlayerId() == PlayerId)
			return *Pawn;
	return nullptr;
}

class FCheckRechargePIE : public IAutomationLatentCommand
{
public:
	FCheckRechargePIE(FAutomationTestBase& InTest, TSharedRef<FRechargePIEState> InState)
		: Test(InTest), State(InState) {}

	virtual bool Update() override
	{
		if (FPlatformTime::Seconds() > State->Deadline)
		{
			Test.AddError(FString::Printf(TEXT("Recharge network PIE timed out at stage %d"), State->Stage));
			if (State->Stage == 5)
			{
				auto Rounds = [](const TWeakObjectPtr<ARifleMagazine>& Magazine)
				{
					return Magazine.IsValid() ? Magazine->GetRoundsRemaining() : -1;
				};
				Test.AddInfo(FString::Printf(TEXT("Return count on server %d, owner %d, observer %d"),
					Rounds(State->ServerHandMagazine), Rounds(State->OwnerHandMagazine), Rounds(State->ObserverHandMagazine)));
			}
			return true;
		}
		UWorld* ServerWorld = nullptr;
		UWorld* ObserverWorld = nullptr;
		for (const FWorldContext& Context : GEngine->GetWorldContexts())
		{
			UWorld* World = Context.World();
			if (Context.WorldType != EWorldType::PIE || !World || !World->HasBegunPlay())
				continue;
			if (World->GetNetMode() == NM_ListenServer)
				ServerWorld = World;
			else if (World->GetNetMode() == NM_Client)
			{
				if (!State->OwnerWorld.IsValid())
					State->OwnerWorld = World;
				else if (World != State->OwnerWorld.Get())
					ObserverWorld = World;
			}
		}
		UWorld* OwnerWorld = State->OwnerWorld.Get();
		if (!ServerWorld || !OwnerWorld || !ObserverWorld)
			return false;

		APlayerController* Controller = OwnerWorld->GetFirstPlayerController();
		auto* Owner = Controller ? Cast<ARechargeTestPawn>(Controller->GetPawn()) : nullptr;
		if (!Owner || !Owner->GetPlayerState())
			return false;
		const int32 PlayerId = Owner->GetPlayerState()->GetPlayerId();
		ARechargeTestPawn* Server = FindPlayer(*ServerWorld, PlayerId);
		ARechargeTestPawn* Observer = FindPlayer(*ObserverWorld, PlayerId);
		if (!Server || !Observer || !Server->GetController())
			return false;

		switch (State->Stage)
		{
		case 0:
		{
			int32 OtherPawnIndex = 0;
			for (TActorIterator<ARechargeTestPawn> Pawn(ServerWorld); Pawn; ++Pawn)
				if (*Pawn != Server)
					MoveItem(**Pawn, Server->GetActorLocation() + FVector(500. * ++OtherPawnIndex, 0., 0.));
			UClass* Class = RifleClass();
			if (!Test.TestNotNull(TEXT("Production Rifle class is available for PIE"), Class))
				return true;
			FActorSpawnParameters Spawn;
			Spawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
			State->ServerRifle = ServerWorld->SpawnActor<ARifle>(
				Class, Server->GetActorLocation() + FVector(150., 0., 70.), FRotator::ZeroRotator, Spawn);
			if (!Test.TestTrue(TEXT("Server spawned the Rifle"), State->ServerRifle.IsValid()))
				return true;
			GripInstant(*Server->RightHand, *State->ServerRifle.Get());
			break;
		}
		case 1:
		{
			if (!Server->RightHand->GetConfirmedFirearm() || !Owner->RightHand->GetConfirmedFirearm()
				|| Owner->GetCurrentAmmo(EAmmoType::Rifle) != 30)
				return false;
			Server->LeftHand->SetWorldLocation(Server->GetLeftSlot()->GetPointLocation());
			Owner->LeftHand->SetWorldLocation(Owner->GetLeftSlot()->GetPointLocation());
			Owner->GetGrabManager()->RefreshNearbyInteractionPoints();
			Owner->LeftHand->TickComponent(0.f, LEVELTICK_All, nullptr);
			if (!Test.TestTrue(TEXT("Remote hand selects its own ammo slot"),
				Owner->LeftHand->GetCachedInteractionResult().Point.GetObject() == Owner->GetLeftSlot()))
				return true;
			Owner->LeftHand->Grab();
			break;
		}
		case 2:
		{
			auto* ServerMagazine = HeldMagazine(*Server->LeftHand);
			auto* OwnerMagazine = HeldMagazine(*Owner->LeftHand);
			auto* ObserverMagazine = HeldMagazine(*Observer->LeftHand);
			if (!ServerMagazine || !OwnerMagazine || !ObserverMagazine || Owner->GetCurrentAmmo(EAmmoType::Rifle) != 5)
				return false;
			Test.TestEqual(TEXT("Server debits 25 after the remote Weld"), Server->GetCurrentAmmo(EAmmoType::Rifle), 5);
			Test.TestTrue(TEXT("Observer sees the instant Weld and full magazine"),
				CastChecked<UInteractionPoint>(Observer->LeftHand->GetRequestedInteractionPoint()->_getUObject())
					->GetAttachmentState().bIsInstant && ObserverMagazine->GetRoundsRemaining() == 25);
			State->ServerHandMagazine = ServerMagazine;
			State->OwnerHandMagazine = OwnerMagazine;
			State->ObserverHandMagazine = ObserverMagazine;
			EnableDirect(*State->ServerRifle.Get(), true);
			MoveMount(*State->ServerRifle.Get(), Server->GetRightSlot()->GetPointLocation());
			Server->Tick(0.f);
			break;
		}
		case 3:
		{
			auto* OwnerRifle = Cast<ARifle>(Owner->RightHand->GetConfirmedFirearm());
			auto* ObserverRifle = Cast<ARifle>(Observer->RightHand->GetConfirmedFirearm());
			auto* OwnerMounted = OwnerRifle ? OwnerRifle->GetMagazineWell()->GetSeatedMagazine() : nullptr;
			auto* ObserverMounted = ObserverRifle ? ObserverRifle->GetMagazineWell()->GetSeatedMagazine() : nullptr;
			if (!OwnerMounted || !ObserverMounted || OwnerMounted->GetRoundsRemaining() != 5
				|| ObserverMounted->GetRoundsRemaining() != 5 || Owner->GetCurrentAmmo(EAmmoType::Rifle) != 0)
				return false;
			Test.TestEqual(TEXT("Direct seating replicates its partial load to the observer"), ObserverMounted->GetRoundsRemaining(), 5);
			Test.TestEqual(TEXT("Direct seating spends the remaining reserve"), Server->GetCurrentAmmo(EAmmoType::Rifle), 0);
			SetReserve(*Server, 46);
			EnableDirect(*State->ServerRifle.Get(), false);
			Owner->LeftHand->Release();
			break;
		}
		case 4:
		{
			auto* Magazine = State->ServerHandMagazine.Get();
			if (!Magazine || !Server->LeftHand->IsHandFree() || !Magazine->IsFreeForInteraction())
				return false;
			MoveItem(*Magazine, Server->GetLeftSlot()->GetPointLocation());
			Server->Tick(0.f);
			if (!Test.TestEqual(TEXT("Authority accepts a loose magazine at the slot"), Server->GetCurrentAmmo(EAmmoType::Rifle), 50))
			{
				const auto* Body = CastChecked<UPrimitiveComponent>(Magazine->GetRootComponent());
				Test.AddInfo(FString::Printf(TEXT("Return body %s, collision %d, slot %s, round count %d"),
					*Body->GetComponentLocation().ToString(), static_cast<int32>(Body->GetCollisionEnabled()),
					*Server->GetLeftSlot()->GetPointLocation().ToString(), Magazine->GetRoundsRemaining()));
				return true;
			}
			break;
		}
		case 5:
		{
			auto* Magazine = State->ServerHandMagazine.Get();
			if (!Magazine || !State->OwnerHandMagazine.IsValid() || !State->ObserverHandMagazine.IsValid()
				|| State->OwnerHandMagazine->GetRoundsRemaining() != 21
				|| State->ObserverHandMagazine->GetRoundsRemaining() != 21 || Owner->GetCurrentAmmo(EAmmoType::Rifle) != 50)
				return false;
			Test.TestEqual(TEXT("Server and observer agree after a partial return"), Magazine->GetRoundsRemaining(), 21);
			MoveItem(*Magazine, Server->GetActorLocation() + FVector(400., 0., 200.));
			Server->Tick(0.f);
			SetReserve(*Server, 20);
			MoveItem(*Magazine, Server->GetRightSlot()->GetPointLocation());
			Server->Tick(0.f);
			break;
		}
		case 6:
			if (State->ServerHandMagazine.IsValid() || State->OwnerHandMagazine.IsValid()
				|| State->ObserverHandMagazine.IsValid() || Owner->GetCurrentAmmo(EAmmoType::Rifle) != 41)
				return false;
			Test.TestEqual(TEXT("Full return destroys the carrier on all peers and credits its remainder"),
				Server->GetCurrentAmmo(EAmmoType::Rifle), 41);
			return true;
		default:
			checkNoEntry();
			return true;
		}
		++State->Stage;
		return false;
	}

private:
	FAutomationTestBase& Test;
	TSharedRef<FRechargePIEState> State;
};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FRechargeNetworkPIETest, "VRShooter.Interaction.RechargeSlot.NetworkPIE",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FRechargeNetworkPIETest::RunTest(const FString& Parameters)
{
	UWorld* World = FAutomationEditorCommonUtils::CreateNewMap();
	World->GetWorldSettings()->DefaultGameMode = ARechargeTestGameMode::StaticClass();
	const TSharedRef<FRechargePIEState> State = MakeShared<FRechargePIEState>();
	State->Settings.Emplace(PIE_ListenServer, 3);
	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	FAutomationTestFramework::Get().EnqueueLatentCommand(MakeShared<FCheckRechargePIE>(*this, State));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FColtLoadingNetworkPIETest, "VRShooter.Interaction.Firearm.ColtLoadingNetworkPIE",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FColtLoadingNetworkPIETest::RunTest(const FString& Parameters)
{
	UClass* Class = ColtLoadingClass();
	if (!TestNotNull(TEXT("Colt Blueprint for PIE"), Class))
		return false;
	UWorld* Map = FAutomationEditorCommonUtils::CreateNewMap();
	Map->GetWorldSettings()->DefaultGameMode = ARechargeTestGameMode::StaticClass();
	auto Settings = MakeShared<FScopedPIESettings>(PIE_ListenServer, 3, false);
	const double Deadline = FPlatformTime::Seconds() + 45.;
	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	auto Check = [this, Class, Deadline, Stage = 0, Closed = FTransform::Identity]() mutable
	{
		if (FPlatformTime::Seconds() > Deadline)
		{
			AddError(FString::Printf(TEXT("Colt loading PIE timed out at stage %d"), Stage));
			return true;
		}
		UWorld* ServerWorld = nullptr;
		TArray<UWorld*, TInlineAllocator<2>> Clients;
		for (const FWorldContext& Context : GEngine->GetWorldContexts())
		{
			UWorld* World = Context.World();
			if (Context.WorldType != EWorldType::PIE || !World || !World->HasBegunPlay())
				continue;
			if (World->GetNetMode() == NM_ListenServer)
				ServerWorld = World;
			else if (World->GetNetMode() == NM_Client)
				Clients.Add(World);
		}
		if (!ServerWorld || Clients.Num() != 2 || !Clients[0]->GetFirstPlayerController())
			return false;
		auto* Owner = Cast<ARechargeTestPawn>(Clients[0]->GetFirstPlayerController()->GetPawn());
		if (!Owner || !Owner->GetPlayerState())
			return false;
		const int32 Id = Owner->GetPlayerState()->GetPlayerId();
		ARechargeTestPawn* Server = FindPlayer(*ServerWorld, Id);
		ARechargeTestPawn* Observer = FindPlayer(*Clients[1], Id);
		if (!Server || !Observer || !Server->GetController())
			return false;
		if (Stage == 0)
		{
			ArmRevolverReserve(*Server, 2);
			FActorSpawnParameters Params;
			Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
			auto* Colt = ServerWorld->SpawnActor<ABasicRevolver>(Class, Server->GetActorLocation() + FVector(150., 0., 70.),
				FRotator::ZeroRotator, Params);
			if (!TestNotNull(TEXT("Server spawned the live Colt"), Colt))
				return true;
			GripInstant(*Server->RightHand, *Colt);
			CastChecked<USkeletalMeshComponent>(Colt->GetRootComponent())->SetEnableGravity(false);
			++Stage;
			return false;
		}
		auto* Colt = Cast<ABasicRevolver>(Server->RightHand->GetConfirmedFirearm());
		auto* OwnerColt = Cast<ABasicRevolver>(Owner->RightHand->GetConfirmedFirearm());
		auto* ObserverColt = Cast<ABasicRevolver>(Observer->RightHand->GetConfirmedFirearm());
		if (!Colt || !OwnerColt || !ObserverColt)
			return false;
		auto* Mesh = CastChecked<USkeletalMeshComponent>(Colt->GetRootComponent());
		FBodyInstance* Crane = Mesh->GetBodyInstance(TEXT("Crane"));
		const FTransform Frame = Mesh->GetBodyInstance(TEXT("Frame1"))->GetUnrealWorldTransform();
		if (Stage == 1)
		{
			if (Owner->GetCurrentAmmo(EAmmoType::Revolver) != 2)
				return false;
			Closed = Crane->GetUnrealWorldTransform().GetRelativeTransform(Frame);
			TiltColtForLoading(*Colt, *Server->RightHand);
			TiltColtForLoading(*OwnerColt, *Owner->RightHand);
			TiltColtForLoading(*ObserverColt, *Observer->RightHand);
			Server->LeftHand->SetWorldLocation(Server->GetLeftSlot()->GetPointLocation());
			Owner->LeftHand->SetWorldLocation(Owner->GetLeftSlot()->GetPointLocation());
			Owner->GetGrabManager()->RefreshNearbyInteractionPoints();
			Owner->LeftHand->TickComponent(0.f, LEVELTICK_All, nullptr);
			Owner->LeftHand->Grab();
			Owner->RightHand->ReloadAction();
			++Stage;
			return false;
		}
		auto* Chamber = FindObjectFast<UColtChamber>(Colt, TEXT("Chamber04"));
		auto* OwnerChamber = FindObjectFast<UColtChamber>(OwnerColt, TEXT("Chamber04"));
		auto* ObserverChamber = FindObjectFast<UColtChamber>(ObserverColt, TEXT("Chamber04"));
		if (!TestTrue(TEXT("Named socket resolves in each world"), Chamber && OwnerChamber && ObserverChamber))
			return true;
		if (Stage == 2)
		{
			auto* Round = HeldCartridge(*Server->LeftHand);
			if (!Round || !HeldCartridge(*Owner->LeftHand) || !HeldCartridge(*Observer->LeftHand) || !Colt->AreChambersExposed())
				return false;
			// Feed the authoritative hand pose without requiring a headset in PIE.
			AimCartridge(*Round, *Chamber);
			Round->Tick(0.f);
			if (!TestTrue(TEXT("Remote held round seats through normal capture"), SeatedCartridge(*Chamber) == Round))
				return true;
			++Stage;
			return false;
		}
		auto* ObservedRound = SeatedCartridge(*ObserverChamber);
		if (!SeatedCartridge(*Chamber) || !SeatedCartridge(*OwnerChamber) || !ObservedRound)
			return false;
		if (Stage == 3)
		{
			TestEqual(TEXT("One debit on authority"), Server->GetCurrentAmmo(EAmmoType::Revolver), 1);
			TestEqual(TEXT("One debit on owner"), Owner->GetCurrentAmmo(EAmmoType::Revolver), 1);
			TestEqual(TEXT("One mounted round on observer"), ObservedRound->GetRoundsRemaining(), 1);
			Crane->SetBodyTransform(Closed * Frame, ETeleportType::TeleportPhysics);
			Colt->Tick(0.f);
			++Stage;
			return false;
		}
		if (Colt->IsCylinderOpen() || OwnerColt->IsCylinderOpen() || ObserverColt->IsCylinderOpen())
			return false;
		TestTrue(TEXT("Observer keeps the same occupied socket after relatching"),
			ObservedRound->GetRechargeAttachmentPoint(*ObserverChamber)->GetComponentTransform()
				.Equals(ObserverChamber->GetComponentTransform(), 0.01));
		return true;
	};
	FAutomationTestFramework::Get().EnqueueLatentCommand(MakeShared<FFunctionLatentCommand>(MoveTemp(Check)));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	FAutomationTestFramework::Get().EnqueueLatentCommand(MakeShared<FFunctionLatentCommand>([Settings]() { return !GEditor->PlayWorld; }));
	return true;
}

static bool RunColtEjectionPIE(FAutomationTestBase& Test, bool bTilt)
{
	UClass* Class = ColtLoadingClass();
	if (!Test.TestNotNull(TEXT("Saved Colt Blueprint"), Class))
		return false;
	UWorld* Map = FAutomationEditorCommonUtils::CreateNewMap();
	Map->GetWorldSettings()->DefaultGameMode = ARechargeTestGameMode::StaticClass();
	auto Settings = MakeShared<FScopedPIESettings>(PIE_ListenServer, 3, false);
	const double Deadline = FPlatformTime::Seconds() + 45.;
	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	auto Check = [&Test, bTilt, Class, Deadline, Stage = 0, FinishAt = 0.]() mutable
	{
		const double Now = FPlatformTime::Seconds();
		if (Now > Deadline)
		{
			Test.AddError(FString::Printf(TEXT("Colt ejection PIE timed out at stage %d"), Stage));
			return true;
		}
		UWorld* ServerWorld = nullptr;
		TArray<UWorld*, TInlineAllocator<2>> Clients;
		for (const FWorldContext& Context : GEngine->GetWorldContexts())
		{
			UWorld* World = Context.World();
			if (Context.WorldType != EWorldType::PIE || !World || !World->HasBegunPlay())
				continue;
			if (World->GetNetMode() == NM_ListenServer)
				ServerWorld = World;
			else if (World->GetNetMode() == NM_Client)
				Clients.Add(World);
		}
		if (!ServerWorld || Clients.Num() != 2 || !Clients[0]->GetFirstPlayerController())
			return false;
		auto* Owner = Cast<ARechargeTestPawn>(Clients[0]->GetFirstPlayerController()->GetPawn());
		if (!Owner || !Owner->GetPlayerState())
			return false;
		const int32 Id = Owner->GetPlayerState()->GetPlayerId();
		auto* Server = FindPlayer(*ServerWorld, Id);
		auto* Observer = FindPlayer(*Clients[1], Id);
		if (!Server || !Observer || !Server->GetController())
			return false;
		if (Stage == 0)
		{
			FActorSpawnParameters Spawn;
			Spawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
			auto* Colt = ServerWorld->SpawnActor<ABasicRevolver>(Class, Server->GetActorLocation() + FVector(150., 0., 70.),
				FRotator::ZeroRotator, Spawn);
			if (!Test.TestNotNull(TEXT("Authority spawns Colt"), Colt))
				return true;
			auto* Live = LoadTestChamber(*Colt, TEXT("Chamber02"));
			auto* Spent = LoadTestChamber(*Colt, TEXT("Chamber04"));
			if (!Test.TestTrue(TEXT("Two physical rounds mounted"), Live && Spent))
				return true;
			Spent->MarkSpent();
			GripInstant(*Server->RightHand, *Colt);
			CastChecked<USkeletalMeshComponent>(Colt->GetRootComponent())->SetEnableGravity(false);
			++Stage;
			return false;
		}
		auto* Colt = Cast<ABasicRevolver>(Server->RightHand->GetConfirmedFirearm());
		auto* OwnerColt = Cast<ABasicRevolver>(Owner->RightHand->GetConfirmedFirearm());
		auto* ObserverColt = Cast<ABasicRevolver>(Observer->RightHand->GetConfirmedFirearm());
		if (!Colt || !OwnerColt || !ObserverColt)
			return false;
		auto* Mesh = CastChecked<USkeletalMeshComponent>(Colt->GetRootComponent());
		auto* OwnerPoint = OwnerColt->FindComponentByClass<URevolverEjectorPoint>();
		auto* ServerPoint = Colt->FindComponentByClass<URevolverEjectorPoint>();
		auto* ObserverPoint = ObserverColt->FindComponentByClass<URevolverEjectorPoint>();
		if (!Test.TestTrue(TEXT("Every peer resolves the ejector"), OwnerPoint && ServerPoint && ObserverPoint))
			return true;
		if (Stage == 1)
		{
			for (ABasicRevolver* Peer : {Colt, OwnerColt, ObserverColt})
				for (const FName Name : {FName(TEXT("Chamber02")), FName(TEXT("Chamber04"))})
				{
					const auto* Chamber = FindObjectFast<UColtChamber>(Peer, Name);
					const auto* Round = Chamber ? Chamber->GetSeatedCartridge() : nullptr;
					if (!Round || Round->IsLive() != (Name == TEXT("Chamber02")))
						return false;
				}
			FPacketSimulationSettings Lag;
			Lag.PktIncomingLagMin = 45;
			Lag.PktIncomingLagMax = 140;
			Lag.PktIncomingLoss = 5;
			for (UWorld* World : {ServerWorld, Clients[0], Clients[1]})
				World->GetNetDriver()->SetPacketSimulationSettings(Lag);
			TiltColtForLoading(*Colt, *Server->RightHand);
			TiltColtForLoading(*OwnerColt, *Owner->RightHand);
			TiltColtForLoading(*ObserverColt, *Observer->RightHand);
			Owner->RightHand->ReloadAction();
			++Stage;
			return false;
		}
		if (Stage == 2)
		{
			if (!ServerPoint->IsInteractionEnabled() || !OwnerPoint->IsInteractionEnabled() || !ObserverPoint->IsInteractionEnabled())
				return false;
			if (bTilt)
			{
				// Give both delayed clients time to observe the in-flight visuals.
				FindFProperty<FFloatProperty>(Class, TEXT("SlideTimeAtThreshold"))->SetPropertyValue_InContainer(Colt, .85f);
				const FQuat Original = Colt->GetActorQuat();
				SetColtTilt(*Colt, 75.);
				Colt->Tick(.02f);
				Colt->SetActorRotation(Original, ETeleportType::TeleportPhysics);
			}
			else
				Owner->LeftHand->RequestInteraction(OwnerPoint);
			++Stage;
			return false;
		}
		if (Stage == 3 && bTilt)
		{
			for (ABasicRevolver* Peer : {Colt, OwnerColt, ObserverColt})
				for (const FName Name : {FName(TEXT("Chamber02")), FName(TEXT("Chamber04"))})
				{
					const auto* Slot = FindObjectFast<UColtChamber>(Peer, Name);
					const auto* Round = Slot ? Slot->GetSeatedCartridge() : nullptr;
					if (!Round || Slot->GetSlideProgress() <= 0.f)
						return false;
					const auto* Visual = Round->FindComponentByClass<UStaticMeshComponent>();
					const bool bCasing = Visual->GetStaticMesh() == Peer->GetSpentCasingMesh();
					const double Distance = SlideDistance(*Slot, *Round);
					if (bCasing != (Name == TEXT("Chamber04")) || Distance <= 0. || Distance >= Visual->GetStaticMesh()->GetBoundingBox().Max.X)
						return false;
				}
			++Stage;
			return false;
		}
		if (Stage == 3)
		{
			if (!ServerPoint->GetAttachmentState().IsWeld || !Owner->LeftHand->IsWeldedTo(OwnerPoint)
				|| !Observer->LeftHand->IsWeldedTo(ObserverPoint))
				return false;
			const auto* Property = FindFProperty<FStructProperty>(ABasicRevolver::StaticClass(), TEXT("EjectorSlider"));
			const double End = Property->ContainerPtrToValuePtr<FRevolverSliderSettings>(Colt)->Travel * Mesh->GetComponentScale().X;
			SetEjectorTravel(*Mesh, End);
			Colt->Tick(0.f);
			Colt->Tick(0.f);
			Test.TestEqual(TEXT("Repeated endpoint on authority creates just one casing"), CountCasings(*ServerWorld), 1);
			++Stage;
			return false;
		}
		for (ABasicRevolver* Peer : {Colt, OwnerColt, ObserverColt})
		{
			UWorld* World = Peer->GetWorld();
			if (CountCasings(*World) != 1)
				return false;
			auto* LiveChamber = FindObjectFast<UColtChamber>(Peer, TEXT("Chamber02"));
			auto* SpentChamber = FindObjectFast<UColtChamber>(Peer, TEXT("Chamber04"));
			TActorIterator<AColtCartridge> Round(World);
			if (!Round || !Round->IsLive() || Round->GetMountParent() || !Round->IsFreeForInteraction()
				|| !LiveChamber || !SpentChamber || LiveChamber->GetRequestedInteractionPoint() || SpentChamber->GetRequestedInteractionPoint())
				return false;
			if (Stage == 4)
			{
				TActorIterator<AColtSpentCasing> Casing(World);
				if (FVector::DistSquared(Round->GetActorLocation(), LiveChamber->GetComponentLocation()) < FMath::Square(4.)
					|| !Casing || FVector::DistSquared(Casing->GetActorLocation(), SpentChamber->GetComponentLocation()) < FMath::Square(4.))
					return false;
			}
			++Round;
			if (Round)
			{
				Test.AddError(TEXT("A peer has a duplicate or a surviving spent cartridge"));
				return true;
			}
		}
		if (Stage == 4)
		{
			Owner->LeftHand->RequestInteraction(OwnerPoint);
			Mesh->GetBodyInstance(TEXT("Crane"))->SetBodyTransform(SliderHomeWorld(*Mesh, TEXT("CraneClosed")), ETeleportType::TeleportPhysics);
			Colt->Tick(0.f);
			FinishAt = Now + 1.;
			++Stage;
			return false;
		}
		if (Now < FinishAt || Colt->IsCylinderOpen() || OwnerColt->IsCylinderOpen() || ObserverColt->IsCylinderOpen())
			return false;
		Test.TestTrue(TEXT("Closing and a delayed grab leave the ejector released on all three peers"),
			!Server->LeftHand->GetRequestedInteractionPoint() && !Owner->LeftHand->GetRequestedInteractionPoint()
			&& !Observer->LeftHand->GetRequestedInteractionPoint());
		return true;
	};
	FAutomationTestFramework::Get().EnqueueLatentCommand(MakeShared<FFunctionLatentCommand>(MoveTemp(Check)));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	FAutomationTestFramework::Get().EnqueueLatentCommand(MakeShared<FFunctionLatentCommand>([Settings]() { return !GEditor->PlayWorld; }));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FColtEjectionNetworkPIETest, "VRShooter.Interaction.Firearm.ColtEjectionNetworkPIE",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FColtEjectionNetworkPIETest::RunTest(const FString& Parameters)
{
	return RunColtEjectionPIE(*this, false);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FColtTiltReleaseNetworkPIETest, "VRShooter.Interaction.Firearm.ColtTiltReleaseNetworkPIE",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FColtTiltReleaseNetworkPIETest::RunTest(const FString& Parameters)
{
	return RunColtEjectionPIE(*this, true);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FColtAnalogFiringNetworkPIETest, "VRShooter.Interaction.Firearm.ColtFiringNetworkPIE",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FColtAnalogFiringNetworkPIETest::RunTest(const FString& Parameters)
{
	UClass* Class = ColtLoadingClass();
	if (!TestNotNull(TEXT("Colt Blueprint for PIE"), Class))
		return false;
	UWorld* Map = FAutomationEditorCommonUtils::CreateNewMap();
	Map->GetWorldSettings()->DefaultGameMode = ARechargeTestGameMode::StaticClass();
	auto Settings = MakeShared<FScopedPIESettings>(PIE_ListenServer, 3);
	const double Deadline = FPlatformTime::Seconds() + 45.;
	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	auto Check = [this, Class, Deadline, Stage = 0, bSawBlend = false, EndWait = 0.]() mutable
	{
		const double Now = FPlatformTime::Seconds();
		if (Now > Deadline)
		{
			AddError(FString::Printf(TEXT("Variable-latency Colt test timed out at stage %d"), Stage));
			return true;
		}
		UWorld* ServerWorld = nullptr;
		TArray<UWorld*, TInlineAllocator<2>> Clients;
		for (const FWorldContext& Context : GEngine->GetWorldContexts())
		{
			UWorld* World = Context.World();
			if (Context.WorldType != EWorldType::PIE || !World || !World->HasBegunPlay())
				continue;
			if (World->GetNetMode() == NM_ListenServer)
				ServerWorld = World;
			else if (World->GetNetMode() == NM_Client)
				Clients.Add(World);
		}
		if (!ServerWorld || Clients.Num() != 2 || !Clients[0]->GetFirstPlayerController())
			return false;
		auto* Owner = Cast<ARechargeTestPawn>(Clients[0]->GetFirstPlayerController()->GetPawn());
		if (!Owner || !Owner->GetPlayerState())
			return false;
		const int32 Id = Owner->GetPlayerState()->GetPlayerId();
		auto* Server = FindPlayer(*ServerWorld, Id);
		auto* Observer = FindPlayer(*Clients[1], Id);
		if (!Server || !Observer || !Server->GetController())
			return false;
		if (Stage == 0)
		{
			FActorSpawnParameters Params;
			Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
			auto* Colt = ServerWorld->SpawnActor<ABasicRevolver>(Class, Server->GetActorLocation() + FVector(150., 0., 70.),
				FRotator::ZeroRotator, Params);
			if (!TestTrue(TEXT("Authority Colt has two live test cartridges"), Colt
				&& LoadTestChamber(*Colt, TEXT("Chamber02")) && LoadTestChamber(*Colt, TEXT("Chamber03"))))
				return true;
			GripInstant(*Server->RightHand, *Colt);
			++Stage;
			return false;
		}
		TActorIterator<ABasicRevolver> Authority(ServerWorld);
		TActorIterator<ABasicRevolver> Replica(Clients[0]);
		TActorIterator<ABasicRevolver> Observed(Clients[1]);
		if (!Authority || !Replica || !Observed)
			return false;
		auto Sample = [Owner](float Pressure, float Hammer = 0.f) { Owner->RightHand->AnalogActionInput(Pressure, Hammer, Hammer > 0.f); };
		if (Stage == 1)
		{
			if (!Owner->RightHand->HasAnalogActionGrip() || !Observer->RightHand->HasAnalogActionGrip())
				return false;
			FPacketSimulationSettings Lag;
			Lag.PktIncomingLagMin = 55;
			Lag.PktIncomingLagMax = 210;
			Lag.PktIncomingLoss = 5;
			for (UWorld* World : {ServerWorld, Clients[0], Clients[1]})
				World->GetNetDriver()->SetPacketSimulationSettings(Lag);
			AddInfo(TEXT("All three peers use 55–210 ms inbound delay and five percent inbound loss"));
			Sample(0.f);
			Sample(0.32f);
			TestTrue(TEXT("Owner responds to the pressure before server round trip"), Replica->GetMechanismPose().Trigger > 0.28f);
			++Stage;
			return false;
		}
		if (Stage == 2)
		{
			const float ObserverPressure = Observed->GetMechanismPose().Trigger;
			bSawBlend |= ObserverPressure > 0.01f && ObserverPressure < 0.29f;
			if (ObserverPressure < 0.299f)
				return false;
			TestTrue(TEXT("Simulated observer interpolated to the remote partial hold"), bSawBlend);
			TestTrue(TEXT("No shot and no index lock at a partial hold"), Authority->GetVirtualShots() == 0
				&& Authority->GetMechanismState().IndexedSteps == 0 && Authority->GetMechanismState().CylinderTravel > .5f);
			Sample(1.f);
			Sample(0.f);
			Sample(1.f);
			Sample(1.f, 1.f);
			Sample(1.f);
			++Stage;
			return false;
		}
		if (Stage == 3)
		{
			if (Observed->GetVirtualShots() < 2 || Observed->GetDryFireCount() < 1 || Replica->GetDryFireCount() < 1)
				return false;
			for (ABasicRevolver* Colt : {*Authority, *Replica, *Observed})
			{
				if (Colt->GetMechanismState().IndexedSteps != 2)
					return false;
				for (const FName Name : {FName(TEXT("Chamber02")), FName(TEXT("Chamber03"))})
				{
					const auto* Chamber = FindObjectFast<UColtChamber>(Colt, Name);
					const auto* Round = Chamber ? Chamber->GetSeatedCartridge() : nullptr;
					if (!Round || Round->IsLive())
						return false;
				}
				TestEqual(TEXT("Exactly two shots on every peer"), Colt->GetVirtualShots(), 2);
				TestEqual(TEXT("Exactly one manual dry click on every peer"), Colt->GetDryFireCount(), 1);
			}
			Sample(0.f);
			Sample(1.f);
			Server->RightHand->ForceRelease();
			EndWait = Now + 1.5;
			++Stage;
			return false;
		}
		if (Now < EndWait)
			return false;
		TestTrue(TEXT("Queued samples from the released grip do not index, fire or click"), Authority->GetMechanismState().IndexedSteps == 2
			&& Authority->GetVirtualShots() == 2 && Authority->GetDryFireCount() == 1);
		return true;
	};
	FAutomationTestFramework::Get().EnqueueLatentCommand(MakeShared<FFunctionLatentCommand>(MoveTemp(Check)));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	FAutomationTestFramework::Get().EnqueueLatentCommand(MakeShared<FFunctionLatentCommand>([Settings]() { return !GEditor->PlayWorld; }));
	return true;
}

#endif
