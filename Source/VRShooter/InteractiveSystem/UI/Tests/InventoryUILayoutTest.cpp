#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "InteractiveSystem/UI/InteractionUILayout.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FInventoryUILayoutTest, "VRShooter.Interaction.UI.InventoryLayout",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FInventoryUILayoutTest::RunTest(const FString& Parameters)
{
	using namespace InteractionUILayout;
	for (double Radius : {0., 25., 1000.})
		for (int32 Index = 0; Index < 4; ++Index)
		{
			FLayout Layout;
			TestTrue(TEXT("Every slot has a valid diagonal layout"), BuildInventorySlot(Index, 100., Radius,
				FVector2D(35., 25.), FVector2D(28., 5.), FVector2D(20., 5.), 1., Layout));
			TestEqual(TEXT("There are exactly four fixed slot anchors"), Layout.Anchors.Num(), 4);
			const double Side = Index % 2 == 0 ? -1. : 1.;
			const double Height = Index < 2 ? 1. : -1.;
			TestTrue(TEXT("Slot side is fixed"), Layout.Anchor.Y * Side >= 0.);
			TestTrue(TEXT("Spine is above and belt is below center"), Layout.Anchor.Z * Height >= 0.);
			TestTrue(TEXT("Anchor lies on a 45 degree diagonal"), FMath::IsNearlyEqual(FMath::Abs(Layout.Anchor.Y), FMath::Abs(Layout.Anchor.Z)));
			const double EffectiveRadius = FVector2D(Layout.Anchor.Y, Layout.Anchor.Z).Size();
			for (const FVector& Anchor : Layout.Anchors)
				TestTrue(TEXT("All four anchors lie on one circle"), FMath::IsNearlyEqual(FVector2D(Anchor.Y, Anchor.Z).Size(), EffectiveRadius));
			if (Radius == 25.)
				TestTrue(TEXT("Normal radius preserves the requested physical circle"), FMath::IsNearlyEqual(EffectiveRadius, Radius));
			TestTrue(TEXT("Underline extends toward the slot's side"), (Layout.End.Y - Layout.Anchor.Y) * Side > 0.);
			TestTrue(TEXT("Name is above its underline"), Layout.LabelCenter.Z > Layout.Anchor.Z);
			const double SafeX = 100. * FMath::Tan(FMath::DegreesToRadians(35.));
			const double SafeY = 100. * FMath::Tan(FMath::DegreesToRadians(25.));
			TestTrue(TEXT("Entire label stays horizontally inside the safe cone"), FMath::Abs(Layout.LabelCenter.Y) + Layout.LabelSize.X * 0.5 <= SafeX + UE_SMALL_NUMBER);
			TestTrue(TEXT("Entire label stays vertically inside the safe cone"), FMath::Abs(Layout.LabelCenter.Z) + Layout.LabelSize.Y * 0.5 <= SafeY + UE_SMALL_NUMBER);
			FLayout ShortName;
			BuildInventorySlot(Index, 100., Radius, FVector2D(35., 25.), FVector2D(28., 5.), FVector2D(3., 5.), 1., ShortName);
			TestTrue(TEXT("Changing item names cannot move a slot anchor"), ShortName.Anchor.Equals(Layout.Anchor));
		}
	return true;
}

#endif
