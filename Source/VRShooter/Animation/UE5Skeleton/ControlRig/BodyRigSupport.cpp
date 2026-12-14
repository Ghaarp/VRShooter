#include "Animation/UE5Skeleton/ControlRig/BodyRigSupport.h"
#include "Animation/UE5Skeleton/ControlRig/BodyControlRig.h"
#include "Animation/UE5Skeleton/ControlRig/FullBodyCRStructs.h"

#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "ControlRigObjectBinding.h"
#include "Units/Execution/RigUnit_BeginExecution.h"
#include "Units/Execution/RigUnit_PrepareForExecution.h"

USkeletalMeshComponent* BodyRigSupport::FindMesh(const UControlRig& Rig, USceneComponent* OuterSceneComponent)
{
	if (auto* Mesh = Cast<USkeletalMeshComponent>(OuterSceneComponent))
		return Mesh;
	if (auto* Mesh = Rig.GetTypedOuter<USkeletalMeshComponent>())
		return Mesh;
	const auto Binding = Rig.GetObjectBinding();
	return Binding ? Cast<USkeletalMeshComponent>(Binding->GetBoundObject()) : nullptr;
}

void BodyRigSupport::InitializePoseRig(UControlRig& Rig, USkeletalMeshComponent& Component, USkeletalMesh& MeshAsset)
{
	auto Binding = MakeShared<FControlRigObjectBinding>();
	Binding->BindToObject(&Component);
	Rig.SetObjectBinding(Binding);
	Rig.Initialize();
	Rig.SetBoneInitialTransformsFromSkeletalMesh(&MeshAsset);
	Rig.SetEventQueue({FRigUnit_BeginExecution::EventName});
}

void BodyRigSupport::EvaluatePoseRig(UControlRig& Rig, float DeltaTime, const FReferenceSkeleton& Skeleton,
	TConstArrayView<FTransform> Pose, FFrameRigBones& RigBones)
{
	if (Rig.IsConstructionRequired())
		Rig.Execute(FRigUnit_PrepareForExecution::EventName);

	URigHierarchy* Hierarchy = Rig.GetHierarchy();
	if (!Hierarchy || Pose.Num() != Skeleton.GetNum())
		return;

	RigBones.SetNumUninitialized(Pose.Num());
	for (int32 Bone = 0; Bone < Pose.Num(); ++Bone)
	{
		RigBones[Bone] = Hierarchy->GetIndex(FRigElementKey(Skeleton.GetBoneName(Bone), ERigElementType::Bone));
		if (RigBones[Bone] != INDEX_NONE)
			Hierarchy->SetGlobalTransform(RigBones[Bone], Pose[Bone]);
	}

	Rig.SetDeltaTime(DeltaTime);
	Rig.Evaluate_AnyThread();
}

bool BodyRigSupport::SolveMeshBody(USkeletalMeshComponent& Component, TSubclassOf<UBodyControlRig> RigClass,
	TObjectPtr<UBodyControlRig>& Rig, TWeakObjectPtr<USkeletalMesh>& RigMesh, TArrayView<FTransform> Pose, float DeltaTime)
{
	USkeletalMesh* MeshAsset = Component.GetSkeletalMeshAsset();
	if (!RigClass || !MeshAsset)
		return false;

	if (!Rig || Rig->GetClass() != RigClass.Get() || RigMesh.Get() != MeshAsset)
	{
		Rig = NewObject<UBodyControlRig>(&Component, RigClass);
		RigMesh = MeshAsset;
		InitializePoseRig(*Rig, Component, *MeshAsset);
	}

	FFrameRigBones RigBones;
	EvaluatePoseRig(*Rig, DeltaTime, MeshAsset->GetRefSkeleton(), Pose, RigBones);
	if (RigBones.IsEmpty() || Rig->GetLastSolveFrame() != GFrameCounter)
		return false;

	const auto* Hierarchy = Rig->GetHierarchy();
	for (int32 Bone = 0; Bone < Pose.Num(); ++Bone)
		if (RigBones[Bone] != INDEX_NONE)
			Pose[Bone] = Hierarchy->GetGlobalTransform(RigBones[Bone]);
	return true;
}

