// Fill out your copyright notice in the Description page of Project Settings.


#include "InteractiveSystem/Player/Component/HandSlot.h"

#include "Components/PrimitiveComponent.h"
#include "Components/MeshComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/World.h"
#include "InteractiveSystem/Actor/InteractableActor.h"
#include "InteractiveSystem/Component/InteractionPoint.h"
#include "InteractiveSystem/Component/ItemActionComponent.h"
#include "Player/VRPlayer.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Pawn.h"
#include "InteractiveSystem/Player/Component/GrabManager.h"
#include "InteractiveSystem/Player/Component/InventorySlot.h"
#include "InteractiveSystem/Player/Component/RechargeSlot.h"
#include "Items/Firearm/Firearm.h"
#include "PhysicsEngine/PhysicsConstraintComponent.h"
#include "PhysicsEngine/BodyInstance.h"
#include "Player/Component/IK/HandsIKHelper.h"
#include "Player/Component/IK/Interface/HandsIKCompatible.h"
#include "InteractiveSystem/Interface/InteractionMaster.h"

UHandSlot::UHandSlot()
{
	// Read the hand and body socket positions after physics and mesh updates.
	PrimaryComponentTick.TickGroup = TG_PostUpdateWork;
}

FTransform UHandSlot::GetPointTransform() const
{
	const AActor* Owner = GetOwner();
	const IHandsIKCompatible* IKOwner = Cast<IHandsIKCompatible>(Owner);
	const IInteractionMaster* Master = Cast<IInteractionMaster>(Owner);
	const UHandsIKHelper* IK = Owner ? Owner->FindComponentByClass<UHandsIKHelper>() : nullptr;
	const USkeletalMeshComponent* Mesh = Master ? Master->GetFullBodyMesh() : nullptr;
	const InteractablePointHand Hand = GetInteractablePointHand();
	if (IsValid(PhysicalHand)
		&& IKOwner
		&& IKOwner->IsTrackedIKEnabled()
		&& IK
		&& IK->HasBegunPlay()
		&& Mesh
		&& (Hand == InteractablePointHand::Left || Hand == InteractablePointHand::Right))
		return IK->GetHandTargetTransform(Hand == InteractablePointHand::Left) * Mesh->GetComponentTransform();
	return Super::GetPointTransform();
}

void UHandSlot::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	if (const APawn* Pawn = Cast<APawn>(GetOwner()); Pawn && !Pawn->IsLocallyControlled())
	{
		CachedInteractionResult = {};
		return;
	}
	CachedInteractionResult = FindPointForInteraction();
}

void UHandSlot::Grab()
{
	if (!IsHandFree())
		return;
	IInteractablePoint* Candidate = CachedInteractionResult.Point.Get();
	if (!Candidate
		|| !Candidate->IsInteractionEnabled()
		|| !IsValid(Candidate->GetPointOwner())
		|| !CanInteractWith(Candidate))
		return;
	if (URechargeSlot* Slot = Cast<URechargeSlot>(Candidate->_getUObject()))
	{
		if (CanReachInteractionPoint(Slot))
			ServerGrabFromRechargeSlot(Slot, GetOtherHandFirearm(), GetRequestRevision());
		return;
	}
	if (UInventorySlot* Slot = Cast<UInventorySlot>(Candidate->_getUObject()))
	{
		UInteractionPoint* Stored = Cast<UInteractionPoint>(Slot->GetRequestedInteractionPoint()->_getUObject());
		ServerGrabFromInventory(Slot, Slot->GetStoredMainPoint(), GetRequestRevision(),
			Slot->GetRequestRevision(), Stored->GetAttachmentState().AttachmentId);
		return;
	}
	if (UInteractionPoint* Point = Cast<UInteractionPoint>(Candidate->_getUObject()))
		RequestInteraction(Point);
}

void UHandSlot::ServerGrabFromRechargeSlot_Implementation(URechargeSlot* Source,
	AFirearm* ExpectedFirearm, uint32 ExpectedRevision)
{
	if (!IsValid(Source)
		|| !IsValid(ExpectedFirearm)
		|| ExpectedRevision != GetRequestRevision()
		|| !CanUseInteractionPoint(Source)
		|| GetOtherHandFirearm() != ExpectedFirearm)
		return;
	Source->Withdraw(*this, *ExpectedFirearm);
}

