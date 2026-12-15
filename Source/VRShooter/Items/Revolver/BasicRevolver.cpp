#include "Items/Revolver/BasicRevolver.h"

#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMeshSocket.h"
#include "InteractiveSystem/Player/Component/ItemSlot.h"
#include "Net/UnrealNetwork.h"
#include "PhysicsEngine/BodyInstance.h"
#include "PhysicsEngine/BodySetup.h"

namespace
{
const FName FrameBone(TEXT("Frame1"));
const FName SliderBone(TEXT("Recoil"));
const FName CraneBone(TEXT("Crane"));
const FName EjectorBone(TEXT("Ejector"));
const FName SliderConstraint(TEXT("RecoilConstraint"));
const FName CraneConstraint(TEXT("CraneConstraint"));
const FName EjectorConstraint(TEXT("EjectorConstraint"));
const FName RecoilSocket(TEXT("RecoilSocket"));
const FName EjectorSocket(TEXT("EjectorSocket"));

bool ReadLandmark(const USkeletalMeshComponent& Mesh, FName Name, FName ParentBone, FTransform& LocalPose)
{
	const USkeletalMeshSocket* Socket = Mesh.GetSocketByName(Name);
	if (!Socket || Socket->BoneName != ParentBone)
		return false;
	LocalPose = Socket->GetSocketLocalTransform();
	return LocalPose.IsValid();
}

FTransform ScaleLocation(FTransform Pose, double Scale)
{
	Pose.ScaleTranslation(FVector(Scale));
	return Pose;
}

void MoveWithFrame(FBodyInstance& Body, const FBodyInstance& Frame, const FTransform& Pose)
{
	Body.SetBodyTransform(Pose, ETeleportType::TeleportPhysics);
	Body.SetLinearVelocity(Frame.GetUnrealWorldVelocityAtPoint(Body.GetCOMPosition()), false);
	Body.SetAngularVelocityInRadians(Frame.GetUnrealWorldAngularVelocityInRadians(), false);
}

bool IsSliderConfigured(const FConstraintInstance& Joint, const FRevolverSliderSettings& Settings)
{
	return Settings.Travel > UE_SMALL_NUMBER && Settings.SpringStiffness > 0.f && Settings.SpringDamping >= 0.f
		&& Joint.GetLinearXMotion() == LCM_Limited
		&& Joint.GetLinearYMotion() == LCM_Locked && Joint.GetLinearZMotion() == LCM_Locked
		&& Joint.GetAngularTwistMotion() == ACM_Locked
		&& Joint.GetAngularSwing1Motion() == ACM_Locked && Joint.GetAngularSwing2Motion() == ACM_Locked;
}

bool IsSliderHeld(const UInteractionPoint& Point)
{
	const FInteractionAttachmentState& Grip = Point.GetAttachmentState();
	return Grip.IsWeld && Grip.BindingActor == Point.GetOwner() && IsValid(Grip.MasterPoint)
		&& Grip.MasterPoint->GetRequestedInteractionPoint() == &Point;
}

void ReleaseSliderGrip(UInteractionPoint* Point)
{
	if (IsValid(Point))
		if (UItemSlot* Slot = Point->GetAttachmentState().MasterPoint; IsValid(Slot) && Slot->GetRequestedInteractionPoint() == Point)
			Slot->ForceRelease();
}

double SliderFraction(const FBodyInstance& Body, const FTransform& Home, double Travel)
{
	return Home.InverseTransformPositionNoScale(Body.GetUnrealWorldTransform().GetLocation()).X / Travel;
}
}

bool URevolverRecoilPoint::IsInteractionEnabled() const
{
	const auto* Revolver = Cast<ABasicRevolver>(GetOwner());
	return Super::IsInteractionEnabled() && Revolver && Revolver->CanGripRecoil();
}

bool URevolverEjectorPoint::IsInteractionEnabled() const
{
	const auto* Revolver = Cast<ABasicRevolver>(GetOwner());
	return Super::IsInteractionEnabled() && Revolver && Revolver->CanGripEjector();
}

