#include "Items/Revolver/ColtCartridge.h"

#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Items/Firearm/Firearm.h"
#include "Items/Revolver/ColtChamber.h"
#include "Net/UnrealNetwork.h"
#include "PhysicsEngine/BodyInstance.h"

bool UColtCartridgeGrip::IsInteractionEnabled() const
{
	const auto* Cartridge = Cast<AColtCartridge>(GetOwner());
	return Super::IsInteractionEnabled() && Cartridge && !Cartridge->HasChamberReservation();
}

AColtCartridge::AColtCartridge()
{
	ActorType = InteractionActorType::OneHanded;
}

void AColtCartridge::PostInitializeComponents()
{
	Super::PostInitializeComponents();
	Grip = FindComponentByClass<UColtCartridgeGrip>();
	for (UInteractionPoint* Point : TInlineComponentArray<UInteractionPoint*>(this))
		if (Point->GetInteractablePointType() == InteractablePointType::Mount)
		{
			InsertionPoint = Point;
			break;
		}
	const auto* Mesh = FindComponentByClass<UStaticMeshComponent>();
	if (Mesh && Mesh->GetStaticMesh())
		NoseLength = Mesh->GetStaticMesh()->GetBoundingBox().Max.X;
}

void AColtCartridge::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (HasAuthority() && IsReplicatingMovement() && !IsFreeForInteraction())
		SetReplicateMovement(false);
	if (RoundsRemaining == 1 && IsValid(Grip) && IsValid(InsertionPoint))
		AFirearm::TrySeatHeldRecharge(*this, *Grip, *InsertionPoint);
}

void AColtCartridge::LaunchFromChamber(const FTransform& SeatedPose, const FVector& Velocity, const FVector& AngularVelocity)
{
	check(HasAuthority());
	SetActorLocationAndRotation(SeatedPose.GetLocation(), SeatedPose.GetRotation(), false, nullptr, ETeleportType::TeleportPhysics);
	if (auto* Primitive = Cast<UPrimitiveComponent>(GetRootComponent()))
		if (FBodyInstance* Body = Primitive->GetBodyInstance())
		{
			Body->SetLinearVelocity(Velocity, false);
			Body->SetAngularVelocityInRadians(AngularVelocity, false);
		}
	SetReplicateMovement(true);
	ForceNetUpdate();
}

void AColtCartridge::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(AColtCartridge, RoundsRemaining);
	DOREPLIFETIME(AColtCartridge, bSpent);
}

void AColtCartridge::MarkSpent()
{
	if (HasAuthority() && IsLive())
	{
		bSpent = true;
		RoundsRemaining = 0;
		ForceNetUpdate();
	}
}

bool AColtCartridge::SetRoundsRemaining(int32 Rounds)
{
	if (!HasAuthority() || bSpent || Rounds < 0 || Rounds > GetCapacity())
		return false;
	RoundsRemaining = Rounds;
	ForceNetUpdate();
	return true;
}

UInteractionPoint* AColtCartridge::GetRechargeAttachmentPoint(UItemSlot& Target) const
{
	if (Target.GetInteractablePointType() == InteractablePointType::Hand)
		return IsValid(Grip) && Grip->SupportsHand(Target.GetInteractablePointHand()) ? Grip.Get() : nullptr;
	return Target.IsA<UColtChamber>() ? InsertionPoint.Get() : nullptr;
}

bool AColtCartridge::RequestRechargeAttachment(UItemSlot& Target, bool bInstant)
{
	if (const auto* Chamber = Cast<UColtChamber>(&Target))
		if (RoundsRemaining != 1 || !Chamber->HasAccess())
			return false;
	return IRecharger::RequestRechargeAttachment(Target, bInstant);
}

bool AColtCartridge::GetNosePosition(FVector& Position) const
{
	if (!IsValid(InsertionPoint) || NoseLength <= 0.)
		return false;
	Position = InsertionPoint->GetComponentTransform().TransformPosition(FVector(NoseLength, 0., 0.));
	return true;
}

bool AColtCartridge::HasChamberReservation() const
{
	return IsValid(InsertionPoint) && IsValid(InsertionPoint->GetAttachmentState().MasterPoint);
}