AFirearm* UHandSlot::GetConfirmedFirearm() const
{
	const auto* Point = Cast<UInteractionPoint>(GetWeldedPoint() ? GetWeldedPoint()->_getUObject() : nullptr);
	if (!IsValid(Point) || Point->GetAttachmentState().MasterPoint != this
		|| !Point->GetAttachmentState().IsWeld || !IsWeldedTo(Point))
		return nullptr;
	return Cast<AFirearm>(Point->GetPointOwner());
}

AFirearm* UHandSlot::GetOtherHandFirearm() const
{
	if (!IsValid(GetOwner()))
		return nullptr;
	const InteractablePointHand OtherSide = GetInteractablePointHand() == InteractablePointHand::Left
		? InteractablePointHand::Right : InteractablePointHand::Left;
	for (const UHandSlot* Hand : TInlineComponentArray<UHandSlot*>(GetOwner()))
		if (Hand != this && Hand->GetInteractablePointHand() == OtherSide)
			return Hand->GetConfirmedFirearm();
	return nullptr;
}

void UHandSlot::ServerGrabFromInventory_Implementation(UInventorySlot* Source, UInteractionPoint* MainPoint,
	uint32 ExpectedRevision, uint32 SourceRevision, uint32 SourceAttachmentId)
{
	if (!IsValid(Source)
		|| ExpectedRevision != GetRequestRevision()
		|| SourceRevision != Source->GetRequestRevision()
		|| !IsHandFree()
		|| !Source->IsInteractionEnabled()
		|| !CanInteractWith(Source)
		|| Source->GetStoredMainPoint() != MainPoint)
		return;
	UInteractionPoint* Stored = Cast<UInteractionPoint>(Source->GetRequestedInteractionPoint()->_getUObject());
	if (Stored->GetAttachmentState().AttachmentId != SourceAttachmentId)
		return;
	Source->ForceRelease();
	SetRequestedInteractionPoint(TScriptInterface<IInteractableSlavePoint>(MainPoint), true);
}

void UHandSlot::Release()
{
	UInteractionPoint* Source = Cast<UInteractionPoint>(GetRequestedInteractionPoint() ? GetRequestedInteractionPoint()->_getUObject() : nullptr);
	UInventorySlot* Target = Cast<UInventorySlot>(CachedInteractionResult.Point.GetObject());
	if (Source
		&& Target
		&& Source->GetAttachmentState().MasterPoint == this
		&& CanUseInteractionPoint(Target))
	{
		ServerReleaseToInventory(Target, Source, Source->GetAttachmentState().AttachmentId,
			GetRequestRevision(), Target->GetRequestRevision());
		return;
	}
	RequestInteraction(nullptr);
}

void UHandSlot::ActionInput(bool bHeld, float Pressure)
{
	if (!bHeld)
	{
		const auto Item = ActiveActionItem;
		const auto Point = ActiveActionPoint;
		ActiveActionItem.Reset();
		ActiveActionPoint.Reset();
		if (Item.IsValid() && Point.IsValid())
			Item->OnActionInputReleased(Point.Get(), ActiveActionAttachmentId);
		return;
	}
	IInteractableSlavePoint* HeldPoint = GetWeldedPoint();
	auto* Point = HeldPoint ? Cast<UInteractionPoint>(HeldPoint->_getUObject()) : nullptr;
	if (!IsValid(Point) || !IsWeldedTo(Point))
		return;
	bool bSecondary = false;
	AInteractableActor* Item = Point->GetActionTarget(bSecondary);
	const auto& State = Point->GetAttachmentState();
	if (!IsValid(Item)
		|| Item->GetOwner() != GetOwner()
		|| State.MasterPoint != this
		|| !State.IsWeld
		|| State.BindingActor != Point->GetPointOwner())
		return;
	if (!bSecondary && Item->UsesAnalogPrimaryAction())
		return;

	FItemActionInput Input;
	Input.Point = Point;
	Input.AttachmentId = State.AttachmentId;
	Input.bSecondary = bSecondary;
	Input.Pressure = Pressure;
	Input.bJustPressed = ActiveActionPoint != Point || ActiveActionAttachmentId != State.AttachmentId;
	ActiveActionPoint = Point;
	ActiveActionItem = Item;
	ActiveActionAttachmentId = State.AttachmentId;
	Item->ActionInput(Input);
}