bool BodyRigSupport::TryReadBone(const URigHierarchy& Hierarchy, FName BoneName, FTransform& Transform, bool bInitial)
{
	const FRigElementKey Key(BoneName, ERigElementType::Bone);
	const int32 Index = Hierarchy.GetIndex(Key, /*bFollowRedirector=*/false);
	if (Index == INDEX_NONE || Hierarchy.GetKey(Index) != Key)
		return false;

	Transform = Hierarchy.GetGlobalTransformByIndex(Index, bInitial);
	return true;
}

void BodyRigSupport::ReadLeg(const URigHierarchy& Hierarchy, const USkeletalMeshComponent& Component, const FTransform& Mesh,
	FName Foot, FName Calf, FName Sole, FBodyRigLegReference& Reference, FSocketParams& Leg, bool bInitial)
{
	Leg.Geometry.Reset();
	USkeletalMesh* Asset = Component.GetSkeletalMeshAsset();
	if (!Asset)
	{
		Reference = {};
		return;
	}

	const bool bHasFoot = TryReadBone(Hierarchy, Foot, Leg.FootLocalTransform, bInitial);
	const bool bHasCalf = TryReadBone(Hierarchy, Calf, Leg.CalfLocalTransform, bInitial);
	if (bHasFoot)
		Leg.FootWorldTransform = Leg.FootLocalTransform * Mesh;
	if (bHasCalf)
		Leg.CalfWorldTransform = Leg.CalfLocalTransform * Mesh;
	if (!bHasFoot || !bHasCalf)
		return;

	const uint32 Topology = Hierarchy.GetTopologyVersion();
	if (Reference.Hierarchy != &Hierarchy || Reference.MeshAsset != Asset || Reference.TopologyVersion != Topology
		|| Reference.Foot != Foot || Reference.Calf != Calf)
	{
		const auto HipKey = Hierarchy.GetFirstParent(FRigElementKey(Calf, ERigElementType::Bone));
		FTransform InitialHip;
		FTransform InitialKnee;
		FTransform InitialAnkle;
		if (!TryReadBone(Hierarchy, HipKey.Name, InitialHip, true) || !TryReadBone(Hierarchy, Calf, InitialKnee, true)
			|| !TryReadBone(Hierarchy, Foot, InitialAnkle, true))
			return;
		const FVector Upper = InitialKnee.GetLocation() - InitialHip.GetLocation();
		const FVector Lower = InitialAnkle.GetLocation() - InitialKnee.GetLocation();
		// The component template retains the authored mesh scale independently of the player's runtime scale.
		const auto* Template = CastChecked<USkeletalMeshComponent>(Component.GetArchetype());
		const FVector NominalScale = Template->GetRelativeScale3D();
		Reference = {Asset, &Hierarchy, Topology, Foot, Calf, HipKey, Upper, Lower,
			FTransform::GetSafeScaleReciprocal(InitialHip.GetScale3D()), FTransform::GetSafeScaleReciprocal(InitialKnee.GetScale3D()),
			(Upper * NominalScale).Size() + (Lower * NominalScale).Size()};
	}

	FTransform Hip;
	FTransform SoleTransform;
	if (!TryReadBone(Hierarchy, Reference.Hip.Name, Hip, bInitial) || !TryReadBone(Hierarchy, Sole, SoleTransform, bInitial))
		return;

	FLegIKGeometry Geometry;
	Geometry.Hip = Mesh.TransformPosition(Hip.GetLocation());
	const FVector Ankle = Leg.FootWorldTransform.GetLocation();
	Geometry.AnkleToSole = Mesh.TransformPosition(SoleTransform.GetLocation()) - Ankle;
	// Basic IK uses bind-pose segment lengths adjusted by the current bone scale.
	Geometry.UpperLength = Mesh.TransformVector(Reference.Upper * Reference.InverseHipScale * Hip.GetScale3D()).Size();
	Geometry.LowerLength = Mesh.TransformVector(Reference.Lower * Reference.InverseKneeScale * Leg.CalfLocalTransform.GetScale3D()).Size();
	Geometry.NominalTraceLength = Reference.NominalLength;
	if (Geometry.UpperLength > UE_SMALL_NUMBER
		&& Geometry.LowerLength > UE_SMALL_NUMBER
		&& FMath::IsFinite(Geometry.UpperLength)
		&& FMath::IsFinite(Geometry.LowerLength))
		Leg.Geometry = Geometry;
}

