#include "Items/Revolver/BasicRevolver.h"

#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMeshSocket.h"
#include "Engine/World.h"
#include "Items/Revolver/ColtCartridge.h"
#include "Items/Revolver/ColtChamber.h"
#include "Kismet/GameplayStatics.h"
#include "Sound/SoundBase.h"

namespace
{
constexpr double RevolverSampleInterval = 1. / 20.;

void ClearMechanism(FRevolverMechanismState& State, bool bNeedsRest)
{
	const uint32 Index = State.IndexedSteps;
	const uint32 Generation = State.ReloadGeneration;
	State = {};
	State.IndexedSteps = Index;
	State.ReloadGeneration = Generation;
	State.bNeedsRest = bNeedsRest;
}

double ChamberAngle(const FVector& Radial, const FVector& Reference)
{
	return FMath::RadiansToDegrees(FMath::Atan2(FVector::CrossProduct(Radial, Reference).X, FVector::DotProduct(Radial, Reference)));
}
}

bool ABasicRevolver::ConfigureFiring()
{
	if (!ReloadMesh || !GetShootComponent() || !(Threshold >= 0.f && Threshold < 100.f)
		|| !(CylinderLockThreshold > 0.f && CylinderLockThreshold < HammerCockThreshold
			&& HammerCockThreshold < FireThreshold && FireThreshold <= 1.f))
		return false;
	const USkeletalMesh* Mesh = ReloadMesh->GetSkeletalMeshAsset();
	const auto* Muzzle = ReloadMesh->GetSocketByName(GetShootComponent()->GetMuzzleSocketName());
	if (!Mesh || !Muzzle)
		return false;
	const FReferenceSkeleton& Bones = Mesh->GetRefSkeleton();
	const int32 CylinderIndex = Bones.FindBoneIndex(TEXT("Cylinder"));
	const int32 MuzzleIndex = Bones.FindBoneIndex(Muzzle->BoneName);
	if (CylinderIndex == INDEX_NONE || MuzzleIndex == INDEX_NONE)
		return false;
	const FTransform Cylinder = Bones.GetBoneAbsoluteTransform(CylinderIndex);
	FVector Bore = Cylinder.InverseTransformPosition((Muzzle->GetSocketLocalTransform()
		* Bones.GetBoneAbsoluteTransform(MuzzleIndex)).GetLocation());
	Bore.X = 0.;
	if (!Bore.Normalize())
		return false;

	struct FChamberBinding
	{
		UColtChamber* Chamber;
		FVector Radial;
		double Angle;
	};
	TArray<FChamberBinding, TInlineAllocator<6>> Bindings;
	for (UColtChamber* Chamber : TInlineComponentArray<UColtChamber*>(this))
	{
		const auto* Socket = ReloadMesh->GetSocketByName(Chamber->GetAttachSocketName());
		if (Chamber->GetAttachParent() != ReloadMesh || !Socket || Socket->BoneName != TEXT("Cylinder"))
			return false;
		FVector Radial = Socket->GetSocketLocalTransform().GetLocation();
		Radial.X = 0.;
		if (!Radial.Normalize())
			return false;
		Bindings.Add({Chamber, Radial, FMath::Abs(ChamberAngle(Radial, Bore))});
	}
	if (Bindings.Num() < 2)
		return false;
	Bindings.Sort([](const auto& A, const auto& B) { return A.Angle < B.Angle; });
	const FVector Home = Bindings[0].Radial;
	for (auto& Binding : Bindings)
	{
		const double Angle = ChamberAngle(Binding.Radial, Home);
		Binding.Angle = Angle < 0. ? Angle + 360. : Angle;
	}
	Bindings.Sort([](const auto& A, const auto& B) { return A.Angle < B.Angle; });
	for (const auto& Binding : Bindings)
	{
		if (!ChamberAngles.IsEmpty() && FMath::IsNearlyEqual(ChamberAngles.Last(), float(Binding.Angle)))
			return false;
		ChamberOrder.Add(Binding.Chamber);
		ChamberAngles.Add(Binding.Angle);
	}
	return true;
}

