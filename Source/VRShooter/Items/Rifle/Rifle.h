#pragma once

#include "CoreMinimal.h"
#include "Items/Firearm/Firearm.h"
#include "Rifle.generated.h"

class USkeletalMeshComponent;
class UMagazineWell;

UCLASS(Blueprintable)
class VRSHOOTER_API ARifle : public AFirearm
{
	GENERATED_BODY()

public:
	virtual void PostInitializeComponents() override;
	virtual void ReloadAction_Implementation() override;
	UMagazineWell* GetMagazineWell() const { return ResolvedMagazineWell; }
	virtual UItemSlot* GetReadyRechargeMount() const override;

	UFUNCTION(BlueprintPure, Category = "Rifle|Bolt")
	float GetBoltTravel() const { return BoltTravel; }

	/** Local physical end-stop transition. A full return rearms the rear event. */
	UFUNCTION(BlueprintImplementableEvent, Category = "Rifle|Bolt")
	void OnBoltEndReached(bool bAtRear);

private:
	virtual void TickBolt(float DeltaSeconds) override;
	virtual bool IsBoltReady() const override;
	virtual bool IsAutomaticStrokeActive() const override { return StrokeElapsed >= 0.f; }
	virtual void StartAutomaticStroke(float Elapsed) override { StrokeElapsed = Elapsed; }
	virtual bool TryFeedRound() override;
	virtual FName GetRecoilBody() const override;
	virtual void ConfigureShotTrace(FCollisionQueryParams& Params) const override;
	void SampleBoltTravel(float Travel);
	float AdvanceAutomaticStroke(float DeltaSeconds);

	float StrokeElapsed = -1.f;
	UPROPERTY(Transient)
	TObjectPtr<USkeletalMeshComponent> ReceiverMesh;

	UPROPERTY(Transient)
	TObjectPtr<UMagazineWell> ResolvedMagazineWell;

	UPROPERTY(Transient)
	TObjectPtr<UInteractionPoint> BoltGrip;

	float BoltTravel = 0.f;
	bool bHasBoltSample = false;
	bool bLastEndWasRear = false;
};
