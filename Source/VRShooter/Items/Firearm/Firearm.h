#pragma once

#include "CoreMinimal.h"
#include "InteractiveSystem/Actor/InteractableActor.h"
#include "Items/Firearm/ShootComponent.h"
#include "Firearm.generated.h"

class UTracerPoolComponent;

UCLASS(Abstract, Blueprintable)
class VRSHOOTER_API AFirearm : public AInteractableActor
{
	GENERATED_BODY()

public:
	virtual void PostInitializeComponents() override;
	virtual void Tick(float DeltaSeconds) override;
	virtual bool CanExecuteItemAction(bool bSecondary) const override;
	virtual void ActionInput_Implementation(const FItemActionInput& Input) override;
	virtual void OnActionInputReleased(UInteractionPoint* Point, uint32 AttachmentId) override;
	virtual void Action_Implementation(const FItemActionArgs& Args) override;

	UFUNCTION(BlueprintPure, Category = "Firearm")
	bool CanFire() const;
	bool HasChamberedRound() const;
	int32 GetVirtualShots() const;
	UShootComponent* GetShootComponent() const { return Shooting; }

	/** Local playback of one accepted, predicted or observed shot. One endpoint per projectile. */
	UFUNCTION(BlueprintNativeEvent, Category = "Firearm")
	void Shot(const TArray<FVector>& Endpoints);
	virtual void Shot_Implementation(const TArray<FVector>& Endpoints);

protected:
	virtual void BeginPlay() override;
	virtual void BuildActionArgs(FItemActionArgs& Args) const override;
	virtual bool ShouldPredictItemAction(bool bSecondary) const override;
	virtual int32 GetMaxItemActionEndpoints(bool bSecondary) const override;
	virtual void TickBolt(float DeltaSeconds) {}
	virtual bool IsBoltReady() const { return true; }
	virtual bool IsAutomaticStrokeActive() const { return false; }
	virtual void StartAutomaticStroke(float Elapsed) {}
	virtual bool TryFeedRound() { return false; }
	virtual FName GetRecoilBody() const { return NAME_None; }
	virtual void ConfigureShotTrace(FCollisionQueryParams& Params) const;
	void NotifyBoltEnd(bool bAtRear);

private:
	friend class UShootComponent;

	UPROPERTY(Transient)
	TObjectPtr<UShootComponent> Shooting;

	UPROPERTY(Transient)
	TObjectPtr<UTracerPoolComponent> Tracers;
};
