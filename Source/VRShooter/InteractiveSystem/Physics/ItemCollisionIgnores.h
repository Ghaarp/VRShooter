#pragma once

#include "CoreMinimal.h"

class AActor;
class UPrimitiveComponent;

// Reserved scene-query mask bit for simulated interactive bodies.
inline constexpr FMaskFilter InteractiveBodyQueryMask = 1;

struct FItemCollisionIgnores
{
	void Update(AActor& Item, TConstArrayView<UPrimitiveComponent*> Capsules,
		TConstArrayView<UPrimitiveComponent*> Hands, TConstArrayView<UPrimitiveComponent*> Bodies);
	void RestoreSeparated(AActor& Item);
	void Clear(AActor& Item);
	bool IsEmpty() const { return Pairs.IsEmpty(); }

private:
	struct FPair
	{
		TWeakObjectPtr<UPrimitiveComponent> Other;
		TWeakObjectPtr<UPrimitiveComponent> Body;
		bool bOtherIgnoredBody = false;
		bool bBodyIgnoredOther = false;
		bool bReleased = false;

		void RestoreMovementIgnores() const;
	};

	TArray<FPair> Pairs;
};
