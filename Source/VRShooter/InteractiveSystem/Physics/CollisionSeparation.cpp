#include "InteractiveSystem/Physics/CollisionSeparation.h"

#include "Physics/Experimental/PhysInterface_Chaos.h"
#include "Components/SkeletalMeshComponent.h"
#include "Physics/PhysicsInterfaceCore.h"
#include "PhysicsEngine/BodyInstance.h"

namespace
{
void GetBodies(UPrimitiveComponent* Component, TArray<FBodyInstance*>& OutBodies)
{
	if (USkeletalMeshComponent* Skeletal = Cast<USkeletalMeshComponent>(Component))
		OutBodies.Append(Skeletal->Bodies);
	else if (FBodyInstance* Body = Component->GetBodyInstance())
		OutBodies.Add(Body);
}
}

bool InteractionCollision::AreComponentsSeparated(UPrimitiveComponent* First, UPrimitiveComponent* Second)
{
	TArray<FBodyInstance*> FirstBodies;
	TArray<FBodyInstance*> SecondBodies;
	GetBodies(First, FirstBodies);
	GetBodies(Second, SecondBodies);
	if (FirstBodies.IsEmpty() || SecondBodies.IsEmpty())
		return false;
	for (FBodyInstance* FirstBody : FirstBodies)
		for (FBodyInstance* SecondBody : SecondBodies)
		{
			if (!FirstBody || !SecondBody || !FirstBody->IsValidBodyInstance() || !SecondBody->IsValidBodyInstance())
				return false;
			bool bSeparated = false;
			FPhysicsCommand::ExecuteRead(FirstBody->GetPhysicsActor(), SecondBody->GetPhysicsActor(),
				[&](const FPhysicsActorHandle& FirstActor, const FPhysicsActorHandle& SecondActor)
				{
					PhysicsInterfaceTypes::FInlineShapeArray FirstShapes;
					PhysicsInterfaceTypes::FInlineShapeArray SecondShapes;
					FPhysicsInterface::GetAllShapes_AssumedLocked(FirstActor, FirstShapes);
					FPhysicsInterface::GetAllShapes_AssumedLocked(SecondActor, SecondShapes);
					const FTransform FirstPose = FPhysicsInterface::GetGlobalPose_AssumesLocked(FirstActor);
					const FTransform SecondPose = FPhysicsInterface::GetGlobalPose_AssumesLocked(SecondActor);
					if (FirstShapes.IsEmpty() || SecondShapes.IsEmpty())
						return;
					for (const FPhysicsShapeHandle& FirstShape : FirstShapes)
						for (const FPhysicsShapeHandle& SecondShape : SecondShapes)
						{
							const auto& FirstGeometry = FirstShape.GetGeometry();
							const auto& SecondGeometry = SecondShape.GetGeometry();
							// Ignore render-query triangle meshes when the component uses simple physics shapes.
							if (!FPhysicsInterface::IsSimulationShape(FirstShape) && !FirstGeometry.IsConvex())
								continue;
							if (!FPhysicsInterface::IsSimulationShape(SecondShape) && !SecondGeometry.IsConvex())
								continue;
							// Hands/capsules use convex shapes. Keep unsupported simulation mesh/mesh pairs excluded.
							if (!FirstGeometry.IsConvex() && !SecondGeometry.IsConvex())
								return;
							const FBodyInstance* Target = FirstGeometry.IsConvex() ? SecondBody : FirstBody;
							const FPhysicsGeometryCollection Geometry = FPhysicsInterface::GetGeometryCollection(
								FirstGeometry.IsConvex() ? FirstShape : SecondShape);
							const FTransform& Pose = FirstGeometry.IsConvex() ? FirstPose : SecondPose;
							const bool bOverlap = FPhysicsInterface::Overlap_Geom(Target, Geometry, Pose, nullptr, false)
								|| FPhysicsInterface::Overlap_Geom(Target, Geometry, Pose, nullptr, true);
							if (bOverlap)
								return;
						}
					bSeparated = true;
				});
			if (!bSeparated)
				return false;
		}
	return true;
}
