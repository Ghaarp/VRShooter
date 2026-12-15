// Fill out your copyright notice in the Description page of Project Settings.


#include "InteractiveSystem/Actor/InteractableActor.h"
#include "Components/PrimitiveComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "PhysicsEngine/BodyInstance.h"
#include "Components/CapsuleComponent.h"
#include "Engine/World.h"
#include "InteractiveSystem/Player/Component/HandSlot.h"
#include "InteractiveSystem/Component/InteractionPoint.h"
#include "InteractiveSystem/Component/ItemActionComponent.h"
#include "InteractiveSystem/Player/Component/ItemSlot.h"
#include "InteractiveSystem/Interface/InteractableMasterPoint.h"
#include "InteractiveSystem/Interface/InteractableSlavePoint.h"
#include "Net/UnrealNetwork.h"

namespace
{
void RefreshCapsuleQueryMask(AActor& Item)
{
	const auto Refresh = [](FBodyInstance* Body)
	{
		if (!Body)
			return;
		const FMaskFilter Mask = Body->GetMaskFilter();
		Body->SetMaskFilter(Body->IsInstanceSimulatingPhysics() ? Mask | InteractiveBodyQueryMask : Mask & ~InteractiveBodyQueryMask);
	};
	for (UPrimitiveComponent* Component : TInlineComponentArray<UPrimitiveComponent*>(&Item))
	{
		if (auto* Mesh = Cast<USkeletalMeshComponent>(Component))
		{
			for (FBodyInstance* Body : Mesh->Bodies)
				Refresh(Body);
		}
		else
			Refresh(Component->GetBodyInstance(NAME_None, false));
	}
}
}

FAttachmentSession::FAttachmentSession(IInteractableSlavePoint* InSlavePoint, IInteractableMasterPoint* InMasterPoint, const FTransform& ActorTransform)
	: bIsAttaching(true)
	, StartPointTransform(InSlavePoint->GetPointTransform())
	, PointRelativeTransform(StartPointTransform.GetRelativeTransform(ActorTransform))
	, StartActorScale(ActorTransform.GetScale3D())
	, SlavePoint(InSlavePoint)
	, MasterPoint(InMasterPoint)
{
}

// Sets default values
AInteractableActor::AInteractableActor()
{
 	// Set this actor to call Tick() every frame.  You can turn this off to improve performance if you don't need it.
	PrimaryActorTick.bCanEverTick = true;
	// Follow hand and skeletal socket transforms after physics and animation updates.
	PrimaryActorTick.TickGroup = TG_PostUpdateWork;
	bReplicates = true;
	ActionComponent = CreateDefaultSubobject<UItemActionComponent>(TEXT("ItemAction"));

}

// Called when the game starts or when spawned
void AInteractableActor::BeginPlay()
{
	Super::BeginPlay();
	RefreshCapsuleQueryMask(*this);
	// InteractionState owns attachment and local physics; a second root attachment
	// replication path could detach a newer binding when properties arrive out of order.
	if (GetRootComponent())
		GetRootComponent()->SetIsReplicated(false);
}

void AInteractableActor::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(AInteractableActor, LifecycleState);
	RESET_REPLIFETIME_CONDITION(AInteractableActor, AttachmentReplication, COND_Never);
}

void AInteractableActor::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	CallDetach();
	DetachAll();
	PlayerCollisionIgnores.Clear(*this);
	Super::EndPlay(EndPlayReason);
}

// Called every frame
void AInteractableActor::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);

	TInlineComponentArray<UInteractionPoint*> Points(this);
	for (UInteractionPoint* Point : Points)
		if (IsValid(Point))
			Point->ValidateConnection();
	AttachmentTick(DeltaTime);
	PlayerCollisionIgnores.RestoreSeparated(*this);
	RefreshCapsuleQueryMask(*this);
}

bool AInteractableActor::IsAttached() const
{
	for (const UInteractionPoint* Point : GetInteractionPoints())
		if (IsValid(Point) && Point->GetConnectionState().bIsConnected)
			return true;
	return false;
}

AInteractableActor* AInteractableActor::GetMountParent() const
{
	auto* Parent = Cast<AInteractableActor>(GetAttachParentActor());
	if (!Parent)
		return nullptr;
	for (UItemSlot* Slot : TInlineComponentArray<UItemSlot*>(Parent))
		if (Slot->GetInteractablePointType() == InteractablePointType::Mount && Slot->GetWeldedRoot() == GetRootComponent())
			return Parent;
	return nullptr;
}