bool ABasicRevolver::IsFiringGrip(UInteractionPoint* Point, uint32 AttachmentId) const
{
	return Point && Point->GetOwner() == this && Point->IsMainPoint()
		&& GetActionComponent()->IsPrimaryActionGrip(Point, AttachmentId);
}

float ABasicRevolver::NormalizeTrigger(float Pressure) const
{
	const float Trim = Threshold / 200.f;
	if (Pressure <= Trim)
		return 0.f;
	if (Pressure >= 1.f - Trim)
		return 1.f;
	return (Pressure - Trim) / (1.f - 2.f * Trim);
}

void ABasicRevolver::ActionInput_Implementation(const FItemActionInput& Input)
{
	if (Input.bSecondary)
	{
		Super::ActionInput_Implementation(Input);
		return;
	}
	if (!bFiringConfigured || (!HasAuthority() && !HasLocalNetOwner()) || !IsFiringGrip(Input.Point, Input.AttachmentId)
		|| !FMath::IsFinite(Input.Pressure) || !FMath::IsFinite(Input.HammerPull))
		return;

	const bool bNewGrip = FiringGrip != Input.Point || FiringAttachmentId != Input.AttachmentId;
	if (bNewGrip)
	{
		FiringGrip = Input.Point;
		FiringAttachmentId = Input.AttachmentId;
		PredictedMechanism = Mechanism;
		ClearMechanism(PredictedMechanism, true);
		if (HasAuthority())
			ClearMechanism(Mechanism, true);
		LastLocalSample = {};
		LastSentSample = {};
		PendingTriggerPeak = 0.f;
	}

	FRevolverInputSample Sample;
	Sample.Trigger = NormalizeTrigger(Input.Pressure);
	Sample.bManual = Input.bManualGesture && Input.HammerPull > 0.f;
	Sample.HammerPull = Sample.bManual ? FMath::Clamp(Input.HammerPull, 0.f, 1.f) : 0.f;
	Sample.bCanceled = Input.bCanceled;
	Sample.ReloadGeneration = Mechanism.ReloadGeneration;
	if (HasAuthority())
	{
		if (bNewGrip || Sample.Trigger != LastLocalSample.Trigger || Sample.HammerPull != LastLocalSample.HammerPull
			|| Sample.bManual != LastLocalSample.bManual || Sample.bCanceled)
			CommitMechanismInput(Sample);
		LastLocalSample = Sample;
		return;
	}

	AdvanceMechanism(PredictedMechanism, Sample);
	PendingTriggerPeak = FMath::Max(PendingTriggerPeak, Sample.Trigger);
	const auto Crosses = [](float Before, float After, float Stage) { return (Before >= Stage) != (After >= Stage); };
	const bool bTransition = bNewGrip || Sample.bCanceled || Sample.ReloadGeneration != LastSentSample.ReloadGeneration
		|| (LastLocalSample.Trigger == 0.f) != (Sample.Trigger == 0.f)
		|| Crosses(LastLocalSample.Trigger, Sample.Trigger, CylinderLockThreshold)
		|| Crosses(LastLocalSample.Trigger, Sample.Trigger, HammerCockThreshold)
		|| Crosses(LastLocalSample.Trigger, Sample.Trigger, FireThreshold)
		|| Crosses(LastLocalSample.HammerPull, Sample.HammerPull, HammerCockThreshold)
		|| Sample.bManual != LastLocalSample.bManual;
	LastLocalSample = Sample;
	const double Now = GetWorld()->GetTimeSeconds();
	const bool bMotionChanged = Sample.Trigger != LastSentSample.Trigger || Sample.HammerPull != LastSentSample.HammerPull
		|| PendingTriggerPeak > LastSentSample.Trigger;
	if (bTransition || (bMotionChanged && Now - LastInputSendTime >= RevolverSampleInterval))
	{
		Sample.PeakTrigger = PendingTriggerPeak;
		LastSentSample = Sample;
		LastInputSendTime = Now;
		PendingTriggerPeak = 0.f;
		ServerMechanismInput(Input.Point, Input.AttachmentId, Sample);
	}
}

