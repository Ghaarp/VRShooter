#pragma once

#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS

#include "CoreMinimal.h"

class UAnimInstance;
class UBlendSpace;
class FAutomationTestBase;

// One instance per isolated pawn. Read after graph evaluation, before the leg solve.
struct FBalanceProbe
{
	FBalanceProbe();
	~FBalanceProbe();
	bool Bind(UAnimInstance& Anim);
	bool Read(double Frames, bool bGameFrames, double Raw);
	static bool Check(FAutomationTestBase& Test);

	FString Error;
	FString Sources;
	double Direct = 0.;
	double Shifted = 0.;
	double Rebuilt = 0.;
	bool bValidCurve = false;
	const UBlendSpace* StrideSpace = nullptr;
	double InputStride = -1.;
	double BlendStride = -1.;

private:
	struct FGraph;
	TUniquePtr<FGraph> Graph;
};

#endif
