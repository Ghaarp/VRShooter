#pragma once

#include "Components/ActorComponent.h"
#include "Animation/UE5Skeleton/ControlRig/Interface/BodyIKCalculator.h"
#include "LegsIKComponent.generated.h"

class UCharacterMovementComponent;

struct FLegSweep
{
	FVector Start = FVector::ZeroVector;
	FVector End = FVector::ZeroVector;
	FVector Extent = FVector::ZeroVector;
	FQuat Rotation = FQuat::Identity;
	FHitResult Hit;
	TOptional<double> Bottom;
	// Includes a blocking side face, which can raise the foot but cannot carry load.
	TOptional<double> Clearance;
#if WITH_DEV_AUTOMATION_TESTS
	int32 SweepCount = 0;
	FVector ControlBall = FVector::ZeroVector;
	bool bStance = false;
	bool bMovingSolve = false;
	bool bReleased = false;
	double PelvisOffset = 0.;
	double Direct = 0.;
	double Shifted = 0.;
	double TerrainOffsetFrames = 0.;
	double ReleaseZ = 0.;
	double GroundZ = 0.;
	double PelvisAdjust = 0.;
	double PelvisRequest = 0.;
	FVector AnimatedHip = FVector::ZeroVector;
	FVector AnimatedKnee = FVector::ZeroVector;
	FVector AnimatedAnkle = FVector::ZeroVector;
	FVector AnimatedBall = FVector::ZeroVector;
	FVector AnkleTarget = FVector::ZeroVector;
	TOptional<FVector> SupportAnkle;
	bool bAnimatedContact = false;
	bool bTerrainSuspended = false;
	double ShorterLeg = 0.;
	double FootAlpha = 0.;
	double BodyAlpha = 0.;
	double RequestedBodyZ = 0.;
	double RequestedViewZ = 0.;
	double Lift = 0.;
	double RequestedZ = 0.;
	double SmoothedZ = 0.;
	double LimitedZ = 0.;
#endif
};

UCLASS(ClassGroup=(Custom), Config=Game, DefaultConfig, meta=(BlueprintSpawnableComponent))
class VRSHOOTER_API ULegsIKComponent : public UActorComponent, public IBodyIKCalculator
{
	GENERATED_BODY()

public:
	/** Suspend terrain IK when the box bottoms differ by more than this share of the shorter leg. */
	UPROPERTY(Config, EditDefaultsOnly, Category="Limits", meta=(ClampMin="0", DisplayName="Maximum Foot Height Difference (%)"))
	float MaximumFootHeightDifferencePercent;

	/** Maximum grounded hip-to-ankle distance as a percentage of the leg chain. */
	UPROPERTY(Config, EditDefaultsOnly, Category="Limits", meta=(ClampMin="1", ClampMax="100", DisplayName="Maximum Leg IK Reach (%)"))
	float MaximumLegIKReachPercent;

	/** At or below this speed the lower box sets support height. */
	UPROPERTY(Config, EditDefaultsOnly, Category="Support", meta=(ClampMin="0", Units="cm/s"))
	float FootSupportStationarySpeed;

	/** Distance tolerance for treating contacts as part of the same ramp. */
	UPROPERTY(Config, EditDefaultsOnly, Category="Support", meta=(ClampMin="0", Units="cm"))
	float FootSupportSurfaceTolerance;

	/** Animated sole height above the mesh base at which a foot still counts as planted. */
	UPROPERTY(Config, EditDefaultsOnly, Category="Support", meta=(ClampMin="0", Units="cm"))
	float AnimatedSoleContactTolerance;

	UPROPERTY(Config, EditDefaultsOnly, Category="Footprint", meta=(ClampMin="0", DisplayName="Upward Sweep (%)"))
	float LegSweepUpPercent;

	UPROPERTY(Config, EditDefaultsOnly, Category="Footprint", meta=(ClampMin="0", DisplayName="Downward Sweep (%)"))
	float LegSweepDownPercent;

	/** Higher values move each sole toward its world height faster. */
	UPROPERTY(Config, EditDefaultsOnly, Category="Interpolation", meta=(ClampMin="0.01", DisplayName="Feet Interpolation Speed"))
	float FeetInterpolationSpeed;

