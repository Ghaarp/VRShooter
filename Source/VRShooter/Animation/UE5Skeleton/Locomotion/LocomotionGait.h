#pragma once

#include "CoreMinimal.h"

namespace LocomotionGait
{
	inline float HalfLifeAlpha(float DeltaSeconds, float HalfLife)
	{
		if (!FMath::IsFinite(HalfLife) || HalfLife <= 0.f)
			return 1.f;
		return FMath::IsFinite(DeltaSeconds) ? 1.f - FMath::Exp2(-FMath::Max(DeltaSeconds, 0.f) / HalfLife) : 0.f;
	}

	// Nominal travel in cm per cycle. The weights include current direction and stance, excluding idle.
	struct FTravel
	{
		double Walk = 0.;
		double Run = 0.;
		double Crouch = 0.;

		double Distance(double X, double Y) const
		{
			const double WalkWeight = FMath::Min(X, 1. - Y);
			return Walk * WalkWeight + Run * (X - WalkWeight) + Crouch * X;
		}

		// Invert the two triangles on either side of the full walk to run pose diagonal.
		double StrideFor(double DistanceCm, double Y) const
		{
			const double Split = 1. - Y;
			const double Boundary = Split * (Walk + Crouch);
			return DistanceCm <= Boundary ? DistanceCm / (Walk + Crouch)
				: Split + (DistanceCm - Boundary) / (Run + Crouch);
		}
	};

	struct FResult
	{
		double Level = 0.;
		double Target = 0.;
		float Stride = 0.f;
		double Achieved = 0.;
		double RequestedRate = 0.;
		float PlayRate = 0.f;
	};

	struct FRequest
	{
		double Speed = 0.;
		double TargetX = 0.;
		double TargetY = 0.;
		double FilteredY = 0.;
		double Ceiling = 1.;
		float PreviousX = 0.f;
		float Alpha = 1.f;

		FResult Solve(const FTravel& Travel, double Period, float MaxRate) const
		{
			FResult Result;
			// A stopped graph may have no movement players. Its step still decays.
			if (Speed != 0.)
			{
				if (!FMath::IsFinite(Speed)
					|| Speed < 0.
					|| !FMath::IsFinite(Period)
					|| Period <= 0.
					|| !FMath::IsFinite(Travel.Walk + Travel.Run + Travel.Crouch)
					|| Travel.Walk + Travel.Crouch <= 0.
					|| Travel.Run + Travel.Crouch <= 0.)
					return {};

				const double Desired = Travel.Distance(TargetX, TargetY);
				Result.Level = FMath::Clamp(Travel.StrideFor(Desired, FilteredY), 0., 1.);
				Result.Target = FMath::Min(Result.Level, Ceiling);
			}

			// Only the target is grade-limited. Never clip the filtered step on entry.
			Result.Stride = FMath::Lerp(PreviousX, float(Result.Target), Alpha);
			if (Speed == 0.)
				return Result;

			Result.Achieved = Travel.Distance(Result.Stride, FilteredY);
			if (Result.Achieved > 0. && FMath::IsFinite(Result.Achieved))
			{
				Result.RequestedRate = Speed * Period / Result.Achieved;
				if (MaxRate > 0.f && FMath::IsFinite(MaxRate) && FMath::IsFinite(Result.RequestedRate))
					Result.PlayRate = float(FMath::Min(Result.RequestedRate, double(MaxRate)));
			}
			return Result;
		}
	};
}
