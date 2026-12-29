#pragma once

#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS

#include "CoreMinimal.h"

namespace LiveGait
{
	constexpr int32 NumPanels = 4;
	constexpr double WalkSpeed = 150.;
	constexpr double MaxSpeed = 350.;
	enum EJoint { Pelvis, Spine, Chest, Neck, Head, LHip, LKnee, LAnkle, LBall, RHip, RKnee, RAnkle, RBall,
		LShoulder, LElbow, LWrist, RShoulder, RElbow, RWrist, NumJoints };

	struct FSettings
	{
		double FullRun = 0.;
		double HalfLifeMs = 0.;
		static bool ParseNumber(FString Text, double& Value);
		bool Load(FString& Error);
		bool IsValid() const;
	};

	struct FPanel
	{
		// X forward, Y up. Units are centimetres above the ground at the capsule base.
		FVector2D Joints[NumJoints] = {};
		double Stride = 0., RequestedY = 0., AppliedY = -1., PlayRate = 0.;
		double PredictedForward = 0., MeasuredForward = -1.;
		double WalkWeight = 0., RunWeight = 0., StepCm = 0., PelvisDelta = 0.;
		// Negative means unavailable. Slip is the magnitude in cm/s.
		double Phase = -1., Cadence = -1., Slip[2] = {-1., -1.};
		FName Player, Leader, Predicted;
		bool bSaturated = false, bMismatch = false, bBackward = false;
		bool DirectionMismatch() const { return MeasuredForward >= 0. && FMath::Abs(PredictedForward - MeasuredForward) > 0.001; }
	};

	struct FFrame
	{
		int64 Index = 0;
		double Time = 0., Speed = 0., Travel = 0.;
		FPanel Panels[NumPanels];
		FPanel Gameplay; // Only populated for the automation comparison.
	};

	class FSession
	{
	public:
		FSession();
		~FSession();
		bool Reset(FString& Error, bool bCheckControl = false);
		bool Advance(double Speed, float Delta, const FSettings& Settings, FFrame& Out, FString& Error);

	private:
		struct FScene;
		TUniquePtr<FScene> Scene;
	};
}

#endif
