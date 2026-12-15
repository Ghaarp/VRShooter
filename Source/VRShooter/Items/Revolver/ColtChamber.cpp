#include "Items/Revolver/ColtChamber.h"

#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Items/Revolver/BasicRevolver.h"
#include "Items/Revolver/ColtCartridge.h"
#include "Net/UnrealNetwork.h"

void UColtChamber::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(UColtChamber, SlideProgress);
}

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
	auto* Cartridge = Anchor ? Cast<AColtCartridge>(Anchor->GetOwner()) : nullptr;
	if (!Cartridge || Cartridge->GetRechargeAttachmentPoint(*this) != Anchor)
		return false;
	const FTransform Offset = Anchor->GetComponentTransform().GetRelativeTransform(Root->GetComponentTransform());
	if (!Super::CreateWeld(SlavePoint, Root, bTeleportToSlave))
		return false;
	Root->SetRelativeTransform(Offset.Inverse());
	SeatedLocation = Root->GetRelativeLocation();
	if (const auto* Visual = Cartridge->FindComponentByClass<UStaticMeshComponent>())
		SeatedMesh = Visual->GetStaticMesh();
	// On a replica the chamber state can arrive before the item is attached.
	if (SlideProgress > 0.f)
		ApplySlide(*Cartridge);
	return true;
}

void UColtChamber::DestroyWeld()
{
	if (GetOwner()->HasAuthority())
		SlideProgress = 0.f;
	SeatedMesh = nullptr;
	Super::DestroyWeld();
}

void UColtChamber::OnRep_SlideProgress()
{
	if (AColtCartridge* Cartridge = GetSeatedCartridge())
		ApplySlide(*Cartridge);
}

bool UColtChamber::SetSlideProgress(float Progress)
{
	AColtCartridge* Cartridge = GetSeatedCartridge();
	if (!Cartridge)
		return true;
	SlideProgress = Progress;
	return ApplySlide(*Cartridge);
}

bool UColtChamber::ApplySlide(AColtCartridge& Cartridge)
{
	auto* Visual = Cartridge.FindComponentByClass<UStaticMeshComponent>();
	UStaticMesh* Mesh = SeatedMesh;
	if (SlideProgress > 0.f && !Cartridge.IsLive())
		Mesh = CastChecked<ABasicRevolver>(GetOwner())->GetSpentCasingMesh();
	if (!Visual || !Mesh || !SeatedMesh)
		return false;
	if (Visual->GetStaticMesh() != Mesh && !Visual->SetStaticMesh(Mesh))
		return false;
	// Both visuals share the insertion point as their origin in the socket frame.
	const double Travel = Mesh->GetBoundingBox().Max.X;
	if (Travel <= 0. || !FMath::IsFinite(Travel))
		return false;
	Cartridge.GetRootComponent()->SetRelativeLocation(SeatedLocation - FVector::ForwardVector * (SlideProgress * Travel));
	return true;
}

void UColtChamber::ServerRequestInteraction_Implementation(UInteractionPoint*, uint32)
{
	// Chamber reservations come from authoritative held-cartridge capture.
}
