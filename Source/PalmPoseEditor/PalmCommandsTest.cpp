#include "PalmPanels.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "PalmEdit.h"
#include "BlueprintEditorModule.h"
#include "BlueprintEditorTabs.h"
#include "Editor.h"
#include "Engine/SimpleConstructionScript.h"
#include "SEditorViewport.h"
#include "Widgets/Docking/SDockTab.h"
#include "Editor/Transactor.h"
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "ScopedTransaction.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SEditableText.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/SWindow.h"

namespace
{
TSharedPtr<SWidget> FindControl(const TSharedRef<SWidget>& Root, const TCHAR* Type, const FString& Label = {})
{
	if (Root->GetTypeAsString().StartsWith(Type))
	{
		if (Label.IsEmpty() || Root->GetTag().ToString() == Label)
			return Root;
		if (Root->GetType() == TEXT("SEditableTextBox") && StaticCastSharedRef<SEditableTextBox>(Root)->GetText().ToString() == Label)
			return Root;
		if (Root->GetType() == TEXT("SButton"))
		{
			auto Content = StaticCastSharedRef<SButton>(Root)->GetContent();
			if (Content->GetType() == TEXT("STextBlock") && StaticCastSharedRef<STextBlock>(Content)->GetText().ToString() == Label)
				return Root;
		}
	}
	auto* Children = Root->GetChildren();
	for (int32 I = 0; I < Children->Num(); ++I)
		if (auto Found = FindControl(Children->GetChildAt(I), Type, Label))
			return Found;
	return nullptr;
}

bool SendUndo(bool bRepeat = false)
{
	auto& Slate = FSlateApplication::Get();
	const FModifierKeysState Ctrl(false, false, true, false, false, false, false, false, false);
	const FKeyEvent Key(EKeys::Z, Ctrl, 0, bRepeat, 0, 0);
	const bool bHandled = Slate.ProcessKeyDownEvent(Key);
	Slate.ProcessKeyUpEvent(Key);
	return bHandled;
}

void DragSpinBox(const TSharedRef<SWidget>& Spin)
{
	auto& Slate = FSlateApplication::Get();
	FWidgetPath FocusPath;
	if (!Slate.GeneratePathToWidgetUnchecked(Spin, FocusPath))
		return;
	// A focus path lacks the per-widget pointer positions required for mouse routing.
	TArray<FWidgetAndPointer> Widgets;
	for (int32 I = 0; I < FocusPath.Widgets.Num(); ++I)
		Widgets.Emplace(FocusPath.Widgets[I]);
	const FWidgetPath Path(Widgets);
	Slate.ForceRedrawWindow(Path.GetWindow());
	const uint32 Pointer = FSlateApplication::CursorPointerIndex;
	const TSet<FKey> Held{EKeys::LeftMouseButton};
	const FVector2D At = Slate.GetCursorPos();
	const FVector2D Step(Slate.GetDragTriggerDistance() + 10., 0.);
	// The first move starts the drag and records where the spin box will restore the cursor.
	Slate.RoutePointerDownEvent(Path, FPointerEvent(Pointer, At - Step, At - Step, Held, EKeys::LeftMouseButton, 0, {}));
	Slate.RoutePointerMoveEvent(Path, FPointerEvent(Pointer, At, At - Step, Held, EKeys::Invalid, 0, {}), false);
	// Slate defers slider changes until the next widget tick.
	for (int32 I = 0; I < 2; ++I)
	{
		Slate.RoutePointerMoveEvent(Path, FPointerEvent(Pointer, At + Step * (I + 1), At + Step * I, Held, EKeys::Invalid, 0, {}), false);
		Spin->Tick(Spin->GetCachedGeometry(), Slate.GetCurrentTime(), Slate.GetDeltaTime());
	}
	Slate.RoutePointerUpEvent(Path, FPointerEvent(Pointer, At + Step * 2, At + Step * 2, {}, EKeys::LeftMouseButton, 0, {}));
}

void CheckTextUndo(FAutomationTestBase& Test)
{
	auto& Slate = FSlateApplication::Get();
	auto Focus = Slate.GetKeyboardFocusedWidget();
	if (!Test.TestTrue(TEXT("Focus on text"), Focus && Focus->GetType() == TEXT("SEditableText")))
		return;
	auto Field = StaticCastSharedPtr<SEditableText>(Focus);
	// A spin box's bound value still contains the last commit during text entry.
	Field->SelectAllText();
	const auto Before = Field->GetSelectedText().ToString();
	Slate.ProcessKeyCharEvent(FCharacterEvent('7', FModifierKeysState(), 0, false));
	Field->SelectAllText();
	Test.TestEqual(TEXT("Typing changes text"), Field->GetSelectedText().ToString(), FString(TEXT("7")));
	Test.TestTrue(TEXT("Text undo handled"), SendUndo());
	Field->SelectAllText();
	Test.TestEqual(TEXT("Text undo restores input"), Field->GetSelectedText().ToString(), Before);
	SendUndo();
}

void CheckBlueprintPlacement(FAutomationTestBase& Test, FPalmEdit& Edit, FPalmEdit& Other, TSharedRef<SWindow> Window)
{
	auto& Module = FModuleManager::LoadModuleChecked<FBlueprintEditorModule>("Kismet");
	auto Editor = Module.CreateBlueprintEditor(EToolkitMode::Standalone, nullptr, Edit.Blueprint.Get());
	ON_SCOPE_EXIT { Editor->CloseWindow(EAssetEditorCloseReason::AssetEditorHostClosed); };
	auto& Slate = FSlateApplication::Get();
	Editor->GetTabManager()->TryInvokeTab(FBlueprintEditorTabs::SCSViewportID);
	auto Details = Editor->GetTabManager()->TryInvokeTab(FBlueprintEditorTabs::DetailsID);
	if (!Test.TestTrue(TEXT("Select disposable component"), Details && Editor->FindAndSelectSubobjectEditorTreeNode(Edit.Socket(), false)))
		return;
	Slate.Tick();
	Slate.Tick();
	auto* Actor = Edit.Blueprint->SimpleConstructionScript->GetComponentEditorActorInstance();
	auto* Client = Actor ? GEditor->GetAllViewportClients().FindByPredicate([Actor](FEditorViewportClient* View)
	{
		return View->GetWorld() == Actor->GetWorld();
	}) : nullptr;
	auto View = StaticCastSharedPtr<SEditorViewport>(FindControl(Window, TEXT("SPalmViewport")));
	if (!Test.TestTrue(TEXT("Blueprint and pose viewports"), Client && (*Client)->Viewport && View))
		return;
	auto* BlueprintView = *Client;
	auto PoseView = View->GetViewportClient();
	const auto Camera = PoseView->GetViewLocation();
	const auto Direction = PoseView->GetViewRotation();
	Edit.Resize(40, FPalmEdit::EResize::Rescale);
	Edit.Rotate(Edit.Rotation() * FQuat(FVector::ForwardVector, .25));
	const auto Pending = Edit.Rotation();
	const int32 Frame = Edit.Frame;
	const int32 Joint = Edit.Joint;
	const int32 Changes = Edit.History.Num();
	Other.Values[0].Pressure = .45f;
	Other.Touches[0] = true;
	Other.Preview(true);

	const auto Before = Edit.Hand->GetComponentTransform();
	const auto Origin = Edit.Socket()->GetRelativeTransform();
	auto Refresh = [&]
	{
		PoseView->Tick(.016f);
		Other.RefreshPlacement();
		Test.TestTrue(TEXT("Preserve camera and joint gizmo"), Camera.Equals(PoseView->GetViewLocation())
			&& Direction.Equals(PoseView->GetViewRotation())
			&& PoseView->GetWidgetLocation().Equals(Edit.Hand->GetSocketLocation(Edit.Bone())));
		Test.TestTrue(TEXT("Preserve editing and preview"), Edit.Pending && Edit.Rotation().Equals(Pending)
			&& Edit.Frame == Frame && Edit.Joint == Joint && Edit.End() == 40 && Edit.History.Num() == Changes
			&& Other.bPreview && Other.Touches[0] && Other.Values[0].Pressure == .45f
			&& Other.Hand->GetComponentTransform().Equals(Edit.Hand->GetComponentTransform()));
	};
	BlueprintView->TrackingStarted(FInputEventState(BlueprintView->Viewport, EKeys::LeftMouseButton, IE_Pressed), true, false);
	FVector Drag(5., 0., 0.), Scale(0.);
	FRotator Turn(0., 12., 0.);
	Test.TestTrue(TEXT("Drag Blueprint widget"), BlueprintView->InputWidgetDelta(BlueprintView->Viewport, EAxisList::X, Drag, Turn, Scale));
	Refresh();
	Test.TestTrue(TEXT("Defer interactive placement"), !Edit.Socket()->GetRelativeTransform().Equals(Origin)
		&& Edit.Hand->GetComponentTransform().Equals(Before));
	BlueprintView->TrackingStopped();
	Refresh();
	const auto Moved = Edit.Hand->GetComponentTransform();
	Test.TestTrue(TEXT("Completed drag updates once"), !Moved.Equals(Before) && !Edit.RefreshPlacement());
	if (!Test.TestTrue(TEXT("Undo Blueprint drag"), GEditor->UndoTransaction()))
		return;
	Refresh();
	Test.TestTrue(TEXT("Undo placement"), Edit.Hand->GetComponentTransform().Equals(Before));
	Test.TestTrue(TEXT("Redo Blueprint drag"), GEditor->RedoTransaction());
	Refresh();
	Test.TestTrue(TEXT("Redo placement"), Edit.Hand->GetComponentTransform().Equals(Moved));
	GEditor->UndoTransaction();
	Refresh();

	Editor->FindAndSelectSubobjectEditorTreeNode(Edit.Socket(), false);
	Slate.Tick();
	Slate.Tick();
	auto Location = FindControl(Details->GetContent(), TEXT("SNumericVectorInputBox"));
	if (!Test.TestTrue(TEXT("Blueprint Details location"), Location.IsValid()))
		return;
	auto X = FindControl(Location.ToSharedRef(), TEXT("SSpinBox"));
	if (!Test.TestTrue(TEXT("Focus location X"), X && Slate.SetKeyboardFocus(X, EFocusCause::Mouse)))
		return;
	const FKeyEvent Enter(EKeys::Enter, {}, 0, false, 0, 0);
	Slate.ProcessKeyDownEvent(Enter);
	Slate.ProcessKeyUpEvent(Enter);
	auto Field = Slate.GetKeyboardFocusedWidget();
	if (!Test.TestTrue(TEXT("Edit location X"), Field && Field->GetType() == TEXT("SEditableText")))
		return;
	StaticCastSharedPtr<SEditableText>(Field)->SelectAllText();
	for (char C : {'3', '7'})
		Slate.ProcessKeyCharEvent(FCharacterEvent(C, {}, 0, false));
	Slate.ProcessKeyDownEvent(Enter);
	Slate.ProcessKeyUpEvent(Enter);
	Refresh();
	Test.TestTrue(TEXT("Committed Details value"), Edit.Socket()->GetRelativeLocation().X == 37.
		&& !Edit.Hand->GetComponentTransform().Equals(Before));
	GEditor->UndoTransaction();
	Refresh();
	Test.TestTrue(TEXT("Undo Details"), Edit.Hand->GetComponentTransform().Equals(Before));
}
}