TInlineComponentArray<UInteractionPoint*> AInteractableActor::GetInteractionPoints() const
{
	TInlineComponentArray<UInteractionPoint*> Points(this);
	if (GetMountParent())
	{
		Points.RemoveAll([](UInteractionPoint* Point) { return Point->GetInteractablePointType() == InteractablePointType::Hand; });
		return Points;
	}
	TArray<AActor*> MountedItems;
	GetAttachedActors(MountedItems);
	for (int32 Index = 0; Index < MountedItems.Num(); ++Index)
	{
		auto* Item = Cast<AInteractableActor>(MountedItems[Index]);
		if (!Item || !Item->GetMountParent())
			continue;
		for (UInteractionPoint* Point : TInlineComponentArray<UInteractionPoint*>(Item))
			if (Point->GetInteractablePointType() == InteractablePointType::Hand)
				Points.Add(Point);
		Item->GetAttachedActors(MountedItems, false);
	}
	return Points;
}

void AInteractableActor::Action_Implementation(const FItemActionArgs& Args)
{
}

void AInteractableActor::SecondaryAction_Implementation()
{
}

void AInteractableActor::DispatchAction(bool bSecondary, const FItemActionArgs& Args)
{
	if (bSecondary)
		SecondaryAction();
	else
		Action(Args);
}

void AInteractableActor::ActionInput_Implementation(const FItemActionInput& Input)
{
	if (Input.bJustPressed)
		ActionComponent->ExecuteAction(Input);
}

void AInteractableActor::RefreshGripOwner(const AInteractableActor& BindingActor)
{
	AActor* Holder = nullptr;
	for (const UInteractionPoint* Point : BindingActor.GetInteractionPoints())
	{
		const auto& State = Point->GetAttachmentState();
		if (State.BindingActor == &BindingActor
			&& IsValid(State.MasterPoint)
			&& State.MasterPoint->GetInteractablePointType() == InteractablePointType::Hand
			&& State.MasterPoint->GetRequestedInteractionPoint() == Point
			&& (this == &BindingActor || Point->GetOwner() == this))
		{
			Holder = State.MasterPoint->GetOwner();
			break;
		}
	}
	if (IsValid(Holder))
	{
		if (!OwnerBeforeGrip.IsSet())
			OwnerBeforeGrip.Emplace(GetOwner());
	}
	else if (OwnerBeforeGrip.IsSet())
	{
		Holder = OwnerBeforeGrip.GetValue().Get();
		OwnerBeforeGrip.Reset();
	}
	else
		return;

	if (GetOwner() != Holder)
	{
		SetOwner(Holder);
		ForceNetUpdate();
	}
}

void AInteractableActor::ReloadAction_Implementation()
{
}

IInteractableSlavePoint* AInteractableActor::GetMainPoint()
{
	TInlineComponentArray<UInteractionPoint*> Points(this);
	for (UInteractionPoint* Point : Points)
		if (IsValid(Point) && Point->IsInteractionEnabled() && Point->IsMainPoint())
			return Point;
	return nullptr;
}

bool AInteractableActor::IsFreeForInteraction() const
{
	if (IsAttaching() || IsAttached())
		return false;
	for (const UInteractionPoint* Point : GetInteractionPoints())
		if (IsValid(Point) && IsValid(Point->GetAttachmentState().MasterPoint))
			return false;
	return true;
}

