#pragma once

#include "AnimGraphNode_Base.h"
#include "Animation/Palms/PalmAnimInstance.h"
#include "AnimGraphNode_ApplyPalm.generated.h"

UCLASS()
class UAnimGraphNode_ApplyPalm : public UAnimGraphNode_Base
{
	GENERATED_BODY()

public:
	UPROPERTY(EditAnywhere, Category="Settings")
	FAnimNode_ApplyPalm Node;

	FText GetNodeTitle(ENodeTitleType::Type TitleType) const override
	{
		return NSLOCTEXT("Palm", "Title", "Apply Hand Pose");
	}
};
