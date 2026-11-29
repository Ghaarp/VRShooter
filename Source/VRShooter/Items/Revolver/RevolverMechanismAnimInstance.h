#pragma once

#include "Animation/AnimInstance.h"
#include "RevolverMechanismAnimInstance.generated.h"

UCLASS()
class VRSHOOTER_API URevolverMechanismAnimInstance : public UAnimInstance
{
	GENERATED_BODY()

protected:
	virtual FAnimInstanceProxy* CreateAnimInstanceProxy() override;
	virtual void DestroyAnimInstanceProxy(FAnimInstanceProxy* Proxy) override;
};
