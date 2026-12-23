#pragma once

#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS

#include "Tests/AnchoredSlopeIK.h"
#include "Tests/BalanceProbe.h"
#include "Misc/FileHelper.h"

// Controlled transition on level ground. Both panels decide contact from the live input pose.
struct FPivotFootTrial
{
	struct FSettings
	{
		float Rate = 0.f;
		int32 Shorten = 0;
		double Window = 0., Fade = 0., Confirm = 0.;

		bool Load(const FString& Path)
		{
			FString Line;
			TArray<FString> Fields;
			if (!FFileHelper::LoadFileToString(Line, *Path) || Line.ParseIntoArray(Fields, TEXT(","), false) != 5)
				return false;
			return LexTryParseString(Rate, *Fields[0]) && Rate > 0.f && Rate <= 60.f
				&& LexTryParseString(Shorten, *Fields[1]) && Shorten > 0 && Shorten <= 45
				&& LexTryParseString(Window, *Fields[2]) && Window > 0. && Window <= 1.
				&& LexTryParseString(Fade, *Fields[3]) && Fade > 0. && Fade <= Window
				&& LexTryParseString(Confirm, *Fields[4]) && Confirm > 0. && Confirm <= Window;
		}
	};

	struct FContact
	{
		bool bArmed = true;
		double Height = 0., Load = 0., Rising = 0.;
		FVector Residual = FVector::ZeroVector;
		FVector Offset = FVector::ZeroVector;
		int32 Released = INDEX_NONE;
	};

	FContact Contact[2];
	FAnchoredSlopeTrial Trial;
	FBalanceProbe Balance;

	void Locate(const FIKParams& Params, double Phase, bool bReset, const FSettings& Settings,
		double Tolerance, int32 Hz, bool bCompensate)
	{
		// The horizontal plane gives zero dynamic lead, so the two reads coincide.
		const bool bReady = Balance.Read(0., false, Params.BodyBalance);
		for (int32 Side = 0; Side < 2; ++Side)
		{
			auto& Foot = Trial.Feet[Side];
			auto& State = Contact[Side];
			FVector& Shift = Trial.SweepShift[Side];
			Shift = FVector::ZeroVector;
			if (bReset || Phase < 0. || !bReady)
			{
				State = {};
				Foot = {};
				continue;
			}
			const auto& Leg = Side ? Params.RightFoot : Params.LeftFoot;
			const FVector Ball = Leg.FootWorldTransform.GetLocation() + Leg.Geometry->AnkleToSole;
			const double Height = Ball.Z - Params.MeshTransform.GetLocation().Z;
			const double Load = .5 * (1. + (Side ? Balance.Direct : -Balance.Direct));
			const bool bAbove = Height > Tolerance;
			if (bAbove)
				State.bArmed = true;
			State.Rising = Foot.bStance && Height > State.Height && Load < State.Load ? State.Rising + 1. / Hz : 0.;
			Foot.bLand = !Foot.bStance && State.bArmed && !bAbove && Height <= State.Height;
			Foot.bLift = Foot.bStance && (bAbove || State.Rising >= Settings.Confirm);
			State.Height = Height;
			State.Load = Load;
			if (Foot.bLand)
			{
				Foot.Anchor = Ball;
				Foot.bStance = true;
				State.bArmed = false;
				State.Released = INDEX_NONE;
			}
			if (Foot.bLift)
			{
				Foot.bStance = false;
				Foot.Anchor.Reset();
				// Gate by the input change in this experiment, never by a future contact.
				const double SinceCommand = double(Trial.Frame - Hz) / Hz;
				if (bCompensate && Trial.bApplied && SinceCommand >= 0. && SinceCommand <= Settings.Window)
				{
					State.Residual = Foot.LastBall - Ball;
					State.Residual.Z = 0.;
					State.Released = Trial.Frame;
				}
			}
			State.Offset = FVector::ZeroVector;
			if (State.Released != INDEX_NONE)
			{
				const double Time = double(Trial.Frame - State.Released) / Hz;
				State.Offset = State.Residual * (1. - FMath::SmoothStep(0., Settings.Fade, Time));
			}
			Shift = !Trial.bFollowPose && Foot.Anchor.IsSet() ? *Foot.Anchor - Ball : State.Offset;
			Shift.Z = 0.;
		}
	}
};

#endif