void ABasicRevolver::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(ABasicRevolver, bCylinderOpen);
	DOREPLIFETIME(ABasicRevolver, bEjectorAvailable);
	DOREPLIFETIME(ABasicRevolver, Mechanism);
}

void ABasicRevolver::BeginPlay()
{
	Super::BeginPlay();
	ReloadMesh = Cast<USkeletalMeshComponent>(GetRootComponent());
	bFiringConfigured = ConfigureFiring();
	if (!HasAuthority() && bFiringConfigured)
	{
		ObservedPose = MakeMechanismPose(Mechanism);
		ObserverStart = ObserverTarget = ObservedPose;
	}
	RecoilPoint = FindComponentByClass<URevolverRecoilPoint>();
	EjectorPoint = FindComponentByClass<URevolverEjectorPoint>();
	FReloadPhysics Physics;
	bReloadConfigured = ReadReloadPhysics(Physics) && ConfigureReload(Physics);
	if (!bReloadConfigured)
	{
		if (Physics.SliderJoint)
			Lock(*Physics.SliderJoint);
		if (Physics.CraneJoint)
			Lock(*Physics.CraneJoint);
		if (Physics.EjectorJoint)
			Lock(*Physics.EjectorJoint);
		if (RecoilPoint || Physics.SliderJoint || Physics.CraneJoint)
			UE_LOG(LogTemp, Warning, TEXT("%s: invalid revolver reload bindings or settings"), *GetPathName());
		return;
	}
	SetSliderLocked(Physics, true);
	bEjectorConfigured = ConfigureEjector(Physics);
	if (bEjectorConfigured)
		SetAxialSliderLocked(EjectorMechanism, EjectorSlider, *Physics.Ejector, *Physics.Crane, *Physics.EjectorJoint, Physics.Scale, true);
	else if (EjectorPoint || Physics.EjectorJoint)
	{
		if (Physics.EjectorJoint)
			Lock(*Physics.EjectorJoint);
		UE_LOG(LogTemp, Warning, TEXT("%s: invalid revolver ejector bindings or settings"), *GetPathName());
	}
	ApplyCylinderState(Physics, bCylinderOpen);
	AppliedScale = Physics.Scale;
}

bool ABasicRevolver::ReadReloadPhysics(FReloadPhysics& Physics) const
{
	if (!IsValid(ReloadMesh))
		return false;
	Physics.Frame = ReloadMesh->GetBodyInstance(FrameBone);
	Physics.Slider = ReloadMesh->GetBodyInstance(SliderBone);
	Physics.Crane = ReloadMesh->GetBodyInstance(CraneBone);
	Physics.Ejector = ReloadMesh->GetBodyInstance(EjectorBone);
	Physics.SliderJoint = ReloadMesh->FindConstraintInstance(SliderConstraint);
	Physics.CraneJoint = ReloadMesh->FindConstraintInstance(CraneConstraint);
	Physics.EjectorJoint = ReloadMesh->FindConstraintInstance(EjectorConstraint);
	const FVector ComponentScale = ReloadMesh->GetComponentScale();
	Physics.Scale = ComponentScale.X;
	return Physics.Frame && Physics.Frame->IsInstanceSimulatingPhysics()
		&& Physics.Slider && Physics.Slider->IsInstanceSimulatingPhysics()
		&& Physics.Crane && Physics.Crane->IsInstanceSimulatingPhysics()
		&& Physics.SliderJoint && Physics.SliderJoint->IsValidConstraintInstance()
		&& Physics.CraneJoint && Physics.CraneJoint->IsValidConstraintInstance()
		&& Physics.Scale > UE_SMALL_NUMBER && ComponentScale.IsUniform();
}