void PalmPanels::TestCommands(FAutomationTestBase& Test, UInteractionPointSocket* Socket)
{
	// Exercise keyboard focus and the real modal dialog only in a dedicated offscreen editor.
	if (!FParse::Param(FCommandLine::Get(), TEXT("RenderOffscreen")))
		return;
	auto& Slate = FSlateApplication::Get();
	auto Edit = MakeShared<FPalmEdit>();
	auto Other = MakeShared<FPalmEdit>();
	auto Scene = MakeShared<FPreviewScene>(FPreviewScene::ConstructionValues().ShouldSimulatePhysics(false).SetTransactional(false));
	auto Second = MakeShared<FPreviewScene>(FPreviewScene::ConstructionValues().ShouldSimulatePhysics(false).SetTransactional(false));
	if (!Test.TestTrue(TEXT("Two pose sessions"), Edit->Identify(Socket)
		&& Edit->Assemble(*Scene)
		&& Edit->Select(0, false)
		&& Other->Identify(Socket)
		&& Other->Assemble(*Second)
		&& Other->Select(INDEX_NONE, false)))
		return;
	Edit->Rebuild(20);
	Edit->Move(4, 10);
	Other->Key(Other->Rotation());
	auto Window = PalmPanels::Window(Edit, Scene);
	auto Peer = PalmPanels::Window(Other, Second);
	Slate.AddWindow(Peer);
	Slate.AddWindow(Window);
	ON_SCOPE_EXIT
	{
		Slate.DestroyWindowImmediately(Window);
		Slate.DestroyWindowImmediately(Peer);
	};
	Slate.ForceRedrawWindow(Window);
	auto Focus = [&](const TSharedPtr<SWidget>& Widget)
	{
		return Test.TestTrue(TEXT("Set focus"), Widget && Slate.SetKeyboardFocus(Widget, EFocusCause::Mouse)
			&& Slate.GetKeyboardFocusedWidget() == Widget);
	};

	{
		FScopedTransaction Transaction(TEXT("PalmTest"), FText::FromString("Disposable Blueprint change"), Edit->Blueprint.Get());
		Edit->Blueprint->Modify();
		Edit->Blueprint->BlueprintDescription = TEXT("Keep this transaction");
	}
	const auto TransactionId = GEditor->Trans->GetUndoContext().TransactionId;
	const FQuat Seed = Edit->Rotation();
	const FQuat First = Seed * FQuat(FVector::ForwardVector, .5);
	const FQuat Next = Seed * FQuat(FVector::ForwardVector, 1.);
	const auto Count = FindControl(Window, TEXT("SSpinBox<int32>"), TEXT("PalmIntervals"));
	const auto UndoButton = FindControl(Window, TEXT("SButton"), TEXT("Undo"));
	if (!Test.TestTrue(TEXT("Timeline interval and undo controls"), Count && UndoButton))
		return;
	for (const FString Command : {FString(TEXT("Extend")), FString(TEXT("Rescale"))})
	{
		auto Button = FindControl(Window, TEXT("SButton"), Command);
		if (!Test.TestTrue(TEXT("Length command"), Button.IsValid()))
			return;
		Edit->Key(First);
		Edit->Rotate(Next);
		if (!Focus(Count))
			return;
		const FKeyEvent Enter(EKeys::Enter, FModifierKeysState(), 0, false, 0, 0);
		Slate.ProcessKeyDownEvent(Enter);
		Slate.ProcessKeyUpEvent(Enter);
		CheckTextUndo(Test);
		auto Field = Slate.GetKeyboardFocusedWidget();
		if (!Test.TestTrue(TEXT("Interval text field"), Field && Field->GetType() == TEXT("SEditableText")))
			return;
		StaticCastSharedPtr<SEditableText>(Field)->SelectAllText();
		for (char C : {'4', '0'})
			Slate.ProcessKeyCharEvent(FCharacterEvent(C, FModifierKeysState(), 0, false));
		Slate.ProcessKeyDownEvent(Enter);
		Slate.ProcessKeyUpEvent(Enter);
		Focus(Window);
		Test.TestTrue(TEXT("Stage length only"), Edit->TargetIntervals == 40 && Edit->End() == 20 && Edit->Pending);
		for (bool Keyboard : {true, false})
		{
			if (!Keyboard)
				Edit->TargetIntervals = 40;
			StaticCastSharedPtr<SButton>(Button)->SimulateClick();
			Test.TestTrue(TEXT("Apply resize once"), Edit->End() == 40 && Edit->Frame == (Command == TEXT("Extend") ? 10 : 20)
				&& Edit->HasKey() && !Edit->Pending && Edit->History.Num() == 2);
			if (Keyboard)
				SendUndo();
			else
				StaticCastSharedPtr<SButton>(UndoButton)->SimulateClick();
			Test.TestTrue(TEXT("Restore pending and length"), Edit->End() == 20 && Edit->Frame == 10
				&& Edit->Pending && Edit->History.Num() == 1 && Edit->Rotation().Equals(Next, .0001));
		}
		SendUndo();
		SendUndo();
		Test.TestFalse(TEXT("Original history still usable"), Edit->Changed());
	}
	Edit->Rotate(First);
	Edit->Move(5, 10);
	Edit->Move(4, 10);
	Edit->Rotate(Next);
	if (Focus(FindControl(Window, TEXT("SViewport"))))
		Test.TestTrue(TEXT("Viewport cancels pending rotation"), SendUndo() && !Edit->Pending && Edit->HasKey() && Edit->Rotation().Equals(First, .0001));
	if (Focus(FindControl(Window, TEXT("STreeView"))))
	{
		SendUndo(true);
		Test.TestTrue(TEXT("Repeat suppressed"), Edit->HasKey());
		Test.TestTrue(TEXT("Tree reverses automatic key"), SendUndo() && !Edit->HasKey() && Edit->Rotation().Equals(Seed, .0001));
	}
	Edit->Key(First);
	Edit->Key(Next);
	if (Focus(FindControl(Window, TEXT("SSpinBox<int32>"))))
		Test.TestTrue(TEXT("Timeline reverses replacement"), SendUndo() && Edit->Rotation().Equals(First, .0001));
	Edit->DeleteKey();
	auto Spin = FindControl(Window, TEXT("SSpinBox<double>"));
	if (Focus(Spin))
	{
		Test.TestTrue(TEXT("Tools reverse deletion"), SendUndo() && Edit->HasKey());
		Edit->Move(4, 5);
		const FQuat Sample = Edit->Rotation();
		Test.TestTrue(TEXT("Recomputed samples"), Sample.Equals(FQuat::Slerp(Seed, First, .5), .0001));
		DragSpinBox(Spin.ToSharedRef());
		if (Test.TestTrue(TEXT("Drag changes rotation"), Edit->Pending && !Edit->Rotation().Equals(Sample)))
			Test.TestTrue(TEXT("Undo after drag"), SendUndo() && !Edit->Pending && Edit->Rotation().Equals(Sample, .0001));
		auto Undo = FindControl(Window, TEXT("SButton"), TEXT("Undo"));
		if (Test.TestTrue(TEXT("Timeline undo control"), Undo.IsValid()))
		{
			Edit->Move(4, 10);
			Edit->Key(Next);
			StaticCastSharedPtr<SButton>(Undo)->SimulateClick();
			Test.TestTrue(TEXT("Button restores the same marker and rotation"), Edit->HasKey() && Edit->Rotation().Equals(First, .0001));
			Test.TestTrue(TEXT("Button restores the same sample"), Edit->Move(4, 5) && Edit->Rotation().Equals(Sample, .0001));
		}
		const FKeyEvent Enter(EKeys::Enter, FModifierKeysState(), 0, false, 0, 0);
		Slate.ProcessKeyDownEvent(Enter);
		Slate.ProcessKeyUpEvent(Enter);
		CheckTextUndo(Test);
		Test.TestEqual(TEXT("Text undo kept the pose history"), Edit->History.Num(), 1);
	}
	if (Focus(Window))
	{
		Edit->Preview(true);
		Test.TestTrue(TEXT("Preview consumes shortcut"), SendUndo() && Edit->History.Num() == 1);
		Edit->Preview(false);
		Test.TestTrue(TEXT("Window undoes one insertion"), SendUndo() && !Edit->Changed());
		Test.TestTrue(TEXT("Empty history consumes shortcut"), SendUndo());
		Edit->Key(First);
		TGuardValue<FGuid> Missing(Edit->NodeId, FGuid());
		Test.TestTrue(TEXT("Stale target consumes shortcut"), SendUndo() && Edit->Changed());
	}
	Test.TestTrue(TEXT("Second session is independent"), Other->HasKey() && Other->CanUndo());

	auto Save = FindControl(Window, TEXT("SButton"), TEXT("Save As"));
	if (!Test.TestTrue(TEXT("Save As control"), Save.IsValid()))
		return;
	bool bOpened = false;
	auto Handle = Slate.GetOnModalLoopTickEvent().AddLambda([&](float)
	{
		auto Dialog = Slate.GetActiveModalWindow();
		if (!Dialog || bOpened)
			return;
		bOpened = true;
		auto Field = FindControl(Dialog.ToSharedRef(), TEXT("SEditableTextBox"), TEXT("AS_GripHandleRight_Channel0Pose"));
		if (Test.TestTrue(TEXT("Suggested name in save dialog"), Field.IsValid()))
		{
			Slate.SetKeyboardFocus(Field);
			CheckTextUndo(Test);
		}
		Dialog->RequestDestroyWindow();
	});
	StaticCastSharedPtr<SButton>(Save)->SimulateClick();
	Slate.GetOnModalLoopTickEvent().Remove(Handle);
	Test.TestTrue(TEXT("Cancelled Save As keeps the session"), bOpened && Edit->Changed() && !Socket->HandPose.Channels[0].Animation);
	if (Focus(Peer))
		Test.TestTrue(TEXT("Undo in second window leaves first intact"), SendUndo() && !Other->Changed() && Edit->Changed());
	const auto Context = GEditor->Trans->GetUndoContext();
	if (Test.TestTrue(TEXT("Blueprint transaction intact"), Context.PrimaryObject == Edit->Blueprint.Get()
		&& Context.TransactionId == TransactionId && Edit->Blueprint->BlueprintDescription == TEXT("Keep this transaction")))
		Test.TestTrue(TEXT("Editor can still undo its transaction"), GEditor->UndoTransaction() && Edit->Blueprint->BlueprintDescription.IsEmpty());
	CheckBlueprintPlacement(Test, *Edit, *Other, Window);
}
#endif
