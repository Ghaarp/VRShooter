#pragma once

#include "Engine/AssetUserData.h"
#include "PalmKeyData.generated.h"

class UAnimSequence;

USTRUCT()
struct FPalmKeyTrack
{
	GENERATED_BODY()

	UPROPERTY()
	FQuat Seed = FQuat::Identity;

	// Each entry marks an authored frame. Its value restores a frame-local edit on deletion.
	UPROPERTY()
	TMap<int32, FQuat> Previous;

	// Extension boundaries participate in interpolation but are never authored markers.
	UPROPERTY()
	TMap<int32, FQuat> Boundaries;

	UPROPERTY()
	bool bAdded = false;

	void Interpolate(TArray<FTransform>& Samples) const;
};

UCLASS(NotEditInlineNew)
class UPalmKeyData : public UAssetUserData
{
	GENERATED_BODY()

public:
	virtual bool IsEditorOnly() const override { return true; }

	UPROPERTY()
	int32 Version = 1;

	UPROPERTY()
	FGuid Model;

	UPROPERTY()
	bool bInterpolate = false;

	UPROPERTY()
	bool bStatic = false;

	UPROPERTY()
	TMap<FName, FPalmKeyTrack> Tracks;

	static UPalmKeyData* Find(UAnimSequence* Clip);
	bool Matches(const UAnimSequence& Clip) const;
};