void AInteractableActor::Attach(IInteractableSlavePoint* SlavePoint, IInteractableMasterPoint* MasterPoint, bool bIsInstant)
{
	if (IsAttaching() || !SlavePoint || !MasterPoint
		|| !IsValid(SlavePoint->_getUObject())
		|| !IsValid(MasterPoint->_getUObject())
		|| SlavePoint->GetPointOwner() != this
		|| !IsValid(MasterPoint->GetPointOwner())
		|| MasterPoint->GetPointOwner() == this
		|| !IsValid(GetRootComponent()))
		return;

	UInteractionPoint* Point = Cast<UInteractionPoint>(SlavePoint->_getUObject());
	if (!Point)
		return;

	if (bIsInstant)
	{
		if (Point->GetConnectionState().bIsConnected)
			return;
		CapturePhysicsState();
		AttachmentSession = FAttachmentSession(SlavePoint, MasterPoint, GetActorTransform());
		++AttachmentSerial;
		UpdateAttachmentCollision(false);
		// The first local binding (including late join) moves the item. Further
		// bindings move the hand so existing joints and the held item stay in place.
		const bool bAdditionalBinding = IsAttached();
		if (!bAdditionalBinding)
			UpdateAttachmentTransform(1.f);
		CompleteAttachment(bAdditionalBinding);
		return;
	}

	// Release the previous joint before moving the actor toward another hand.
	DetachAll();
	++AttachmentSerial;
	CapturePhysicsState();
	AttachmentSession = FAttachmentSession(SlavePoint, MasterPoint, GetActorTransform());
	UpdateAttachmentPhysics(false);

	TInlineComponentArray<UPrimitiveComponent*> Primitives(this);
	for (UPrimitiveComponent* Primitive : Primitives)
	{
		if (Primitive->IsSimulatingPhysics())
		{
			AttachmentSession.SimulatedComponents.Add(Primitive);
			Primitive->SetSimulatePhysics(false);
		}
	}
}

void AInteractableActor::AttachmentTick(float DeltaTime)
{
	if (!IsAttaching())
		return;

	IInteractableSlavePoint* SlavePoint = AttachmentSession.SlavePoint.Get();
	IInteractableMasterPoint* MasterPoint = AttachmentSession.MasterPoint.Get();
	if (!SlavePoint || !MasterPoint || !IsValid(GetRootComponent()) ||
		SlavePoint->GetPointOwner() != this || !IsValid(MasterPoint->GetPointOwner()))
	{
		ResetAttachment(true);
		return;
	}

	AttachmentSession.TimeElapsed += FMath::Max(DeltaTime, 0.f);
	UpdateAttachmentTransform(AttachmentProgress());

	if (AttachmentSession.TimeElapsed >= AttachmentTime)
		CompleteAttachment();
}

float AInteractableActor::AttachmentProgress() const
{
	return AttachmentTime > 0.f ? FMath::Clamp(AttachmentSession.TimeElapsed / AttachmentTime, 0.f, 1.f) : 1.f;
}

void AInteractableActor::UpdateAttachmentTransform(float Alpha)
{
	IInteractableMasterPoint* MasterPoint = AttachmentSession.MasterPoint.Get();
	const FTransform MasterTransform = MasterPoint->GetPointTransform();
	const FVector PointLocation = FMath::Lerp(AttachmentSession.StartPointTransform.GetLocation(), MasterTransform.GetLocation(), Alpha);
	const FQuat PointRotation = FQuat::Slerp(AttachmentSession.StartPointTransform.GetRotation(), MasterTransform.GetRotation(), Alpha).GetNormalized();
	const FVector TargetScale = OriginalActorScale.GetValue() * MasterPoint->GetAttachmentScaleRatio();
	const FVector ActorScale = FMath::Lerp(AttachmentSession.StartActorScale, TargetScale, Alpha);

	// Solve the actor transform from the desired point pose, including the scaled grip offset.
	const FQuat ActorRotation = (PointRotation * AttachmentSession.PointRelativeTransform.GetRotation().Inverse()).GetNormalized();
	const FVector ActorLocation = PointLocation - ActorRotation.RotateVector(ActorScale * AttachmentSession.PointRelativeTransform.GetLocation());
	SetActorTransform(FTransform(ActorRotation, ActorLocation, ActorScale), false, nullptr, ETeleportType::TeleportPhysics);
}

