#pragma once

#include "Items/Firearm/FirearmMount.h"
#include "ColtChamber.generated.h"

class AColtCartridge;

UCLASS(meta = (BlueprintSpawnableComponent))
class VRSHOOTER_API UColtChamber : public UFirearmMount
{
	GENERATED_BODY()

public:
	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;
	virtual bool IsInteractionEnabled() const override;
	virtual TOptional<double> GetCaptureDistanceSquared(const UInteractionPoint& Anchor) const override;
	bool HasAccess() const;
	AColtCartridge* GetSeatedCartridge() const;
	float GetSlideProgress() const { return SlideProgress; }
	bool SetSlideProgress(float Progress);

protected:
	virtual bool CreateWeld(IInteractableSlavePoint* SlavePoint, USceneComponent* Root, bool bTeleportToSlave) override;
	virtual void DestroyWeld() override;

private:
	virtual void ServerRequestInteraction_Implementation(UInteractionPoint* Point, uint32 ExpectedRevision) override;

	UFUNCTION()
	void OnRep_SlideProgress();

	bool ApplySlide(AColtCartridge& Cartridge);

	UPROPERTY(ReplicatedUsing = OnRep_SlideProgress)
	float SlideProgress = 0.f;

	UPROPERTY(Transient)
	TObjectPtr<UStaticMesh> SeatedMesh;

	FVector SeatedLocation = FVector::ZeroVector;

	UPROPERTY(EditAnywhere, Category = "Chamber|Capture", meta = (ClampMin = "0", Units = "cm"))
	float CaptureRadius = 0.55f;

	UPROPERTY(EditAnywhere, Category = "Chamber|Capture", meta = (ClampMin = "0", Units = "cm"))
	float CaptureDepth = 1.25f;

	UPROPERTY(EditAnywhere, Category = "Chamber|Capture", meta = (ClampMin = "0", ClampMax = "90", Units = "deg"))
	float CaptureAngle = 35.f;
};