bool UHandSlot::HasAnalogActionGrip() const
{
	const IInteractableSlavePoint* Held = GetWeldedPoint();
	auto* Point = Held ? Cast<UInteractionPoint>(Held->_getUObject()) : nullptr;
	const auto* Item = Point ? Cast<AInteractableActor>(Point->GetOwner()) : nullptr;
	return Item && Item->UsesAnalogPrimaryAction() && Point->IsMainPoint() && IsWeldedTo(Point)
		&& Item->GetActionComponent()->IsPrimaryActionGrip(Point, Point->GetAttachmentState().AttachmentId);
}

void UHandSlot::AnalogActionInput(float Pressure, float HammerPull, bool bManualGesture, bool bCanceled)
{
	if (!HasAnalogActionGrip())
		return;
	auto* Point = CastChecked<UInteractionPoint>(GetWeldedPoint()->_getUObject());
	FItemActionInput Input;
	Input.Point = Point;
	Input.AttachmentId = Point->GetAttachmentState().AttachmentId;
	Input.Pressure = Pressure;
	Input.HammerPull = HammerPull;
	Input.bManualGesture = bManualGesture;
	Input.bCanceled = bCanceled;
	CastChecked<AInteractableActor>(Point->GetOwner())->ActionInput(Input);
}

void UHandSlot::ReloadAction()
{
	if (IInteractableSlavePoint* Held = GetWeldedPoint())
		if (auto* Point = Cast<UInteractionPoint>(Held->_getUObject()); Point && Point->IsMainPoint() && IsWeldedTo(Point))
			ServerReloadAction(Point, Point->GetAttachmentState().AttachmentId);
}

void UHandSlot::ServerReloadAction_Implementation(UInteractionPoint* Point, uint32 AttachmentId)
{
	if (!IsValid(Point)
		|| !Point->IsMainPoint()
		|| GetRequestedInteractionPoint() != Point
		|| Point->GetAttachmentState().MasterPoint != this
		|| Point->GetAttachmentState().AttachmentId != AttachmentId
		|| !Point->GetAttachmentState().IsWeld)
		return;
	if (auto* Item = Cast<AInteractableActor>(Point->GetOwner()))
		Item->ReloadAction();
}

void UHandSlot::ServerReleaseToInventory_Implementation(UInventorySlot* Target, UInteractionPoint* SourcePoint,
	uint32 SourceAttachmentId, uint32 ExpectedRevision, uint32 TargetRevision)
{
	ReleaseToInventory(Target, SourcePoint, SourceAttachmentId, ExpectedRevision, TargetRevision);
}

UPrimitiveComponent* UHandSlot::GetWeldedBody() const
{
	return Cast<UPrimitiveComponent>(GetWeldedRoot());
}

bool UHandSlot::IsWeldValid() const
{
	const UPrimitiveComponent* Body = GetWeldedBody();
	return Body
		&& IsValid(WeldConstraint)
		&& Body->IsSimulatingPhysics(WeldConstraint->ConstraintInstance.ConstraintBone2)
		&& IsValid(PhysicalHand) 
		&& PhysicalHand->IsSimulatingPhysics() 
		&& WeldConstraint->ConstraintInstance.IsValidConstraintInstance();
}