bool ABasicRevolver::ConfigureReload(const FReloadPhysics& Physics)
{
	if (!IsValid(RecoilPoint)
		|| RecoilPoint->GetAttachParent() != ReloadMesh
		|| RecoilPoint->GetAttachSocketName() != RecoilSocket
		|| ReloadMesh->GetSocketBoneName(RecoilSocket) != SliderBone
		|| RecoilPoint->GripBodyBone != SliderBone
		|| Physics.SliderJoint->ConstraintBone1 != SliderBone
		|| Physics.SliderJoint->ConstraintBone2 != FrameBone
		|| Physics.CraneJoint->ConstraintBone1 != CraneBone
		|| Physics.CraneJoint->ConstraintBone2 != FrameBone
		|| !ReadLandmark(*ReloadMesh, TEXT("RecoilHome"), FrameBone, RecoilMechanism.Home)
		|| !ReadLandmark(*ReloadMesh, TEXT("CraneClosed"), FrameBone, CraneClosed)
		|| !IsSliderConfigured(*Physics.SliderJoint, RecoilSlider))
		return false;

	if (SliderEndTolerance <= 0.f || SliderEndTolerance >= 0.5f
		|| CraneLatchAngle <= 0.f || CraneClearAngle <= CraneLatchAngle
		|| HalfStrokeDuration <= 0.f || OpeningAngularVelocity <= 0.f)
		return false;

	RecoilMechanism.UnlockedProfile = Physics.SliderJoint->ProfileInstance;
	CraneUnlockedProfile = Physics.CraneJoint->ProfileInstance;
	CraneUnlockedFrame = Physics.CraneJoint->GetRefFrame(EConstraintFrame::Frame2);
	const FQuat RangeCenter = CraneClosed.GetRotation().Inverse() * CraneUnlockedFrame.GetRotation();
	CraneOpeningSign = FMath::Sign(RangeCenter.GetTwistAngle(FVector::ForwardVector));
	return CraneUnlockedProfile.TwistLimit.TwistMotion == ACM_Limited;
}

bool ABasicRevolver::ConfigureEjector(const FReloadPhysics& Physics)
{
	if (!IsValid(EjectorPoint)
		|| EjectorPoint->GetAttachParent() != ReloadMesh
		|| EjectorPoint->GetAttachSocketName() != EjectorSocket
		|| ReloadMesh->GetSocketBoneName(EjectorSocket) != EjectorBone
		|| EjectorPoint->GripBodyBone != EjectorBone
		|| !Physics.Ejector || !Physics.Ejector->IsInstanceSimulatingPhysics()
		|| !Physics.EjectorJoint || !Physics.EjectorJoint->IsValidConstraintInstance()
		|| Physics.EjectorJoint->ConstraintBone1 != EjectorBone
		|| Physics.EjectorJoint->ConstraintBone2 != CraneBone
		|| !ReadLandmark(*ReloadMesh, TEXT("EjectorHome"), CraneBone, EjectorMechanism.Home)
		|| !IsSliderConfigured(*Physics.EjectorJoint, EjectorSlider))
		return false;
	EjectorMechanism.UnlockedProfile = Physics.EjectorJoint->ProfileInstance;
	return true;
}

