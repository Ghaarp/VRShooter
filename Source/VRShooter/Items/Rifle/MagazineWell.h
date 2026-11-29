#pragma once

#include "Items/Firearm/FirearmMount.h"
#include "MagazineWell.generated.h"

class ARifleMagazine;

UCLASS(meta = (BlueprintSpawnableComponent))
class VRSHOOTER_API UMagazineWell : public UFirearmMount
{
	GENERATED_BODY()

public:
	virtual float GetAttachmentScaleRatio() const override { return GetComponentScale().GetAbsMin(); }
	virtual TOptional<double> GetCaptureDistanceSquared(const UInteractionPoint& Anchor) const override;
	bool IsInCaptureRange(const FVector& Anchor) const;
	bool CanSeat(const UInteractionPoint& Anchor) const;
	void Eject();
	ARifleMagazine* GetSeatedMagazine() const;

protected:
	virtual void DestroyWeld() override;

	UPROPERTY(EditAnywhere, Category = "Magazine", meta = (ClampMin = "0", Units = "cm"))
	float CaptureRadius = 8.f;

	UPROPERTY(EditAnywhere, Category = "Magazine", meta = (ClampMin = "0", ClampMax = "180", Units = "deg"))
	float CaptureAngle = 40.f;
};
