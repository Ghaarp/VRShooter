#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "InteractiveSystem/UI/InteractionUIComponent.h"
#include "Player/VRPlayer.h"
#include "UObject/UnrealType.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FInteractionUIBindingTest, "VRShooter.Interaction.UI.PlayerBinding",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FInteractionUIBindingTest::RunTest(const FString& Parameters)
{
	auto CheckPlayer = [this](const AVRPlayer* Player)
	{
		const TInlineComponentArray<UInteractionUIComponent*> Callouts(Player);
		TestEqual(TEXT("Player has exactly two callouts"), Callouts.Num(), 2);
		for (const FName Name : {FName(TEXT("LeftInteractionUI")), FName(TEXT("RightInteractionUI"))})
		{
			const FObjectPropertyBase* Property = FindFProperty<FObjectPropertyBase>(AVRPlayer::StaticClass(), Name);
			if (!TestNotNull(TEXT("Original Blueprint property is retained"), Property))
				continue;
			TestTrue(TEXT("Original Blueprint property type remains compatible"), Property->PropertyClass == UInteractionUIComponent::StaticClass());
			const auto* Callout = Cast<UInteractionUIComponent>(Property->GetObjectPropertyValue_InContainer(Player));
			if (!TestNotNull(TEXT("Existing property references a callout"), Callout))
				continue;
			TestTrue(TEXT("Callout uses the original fixed-anchor implementation"), Callout->GetClass() == UInteractionUIComponent::StaticClass());
			TestTrue(TEXT("Callout retains its original named subobject"), Callout->GetFName() == Name && Callouts.Contains(Callout));
			TestTrue(TEXT("Callout follows the hand selection cache"), Callout->bFollowHandSelection);
		}
	};
	CheckPlayer(GetDefault<AVRPlayer>());
	UClass* BlueprintClass = LoadClass<AVRPlayer>(nullptr, TEXT("/Game/Player/BP_VRPlayer.BP_VRPlayer_C"));
	if (TestNotNull(TEXT("Existing player Blueprint loads"), BlueprintClass))
		CheckPlayer(BlueprintClass->GetDefaultObject<AVRPlayer>());
	return true;
}

#endif