void ABasicRevolver::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	TickFiring(DeltaSeconds);
	FReloadPhysics Physics;
	if (!bReloadConfigured)
		return;
	if (!IsValid(RecoilPoint) || !ReadReloadPhysics(Physics))
	{
		Stroke = EStroke::Idle;
		AppliedScale = 0.;
		SetEjectorAvailable(false);
		CancelChamberSlides();
		return;
	}
	const bool bScaleChanged = !FMath::IsNearlyEqual(AppliedScale, Physics.Scale);
	if (bScaleChanged || Physics.SliderJoint->GetLinearXMotion() != (RecoilMechanism.bLocked ? LCM_Locked : LCM_Limited))
		SetSliderLocked(Physics, RecoilMechanism.bLocked);
	if (bScaleChanged
		|| bAppliedCylinderOpen != bCylinderOpen
		|| Physics.CraneJoint->GetAngularTwistMotion() != (bCylinderOpen ? ACM_Limited : ACM_Locked))
	{
		ApplyCylinderState(Physics, bCylinderOpen && !bAppliedCylinderOpen);
	}
	AppliedScale = Physics.Scale;
	UpdateSlider(Physics, DeltaSeconds);
	if (HasAuthority() && bCylinderOpen)
		UpdateCylinder(Physics);
	if (bCylinderOpen
		&& DeltaSeconds > 0.f
		&& CraneOpeningTorque > 0.f
		&& FMath::IsFinite(CraneOpeningTorque))
	{
		const FVector Torque = GetCraneOpeningAxis(Physics.Frame->GetUnrealWorldTransform().GetRotation()) * CraneOpeningTorque;
		Physics.Crane->AddTorqueInRadians(Torque);
		Physics.Frame->AddTorqueInRadians(-Torque);
	}
	const bool bExposed = HasAuthority() && AreChambersExposed();
	const bool bManualEjection = UpdateEjector(Physics, bScaleChanged, bExposed);
	if (bExposed)
		UpdateChamberContents(Physics, DeltaSeconds, bManualEjection);
	else
		CancelChamberSlides();
	// A grip change or rebuilt mesh physics can reset per-body gravity.
	if (bCylinderOpen)
		ReloadMesh->SetEnableBodyGravity(true, CraneBone);
}

void ABasicRevolver::SetSliderLocked(const FReloadPhysics& Physics, bool bLocked)
{
	SetAxialSliderLocked(RecoilMechanism, RecoilSlider, *Physics.Slider, *Physics.Frame, *Physics.SliderJoint,
		Physics.Scale, bLocked, Stroke == EStroke::Idle);
}

void ABasicRevolver::SetAxialSliderLocked(FAxialSlider& Slider, const FRevolverSliderSettings& Settings, FBodyInstance& Body,
	FBodyInstance& Parent, FConstraintInstance& Joint, double Scale, bool bLocked, bool bSpring)
{
	Slider.bLocked = bLocked;
	FTransform ParentFrame = ScaleLocation(Slider.Home, Scale);
	if (bLocked)
	{
		MoveWithFrame(Body, Parent, ParentFrame * Parent.GetUnrealWorldTransform());
		Lock(Joint);
		Joint.SetRefFrame(EConstraintFrame::Frame2, ParentFrame);
		return;
	}

	const double HalfTravel = Settings.Travel * Scale * 0.5;
	ParentFrame.AddToTranslation(ParentFrame.GetUnitAxis(EAxis::X) * HalfTravel);
	FConstraintProfileProperties Profile = Slider.UnlockedProfile;
	Profile.LinearLimit.Limit = HalfTravel / (Joint.bScaleLinearLimits ? Joint.GetLastKnownScale() : 1.f);
	Profile.LinearDrive.PositionTarget = FVector(-HalfTravel, 0., 0.);
	Profile.LinearDrive.SetLinearPositionDrive(bSpring, false, false);
	Profile.LinearDrive.XDrive.Stiffness = Settings.SpringStiffness;
	Profile.LinearDrive.XDrive.Damping = Settings.SpringDamping;
	Joint.SetRefFrame(EConstraintFrame::Frame2, ParentFrame);
	Unlock(Joint, Profile);
	Body.WakeInstance();
}