void AInteractableActor::CompleteAttachment(bool bTeleportMasterToSlave)
{
	// Both instant and interpolated attachment keep the session locked through Weld.
	IInteractableSlavePoint* SlavePoint = AttachmentSession.SlavePoint.Get();
	IInteractableMasterPoint* MasterPoint = AttachmentSession.MasterPoint.Get();
	const TWeakInterfacePtr<IInteractableSlavePoint> WeakSlave = SlavePoint;
	const TWeakInterfacePtr<IInteractableMasterPoint> WeakMaster = MasterPoint;
	const uint64 Serial = AttachmentSerial;
	const auto PhysicsBeforeWeld = OriginalPhysicsState;
	const auto ScaleBeforeWeld = OriginalActorScale;
	const bool bWelded = MasterPoint->Weld(SlavePoint, bTeleportMasterToSlave);
	if (Serial != AttachmentSerial || !WeakSlave.IsValid() || !WeakMaster.IsValid())
	{
		if (bWelded && WeakMaster.IsValid())
			WeakMaster->Unweld(WeakSlave.Get());
		if (Serial == AttachmentSerial)
			ResetAttachment(true);
		// A callback may restore/clear the snapshot before Weld finishes changing physics.
		if (!IsAttached() && !IsAttaching() && OriginalPhysicsState.IsEmpty())
		{
			OriginalPhysicsState = PhysicsBeforeWeld;
			OriginalActorScale = ScaleBeforeWeld;
		}
		UpdateAttachmentPhysics(!IsAttached() && !IsAttaching());
		return;
	}
	if (bWelded)
	{
		CastChecked<UInteractionPoint>(SlavePoint->_getUObject())->SetConnection(MasterPoint);
		if (MasterPoint->UsesPhysicsAttachment())
		{
			for (const TWeakObjectPtr<UPrimitiveComponent>& Primitive : AttachmentSession.SimulatedComponents)
				if (Primitive.IsValid() && !Primitive->IsSimulatingPhysics())
					Primitive->SetSimulatePhysics(true);
		}
		else if (UItemSlot* Slot = Cast<UItemSlot>(MasterPoint->_getUObject()))
			if (!Slot->IsInventorySlot())
				Slot->SuspendedBodies.Append(AttachmentSession.SimulatedComponents);
		UpdateAttachmentPhysics(false);
	}
	ResetAttachment(!bWelded);
}

void AInteractableActor::Detach(IInteractableSlavePoint* SlavePoint)
{
	if (IsAttaching() && AttachmentSession.SlavePoint.Get() == SlavePoint)
		ResetAttachment(true);
	if (SlavePoint)
		if (UInteractionPoint* Point = Cast<UInteractionPoint>(SlavePoint->_getUObject()))
			if (Point->GetPointOwner() == this)
				Point->ReleaseConnection();
	UpdateAttachmentPhysics(!IsAttached() && !IsAttaching());
}

void AInteractableActor::DetachAll()
{
	for (UInteractionPoint* Point : GetInteractionPoints())
		if (IsValid(Point))
			Point->Detach();
	if (IsAttaching())
		ResetAttachment(true);
}

void AInteractableActor::CallDetach()
{
	if (!HasAuthority())
		return;
	for (UInteractionPoint* Point : GetInteractionPoints())
		if (UItemSlot* Slot = Point->GetAttachmentState().MasterPoint)
			if (Slot->GetRequestedInteractionPoint() == Point)
				Slot->ForceRelease();
	DetachAll();
}

bool AInteractableActor::AcceptOwnership(uint32 Id)
{
	if (Id < AppliedOwnershipId)
		return false;
	if (Id > AppliedOwnershipId)
	{
		DetachAll();
		AppliedOwnershipId = Id;
	}
	return true;
}

void AInteractableActor::CapturePhysicsState()
{
	if (!OriginalActorScale.IsSet())
		OriginalActorScale = GetActorScale3D();
	if (!OriginalPhysicsState.IsEmpty())
		return;
	TInlineComponentArray<UPrimitiveComponent*> Primitives(this);
	for (UPrimitiveComponent* Primitive : Primitives)
		OriginalPhysicsState.Add({Primitive, Primitive->IsSimulatingPhysics(), Primitive->IsGravityEnabled(), Primitive->GetCollisionEnabled()});
}

void AInteractableActor::UpdateAttachmentPhysics(bool bRestoreOriginal)
{
	UpdateAttachmentCollision(bRestoreOriginal);
	if (bRestoreOriginal)
	{
		// Restore only after the last grip/session ends, including failure/cancellation.
		if (OriginalActorScale.IsSet())
		{
			SetActorScale3D(OriginalActorScale.GetValue());
			OriginalActorScale.Reset();
		}
		for (const FOriginalPhysicsState& State : OriginalPhysicsState)
			if (UPrimitiveComponent* Body = State.Body.Get())
			{
				if (Body->IsSimulatingPhysics() != State.bSimulating)
					Body->SetSimulatePhysics(State.bSimulating);
				Body->SetEnableGravity(State.bGravity);
			}
		OriginalPhysicsState.Reset();
		return;
	}
	TInlineComponentArray<UPrimitiveComponent*> Primitives(this);
	for (UPrimitiveComponent* Primitive : Primitives)
		Primitive->SetEnableGravity(false);
}