bool UHandSlot::CreateWeld(IInteractableSlavePoint* SlavePoint, USceneComponent* Root, bool bTeleportToSlave)
{
	if (!IsValid(PhysicalHand)
		|| !PhysicalHand->IsSimulatingPhysics() 
		|| !IsValid(WeldConstraint) 
		|| (GetRequestedInteractionPoint() && GetRequestedInteractionPoint() != SlavePoint))
		return false;

	UPrimitiveComponent* Body = Cast<UPrimitiveComponent>(Root);
	const UInteractionPoint* Point = Cast<UInteractionPoint>(SlavePoint->_getUObject());
	const FName GripBone = Point && Point->GetOwner() == Root->GetOwner() ? Point->GripBodyBone : NAME_None;
	if (!Body || (!GripBone.IsNone() && !Body->IsA<USkeletalMeshComponent>()))
		return false;
	const FBodyInstance* GripBody = Body->GetBodyInstance(GripBone);
	if (!GripBody || !GripBody->IsValidBodyInstance())
		return false;

	const FTransform InitialHandTransform = PhysicalHand->GetComponentTransform();
	const FTransform WeldTransform = bTeleportToSlave ? SlavePoint->GetPointTransform() : GetPointTransform();
	if (bTeleportToSlave)
	{
		// Move the IK hand frame to the item without changing the tracking target.
		const FTransform GripInHand = GetPointTransform().GetRelativeTransform(InitialHandTransform);
		const FQuat HandRotation = (WeldTransform.GetRotation() * GripInHand.GetRotation().Inverse()).GetNormalized();
		const FVector HandLocation = WeldTransform.GetLocation() - HandRotation.RotateVector(InitialHandTransform.GetScale3D() * GripInHand.GetLocation());
		PhysicalHand->SetWorldLocationAndRotation(HandLocation, HandRotation, false, nullptr, ETeleportType::TeleportPhysics);
	}

	const bool bWasSimulating = Body->IsSimulatingPhysics();
	const bool bHadGravity = Body->IsGravityEnabled();
	Body->SetEnableGravity(false);
	Body->SetSimulatePhysics(true);
	WeldConstraint->SetWorldLocationAndRotation(WeldTransform.GetLocation(), WeldTransform.GetRotation());
	WeldConstraint->SetDisableCollision(true);
	WeldConstraint->SetConstrainedComponents(PhysicalHand, NAME_None, Body, GripBone);
	if (!Body->IsSimulatingPhysics(GripBone)
		|| !WeldConstraint->ConstraintInstance.IsValidConstraintInstance())
	{
		ReleaseConstraint();
		Body->SetSimulatePhysics(bWasSimulating);
		Body->SetEnableGravity(bHadGravity);
		if (bTeleportToSlave)
			PhysicalHand->SetWorldTransform(InitialHandTransform, false, nullptr, ETeleportType::TeleportPhysics);
		return false;
	}

	Body->WakeAllRigidBodies();
	PhysicalHand->WakeAllRigidBodies();
	return true;
}

void UHandSlot::DestroyWeld()
{
	ReleaseConstraint();
	if (UPrimitiveComponent* Body = GetWeldedBody())
		Body->SetEnableGravity(true);
}

void UHandSlot::ReleaseConstraint()
{
	if (IsValid(WeldConstraint))
	{
		WeldConstraint->BreakConstraint();
		// Passing null to SetConstrainedComponents does not clear existing endpoints.
		WeldConstraint->ComponentName2.ComponentName = NAME_None;
		WeldConstraint->OverrideComponent2.Reset();
	}
}

bool UHandSlot::CanUseInteractionPoint(IInteractablePoint* Point)
{
	return CanReachInteractionPoint(Point) && CanInteractWith(Point);
}

bool UHandSlot::CanReachInteractionPoint(IInteractablePoint* Point) const
{
	if (!Point || !IsValid(Point->_getUObject())
		|| Point == this
		|| !Point->IsInteractionEnabled()
		|| !IsValid(Point->GetPointOwner()))
		return false;
	
	const float Range = Point->GetInteractionRange();
	return Range > 0.f
		&& FVector::DistSquared(GetPointLocation(), Point->GetPointLocation()) < FMath::Square(static_cast<double>(Range));
}

bool UHandSlot::CanUseInventorySlot(UInventorySlot* Slot)
{
	if (!CanReachInteractionPoint(Slot))
		return false;
	if (IsHandFree())
		return CanInteractWith(Slot);
	const UInteractionPoint* Source = Cast<UInteractionPoint>(GetRequestedInteractionPoint()
		? GetRequestedInteractionPoint()->_getUObject() : nullptr);
	// A pending or shared grip cannot be stored by ReleaseToInventory.
	return IsValid(Source) && IsWeldedTo(Source) && Slot->FindDepositPoint(*this, *Source);
}

bool UHandSlot::GetInteractionRay(FVector& Start, FVector& End)
{
	if (!IsValid(PhysicalHand) || !PhysicalHand->IsRegistered())
		return false;
	const AVRPlayer* Player = Cast<AVRPlayer>(GetOwner());
	const float RayLength = Player ? Player->GetHandRayLength() : 150.f;
	if (RayLength <= 0.f)
		return false;
	const FRotator AngleOffset = Player ? Player->GetHandRayAngleOffset(GetInteractablePointHand()) : FRotator::ZeroRotator;
	Start = PhysicalHand->GetComponentLocation();
	End = Start + PhysicalHand->GetComponentQuat().RotateVector(AngleOffset.RotateVector(-FVector::UpVector)) * RayLength;
	return true;
}