void ABasicRevolver::UpdateSlider(const FReloadPhysics& Physics, float DeltaSeconds)
{
	const FTransform FramePose = Physics.Frame->GetUnrealWorldTransform();
	FTransform Home = ScaleLocation(RecoilMechanism.Home, Physics.Scale) * FramePose;
	const double Travel = RecoilSlider.Travel * Physics.Scale;
	if (Stroke != EStroke::Idle)
	{
		if (RecoilMechanism.bLocked || (Stroke == EStroke::Forward && StrokeElapsed == 0.f))
			SetSliderLocked(Physics, false);
		StrokeElapsed += DeltaSeconds;
		const float Alpha = FMath::Min(StrokeElapsed / HalfStrokeDuration, 1.f);
		Home.AddToTranslation(Home.GetUnitAxis(EAxis::X) * Travel * (Stroke == EStroke::Forward ? Alpha : 1.f - Alpha));
		MoveWithFrame(*Physics.Slider, *Physics.Frame, Home);
		if (Alpha < 1.f)
			return;
		StrokeElapsed = 0.f;
		if (Stroke == EStroke::Forward)
		{
			Stroke = EStroke::Return;
			OpenCylinder(Physics);
		}
		else
		{
			Stroke = EStroke::Idle;
			SetSliderLocked(Physics, true);
		}
		return;
	}

	const bool bHeld = CanGripRecoil() && IsSliderHeld(*RecoilPoint);
	if (bHeld && RecoilMechanism.bLocked)
		SetSliderLocked(Physics, false);
	if (RecoilMechanism.bLocked)
		return;

	const double Fraction = SliderFraction(*Physics.Slider, Home, Travel);
	if (!bHeld && Fraction <= SliderEndTolerance)
		SetSliderLocked(Physics, true);
	else if (bHeld && Fraction >= 1. - SliderEndTolerance)
		OpenCylinder(Physics);
}

bool ABasicRevolver::CanGripEjector() const
{
	return bEjectorConfigured && IsValid(EjectorPoint) && bCylinderOpen && bEjectorAvailable
		&& (!HasAuthority() || AreChambersExposed());
}

void ABasicRevolver::SetEjectorAvailable(bool bAvailable)
{
	if (HasAuthority() && bEjectorAvailable != bAvailable)
	{
		bEjectorAvailable = bAvailable;
		if (!bAvailable)
		{
			bEjectorArmed = false;
			ReleaseSliderGrip(EjectorPoint);
		}
		ForceNetUpdate();
	}
}

bool ABasicRevolver::UpdateEjector(const FReloadPhysics& Physics, bool bScaleChanged, bool bExposed)
{
	const bool bReady = bEjectorConfigured && IsValid(EjectorPoint)
		&& Physics.Ejector && Physics.Ejector->IsInstanceSimulatingPhysics()
		&& Physics.EjectorJoint && Physics.EjectorJoint->IsValidConstraintInstance();
	if (HasAuthority())
		SetEjectorAvailable(bReady && bExposed);
	if (!bReady)
		return false;

	const bool bHeld = bEjectorAvailable && bCylinderOpen && IsSliderHeld(*EjectorPoint);
	const FTransform Home = ScaleLocation(EjectorMechanism.Home, Physics.Scale) * Physics.Crane->GetUnrealWorldTransform();
	const double Fraction = SliderFraction(*Physics.Ejector, Home, EjectorSlider.Travel * Physics.Scale);
	const bool bHome = Fraction <= SliderEndTolerance;
	const bool bLock = !bHeld && (EjectorMechanism.bLocked || bHome);
	if (bScaleChanged || bLock != EjectorMechanism.bLocked
		|| Physics.EjectorJoint->GetLinearXMotion() != (bLock ? LCM_Locked : LCM_Limited))
	{
		SetAxialSliderLocked(EjectorMechanism, EjectorSlider, *Physics.Ejector, *Physics.Crane, *Physics.EjectorJoint, Physics.Scale, bLock);
	}
	if (!HasAuthority())
		return false;
	if (bHome || bLock)
		bEjectorArmed = true;
	else if (!bHeld)
		bEjectorArmed = false;
	else if (bEjectorArmed && Fraction >= 1. - SliderEndTolerance)
	{
		bEjectorArmed = false;
		return true;
	}
	return false;
}

void ABasicRevolver::ReloadAction_Implementation()
{
	IInteractableSlavePoint* MainPoint = GetMainPoint();
	const auto* Main = MainPoint ? Cast<UInteractionPoint>(MainPoint->_getUObject()) : nullptr;
	FReloadPhysics Physics;
	if (HasAuthority() && CanGripRecoil() && RecoilMechanism.bLocked
		&& Main && Main->GetAttachmentState().IsWeld
		&& !IsValid(RecoilPoint->GetAttachmentState().MasterPoint)
		&& ReadReloadPhysics(Physics))
		MulticastReloadStroke();
}