void AInteractableActor::ResetAttachment(bool bRestorePhysics)
{
	++AttachmentSerial;
	if (bRestorePhysics)
		for (const TWeakObjectPtr<UPrimitiveComponent>& Primitive : AttachmentSession.SimulatedComponents)
			if (Primitive.IsValid())
				Primitive->SetSimulatePhysics(true);

	AttachmentSession = FAttachmentSession();
	if (bRestorePhysics)
		UpdateAttachmentPhysics(!IsAttached());
}

void AInteractableActor::UpdateAttachmentCollision(bool bRestoreOriginal)
{
	TArray<UPrimitiveComponent*> Capsules;
	TArray<UPrimitiveComponent*> ContactBodies;
	bool bInventory = false;
	bool bMounted = false;
	auto AddMaster = [&](IInteractableMasterPoint* Master)
	{
		if (!Master || !IsValid(Master->GetPointOwner()))
			return;
		const UItemSlot* Slot = Cast<UItemSlot>(Master->_getUObject());
		bInventory |= Slot && Slot->IsInventorySlot();
		if (const UHandSlot* Hand = Cast<UHandSlot>(Slot))
			if (IsValid(Hand->GetPhysicalHand()))
				ContactBodies.AddUnique(Hand->GetPhysicalHand());
		if (Slot && Master->GetInteractablePointType() == InteractablePointType::Mount)
		{
			bMounted = true;
			if (auto* Carrier = Cast<UPrimitiveComponent>(Slot->GetOwner()->GetRootComponent()))
				ContactBodies.AddUnique(Carrier);
		}
		if (UCapsuleComponent* Capsule = Master->GetPointOwner()->FindComponentByClass<UCapsuleComponent>())
			Capsules.AddUnique(Capsule);
	};
	if (!bRestoreOriginal)
	{
		AddMaster(AttachmentSession.MasterPoint.Get());
		for (UInteractionPoint* Point : GetInteractionPoints())
			if (Point->GetConnectionState().bIsConnected)
				AddMaster(Point->GetConnectionState().MasterPoint.Get());
	}
	// The assembly's grips protect each mounted item, while its own master
	// still determines its collision mode and its contact with the carrier.
	if (const AInteractableActor* Parent = GetMountParent())
	{
		const AInteractableActor* Assembly = Parent;
		while (const AInteractableActor* Ancestor = Assembly->GetMountParent())
			Assembly = Ancestor;

		auto AddGrip = [&](IInteractableMasterPoint* Master)
		{
			if (Master && Master->GetInteractablePointType() == InteractablePointType::Hand)
				AddMaster(Master);
		};
		AddGrip(Assembly->AttachmentSession.MasterPoint.Get());
		for (UInteractionPoint* Point : Assembly->GetInteractionPoints())
			if (Point->GetConnectionState().bIsConnected)
				AddGrip(Point->GetConnectionState().MasterPoint.Get());
	}
	TArray<UPrimitiveComponent*, TInlineAllocator<4>> CollidableBodies;
	for (const FOriginalPhysicsState& State : OriginalPhysicsState)
		if (UPrimitiveComponent* Body = State.Body.Get())
		{
			// The item owns inventory suspension and restores it after collision is back.
			if ((bInventory || bMounted) && Body->IsSimulatingPhysics())
				Body->SetSimulatePhysics(false);
			ECollisionEnabled::Type Mode = State.CollisionEnabled;
			if (bInventory)
				Mode = ECollisionEnabled::NoCollision;
			else if (bMounted && Mode == ECollisionEnabled::QueryAndPhysics)
				Mode = ECollisionEnabled::QueryOnly;
			if (Body->GetCollisionEnabled() != Mode)
				Body->SetCollisionEnabled(Mode);
			if (State.CollisionEnabled != ECollisionEnabled::NoCollision)
				CollidableBodies.Add(Body);
		}
	PlayerCollisionIgnores.Update(*this, Capsules, ContactBodies, CollidableBodies);

	TArray<AActor*> AttachedActors;
	GetAttachedActors(AttachedActors);
	for (AActor* Actor : AttachedActors)
		if (auto* Item = Cast<AInteractableActor>(Actor); IsValid(Item) && Item->GetMountParent() == this)
			Item->UpdateAttachmentCollision(false);
}