void ABasicRevolver::ServerMechanismInput_Implementation(UInteractionPoint* Point, uint32 AttachmentId, FRevolverInputSample Sample)
{
	if (!bFiringConfigured || !IsFiringGrip(Point, AttachmentId) || Sample.ReloadGeneration != Mechanism.ReloadGeneration
		|| !FMath::IsFinite(Sample.Trigger) || !FMath::IsFinite(Sample.HammerPull) || !FMath::IsFinite(Sample.PeakTrigger))
		return;
	if (FiringGrip != Point || FiringAttachmentId != AttachmentId)
	{
		FiringGrip = Point;
		FiringAttachmentId = AttachmentId;
		ClearMechanism(Mechanism, true);
		Sample.PeakTrigger = 0.f;
	}
	Sample.Trigger = FMath::Clamp(Sample.Trigger, 0.f, 1.f);
	Sample.HammerPull = Sample.bManual ? FMath::Clamp(Sample.HammerPull, 0.f, 1.f) : 0.f;
	// Batched peaks preserve partial rotation only. Threshold crossings travel as their own ordered samples.
	Sample.PeakTrigger = FMath::Clamp(Sample.PeakTrigger, 0.f, CylinderLockThreshold - UE_KINDA_SMALL_NUMBER);
	CommitMechanismInput(Sample);
}

bool ABasicRevolver::AdvanceMechanism(FRevolverMechanismState& State, const FRevolverInputSample& Sample) const
{
	const bool bAtRest = Sample.Trigger == 0.f && !Sample.bManual;
	if (bCylinderOpen || Sample.bCanceled || State.bNeedsRest)
	{
		ClearMechanism(State, !bAtRest);
		return false;
	}

	const bool bWasAtFire = State.Trigger >= FireThreshold;
	const bool bAtFire = Sample.Trigger >= FireThreshold;
	State.Trigger = Sample.Trigger;
	const bool bRearmed = State.Trigger == 0.f && State.bCycleFired;
	if (bRearmed)
	{
		State.bIndexed = false;
		State.bCycleFired = false;
	}
	if (!State.bIndexed)
	{
		if (State.Trigger >= CylinderLockThreshold)
		{
			++State.IndexedSteps;
			State.CylinderTravel = 0.f;
			State.bIndexed = true;
		}
		else if (!bRearmed)
			State.CylinderTravel = FMath::Max(State.CylinderTravel, FMath::Max(State.Trigger, Sample.PeakTrigger) / CylinderLockThreshold);
	}

	const bool bManualRelease = State.bManualArmed && !Sample.bManual;
	State.bManualConsumed &= Sample.bManual;
	State.bManualArmed = Sample.bManual && !State.bManualConsumed && (State.bManualArmed || Sample.HammerPull >= HammerCockThreshold);
	const float Auto = bTriggerCocksHammer && !State.bCycleFired ? State.Trigger / HammerCockThreshold : 0.f;
	const float Manual = State.bManualConsumed ? 0.f : Sample.HammerPull / HammerCockThreshold;
	const float Cock = FMath::Min(1.f, FMath::Max(Auto, Manual));
	if (!bAtFire && Cock >= 1.f)
		State.bHammerLatched = true;
	if (bAtFire && State.bIndexed && ((bWasAtFire && bManualRelease)
		|| (!bWasAtFire && (State.bHammerLatched || Auto >= 1.f || bManualRelease))))
	{
		State.bCycleFired = true;
		State.bHammerLatched = false;
		State.bManualArmed = false;
		State.bManualConsumed = Sample.bManual;
		State.Hammer = 0.f;
		return true;
	}
	State.Hammer = State.bHammerLatched || (bAtFire && State.bManualArmed) ? 1.f : Cock;
	return false;
}

void ABasicRevolver::CommitMechanismInput(const FRevolverInputSample& Sample)
{
	if (AdvanceMechanism(Mechanism, Sample))
	{
		FItemActionArgs Args;
		const auto* Chamber = GetIndexedChamber();
		auto* Cartridge = Chamber ? Chamber->GetSeatedCartridge() : nullptr;
		const bool bLiveShot = Cartridge && Cartridge->IsLive() && GetShootComponent()->ConfirmMechanismShot(Args);
		if (bLiveShot)
			Cartridge->MarkSpent();
		MulticastHammerFall(bLiveShot, Args);
	}
	ForceNetUpdate();
}