void ABasicRevolver::MulticastReloadStroke_Implementation()
{
	if (bReloadConfigured)
	{
		Stroke = EStroke::Forward;
		StrokeElapsed = 0.f;
	}
}

void ABasicRevolver::OpenCylinder(const FReloadPhysics& Physics)
{
	if (!HasAuthority() || bCylinderOpen)
		return;
	bCylinderOpen = true;
	bCraneClear = false;
	ReleaseSliderGrip(RecoilPoint);
	ApplyCylinderState(Physics, true);
	ForceNetUpdate();
}

void ABasicRevolver::UpdateCylinder(const FReloadPhysics& Physics)
{
	const FQuat Closed = Physics.Frame->GetUnrealWorldTransform().GetRotation() * CraneClosed.GetRotation();
	const double Angle = FMath::RadiansToDegrees(Closed.AngularDistance(Physics.Crane->GetUnrealWorldTransform().GetRotation()));
	if (Angle >= CraneClearAngle)
		bCraneClear = true;
	if (bCraneClear && Angle <= CraneLatchAngle)
	{
		bCylinderOpen = false;
		ApplyCylinderState(Physics, false);
		ForceNetUpdate();
	}
}

bool ABasicRevolver::AreChambersExposed() const
{
	FReloadPhysics Physics;
	if (!bCylinderOpen || !bReloadConfigured || !ReadReloadPhysics(Physics))
		return false;
	const FQuat Closed = Physics.Frame->GetUnrealWorldTransform().GetRotation() * CraneClosed.GetRotation();
	const double Angle = Closed.AngularDistance(Physics.Crane->GetUnrealWorldTransform().GetRotation());
	return Angle >= FMath::DegreesToRadians(ChamberAccessAngle);
}

void ABasicRevolver::OnRep_CylinderOpen()
{
	FReloadPhysics Physics;
	if (bReloadConfigured && ReadReloadPhysics(Physics))
		ApplyCylinderState(Physics, bCylinderOpen);
}

FVector ABasicRevolver::GetCraneOpeningAxis(const FQuat& FrameRotation) const
{
	return (FrameRotation * CraneClosed.GetRotation()).GetAxisX() * CraneOpeningSign;
}

void ABasicRevolver::ApplyCylinderState(const FReloadPhysics& Physics, bool bKick)
{
	FConstraintInstance& Joint = *Physics.CraneJoint;
	const FTransform Closed = ScaleLocation(CraneClosed, Physics.Scale);
	const FTransform Frame = Physics.Frame->GetUnrealWorldTransform();
	if (bCylinderOpen)
	{
		Joint.SetRefFrame(EConstraintFrame::Frame2, ScaleLocation(CraneUnlockedFrame, Physics.Scale));
		Unlock(Joint, CraneUnlockedProfile);
		Physics.Crane->SetEnableGravity(true);
		if (bKick)
			Physics.Crane->AddAngularImpulseInRadians(GetCraneOpeningAxis(Frame.GetRotation()) * OpeningAngularVelocity, true);
	}
	else
	{
		const FTransform ClosedPose = Closed * Frame;
		MoveWithFrame(*Physics.Crane, *Physics.Frame, ClosedPose);
		Lock(Joint);
		Joint.SetRefFrame(EConstraintFrame::Frame2, Closed);
		if (bAppliedCylinderOpen)
		{
			const UBodySetup* Setup = Physics.Crane->GetBodySetup();
			Physics.Crane->SetEnableGravity(ReloadMesh->IsGravityEnabled() && Setup && Setup->DefaultInstance.bEnableGravity);
		}
	}
	const bool bOpened = bCylinderOpen && !bAppliedCylinderOpen;
	bAppliedCylinderOpen = bCylinderOpen;
	if (bOpened)
	{
		ResetFiringForOpen();
		OnCylinderOpened();
	}
}