	/** Response to changes in support height for the pelvis and local VR terrain tracking. */
	UPROPERTY(Config, EditDefaultsOnly, Category="Interpolation", meta=(ClampMin="0.01", DisplayName="Pelvis Interpolation Speed"))
	float PelvisInterpolationSpeed;

	virtual FLegsIKData CalculateLegsIK(FIKParams& Params) override;
	virtual FQuat CalculateSpineIK(const FTransform& MeshTransform) override;
	void ResetLegInterpolation() { History.Reset(); }
	static bool ExceedsHeightLimit(double LeftZ, double RightZ, double ShorterLeg, double Percent);

#if WITH_DEV_AUTOMATION_TESTS
	struct FAnchoredSlopeTrial* SlopeTrial = nullptr;
	const FLegSweep& GetLastSweep(bool bLeft) const { return LastSweeps[bLeft ? 0 : 1]; }
	int32 GetLegSolveCount() const { return LegSolveCount; }
	float GetLastBodyBalance() const { return LastBodyBalance; }
	float GetLastScaledDefaultPelvisOffset() const { return LastPelvisOffset; }
	double GetLastBodySupportZ() const { return History.IsSet() ? History->BodyZ : 0.; }
	double GetLastViewSupportZ() const { return History.IsSet() ? History->ViewZ : 0.; }
	double GetTraceOffset() const { return TraceOffset * PreviousScale; }
	FVector GetTraceExtent() const { return BoxExtent * PreviousScale; }
#endif

private:
	UPROPERTY(Config, EditDefaultsOnly, Category="Pose", meta=(Units="cm"))
	float DefaultPelvisOffset;

	UPROPERTY(Config, EditDefaultsOnly, Category="Footprint", meta=(Units="cm"))
	FVector BoxExtent;

	UPROPERTY(Config, EditDefaultsOnly, Category="Footprint", meta=(Units="cm"))
	float TraceOffset;

	UPROPERTY(Config, EditDefaultsOnly, Category="Footprint")
	bool bUseFootPitchAngle;

	UPROPERTY(Config, EditDefaultsOnly, Category="Footprint")
	bool bUseFootYawAngle;

	UPROPERTY(Config, EditDefaultsOnly, Category="Footprint")
	bool bUseFootRollAngle;

	UPROPERTY(Config, EditDefaultsOnly, Category="Footprint")
	bool bDrawDebug;

	struct FMovingFoot
	{
		double GroundZ = 0.;
		double Height = 0.;
		double Load = 0.;
		double RisingSeconds = 0.;
		double ReleaseZ = 0.;
		double ReleaseBase = 0.;
		bool bArmed = true;
		bool bStance = false;

		bool UpdateContact(double Lift, double Share, double Band, double Delta, double Confirm);
	};

	struct FMovingSupport
	{
		FMovingFoot Feet[2];
		double TerrainOffsetFrames = 0.;
		double PelvisRequest = 0.;
		double PelvisAdjust = 0.;
	};

	enum class ETraceSupport : uint8 { Air, Suspended, Pair, Left, Right, LeftSide, RightSide, None };

	struct FHistory
	{
		double BodyZ = 0.;
		double ViewZ = 0.;
		double BaseZ = 0.;
		double SoleZ[2] = {};
		ETraceSupport Traces = ETraceSupport::Air;
		double AppliedZ = 0.;
		double TransferStartZ = 0.;
		double Remaining = 0.;
		TOptional<FMovingSupport> Moving;
		bool bLeftPrimary = true;
	};

	void Sweep(const FSocketParams& Foot, int32 Side, double BaseZ, double Scale,
		const UCharacterMovementComponent& Movement, FLegSweep& Sample) const;

	TOptional<FHistory> History;
	FVector PreviousMesh = FVector::ZeroVector;
	float PreviousScale = 0.f;
	FQuat InterpolatedSpineRotation = FQuat::Identity;

#if WITH_DEV_AUTOMATION_TESTS
	FLegSweep LastSweeps[2];
	int32 LegSolveCount = 0;
	float LastBodyBalance = 0.f;
	float LastPelvisOffset = 0.f;
#endif
};