void ABasicRevolver::MulticastHammerFall_Implementation(bool bLiveShot, const FItemActionArgs& Args)
{
	if (bLiveShot)
		GetShootComponent()->PlayMechanismShot(Args);
	else
	{
		++DryFireCount;
		if (DryFireSound)
			UGameplayStatics::PlaySoundAtLocation(this, DryFireSound, GetActorLocation());
		OnDryFire();
	}
}

void ABasicRevolver::ResetFiringForOpen()
{
	if (HasAuthority())
	{
		++Mechanism.ReloadGeneration;
		ClearMechanism(Mechanism, Mechanism.Trigger > 0.f || Mechanism.bManualArmed);
	}
	ClearMechanism(PredictedMechanism, LastLocalSample.Trigger > 0.f || LastLocalSample.bManual);
	PendingTriggerPeak = 0.f;
}

void ABasicRevolver::TickFiring(float DeltaSeconds)
{
	if (FiringAttachmentId && !IsFiringGrip(FiringGrip.Get(), FiringAttachmentId))
	{
		FiringGrip.Reset();
		FiringAttachmentId = 0;
		ClearMechanism(PredictedMechanism, true);
		if (HasAuthority())
		{
			ClearMechanism(Mechanism, true);
			ForceNetUpdate();
		}
		else
			OnRep_Mechanism();
	}
	if (HasAuthority())
		return;
	if (HasLocalNetOwner() && FiringGrip.IsValid())
	{
		ObservedPose = MakeMechanismPose(PredictedMechanism);
		return;
	}
	ObserverElapsed += DeltaSeconds;
	const float Alpha = ObserverSmoothingTime > 0.f ? FMath::Min(ObserverElapsed / ObserverSmoothingTime, 1.f) : 1.f;
	ObservedPose.Trigger = FMath::Lerp(ObserverStart.Trigger, ObserverTarget.Trigger, Alpha);
	ObservedPose.Hammer = FMath::Lerp(ObserverStart.Hammer, ObserverTarget.Hammer, Alpha);
	ObservedPose.CylinderDegrees = FMath::Lerp(ObserverStart.CylinderDegrees, ObserverTarget.CylinderDegrees, Alpha);
}

void ABasicRevolver::OnRep_Mechanism()
{
	if (PredictedMechanism.ReloadGeneration != Mechanism.ReloadGeneration)
	{
		PredictedMechanism = Mechanism;
		PendingTriggerPeak = 0.f;
	}
	ObserverStart = ObservedPose;
	ObserverTarget = MakeMechanismPose(Mechanism);
	ObserverElapsed = 0.f;
}

FRevolverMechanismPose ABasicRevolver::MakeMechanismPose(const FRevolverMechanismState& State) const
{
	if (ChamberAngles.IsEmpty())
		return {};
	const uint32 Count = ChamberAngles.Num();
	const uint32 Index = State.IndexedSteps % Count;
	const float Start = ChamberAngles[Index];
	const float End = Index + 1 < Count ? ChamberAngles[Index + 1] : 360.f;
	const float Angle = (State.IndexedSteps / Count) * 360.f + FMath::Lerp(Start, End, State.CylinderTravel);
	return { State.Trigger, State.Hammer, Angle };
}

FRevolverMechanismPose ABasicRevolver::GetMechanismPose() const
{
	if (HasAuthority())
		return MakeMechanismPose(Mechanism);
	return HasLocalNetOwner() && FiringGrip.IsValid() ? MakeMechanismPose(PredictedMechanism) : ObservedPose;
}

UColtChamber* ABasicRevolver::GetIndexedChamber() const
{
	return bFiringConfigured ? ChamberOrder[Mechanism.IndexedSteps % ChamberOrder.Num()].Get() : nullptr;
}

bool ABasicRevolver::HasChamberedRound() const
{
	const auto* Chamber = GetIndexedChamber();
	const auto* Cartridge = Chamber ? Chamber->GetSeatedCartridge() : nullptr;
	return Cartridge && Cartridge->IsLive();
}

bool ABasicRevolver::CanFire() const
{
	return !bCylinderOpen && HasChamberedRound();
}