FInteractionPointResult UHandSlot::FindPointForInteraction()
{
	FInteractionPointResult Result = FindPointByRange();
	if (!Result.Point.IsValid())
		Result = FindPointByRaycast();
	
	return Result;
}

FInteractionPointResult UHandSlot::FindPointByRange()
{
	FInteractionPointResult Result;
	
	const UGrabManager* Manager = GrabManager.Get();
	if (!IsValid(Manager))
		return Result;

	const FVector Origin = GetPointLocation();
	double ClosestDistanceSquared = TNumericLimits<double>::Max();
	for (const TWeakInterfacePtr<IInteractablePoint>& Candidate : Manager->GetNearbyInteractionPoints())
	{
		IInteractablePoint* Point = Candidate.Get();
		if (!Point 
			|| Point == this 
			|| !Point->IsInteractionEnabled() 
			|| !IsValid(Point->GetPointOwner()))
			continue;

		const double DistanceSquared = FVector::DistSquared(Origin, Point->GetPointLocation());
		const float Range = Point->GetInteractionRange();
		if (Range > 0.f 
			&& DistanceSquared < FMath::Square(static_cast<double>(Range)) 
			&& DistanceSquared < ClosestDistanceSquared
			&& CanInteractWith(Point))
		{
			ClosestDistanceSquared = DistanceSquared;
			Result.Point = Point;
			Result.bIsInventorySlot = Point->IsInventorySlot();
		}
	}
	
	return Result;
}

FInteractionPointResult UHandSlot::FindPointByRaycast()
{
	FInteractionPointResult Result;
	
	if(!IsHandFree())
		return Result;

	FVector Start, End;
	if (GetInteractionRay(Start, End))
	{
		FHitResult Hit;
		FCollisionQueryParams Params(SCENE_QUERY_STAT(HandInteractionRay), true, GetOwner());
		if (GetWorld()->LineTraceSingleByChannel(Hit, Start, End, ECC_Visibility, Params))
			if (AInteractableActor* Actor = Cast<AInteractableActor>(Hit.GetActor()))
				if ((Cast<UMeshComponent>(Hit.GetComponent()) || Hit.GetComponent() == Actor->GetRootComponent())
					&& Actor->IsFreeForInteraction())
				{
					IInteractableSlavePoint* MainPoint = Actor->GetMainPoint();
					if (MainPoint && MainPoint->IsInteractionEnabled()
						&& MainPoint->GetInteractionRange() > 0.f
						&& MainPoint->GetPointOwner() == Actor
						&& MainPoint->GetInteractablePointType() == GetInteractablePointType()
						&& MainPoint->SupportsHand(GetInteractablePointHand()))
						Result.Point = MainPoint;
				}
	}
	
	return Result;
}

bool UHandSlot::CanInteractWith(IInteractablePoint* Point)
{
	if (Point->GetInteractionRange() <= 0.f)
		return false;
	if (IsHandFree())
	{
		if (const URechargeSlot* Slot = Cast<URechargeSlot>(Point->_getUObject()))
		{
			const AFirearm* Firearm = GetOtherHandFirearm();
			return Slot->GetOwner() == GetOwner() && IsValid(Firearm) && Firearm->GetAmmoType() != EAmmoType::None;
		}
		if (UInventorySlot* Slot = Cast<UInventorySlot>(Point->_getUObject()))
		{
			UInteractionPoint* Main = Slot->GetStoredMainPoint();
			return Slot->GetOwner() == GetOwner()
				&& Slot->GetWorld() == GetWorld()
				&& Main
				&& Main->GetInteractionRange() > 0.f
				&& Main->GetInteractablePointType() == InteractablePointType::Hand
				&& Main->SupportsHand(GetInteractablePointHand());
		}
		if (const UInteractionPoint* NativePoint = Cast<UInteractionPoint>(Point->_getUObject()))
			if (!CanReserveInteractionPoint(NativePoint))
				return false;
		IInteractableSlavePoint* SlavePoint = Cast<IInteractableSlavePoint>(Point->_getUObject());
		return SlavePoint && SlavePoint->GetInteractablePointType() == InteractablePointType::Hand &&
			SlavePoint->SupportsHand(GetInteractablePointHand()) && !IsHeldByOtherHand(SlavePoint);
	}

	UInventorySlot* Slot = Cast<UInventorySlot>(Point->_getUObject());
	IInteractableSlavePoint* HeldPoint = GetWeldedPoint();
	if (!HeldPoint)
		HeldPoint = GetRequestedInteractionPoint();
	AActor* HeldOwner = HeldPoint ? HeldPoint->GetPointOwner() : nullptr;
	return Slot && Slot->FindStoragePoint(*this, HeldOwner);
}

