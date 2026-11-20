#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "InteractiveSystem/UI/InteractionUIComponent.h"
#include "InteractiveSystem/UI/InventoryInteractionUIComponent.h"
#include "Player/VRPlayer.h"
#include "UObject/UnrealType.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FInteractionUIBindingTest, "VRShooter.Interaction.UI.PlayerBinding",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FInteractionUIBindingTest::RunTest(const FString& Parameters)
{
	auto CheckPlayer = [this](const AVRPlayer* Player)
	{
		const TInlineComponentArray<UInteractionUIComponent*> Callouts(Player);
		TestEqual(TEXT("Player has two hand Price Tag sources and four inventory leashes"), Callouts.Num(), 6);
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
		const FName SlotNames[] = {TEXT("LeftSpineInteractionUI"), TEXT("RightSpineInteractionUI"), TEXT("LeftBeltInteractionUI"), TEXT("RightBeltInteractionUI")};
		for (int32 Index = 0; Index < 4; ++Index)
		{
			const FObjectPropertyBase* Property = FindFProperty<FObjectPropertyBase>(AVRPlayer::StaticClass(), SlotNames[Index]);
			if (!TestNotNull(TEXT("Inventory leash property exists"), Property))
				continue;
			const auto* Callout = Cast<UInventoryInteractionUIComponent>(Property->GetObjectPropertyValue_InContainer(Player));
			if (!TestNotNull(TEXT("Inventory has a dedicated leash component"), Callout))
				continue;
			TestEqual(TEXT("Slot owns its diagonal anchor independent of the interacting hand"), static_cast<int32>(Callout->SlotAnchor), Index);
			TestFalse(TEXT("Inventory leash does not follow one hand's cache"), Callout->bFollowHandSelection);
		}
	};
	CheckPlayer(GetDefault<AVRPlayer>());
	UClass* BlueprintClass = LoadClass<AVRPlayer>(nullptr, TEXT("/Game/Player/BP_VRPlayer.BP_VRPlayer_C"));
	if (TestNotNull(TEXT("Existing player Blueprint loads"), BlueprintClass))
		CheckPlayer(BlueprintClass->GetDefaultObject<AVRPlayer>());
	return true;
}

#endif
