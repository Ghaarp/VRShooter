#pragma once

#include "CoreMinimal.h"
#include "InteractiveSystem/Component/ItemActionComponent.h"
#include "ShootComponent.generated.h"

class UPrimitiveComponent;

UENUM(BlueprintType)
enum class EFireMode : uint8
{
	Single,
	SemiAuto,
	Auto
};

UCLASS(ClassGroup = (Firearm), meta = (BlueprintSpawnableComponent))
class VRSHOOTER_API UShootComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UShootComponent();
	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

	bool TriggerInput(const FItemActionInput& Input);
	void ReleaseTrigger(UInteractionPoint* Point, uint32 AttachmentId);
	bool CanExecuteTrigger() const;
	bool CanFire() const;
	void NotifyBoltEnd(bool bAtRear);
	void BuildShotArgs(FItemActionArgs& Args) const;
	void ExecuteShot(const FItemActionArgs& Args);
	bool ConfirmMechanismShot(FItemActionArgs& Args);
	void PlayMechanismShot(const FItemActionArgs& Args);
	void UpdateFire();
	void ApplyRecoil(FName Body);

	EFireMode GetFireMode() const { return FireMode; }
	double GetShotInterval() const { return 60.0 / FMath::Max(1.0, static_cast<double>(RoundsPerMinute)); }
	int32 GetProjectileCount() const { return ProjectileDirections.Num(); }
	FName GetMuzzleSocketName() const { return MuzzleSocketName; }
	bool HasChamberedRound() const { return bHasChamberedRound; }
	int32 GetVirtualShots() const { return VirtualShots; }

private:
	friend class FRifleCycleNetworkPIETest;
	friend class FFirearmTriggerModesTest;

	bool TryGetMuzzleTransform(FTransform& OutTransform) const;
	bool TraceShot(const FTransform& Muzzle, const FVector& Direction, FHitResult& Hit) const;
	void ApplyShotImpacts();
	void ApplyHitImpulse(const FHitResult& Hit, const FVector& Direction);
	void PlayShot(const FItemActionArgs& Args, bool bCycle = true);
	void TickObservedFire();
	void SetBurstActive(bool bActive);
	double GetServerTime() const;

	UFUNCTION(Server, Reliable)
	void ServerSetTriggerHeld(UInteractionPoint* Point, uint32 AttachmentId, bool bHeld);
	UFUNCTION(NetMulticast, Reliable)
	void MulticastSetBurstActive(bool bActive);
	UFUNCTION(NetMulticast, Reliable)
	void MulticastShotImpact(UPrimitiveComponent* Target, FName Bone, FVector_NetQuantize10 Impulse, FVector_NetQuantize10 LocalPoint);
	UFUNCTION()
	void OnRep_ShotStart();

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Firearm|Shot", meta = (AllowPrivateAccess = "true"))
	EFireMode FireMode = EFireMode::Auto;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Firearm|Shot", meta = (ClampMin = "1", AllowPrivateAccess = "true"))
	float RoundsPerMinute = 120.f;

	UPROPERTY(EditDefaultsOnly, Category = "Firearm|Shot")
	FName MuzzleSocketName = TEXT("Muzzle");

	/** One direction per projectile, relative to the muzzle's forward axis. */
	UPROPERTY(EditDefaultsOnly, Category = "Firearm|Shot")
	TArray<FRotator> ProjectileDirections = { FRotator::ZeroRotator };

	UPROPERTY(EditDefaultsOnly, Category = "Firearm|Shot", meta = (ClampMin = "1", Units = "cm"))
	float ShotRange = 10000.f;

	UPROPERTY(EditDefaultsOnly, Category = "Firearm|Shot", meta = (ClampMin = "0"))
	float ShotImpactImpulse = 100.f;

	UPROPERTY(EditDefaultsOnly, Category = "Firearm|Shot")
	FName RecoilSocketName = TEXT("Recoil");

	UPROPERTY(EditDefaultsOnly, Category = "Firearm|Shot", meta = (ClampMin = "0"))
	float RecoilImpulse = 75.f;

	UPROPERTY(Replicated, VisibleInstanceOnly, BlueprintReadOnly, Category = "Firearm", meta = (AllowPrivateAccess = "true"))
	bool bHasChamberedRound = false;

	UPROPERTY(Replicated, VisibleInstanceOnly, BlueprintReadOnly, Category = "Firearm", meta = (AllowPrivateAccess = "true"))
	int32 VirtualShots = 0;

	UPROPERTY(Replicated)
	bool bBurstActive = false;

	UPROPERTY(ReplicatedUsing = OnRep_ShotStart)
	double ShotStartServerTime = -1.;

	TWeakObjectPtr<UInteractionPoint> TriggerGrip;
	uint32 TriggerAttachmentId = 0;
	bool bPressConsumed = false;
	TOptional<int32> PredictedSingleShot;
	TArray<FItemActionArgs> ObservedShots;
	double NextObservedShotTime = -1.;
	int32 UnconfirmedVisualShots = 0;
};
