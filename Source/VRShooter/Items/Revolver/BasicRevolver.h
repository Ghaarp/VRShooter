#pragma once

#include "Items/Firearm/Firearm.h"
#include "InteractiveSystem/Component/InteractionPoint.h"
#include "PhysicsEngine/ConstraintInstance.h"
#include "BasicRevolver.generated.h"

class USkeletalMeshComponent;
class UColtChamber;
class AColtCartridge;
class AColtSpentCasing;
class USoundBase;

USTRUCT(BlueprintType)
struct FRevolverSliderSettings
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, Category = "Slider", meta = (ClampMin = "0.01", Units = "cm"))
	float Travel = 0.6f;

	UPROPERTY(EditAnywhere, Category = "Slider", meta = (ClampMin = "0.01"))
	float SpringStiffness = 180.f;

	UPROPERTY(EditAnywhere, Category = "Slider", meta = (ClampMin = "0"))
	float SpringDamping = 18.f;
};

USTRUCT()
struct FRevolverInputSample
{
	GENERATED_BODY()
	UPROPERTY() float Trigger = 0.f;
	UPROPERTY() float HammerPull = 0.f;
	UPROPERTY() float PeakTrigger = 0.f;
	UPROPERTY() uint32 ReloadGeneration = 0;
	UPROPERTY() bool bManual = false;
	UPROPERTY() bool bCanceled = false;
};

USTRUCT()
struct FRevolverMechanismState
{
	GENERATED_BODY()
	UPROPERTY() float Trigger = 0.f;
	UPROPERTY() float Hammer = 0.f;
	UPROPERTY() float CylinderTravel = 0.f;
	UPROPERTY() uint32 IndexedSteps = 0;
	UPROPERTY() uint32 ReloadGeneration = 0;
	UPROPERTY() bool bIndexed = false;
	UPROPERTY() bool bHammerLatched = false;
	UPROPERTY() bool bManualArmed = false;
	UPROPERTY() bool bManualConsumed = false;
	UPROPERTY() bool bCycleFired = false;
	UPROPERTY() bool bNeedsRest = true;
};

struct FRevolverMechanismPose
{
	float Trigger = 0.f;
	float Hammer = 0.f;
	float CylinderDegrees = 0.f;
};

UCLASS(ClassGroup=(Interaction), meta=(BlueprintSpawnableComponent))
class VRSHOOTER_API URevolverRecoilPoint : public UInteractionPoint
{
	GENERATED_BODY()

public:
	virtual bool IsInteractionEnabled() const override;
};

UCLASS(ClassGroup=(Interaction), meta=(BlueprintSpawnableComponent))
class VRSHOOTER_API URevolverEjectorPoint : public UInteractionPoint
{
	GENERATED_BODY()

public:
	virtual bool IsInteractionEnabled() const override;
};

UCLASS(Abstract, Blueprintable)
class VRSHOOTER_API ABasicRevolver : public AFirearm
{
	GENERATED_BODY()

public:
	virtual void Tick(float DeltaSeconds) override;
	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;
	virtual void ReloadAction_Implementation() override;
	virtual bool UsesAnalogPrimaryAction() const override { return true; }
	virtual void ActionInput_Implementation(const FItemActionInput& Input) override;
	virtual bool CanExecuteItemAction(bool bSecondary) const override { return bSecondary; }
	virtual bool CanFire() const override;
	virtual bool HasChamberedRound() const override;
	FRevolverMechanismPose GetMechanismPose() const;
	const FRevolverMechanismState& GetMechanismState() const { return Mechanism; }
	UColtChamber* GetIndexedChamber() const;
	int32 GetDryFireCount() const { return DryFireCount; }
	bool CanGripRecoil() const { return bReloadConfigured && IsValid(RecoilPoint) && !bCylinderOpen && Stroke == EStroke::Idle; }
	bool CanGripEjector() const;

	UFUNCTION(BlueprintPure, Category = "Revolver|Reload")
	bool IsCylinderOpen() const { return bCylinderOpen; }
	bool AreChambersExposed() const;
	UStaticMesh* GetSpentCasingMesh() const;

protected:
	virtual void BeginPlay() override;

	UFUNCTION(BlueprintImplementableEvent, Category = "Revolver|Reload")
	void OnCylinderOpened();

	UFUNCTION(BlueprintImplementableEvent, Category = "Revolver|Firing")
	void OnDryFire();

private:
	enum class EStroke : uint8 { Idle, Forward, Return };

