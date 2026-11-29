#include "Items/Revolver/ColtChamber.h"

#include "Components/SkeletalMeshComponent.h"
#include "Items/Revolver/BasicRevolver.h"
#include "Items/Revolver/ColtCartridge.h"

bool UColtChamber::IsInteractionEnabled() const
{
	const auto* CylinderMesh = Cast<USkeletalMeshComponent>(GetAttachParent());
	const FName Socket = GetSocketName();
	return Super::IsInteractionEnabled() && IsValid(CylinderMesh) && !Socket.IsNone()
		&& GetAttachSocketName() == Socket && CylinderMesh->GetSocketBoneName(Socket) == TEXT("Cylinder");
}

bool UColtChamber::HasAccess() const
{
	const auto* Revolver = Cast<ABasicRevolver>(GetOwner());
	return IsInteractionEnabled() && Revolver && Revolver->AreChambersExposed();
}

AColtCartridge* UColtChamber::GetSeatedCartridge() const
{
	const IInteractableSlavePoint* Point = GetRequestedInteractionPoint();
	return Point && IsWeldedTo(Point) ? Cast<AColtCartridge>(Point->GetPointOwner()) : nullptr;
}

TOptional<double> UColtChamber::GetCaptureDistanceSquared(const UInteractionPoint& Anchor) const
{
	const auto* Cartridge = Cast<AColtCartridge>(Anchor.GetOwner());
	FVector Nose;
	if (!HasAccess() || !Cartridge || !Cartridge->GetNosePosition(Nose))
		return {};
	const FVector Direction = GetComponentQuat().GetForwardVector();
	if (FVector::DotProduct(Direction, Anchor.GetComponentQuat().GetForwardVector()) < FMath::Cos(FMath::DegreesToRadians(CaptureAngle)))
		return {};
	const FVector Local = GetComponentTransform().InverseTransformPosition(Nose);
	if (FMath::Abs(Local.X) > CaptureDepth || FVector2D(Local.Y, Local.Z).SquaredLength() > FMath::Square(CaptureRadius))
		return {};
	return FVector::DistSquared(Nose, GetComponentLocation());
}

bool UColtChamber::CreateWeld(IInteractableSlavePoint* SlavePoint, USceneComponent* Root, bool bTeleportToSlave)
{
	auto* Anchor = Cast<UInteractionPoint>(SlavePoint->_getUObject());
	const auto* Cartridge = Anchor ? Cast<AColtCartridge>(Anchor->GetOwner()) : nullptr;
	if (!Cartridge || Cartridge->GetRechargeAttachmentPoint(*this) != Anchor)
		return false;
	const FTransform Offset = Anchor->GetComponentTransform().GetRelativeTransform(Root->GetComponentTransform());
	if (!Super::CreateWeld(SlavePoint, Root, bTeleportToSlave))
		return false;
	Root->SetRelativeTransform(Offset.Inverse());
	return true;
}

void UColtChamber::ServerRequestInteraction_Implementation(UInteractionPoint*, uint32)
{
	// Chamber reservations come from authoritative held-cartridge capture.
}
