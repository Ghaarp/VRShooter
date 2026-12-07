#include "Animation/UE5Skeleton/ControlRig/BodyRigSupport.h"
#include "Animation/UE5Skeleton/ControlRig/FullBodyCRStructs.h"

#include "Components/SkeletalMeshComponent.h"
#include "ControlRigObjectBinding.h"

USkeletalMeshComponent* BodyRigSupport::FindMesh(const UControlRig& Rig, USceneComponent* OuterSceneComponent)
{
	if (auto* Mesh = Cast<USkeletalMeshComponent>(OuterSceneComponent))
		return Mesh;
	if (auto* Mesh = Rig.GetTypedOuter<USkeletalMeshComponent>())
		return Mesh;
	const auto Binding = Rig.GetObjectBinding();
	return Binding ? Cast<USkeletalMeshComponent>(Binding->GetBoundObject()) : nullptr;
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

void BodyRigSupport::ReadLeg(const URigHierarchy& Hierarchy, const FTransform& Mesh, FName Foot, FName Calf, FName Sole,
	FSocketParams& Leg, bool bInitial)
{
	const bool bHasFoot = TryReadBone(Hierarchy, Foot, Leg.FootLocalTransform, bInitial);
	const bool bHasCalf = TryReadBone(Hierarchy, Calf, Leg.CalfLocalTransform, bInitial);
	if (bHasFoot)
		Leg.FootWorldTransform = Leg.FootLocalTransform * Mesh;
	if (bHasCalf)
		Leg.CalfWorldTransform = Leg.CalfLocalTransform * Mesh;
	if (!bHasFoot || !bHasCalf)
		return;

	const auto HipKey = Hierarchy.GetFirstParent(FRigElementKey(Calf, ERigElementType::Bone));
	FTransform Hip;
	FTransform SoleTransform;
	if (!TryReadBone(Hierarchy, HipKey.Name, Hip, bInitial) || !TryReadBone(Hierarchy, Sole, SoleTransform, bInitial))
		return;

	FLegIKGeometry Geometry;
	Geometry.Hip = Mesh.TransformPosition(Hip.GetLocation());
	const FVector Ankle = Leg.FootWorldTransform.GetLocation();
	Geometry.AnkleToSole = Mesh.TransformPosition(SoleTransform.GetLocation()) - Ankle;
	const FTransform InitialHip = Hierarchy.GetInitialGlobalTransform(HipKey);
	const FTransform InitialKnee = Hierarchy.GetInitialGlobalTransform(FRigElementKey(Calf, ERigElementType::Bone));
	const FTransform InitialAnkle = Hierarchy.GetInitialGlobalTransform(FRigElementKey(Foot, ERigElementType::Bone));
	// Basic IK uses bind-pose segment lengths adjusted by the current bone scale.
	const auto SegmentLength = [&Mesh](const FTransform& Start, const FTransform& End, const FTransform& Current)
	{
		const FVector Ratio = Current.GetScale3D() * FTransform::GetSafeScaleReciprocal(Start.GetScale3D());
		return Mesh.TransformVector((End.GetLocation() - Start.GetLocation()) * Ratio).Size();
	};
	Geometry.UpperLength = SegmentLength(InitialHip, InitialKnee, Hip);
	Geometry.LowerLength = SegmentLength(InitialKnee, InitialAnkle, Leg.CalfLocalTransform);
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
