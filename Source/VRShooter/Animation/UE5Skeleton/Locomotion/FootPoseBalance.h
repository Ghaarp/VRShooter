#pragma once

#include "CoreMinimal.h"

class UAnimSequence;

namespace FootSupport
{
	struct FPoseSample
	{
		TWeakObjectPtr<UAnimSequence> Clip;
		FName Curve;
		double Time;
		double Weight;
		double Delta;
		bool bLoop;
	};

	// Game-thread snapshot. The tick records and mutable sample caches stay in the animation graph.
	struct FPoseBalance
	{
		TArray<FPoseSample, TInlineAllocator<8>> Samples;
		double Coverage = 0.;
		double Rebuilt = 0.;
		double Direct = 0.;
		uint32 Generation = 0;
		bool bHasMovementPhase = false;
		bool bComplete = false;

		bool Add(UAnimSequence* Clip, double Weight, double Time, double Delta, bool bLoop);
		void Finish(float Evaluated);
		float Read(float SignedFrames, float Evaluated) const;

	private:
		double TrackWeight = 0.;
		bool bHasPrimary = false;
	};
}
