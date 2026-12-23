#pragma once

#include "CoreMinimal.h"

namespace FootSupport
{
	inline const FName BalanceName(TEXT("FootSupportBalance"));
	inline const FName LegacyName(TEXT("BodyPosition"));

	inline double TravelAngle(const FVector& Left, const FVector& Right, const FVector& Velocity)
	{
		const FVector Across = Right - Left;
		const double Ahead = Across | Velocity.GetSafeNormal2D();
		if (!FMath::IsFinite(Ahead) || FMath::IsNearlyZero(Ahead))
			return 0.;
		return FMath::RadiansToDegrees(FMath::Atan2(Ahead > 0. ? Across.Z : -Across.Z, Across.Size2D()));
	}

	inline float AddFrameOffset(double TerrainFrames, float Manual)
	{
		const float Base = FMath::IsFinite(Manual) ? Manual : 0.f;
		const double Frames = Base + TerrainFrames;
		return FMath::Abs(Frames) <= TNumericLimits<float>::Max() ? float(Frames) : Base;
	}

	inline float FrameOffset(double Angle, float Manual, float DegreesPerFrame)
	{
		const bool bValid = FMath::IsFinite(Angle) && FMath::IsFinite(DegreesPerFrame) && DegreesPerFrame > 0.f;
		return AddFrameOffset(bValid ? -Angle / DegreesPerFrame : 0., Manual);
	}

	// Zero is a valid sample at the middle of a weight transfer.
	template<typename TRead>
	float ReadBalance(TRead Read, FName Binding = BalanceName)
	{
		float Value = 0.f;
		const bool bStandard = Binding == LegacyName || Binding == BalanceName;
		if (!Read(bStandard ? BalanceName : Binding, Value) && (!bStandard || !Read(LegacyName, Value)))
			return 0.f;
		return FMath::IsFinite(Value) ? Value : 0.f;
	}
}