	struct FReloadPhysics
	{
		FBodyInstance* Frame = nullptr;
		FBodyInstance* Slider = nullptr;
		FBodyInstance* Crane = nullptr;
		FBodyInstance* Ejector = nullptr;
		FConstraintInstance* SliderJoint = nullptr;
		FConstraintInstance* CraneJoint = nullptr;
		FConstraintInstance* EjectorJoint = nullptr;
		double Scale = 1.;
	};

	struct FAxialSlider
	{
		FTransform Home;
		FConstraintProfileProperties UnlockedProfile;
		bool bLocked = true;
	};

	bool ReadReloadPhysics(FReloadPhysics& Physics) const;
	bool ConfigureReload(const FReloadPhysics& Physics);
	bool ConfigureEjector(const FReloadPhysics& Physics);
	void UpdateSlider(const FReloadPhysics& Physics, float DeltaSeconds);
	bool UpdateEjector(const FReloadPhysics& Physics, bool bScaleChanged, bool bExposed);
	void SetEjectorAvailable(bool bAvailable);
	void UpdateChamberContents(const FReloadPhysics& Physics, float DeltaSeconds, bool bManual);
	void EjectChamberContents(const FReloadPhysics& Physics, double SlideRate);
	void CancelChamberSlides();
	void UpdateCylinder(const FReloadPhysics& Physics);
	void OpenCylinder(const FReloadPhysics& Physics);
	void ApplyCylinderState(const FReloadPhysics& Physics, bool bKick);
	FVector GetCraneOpeningAxis(const FQuat& FrameRotation) const;
	void SetSliderLocked(const FReloadPhysics& Physics, bool bLocked);
	void SetAxialSliderLocked(FAxialSlider& Slider, const FRevolverSliderSettings& Settings, FBodyInstance& Body,
		FBodyInstance& Parent, FConstraintInstance& Joint, double Scale, bool bLocked, bool bSpring = true);
	bool ConfigureFiring();
	void TickFiring(float DeltaSeconds);
	bool AdvanceMechanism(FRevolverMechanismState& State, const FRevolverInputSample& Sample) const;
	bool IsFiringGrip(UInteractionPoint* Point, uint32 AttachmentId) const;
	void CommitMechanismInput(const FRevolverInputSample& Sample);
	void ResetFiringForOpen();
	FRevolverMechanismPose MakeMechanismPose(const FRevolverMechanismState& State) const;
	float NormalizeTrigger(float Pressure) const;

	UFUNCTION(Server, Reliable)
	void ServerMechanismInput(UInteractionPoint* Point, uint32 AttachmentId, FRevolverInputSample Sample);

	UFUNCTION(NetMulticast, Reliable)
	void MulticastHammerFall(bool bLiveShot, const FItemActionArgs& Args);

	UFUNCTION()
	void OnRep_Mechanism();

	UFUNCTION(NetMulticast, Reliable)
	void MulticastReloadStroke();

	UFUNCTION()
	void OnRep_CylinderOpen();

	UPROPERTY(Transient)
	TObjectPtr<USkeletalMeshComponent> ReloadMesh;

	UPROPERTY(Transient)
	TObjectPtr<URevolverRecoilPoint> RecoilPoint;

	UPROPERTY(Transient)
	TObjectPtr<URevolverEjectorPoint> EjectorPoint;

	UPROPERTY(ReplicatedUsing = OnRep_CylinderOpen)
	bool bCylinderOpen = false;

	UPROPERTY(Replicated)
	bool bEjectorAvailable = false;

	UPROPERTY(EditDefaultsOnly, Category = "Revolver|Sliders")
	FRevolverSliderSettings RecoilSlider;

	UPROPERTY(EditDefaultsOnly, Category = "Revolver|Sliders")
	FRevolverSliderSettings EjectorSlider {1.2f, 180.f, 18.f};

	UPROPERTY(EditDefaultsOnly, Category = "Revolver|Ejection")
	TSubclassOf<AColtSpentCasing> SpentCasingClass;

	UPROPERTY(EditDefaultsOnly, Category = "Revolver|Ejection", meta = (ClampMin = "1", Units = "cm/s"))
	float EjectionSpeed = 45.f;

	/** Downward angle of the slot exits from world horizontal. 90 disables automatic release. */
	UPROPERTY(EditDefaultsOnly, Category = "Revolver|Ejection", meta = (ClampMin = "0", ClampMax = "90", Units = "deg"))
	float SlideStartAngle;

