#pragma once

#include "CoreMinimal.h"
#include "InteractiveSystem/Actor/InteractableActor.h"
#include "Items/Firearm/AmmoType.h"
#include "Items/Firearm/ShootComponent.h"
#include "TimerManager.h"
#include "Firearm.generated.h"

class UNiagaraComponent;
class UNiagaraSystem;
class UTracerPoolComponent;
class UItemSlot;
struct FConstraintInstance;
struct FConstraintProfileProperties;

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
	virtual bool CanFire() const;
	virtual bool HasChamberedRound() const;
	int32 GetVirtualShots() const;
	UShootComponent* GetShootComponent() const { return Shooting; }
	EAmmoType GetAmmoType() const { return AmmoType; }
	TSubclassOf<AInteractableActor> GetRechargerClass() const { return RechargerClass; }
	bool IsDirectRechargeEnabled() const { return bEnableDirectRecharge; }
	virtual UItemSlot* GetReadyRechargeMount() const { return nullptr; }
	static void TrySeatHeldRecharge(AInteractableActor& Carrier, UInteractionPoint& Grip, UInteractionPoint& Anchor,
		const UItemSlot* ExcludedMount = nullptr);

	/** Local playback of one accepted, predicted or observed shot. One endpoint per projectile. */
	UFUNCTION(BlueprintNativeEvent, Category = "Firearm")
	void Shot(const TArray<FVector>& Endpoints);
	virtual void Shot_Implementation(const TArray<FVector>& Endpoints);

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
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
	static void Lock(FConstraintInstance& Constraint);
	static void Unlock(FConstraintInstance& Constraint, const FConstraintProfileProperties& UnlockedProfile);

private:
	friend class UShootComponent;

	void ScheduleShotSmoke();
	void SpawnShotSmoke();
	void ClearShotSmoke();

	/** Optional Niagara system authored for one-shot playback. */
	UPROPERTY(EditDefaultsOnly, Category = "Firearm|Smoke")
	TObjectPtr<UNiagaraSystem> SmokeSystem;

	/** Seconds after the most recent shot before smoke starts. */
	UPROPERTY(EditDefaultsOnly, Category = "Firearm|Smoke", meta = (ClampMin = "0.0", Units = "s"))
	float SmokeDelay = 0.25f;

	/** Socket on the firearm's root component used for smoke. */
	UPROPERTY(EditDefaultsOnly, Category = "Firearm|Smoke")
	FName SmokeSocketName = TEXT("Muzzle");

	FTimerHandle SmokeTimer;
	TWeakObjectPtr<UNiagaraComponent> ActiveSmoke;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Ammo", meta = (AllowPrivateAccess = "true"))
	EAmmoType AmmoType = EAmmoType::None;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Ammo",
		meta = (AllowPrivateAccess = "true", MustImplement = "/Script/VRShooter.Recharger"))
	TSubclassOf<AInteractableActor> RechargerClass;

	UPROPERTY(EditDefaultsOnly, Category = "Ammo", meta = (DisplayName = "Enable direct recharge"))
	bool bEnableDirectRecharge = false;

	UPROPERTY(Transient)
	TObjectPtr<UShootComponent> Shooting;

	UPROPERTY(Transient)
	TObjectPtr<UTracerPoolComponent> Tracers;
};
