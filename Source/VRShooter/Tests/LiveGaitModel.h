#pragma once

#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS

#include "Tests/LiveGait.h"
#include "Curves/RichCurve.h"

class UBlendSpace;
class ULocomotionAnimation;

namespace LiveGait
{
	// Init snapshots the authored data on the game thread, before binding transient spaces.
	class FModel
	{
	public:
		bool Init(ULocomotionAnimation& Anim, FString& Error);
		double WalkPeriod() const;
		double StepLength(double X, double Y, double ForwardShare) const;
		void Update(int32 Variant, double SignedSpeed, double ForwardShare, double Delta, const FSettings& Settings, FPanel& Panel);

	private:
		struct FClip
		{
			FName Name;
			double Period = 0.;
			bool bMarkers = false;
		};

		struct FDirection
		{
			FClip Clips[4];
			bool WinsTie[4][4] = {};
			bool Init(UBlendSpace& Space);
			const FClip* Leader(double X, double Y) const;
		};

		FDirection Forward, Backward;
		FRichCurve WalkCurve, RunCurve;
		double WalkReference = 0., RunReference = 0., FilteredY = 0.;
	};
}

#endif
