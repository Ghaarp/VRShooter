#if WITH_DEV_AUTOMATION_TESTS

#include "Animation/UE5Skeleton/Locomotion/FootSupportBalance.h"
#include "Misc/AutomationTest.h"
#include <limits>

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFootSupportBalanceTest, "VRShooter.Movement.BodyMesh.FootSupportBalance",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFootSupportBalanceTest::RunTest(const FString&)
{
	TMap<FName, float> Curves;
	const auto Read = [&Curves](FName Name, float& Value)
	{
		const float* Sample = Curves.Find(Name);
		if (Sample)
			Value = *Sample;
		return Sample != nullptr;
	};
	TestEqual(TEXT("Missing"), FootSupport::ReadBalance(Read), 0.f);
	Curves.Add(FootSupport::LegacyName, 0.6f);
	TestEqual(TEXT("Old channel"), FootSupport::ReadBalance(Read), 0.6f);
	Curves.Add(FootSupport::BalanceName, 0.f);
	TestEqual(TEXT("Explicit zero"), FootSupport::ReadBalance(Read, FootSupport::LegacyName), 0.f);
	Curves.Add(FootSupport::BalanceName, std::numeric_limits<float>::quiet_NaN());
	TestEqual(TEXT("Non-finite"), FootSupport::ReadBalance(Read), 0.f);
	Curves.Remove(FootSupport::LegacyName);
	Curves.Add(FootSupport::BalanceName, -0.5f);
	TestEqual(TEXT("New channel"), FootSupport::ReadBalance(Read), -0.5f);
	Curves.Add(TEXT("Custom"), 0.8f);
	TestEqual(TEXT("Custom binding"), FootSupport::ReadBalance(Read, TEXT("Custom")), 0.8f);
	return true;
}

#endif
