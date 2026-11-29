#include "Items/Revolver/RevolverMechanismAnimInstance.h"

#include "Animation/AnimInstanceProxy.h"
#include "Animation/AnimNodeBase.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMeshSocket.h"
#include "Items/Revolver/BasicRevolver.h"

namespace
{
class FRevolverMechanismProxy final : public FAnimInstanceProxy
{
public:
	explicit FRevolverMechanismProxy(UAnimInstance* Instance) : FAnimInstanceProxy(Instance) {}

	virtual void PreUpdate(UAnimInstance* Instance, float DeltaSeconds) override
	{
		FAnimInstanceProxy::PreUpdate(Instance, DeltaSeconds);
		const auto* Mesh = Instance->GetSkelMeshComponent();
		const auto* Revolver = Cast<ABasicRevolver>(Instance->GetOwningActor());
		if (!Mesh || !Revolver)
			return;
		Pose = Revolver->GetMechanismPose();
		CylinderIndex = Mesh->GetBoneIndex(TEXT("Cylinder"));
		ReadPose(*Mesh, TEXT("TriggerPressed"), TriggerIndex, TriggerDelta);
		ReadPose(*Mesh, TEXT("HammerCocked"), HammerIndex, HammerDelta);
	}

	virtual bool Evaluate(FPoseContext& Output) override
	{
		Output.ResetToRefPose();
		Rotate(Output.Pose, TriggerIndex, FQuat::Slerp(FQuat::Identity, TriggerDelta, Pose.Trigger));
		Rotate(Output.Pose, HammerIndex, FQuat::Slerp(FQuat::Identity, HammerDelta, Pose.Hammer));
		Rotate(Output.Pose, CylinderIndex, FQuat(FVector::ForwardVector, FMath::DegreesToRadians(FMath::Fmod(Pose.CylinderDegrees, 360.f))));
		return true;
	}

private:
	static void ReadPose(const USkeletalMeshComponent& Mesh, FName Name, int32& BoneIndex, FQuat& Delta)
	{
		const USkeletalMeshSocket* Socket = Mesh.GetSocketByName(Name);
		BoneIndex = Socket ? Mesh.GetBoneIndex(Socket->BoneName) : INDEX_NONE;
		Delta = Socket ? Socket->GetSocketLocalTransform().GetRotation() : FQuat::Identity;
	}

	static void Rotate(FCompactPose& Pose, int32 MeshIndex, const FQuat& Delta)
	{
		if (MeshIndex == INDEX_NONE)
			return;
		const auto Index = Pose.GetBoneContainer().MakeCompactPoseIndex(FMeshPoseBoneIndex(MeshIndex));
		if (Index.IsValid())
			Pose[Index].SetRotation((Pose[Index].GetRotation() * Delta).GetNormalized());
	}

	FRevolverMechanismPose Pose;
	FQuat TriggerDelta = FQuat::Identity;
	FQuat HammerDelta = FQuat::Identity;
	int32 TriggerIndex = INDEX_NONE;
	int32 HammerIndex = INDEX_NONE;
	int32 CylinderIndex = INDEX_NONE;
};
}

FAnimInstanceProxy* URevolverMechanismAnimInstance::CreateAnimInstanceProxy()
{
	return new FRevolverMechanismProxy(this);
}

void URevolverMechanismAnimInstance::DestroyAnimInstanceProxy(FAnimInstanceProxy* Proxy)
{
	delete Proxy;
}
