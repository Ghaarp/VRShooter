#pragma once

#include "CoreMinimal.h"
#include "InteractiveSystem/Actor/InteractableActor.h"
#include "InteractiveSystem/Component/ItemActionComponent.h"
#include "Rifle.generated.h"

class USkeletalMeshComponent;
class ANiagaraBulletTracer;
class UInteractionPoint;
class UMagazineWell;
class UPrimitiveComponent;

UCLASS(Blueprintable)
class VRSHOOTER_API ARifle : public AInteractableActor
{
	GENERATED_BODY()

public:
	virtual void PostInitializeComponents() override;
	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;
	virtual void Tick(float DeltaSeconds) override;
	virtual bool CanExecuteItemAction(bool bSecondary) const override;
	virtual void ActionInput_Implementation(const FItemActionInput& Input) override;
	virtual void OnActionInputReleased(UInteractionPoint* Point, uint32 AttachmentId) override;
	virtual void Action_Implementation(const FItemActionArgs& Args) override;
	virtual void ReloadAction_Implementation() override;
	UMagazineWell* GetMagazineWell() const { return ResolvedMagazineWell; }

	UFUNCTION(BlueprintPure, Category = "Rifle|Bolt")
	float GetBoltTravel() const { return BoltTravel; }

	UFUNCTION(BlueprintPure, Category = "Rifle")
	bool CanFire() const;
	bool HasChamberedRound() const { return bHasChamberedRound; }
	int32 GetVirtualShots() const { return VirtualShots; }

	/** Local physical end-stop transition. A full return rearms the rear event. */
	UFUNCTION(BlueprintImplementableEvent, Category = "Rifle|Bolt")
	void OnBoltEndReached(bool bAtRear);

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

private:
	friend class FRifleCycleNetworkPIETest;

	virtual void BuildActionArgs(FItemActionArgs& Args) const override;
	bool TryGetMuzzleTransform(FTransform& OutTransform) const;
	bool TraceShot(const FTransform& Muzzle, FHitResult& Hit) const;
	void ApplyShotImpact();
	void ApplyRecoil();
	void PlayShotTracer(const FVector& Endpoint);
	void StartVisualShot(const FItemActionArgs& Args);
	void TickBolt(float DeltaSeconds);
	void TickObservedFire();
	void SetBurstActive(bool bActive);
	double GetShotInterval() const { return 60.0 / FMath::Max(1.0, static_cast<double>(RoundsPerMinute)); }
	void SampleBoltTravel(float Travel);
	float AdvanceAutomaticStroke(float DeltaSeconds);
	double GetServerTime() const;
	UFUNCTION()
	void OnRep_ShotStart();
	UFUNCTION(Server, Reliable)
	void ServerSetTriggerHeld(UInteractionPoint* Point, uint32 AttachmentId, bool bHeld);
	UFUNCTION(NetMulticast, Reliable)
	void MulticastSetBurstActive(bool bActive);
	UFUNCTION(NetMulticast, Reliable)
	void MulticastShotImpact(UPrimitiveComponent* Target, FName Bone, FVector_NetQuantize10 Impulse, FVector_NetQuantize10 LocalPoint);

	TWeakObjectPtr<UInteractionPoint> TriggerGrip;
	uint32 TriggerAttachmentId = 0;
	UPROPERTY(Replicated)
	bool bBurstActive = false;

	TArray<FItemActionArgs> ObservedShots;
	double NextObservedShotTime = -1.;
	int32 UnconfirmedVisualShots = 0;

	UPROPERTY(Replicated, VisibleInstanceOnly, BlueprintReadOnly, Category = "Rifle", meta = (AllowPrivateAccess = "true"))
	bool bHasChamberedRound = false;

	UPROPERTY(Replicated, VisibleInstanceOnly, BlueprintReadOnly, Category = "Rifle", meta = (AllowPrivateAccess = "true"))
	int32 VirtualShots = 0;

	/** Sets the duration of one complete automatic bolt cycle. */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Rifle|Shot", meta = (ClampMin = "1", AllowPrivateAccess = "true"))
	float RoundsPerMinute = 120.f;

	UPROPERTY(EditDefaultsOnly, Category = "Rifle|Shot")
	FName MuzzleSocketName = TEXT("Muzzle");

	UPROPERTY(EditDefaultsOnly, Category = "Rifle|Shot", meta = (ClampMin = "1", Units = "cm"))
	float ShotRange = 10000.f;

	/** Impulse in kg cm/s applied along the shot at the impact point. */
	UPROPERTY(EditDefaultsOnly, Category = "Rifle|Shot", meta = (ClampMin = "0"))
	float ShotImpactImpulse = 100.f;

	UPROPERTY(EditDefaultsOnly, Category = "Rifle|Shot")
	FName RecoilSocketName = TEXT("Recoil");

	/** Impulse in kg cm/s along the recoil socket's local +X. */
	UPROPERTY(EditDefaultsOnly, Category = "Rifle|Shot", meta = (ClampMin = "0"))
	float RecoilImpulse = 75.f;

	UPROPERTY(EditDefaultsOnly, Category = "Rifle|Shot")
	TSubclassOf<ANiagaraBulletTracer> TracerClass;

	UPROPERTY(Transient)
	TArray<TObjectPtr<ANiagaraBulletTracer>> TracerPool;

	UPROPERTY(ReplicatedUsing = OnRep_ShotStart)
	double ShotStartServerTime = -1.;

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
