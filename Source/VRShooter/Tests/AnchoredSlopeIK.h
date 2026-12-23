#pragma once

#if WITH_DEV_AUTOMATION_TESTS

#include "Player/Component/IK/LegsIKComponent.h"

class ACharacter;
class UBoxComponent;

struct FStepMarks
{
	double Stride = 0.;
	double Land[2] = {};
	double Lift[2] = {};

	static bool Read(const FString& Path, TMap<FString, FStepMarks>& Marks);
	static bool MainContact(int32 Start, int32 End, TFunctionRef<double(int32)> Height,
		TFunctionRef<bool(int32)> InBand, int32& Land, int32& Rise);
};

// Owned by one scope in RunSupportCourses. The control records the same incoming pose.
struct FAnchoredSlopeTrial
{
	enum class ESolve { Saved, Anchored, Weighted };
	enum class ETrace { Control, Box, BoxMax };

	struct FFoot
	{
		FLegIKGeometry Geometry;
		FQuat Rotation = FQuat::Identity;
		FVector Ball = FVector::ZeroVector;
		TOptional<FVector> Anchor;
		FVector Correction = FVector::ZeroVector;
		FVector Target = FVector::ZeroVector;
		FVector ControlBall = FVector::ZeroVector;
		FVector LastBall = FVector::ZeroVector;
		double DesiredZ = 0.;
		double PreviousZ = 0.;
		double ReleaseBase = 0.;
		double ReleaseZ = 0.;
		double Weight = 0.;
		double BoxFloor = 0.;
		double PreviousGround = 0.;
		double Ground = 0.;
		double Free = 0.;
		double Offset = 0.;
		bool bHasRange = false;
		bool bLand = false;
		bool bLift = false;
		bool bStance = false;
		double LandPhase = -1.;
		FVector InputAtLand = FVector::ZeroVector;
	};

	const FStepMarks* Marks = nullptr;
	struct FSupportTerrain* Terrain = nullptr;
	int32 Frame = MIN_int32;
	TFunction<double(double)> ReadBalance;
	TFunction<void(const FIKParams&, double, bool)> PrepareContacts;
	double SelectedBalance = 0.;
	const UBoxComponent* Surface = nullptr;
	ESolve Mode = ESolve::Saved;
	ETrace TraceMode = ETrace::Control;
	bool bSmoothTransfer = false;
	bool bDirectXY = false;
	bool bFollowPose = false;
	bool bFilterZ = false;
	double FilterRate = 0.;
	TOptional<double> LastControlZ[2];
	double PelvisRequest = 0.;
	double PelvisAdjust = 0.;
	FVector SweepShift[2] = {};
	int32 RayCount[2] = {};
	double ControlShift = 0.;
	FFoot Feet[2];
	double Phase = -1.;
	double PelvisZ = 0.;
	double BaseZ = 0.;
	double PlaneZ = 0.;
	FVector Normal = FVector::UpVector;
	bool bContinuous = false;
	bool bApplied = false;
	bool bLeftPrimary = true;
	double Body = 0.;
	double FreeShift = 0.;
	double Shift = 0.;
	double Correction = 0.;
	double RecoveryShift = 0.;
	double PreviousPhase = -1.;
	double PreviousBodyOffset = 0.;
	double LastPlaneZ = 0.;
	FVector Center = FVector::ZeroVector;

	static bool Crossed(double Previous, double Current, double Mark);
	void LocateBoxes(const FIKParams& Params, const ACharacter& Player, double FootAlpha, bool bReset);
	bool OnSurface(const FLegSweep& Sweep) const;
	void Update(const FIKParams& Params, const ACharacter& Player, bool bReset, FLegSweep* Sweeps,
		FLegsIKData& Result, double StrideOffset);
	double Height(const FVector& Point) const;
	void Step(int32 Side);
	void Solve(const FIKParams& Params, FLegSweep* Sweeps, FLegsIKData& Result, double StrideOffset);
	void FilterGround(const FLegSweep* Sweeps, double RightWeight);
	void BlendPelvis(FLegsIKData& Result, double StrideOffset, double BodyAlpha);
	FString PelvisSample(int32 Side, double Balance, double StrideOffset, double AppliedTorso) const;
	static FString Columns();
	FString Sample(int32 Side, const ACharacter& Player, const FVector& Eye, const FVector& View,
		double EyeDelta, double Torso) const;
};

#endif
