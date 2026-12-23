#pragma once

#include "CoreMinimal.h"

class SWidget;
class SWindow;
class FPreviewScene;
class UInteractionPointSocket;
class FAutomationTestBase;
struct FPalmEdit;

namespace PalmPanels
{
	TSharedRef<SWidget> Tree(TSharedRef<FPalmEdit> Edit);
	TSharedRef<SWidget> Timeline(TSharedRef<FPalmEdit> Edit);
	TSharedRef<SWindow> Window(TSharedRef<FPalmEdit> Edit, TSharedRef<FPreviewScene> Scene);
#if WITH_DEV_AUTOMATION_TESTS
	void TestControls(FAutomationTestBase& Test, TSharedRef<FPalmEdit> Edit);
	void TestCommands(FAutomationTestBase& Test, UInteractionPointSocket* Socket);
#endif
}
