#include "Player/Component/IK/FlatBodyMeshComponent.h"

#include "Animation/UE5Skeleton/ControlRig/BodyControlRig.h"
#include "Animation/UE5Skeleton/ControlRig/BodyRigSupport.h"
#include "Engine/World.h"

bool UFlatBodyMeshComponent::UsesMeshBodyRig() const
{
	return BodyRigClass != nullptr;
}

const UBodyControlRig* UFlatBodyMeshComponent::GetMeshBodyRig() const
{
	return MeshBodyRig;
}

void UFlatBodyMeshComponent::FinalizeBoneTransform()
{
	// Animation has copied the pose and its curves into the mesh before this call.
	if (bNeedToFlipSpaceBaseBuffers && HasBegunPlay() && UsesMeshBodyRig() && !ShouldBlendPhysicsBones())
		BodyRigSupport::SolveMeshBody(*this, BodyRigClass, MeshBodyRig, BodyRigMesh,
			GetEditableComponentSpaceTransforms(), GetWorld()->GetDeltaSeconds());

	Super::FinalizeBoneTransform();
}
