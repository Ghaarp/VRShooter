#pragma once

#include "Components/SkeletalMeshComponent.h"
#include "FlatBodyMeshComponent.generated.h"

class UBodyControlRig;

UCLASS()
class VRSHOOTER_API UFlatBodyMeshComponent : public USkeletalMeshComponent
{
	GENERATED_BODY()

public:
	bool UsesMeshBodyRig() const;
	const UBodyControlRig* GetMeshBodyRig() const;

protected:
	virtual void FinalizeBoneTransform() override;

private:
	UPROPERTY(EditDefaultsOnly, Category = "Body IK")
	TSubclassOf<UBodyControlRig> BodyRigClass;

	UPROPERTY(Transient)
	TObjectPtr<UBodyControlRig> MeshBodyRig;

	TWeakObjectPtr<USkeletalMesh> BodyRigMesh;
};