FPelvisReach BodyRigSupport::FindPelvisReach(const FFootSupportTargets& Support, const TOptional<FLegIKGeometry>& Left,
	const TOptional<FLegIKGeometry>& Right, double ReachFraction)
{
	const auto HeightRange = [ReachFraction](const TOptional<FVector>& Ankle, const TOptional<FLegIKGeometry>& Leg) -> TOptional<FVector2D>
	{
		if (!Ankle.IsSet() || !Leg.IsSet())
			return {};

		const FVector ToAnkle = *Ankle - Leg->Hip;
		const double HorizontalSquared = ToAnkle.SizeSquared2D();
		// The supporting hip stays above the ankle. A folded two-bone chain still has a minimum reach.
		const double MinVerticalSquared = FMath::Max(0., FMath::Square(Leg->UpperLength - Leg->LowerLength) - HorizontalSquared);
		const double MaxVerticalSquared = FMath::Square((Leg->UpperLength + Leg->LowerLength) * ReachFraction) - HorizontalSquared;
		if (MaxVerticalSquared < MinVerticalSquared)
			return {};

		return FVector2D(ToAnkle.Z + FMath::Sqrt(MinVerticalSquared),
			ToAnkle.Z + FMath::Sqrt(MaxVerticalSquared));
	};

	const auto LeftRange = HeightRange(Support.LeftAnkle, Left);
	const auto RightRange = HeightRange(Support.RightAnkle, Right);
	FPelvisReach Reach;
	Reach.Primary = Support.bLeftPrimary ? LeftRange : RightRange;
	if (!Reach.Primary.IsSet())
		Reach.Primary = Support.bLeftPrimary ? RightRange : LeftRange;
	if (LeftRange.IsSet() && RightRange.IsSet())
	{
		const FVector2D Intersection(FMath::Max(LeftRange->X, RightRange->X), FMath::Min(LeftRange->Y, RightRange->Y));
		if (Intersection.X <= Intersection.Y)
			Reach.Both = Intersection;
	}
	return Reach;
}

FTransform BodyRigSupport::LimitEffectorReach(const FTransform& Effector, const FVector& Hip, double MaximumDistance)
{
	const FVector ToEffector = Effector.GetLocation() - Hip;
	const double DistanceSquared = ToEffector.SizeSquared();
	if (!FMath::IsFinite(DistanceSquared) || !FMath::IsFinite(MaximumDistance)
		|| MaximumDistance <= 0. || DistanceSquared <= FMath::Square(MaximumDistance))
		return Effector;

	FTransform Result = Effector;
	Result.SetLocation(Hip + ToEffector * (MaximumDistance / FMath::Sqrt(DistanceSquared)));
	return Result;
}

double FPelvisReach::ClampToSupport(double Shift) const
{
	return Both.IsSet() ? FMath::Clamp(Shift, Both->X, Both->Y) : ClampToPrimary(Shift);
}

double FPelvisReach::ClampToPrimary(double Shift) const
{
	return Primary.IsSet() ? FMath::Clamp(Shift, Primary->X, Primary->Y) : Shift;
}

void BodyRigSupport::AppendNativeVariables(const UControlRig& Rig, const UClass& NativeClass, TArray<FRigVMExternalVariable>& Variables)
{
	// The split rigs mark every graph input BlueprintVisible. Property flags are
	// also available in cooked builds, where editor metadata may be stripped.
	for (TFieldIterator<FProperty> It(&NativeClass, EFieldIterationFlags::None); It; ++It)
	{
		FProperty* Property = *It;
		if (!Property->HasAnyPropertyFlags(CPF_BlueprintVisible))
			continue;

		FRigVMExternalVariable Variable = FRigVMExternalVariable::Make(Property, const_cast<UControlRig*>(&Rig));
		if (Variable.IsValid())
			Variables.Add(Variable);
	}
}
