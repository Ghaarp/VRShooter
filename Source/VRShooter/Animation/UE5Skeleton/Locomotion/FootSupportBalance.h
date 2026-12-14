#pragma once

#include "CoreMinimal.h"

namespace FootSupport
{
	inline const FName BalanceName(TEXT("FootSupportBalance"));
	inline const FName LegacyName(TEXT("BodyPosition"));

	// Zero is a valid sample at the middle of a weight transfer.
	template<typename TRead>
	float ReadBalance(TRead Read, FName Binding = BalanceName)
	{
		float Value = 0.f;
		const bool bStandard = Binding == LegacyName || Binding == BalanceName;
		if (!Read(bStandard ? BalanceName : Binding, Value) && (!bStandard || !Read(LegacyName, Value)))
			return 0.f;
		return FMath::IsFinite(Value) ? Value : 0.f;
	}
}