bool UHandSlot::IsHeldByOtherHand(const IInteractableSlavePoint* Point) const
{
	if (!IsValid(GetOwner()))
		return false;

	// Compare the exact point, not the item, and inspect only this player's hands.
	TInlineComponentArray<UHandSlot*> Hands(GetOwner());
	for (const UHandSlot* Hand : Hands)
		if (IsValid(Hand) && Hand != this &&
			(Hand->IsWeldedTo(Point) || Hand->GetRequestedInteractionPoint() == Point))
			return true;
	return false;
}

void UHandSlot::SetGrabManager(UGrabManager* InGrabManager)
{
	if (InGrabManager && InGrabManager->GetOwner() != GetOwner())
		return;
	if (GrabManager.Get() == InGrabManager)
		return;
	CachedInteractionResult = FInteractionPointResult();
	if (GrabManager.IsValid())
		RemoveTickPrerequisiteComponent(GrabManager.Get());
	GrabManager = InGrabManager;
	if (GrabManager.IsValid())
		AddTickPrerequisiteComponent(GrabManager.Get());
}

void UHandSlot::SetPhysicalHand(UPrimitiveComponent* InPhysicalHand)
{
	if (PhysicalHand != InPhysicalHand)
	{
		Unweld(GetWeldedPoint());
		CachedInteractionResult = FInteractionPointResult();
	}
	PhysicalHand = InPhysicalHand;
}

void UHandSlot::BeginPlay()
{
	Super::BeginPlay();

	AActor* Owner = GetOwner();
	if (Owner)
		SetGrabManager(Owner->FindComponentByClass<UGrabManager>());
	if (!Owner || !IsValid(PhysicalHand) || PhysicalHand->GetOwner() != Owner)
	{
		UE_LOG(LogTemp, Warning, TEXT("%s: a physical hand on the owning VR player is required."), *GetPathName());
		return;
	}

	// Replace legacy body-mesh/socket parenting while keeping authored local offsets.
	AttachToComponent(PhysicalHand, FAttachmentTransformRules::KeepRelativeTransform);

	const FName ConstraintName = MakeUniqueObjectName(Owner, UPhysicsConstraintComponent::StaticClass(),
		FName(*(GetName() + TEXT("_WeldConstraint"))));
	WeldConstraint = NewObject<UPhysicsConstraintComponent>(Owner, ConstraintName, RF_Transient);
	WeldConstraint->SetupAttachment(PhysicalHand);
	WeldConstraint->SetLinearXLimit(ELinearConstraintMotion::LCM_Locked, 0.f);
	WeldConstraint->SetLinearYLimit(ELinearConstraintMotion::LCM_Locked, 0.f);
	WeldConstraint->SetLinearZLimit(ELinearConstraintMotion::LCM_Locked, 0.f);
	WeldConstraint->SetAngularSwing1Limit(EAngularConstraintMotion::ACM_Locked, 0.f);
	WeldConstraint->SetAngularSwing2Limit(EAngularConstraintMotion::ACM_Locked, 0.f);
	WeldConstraint->SetAngularTwistLimit(EAngularConstraintMotion::ACM_Locked, 0.f);
	WeldConstraint->RegisterComponent();

	// Store the default endpoint after registration without creating a joint to the world.
	// Future welding must supply component 2 before initializing the constraint.
	WeldConstraint->ComponentName1.ComponentName = PhysicalHand->GetFName();
	WeldConstraint->OverrideComponent1 = PhysicalHand;

}

void UHandSlot::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	SetGrabManager(nullptr);
	Super::EndPlay(EndPlayReason);
	if (IsValid(WeldConstraint))
	{
		WeldConstraint->DestroyComponent();
	}
	WeldConstraint = nullptr;

}