	/** Full travel time at the slowest rate, also used below the start angle once sliding. */
	UPROPERTY(EditDefaultsOnly, Category = "Revolver|Ejection", meta = (ClampMin = "0.001", Units = "s"))
	float SlideTimeAtThreshold;

	/** Full travel time with the slot exits facing straight down. */
	UPROPERTY(EditDefaultsOnly, Category = "Revolver|Ejection", meta = (ClampMin = "0.001", Units = "s"))
	float SlideTimeAtVertical;

	UPROPERTY(EditDefaultsOnly, Category = "Revolver|Reload", meta = (ClampMin = "0.001", ClampMax = "0.49"))
	float SliderEndTolerance = 0.05f;

	UPROPERTY(EditDefaultsOnly, Category = "Revolver|Reload", meta = (ClampMin = "0.1", Units = "deg"))
	float CraneLatchAngle = 2.f;

	UPROPERTY(EditDefaultsOnly, Category = "Revolver|Reload", meta = (ClampMin = "0.1", Units = "deg"))
	float CraneClearAngle = 8.f;

	UPROPERTY(EditDefaultsOnly, Category = "Revolver|Reload", meta = (ClampMin = "0", ClampMax = "90", Units = "deg"))
	float ChamberAccessAngle = 70.f;

	UPROPERTY(EditDefaultsOnly, Category = "Revolver|Reload", meta = (ClampMin = "0.01", Units = "s"))
	float HalfStrokeDuration = 0.11f;

	UPROPERTY(EditDefaultsOnly, Category = "Revolver|Reload", meta = (ClampMin = "0.01"))
	float OpeningAngularVelocity = 3.f;

	/** Torque toward the open stop in kg cm^2/s^2. Zero disables the bias. */
	UPROPERTY(EditDefaultsOnly, Category = "Revolver|Reload", meta = (ClampMin = "0"))
	float CraneOpeningTorque = 10.f;

	FAxialSlider RecoilMechanism;
	FAxialSlider EjectorMechanism;
	FTransform CraneClosed;
	FTransform CraneUnlockedFrame;
	FConstraintProfileProperties CraneUnlockedProfile;
	double CraneOpeningSign = 1.;
	double AppliedScale = 0.;
	EStroke Stroke = EStroke::Idle;
	float StrokeElapsed = 0.f;
	bool bReloadConfigured = false;
	bool bEjectorConfigured = false;
	bool bEjectorArmed = false;
	bool bSliding = false;
	bool bCraneClear = false;
	bool bAppliedCylinderOpen = false;

	UPROPERTY(EditDefaultsOnly, Category = "Revolver|Firing", meta = (ClampMin = "0", ClampMax = "99"))
	float Threshold = 10.f;

	UPROPERTY(EditDefaultsOnly, Category = "Revolver|Firing", meta = (ClampMin = "0.01", ClampMax = "1"))
	float CylinderLockThreshold = 0.5f;

	UPROPERTY(EditDefaultsOnly, Category = "Revolver|Firing", meta = (ClampMin = "0.01", ClampMax = "1"))
	float HammerCockThreshold = 0.75f;

	UPROPERTY(EditDefaultsOnly, Category = "Revolver|Firing", meta = (ClampMin = "0.01", ClampMax = "1"))
	float FireThreshold = 1.f;

	UPROPERTY(EditDefaultsOnly, Category = "Revolver|Firing")
	bool bTriggerCocksHammer = false;

	UPROPERTY(EditDefaultsOnly, Category = "Revolver|Firing", meta = (ClampMin = "0", Units = "s"))
	float ObserverSmoothingTime = 0.10f;

	UPROPERTY(EditDefaultsOnly, Category = "Revolver|Firing")
	TObjectPtr<USoundBase> DryFireSound;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UColtChamber>> ChamberOrder;

	TArray<float> ChamberAngles;
	UPROPERTY(ReplicatedUsing = OnRep_Mechanism)
	FRevolverMechanismState Mechanism;
	FRevolverMechanismState PredictedMechanism;
	FRevolverMechanismPose ObservedPose, ObserverStart, ObserverTarget;
	float ObserverElapsed = 0.f;
	TWeakObjectPtr<UInteractionPoint> FiringGrip;
	uint32 FiringAttachmentId = 0;
	FRevolverInputSample LastLocalSample;
	FRevolverInputSample LastSentSample;
	float PendingTriggerPeak = 0.f;
	double LastInputSendTime = -1.;
	int32 DryFireCount = 0;
	bool bFiringConfigured = false;
};
