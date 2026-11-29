#pragma once

#include "CoreMinimal.h"
#include "AmmoType.generated.h"

UENUM(BlueprintType)
enum class EAmmoType : uint8
{
	None,
	Rifle,
	Revolver
};

USTRUCT(BlueprintType)
struct FAmmoReserve
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Ammo", meta = (ClampMin = "0"))
	int32 Rifle = 0;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Ammo", meta = (ClampMin = "0"))
	int32 Revolver = 0;

	int32 Get(EAmmoType Type) const
	{
		switch (Type)
		{
		case EAmmoType::Rifle: return Rifle;
		case EAmmoType::Revolver: return Revolver;
		default: return 0;
		}
	}

	void Set(EAmmoType Type, int32 Rounds)
	{
		switch (Type)
		{
		case EAmmoType::Rifle: Rifle = Rounds; break;
		case EAmmoType::Revolver: Revolver = Rounds; break;
		default: break;
		}
	}
};
