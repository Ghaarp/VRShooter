#include "PalmEdit.h"
#include "PalmPanels.h"

#include "ContentBrowserModule.h"
#include "DetailCategoryBuilder.h"
#include "DetailLayoutBuilder.h"
#include "DetailWidgetRow.h"
#include "IContentBrowserSingleton.h"
#include "IDetailCustomization.h"
#include "InputAction.h"
#include "Engine/SCS_Node.h"
#include "PropertyEditorModule.h"
#include "SEditorViewport.h"
#include "Animation/AnimData/IAnimationDataModel.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SCheckBox.h"
#include "Widgets/Input/SSlider.h"
#include "Widgets/Input/SSpinBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SSplitter.h"
#include "Widgets/SWindow.h"

namespace
{
class FPalmViewportClient : public FEditorViewportClient
{
	TSharedRef<FPalmEdit> Edit;

public:
	FPalmViewportClient(const TSharedRef<FPalmEdit>& Session, FPreviewScene* Scene, const TSharedRef<SEditorViewport>& View)
		: FEditorViewportClient(nullptr, Scene, View), Edit(Session)
	{
		SetViewModes(VMI_Lit, VMI_Lit);
		EngineShowFlags.SetModeWidgets(true);
		EngineShowFlags.SetGrid(false);
		OverrideNearClipPlane(1.f);
		SetRealtime(true);
		SetViewRotation(FRotator(-20, -45, 0));
		SetViewLocationForOrbiting(Edit->Hand->Bounds.Origin, Edit->Hand->Bounds.SphereRadius * 3);
	}

	void Tick(float DeltaSeconds) override
	{
		Edit->RefreshPlacement();
		FEditorViewportClient::Tick(DeltaSeconds);
	}

	UE::Widget::EWidgetMode GetWidgetMode() const override
	{
		return Edit->CanEdit() ? UE::Widget::WM_Rotate : UE::Widget::WM_None;
	}

	FVector GetWidgetLocation() const override
	{
		return Edit->Hand.IsValid() ? Edit->Hand->GetSocketLocation(Edit->Bone()) : FVector::ZeroVector;
	}

	FQuat Parent() const
	{
		auto* Hand = Edit->Hand.Get();
		return Hand ? Hand->GetSocketQuaternion(Hand->GetParentBone(Edit->Bone())) : FQuat::Identity;
	}

	FMatrix GetWidgetCoordSystem() const override
	{
		return FQuatRotationMatrix(Parent());
	}

	bool InputWidgetDelta(FViewport*, EAxisList::Type Axis, FVector&, FRotator& Rotation, FVector&) override
	{
		if (!Edit->CanEdit() || Axis == EAxisList::None || Rotation.IsNearlyZero())
			return false;
		const FQuat P = Parent();
		Edit->Rotate(P.Inverse() * Rotation.Quaternion() * P * Edit->Rotation());
		return true;
	}
};

class SPalmViewport : public SEditorViewport
{
	TSharedPtr<FPalmEdit> Edit;
	TSharedPtr<FPreviewScene> Scene;

public:
	SLATE_BEGIN_ARGS(SPalmViewport) {}
	SLATE_END_ARGS()

	void Construct(const FArguments&, TSharedRef<FPalmEdit> Session, TSharedRef<FPreviewScene> Preview)
	{
		Edit = Session;
		Scene = Preview;
		SEditorViewport::Construct(SEditorViewport::FArguments());
	}

	TSharedRef<FEditorViewportClient> MakeEditorViewportClient() override
	{
		return MakeShared<FPalmViewportClient>(Edit.ToSharedRef(), Scene.Get(), SharedThis(this));
	}
};

class SPalmTools : public SCompoundWidget
{
	TSharedPtr<FPalmEdit> Edit;
	TSharedPtr<FPreviewScene> Scene;
	TSharedPtr<SVerticalBox> Tools;

	void Label(TAttribute<FText> Text)
	{
		Tools->AddSlot().AutoHeight().Padding(4, 6)[SNew(STextBlock).AutoWrapText(true).Text(Text)];
	}

	TSharedRef<SButton> Button(const FString& Name, TFunction<void()> Action)
	{
		return SNew(SButton).Text(FText::FromString(Name)).HAlign(HAlign_Center)
			.OnClicked_Lambda([Action = MoveTemp(Action)] { Action(); return FReply::Handled(); });
	}

	void Row(TSharedRef<SWidget> A, TSharedRef<SWidget> B)
	{
		Tools->AddSlot().AutoHeight().Padding(4, 2)
		[SNew(SHorizontalBox) + SHorizontalBox::Slot().Padding(1)[A] + SHorizontalBox::Slot().Padding(1)[B]];
	}

	void Choose(int32 Channel, bool Touch)
	{
		if (Edit->Changed() && FMessageDialog::Open(EAppMsgType::YesNo,
			FText::FromString("Discard this working copy and switch animations?")) != EAppReturnType::Yes)
			return;
		Edit->Select(Channel, Touch);
	}

	void SaveAs()
	{
		FSaveAssetDialogConfig Config;
		Config.DefaultAssetName = Edit->SuggestedName();
		if (Config.DefaultAssetName.IsEmpty())
		{
			Edit->Fail(TEXT("Socket or pose unavailable. Reopen Edit Hand Pose."));
			return;
		}
		Config.DefaultPath = FPackageName::GetLongPackagePath(Edit->Blueprint->GetOutermost()->GetName());
		Config.AssetClassNames.Add(UAnimSequence::StaticClass()->GetClassPathName());
		auto& Browser = FModuleManager::LoadModuleChecked<FContentBrowserModule>("ContentBrowser").Get();
		const FString Path = Browser.CreateModalSaveAssetDialog(Config);
		if (!Path.IsEmpty())
			Edit->Commit(FPackageName::ObjectPathToPackageName(Path));
	}

	void StepJoint(int32 Delta)
	{
		for (int32 I = 1; I <= Palm::BoneCount; ++I)
		{
			const int32 Next = (Edit->Joint + Delta * I + Palm::BoneCount) % Palm::BoneCount;
			if (Palm::Finger(Next) & Edit->Mask)
			{
				Edit->Move(Next, Edit->Frame);
				return;
			}
		}
	}

	void Recompiled(UBlueprint*)
	{
		if (!Edit->Socket() || !Edit->Identify(Edit->Socket()) || !Edit->Assemble(*Scene))
		{
			Edit->Working.Reset();
			++Edit->Generation;
			Edit->Fail(TEXT("Selection changed during compilation. Close and reopen."));
			return;
		}
		if (Edit->Select(Edit->Channel, Edit->bTouch))
			Edit->Status = TEXT("Blueprint recompiled. Reloaded saved poses.");
		BuildTools();
	}

public:
	SLATE_BEGIN_ARGS(SPalmTools) {}
	SLATE_END_ARGS()

	void Construct(const FArguments&, TSharedRef<FPalmEdit> Session, TSharedRef<FPreviewScene> Preview)
	{
		Edit = Session;
		Scene = Preview;
		Edit->Blueprint->OnCompiled().AddSP(this, &SPalmTools::Recompiled);
		BuildTools();
	}

	void BuildTools()
	{
		ChildSlot[SNew(SScrollBox) + SScrollBox::Slot()[SAssignNew(Tools, SVerticalBox)]];
		Label(FText::FromName(Edit->Node()->GetVariableName()));
		Row(Button("Base", [this] { Choose(INDEX_NONE, false); }), Button("Discard", [this] { Edit->Select(Edit->Channel, Edit->bTouch); }));
		const auto& Channels = Edit->Socket()->HandPose.Channels;
		for (int32 I = 0; I < Channels.Num(); ++I)
		{
			const auto& C = Channels[I];
			auto Motion = Button(FString::Printf(TEXT("Channel %d"), I), [this,I] { Choose(I, false); });
			if (C.Mode == EPalmSampling::PoseWeight)
				Row(Motion, Button("Touch Pose", [this,I] { Choose(I, true); }));
			else
				Tools->AddSlot().AutoHeight().Padding(5, 2)[Motion];
		}
		Label(TAttribute<FText>::CreateLambda([this]
		{
			const FString Target = Edit->Channel == INDEX_NONE ? TEXT("Base") :
				FString::Printf(TEXT("Channel %d %s"), Edit->Channel, Edit->bTouch ? TEXT("touch") : TEXT("animation"));
			return FText::FromString(Target + "   /   " + (Edit->Original.IsValid() ? Edit->Original->GetName() : TEXT("New")));
		}));
		Row(Button("Edit", [this] { Edit->Preview(false); }),
			Button("Preview", [this] { Edit->Preview(true); }));
		Label(TAttribute<FText>::CreateLambda([this]
		{
			return FText::FromString(Edit->bPreview ? TEXT("Preview all channels") : TEXT("Edit   /   ") + Edit->Bone().ToString());
		}));
		Row(Button("Previous joint", [this] { StepJoint(-1); }), Button("Next joint", [this] { StepJoint(1); }));
		for (auto Axis : {EAxis::X, EAxis::Y, EAxis::Z})
		{
			const FString Name = Axis == EAxis::X ? TEXT("Roll") : Axis == EAxis::Y ? TEXT("Pitch") : TEXT("Yaw");
			Row(SNew(STextBlock).Text(FText::FromString(Name)),
				SNew(SSpinBox<double>).MinValue(-180.).MaxValue(180.)
				.IsEnabled_Lambda([this] { return Edit->CanEdit(); })
				.Value_Lambda([this, Axis] { return Edit->Rotation().Rotator().GetComponentForAxis(Axis); })
				.OnValueChanged_Lambda([this, Axis](double Value)
				{
					auto Rotation = Edit->Rotation().Rotator();
					Rotation.SetComponentForAxis(Axis, Value);
					Edit->Rotate(Rotation.Quaternion());
				}));
		}
		Row(Button("Save As", [this] { SaveAs(); }),
			Button("Update original", [this]
			{
				if (FMessageDialog::Open(EAppMsgType::YesNo, FText::FromString("Update the original animation for every user of this asset?")) == EAppReturnType::Yes)
					Edit->Commit(FString());
			}));
		for (int32 I = 0; I < Channels.Num(); ++I)
		{
			Label(FText::FromString(FString::Printf(TEXT("%d   %s"), I, *GetNameSafe(Channels[I].InputAction))));
			Row(SNew(SSlider).Value_Lambda([this,I] { return Edit->Values.IsValidIndex(I) ? Edit->Values[I].Pressure : 0.f; })
				.OnValueChanged_Lambda([this,I](float V)
				{
					if (Edit->Values.IsValidIndex(I) && Edit->Preview(true))
					{
						Edit->Values[I].Pressure = V;
						Edit->Display();
					}
				}),
				SNew(SCheckBox).IsChecked_Lambda([this,I] { return Edit->Touches.IsValidIndex(I) && Edit->Touches[I] ? ECheckBoxState::Checked : ECheckBoxState::Unchecked; })
				.OnCheckStateChanged_Lambda([this,I](ECheckBoxState State)
				{
					if (Edit->Touches.IsValidIndex(I) && Edit->Preview(true))
					{
						Edit->Touches[I] = State == ECheckBoxState::Checked;
						Edit->Display();
					}
				})[SNew(STextBlock).Text(FText::FromString("Touch"))]);
		}
		Tools->AddSlot().AutoHeight().Padding(6)[Button("Reset preview", [this]
		{
			if (!Edit->Preview(true))
				return;
			Edit->Values.Init({}, Edit->Values.Num());
			Edit->Touches.Init(false, Edit->Touches.Num());
			Edit->Display();
		})];
		Label(TAttribute<FText>::CreateLambda([this] { return FText::FromString(Edit->Status + "\n" + Edit->Diagnostics); }));
	}
};

TSharedRef<SWidget> PalmWindowContent(TSharedRef<FPalmEdit> Edit, TSharedRef<FPreviewScene> Scene)
{
	return SNew(SSplitter)
		+ SSplitter::Slot().Value(.7f).MinSize(430.f)
		[SNew(SVerticalBox)
			+ SVerticalBox::Slot().FillHeight(1)[SNew(SPalmViewport, Edit, Scene)]
			+ SVerticalBox::Slot().AutoHeight()[PalmPanels::Timeline(Edit)]]
		+ SSplitter::Slot().Value(.3f).MinSize(255.f)
		[SNew(SSplitter).Orientation(Orient_Vertical)
			+ SSplitter::Slot().Value(.54f).MinSize(100.f)[PalmPanels::Tree(Edit)]
			+ SSplitter::Slot().Value(.46f).MinSize(120.f)[SNew(SPalmTools, Edit, Scene)]];
}

class SPalmWindow final : public SWindow
{
	TSharedPtr<FPalmEdit> Edit;

	static bool IsUndo(const FKeyEvent& Event)
	{
		return Event.GetKey() == EKeys::Z
			&& Event.IsControlDown()
			&& !Event.IsShiftDown()
			&& !Event.IsAltDown()
			&& !Event.IsCommandDown();
	}

public:
	void Construct(const FArguments& Args, TSharedRef<FPalmEdit> Session)
	{
		Edit = Session;
		SWindow::Construct(Args);
	}

	virtual FReply OnPreviewKeyDown(const FGeometry& Geometry, const FKeyEvent& Event) override
	{
		if (!IsUndo(Event))
			return SWindow::OnPreviewKeyDown(Geometry, Event);
		// During numeric text entry the spin box gives focus to its editable child.
		const auto Focus = FSlateApplication::Get().GetUserFocusedWidget(Event.GetUserIndex());
		if (Focus && Focus->GetType() == TEXT("SEditableText"))
			return FReply::Unhandled();
		if (!Event.IsRepeat())
			Edit->Undo();
		return FReply::Handled();
	}

	virtual FReply OnKeyDown(const FGeometry& Geometry, const FKeyEvent& Event) override
	{
		// An empty text undo stack must not reach the global Blueprint transaction.
		return IsUndo(Event) ? FReply::Handled() : SWindow::OnKeyDown(Geometry, Event);
	}
};

class FPalmDetails : public IDetailCustomization
{
public:
	void CustomizeDetails(IDetailLayoutBuilder& Detail) override
	{
		TArray<TWeakObjectPtr<UObject>> Objects;
		Detail.GetObjectsBeingCustomized(Objects);
		if (Objects.Num() != 1)
			return;
		TWeakObjectPtr<UInteractionPointSocket> Socket = Cast<UInteractionPointSocket>(Objects[0].Get());
		if (!Socket.IsValid())
			return;
		auto& Category = Detail.EditCategory("Hand Pose");
		Category.AddCustomRow(FText::FromString("Edit Hand Pose")).WholeRowContent()
		[SNew(SButton).Text(FText::FromString("Edit Hand Pose")).HAlign(HAlign_Center)
			.OnClicked_Lambda([Socket]
			{
				auto Edit = MakeShared<FPalmEdit>();
				auto Scene = MakeShared<FPreviewScene>(FPreviewScene::ConstructionValues().ShouldSimulatePhysics(false).SetTransactional(false));
				if (!Edit->Identify(Socket.Get()) || !Edit->Assemble(*Scene) || !Edit->Select(INDEX_NONE, false))
					FMessageDialog::Open(EAppMsgType::Ok, FText::FromString(Edit->Status.IsEmpty()
						? TEXT("Select a hand socket defined on this Blueprint.") : Edit->Status));
				else
					FSlateApplication::Get().AddWindow(PalmPanels::Window(Edit, Scene));
				return FReply::Handled();
			})];
	}
};
}

TSharedRef<SWindow> PalmPanels::Window(TSharedRef<FPalmEdit> Edit, TSharedRef<FPreviewScene> Scene)
{
	return SNew(SPalmWindow, Edit).Title(FText::FromString("Edit Hand Pose")).ClientSize(FVector2D(1100, 720))
		.MinWidth(740).MinHeight(480)[PalmWindowContent(Edit, Scene)];
}

class FPalmPoseEditorModule : public IModuleInterface
{
public:
	void StartupModule() override
	{
		auto& Editor = FModuleManager::LoadModuleChecked<FPropertyEditorModule>("PropertyEditor");
		Editor.RegisterCustomClassLayout(UInteractionPointSocket::StaticClass()->GetFName(),
			FOnGetDetailCustomizationInstance::CreateLambda([] { return MakeShared<FPalmDetails>(); }));
	}

	void ShutdownModule() override
	{
		if (auto* Editor = FModuleManager::GetModulePtr<FPropertyEditorModule>("PropertyEditor"))
			Editor->UnregisterCustomClassLayout(TEXT("InteractionPointSocket"));
	}
};

IMPLEMENT_MODULE(FPalmPoseEditorModule, PalmPoseEditor)

#if WITH_DEV_AUTOMATION_TESTS
#include "ImageUtils.h"
#include "Engine/SimpleConstructionScript.h"
#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FPalmViewportTest, "VRShooter.Palms.Viewport",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FPalmViewportTest::RunTest(const FString&)
{
	auto* BP = LoadObject<UBlueprint>(nullptr, TEXT("/Game/Items/Weapons/Colt/BP_SemiAutoRevoler.BP_SemiAutoRevoler"));
	if (!TestTrue(TEXT("Preview item"), BP && BP->SimpleConstructionScript))
		return false;
	for (bool Left : {true, false})
	{
		auto Edit = MakeShared<FPalmEdit>();
		auto Scene = MakeShared<FPreviewScene>(FPreviewScene::ConstructionValues().ShouldSimulatePhysics(false).SetTransactional(false));
		for (auto* Entry : BP->SimpleConstructionScript->GetAllNodes())
			if (Entry->GetVariableName() == (Left ? TEXT("GripHandleLeft") : TEXT("GripHandleRight")))
				Edit->Identify(Cast<UInteractionPointSocket>(Entry->ComponentTemplate));
		if (!TestTrue(TEXT("Assemble the editing session"), Edit->Assemble(*Scene) && Edit->Select(0, false)))
			return false;
		{
			auto* Socket = Edit->Socket();
			FPalmPose Multi = Socket->HandPose;
			auto Extra = Multi.Channels[0];
			Extra.Fingers = 4;
			Extra.Mode = EPalmSampling::PoseWeight;
			Multi.Channels.Insert(Extra, 1);
			TGuardValue<FPalmPose> Guard(Socket->HandPose, Multi);
			TestFalse(TEXT("Stale target blocked"), Edit->CanEdit());
			auto WithChannels = MakeShared<FPalmEdit>();
			auto Preview = MakeShared<FPreviewScene>(FPreviewScene::ConstructionValues().ShouldSimulatePhysics(false).SetTransactional(false));
			if (!TestTrue(TEXT("Multiple channels"), WithChannels->Identify(Socket) && WithChannels->Assemble(*Preview)
				&& WithChannels->Select(1, true)))
				return false;
			const FString Prefix = Left ? TEXT("AS_GripHandleLeft_") : TEXT("AS_GripHandleRight_");
			TestEqual(TEXT("Touch name"), WithChannels->SuggestedName(), Prefix + TEXT("Channel1TouchPose"));
			TestFalse(TEXT("No length for Touch"), WithChannels->bMotion);
			WithChannels->Select(1, false);
			TestFalse(TEXT("No length for Pose Weight"), WithChannels->bMotion);
			TestEqual(TEXT("Motion name"), WithChannels->SuggestedName(), Prefix + TEXT("Channel1Pose"));
			WithChannels->Select(INDEX_NONE, false);
			TestFalse(TEXT("No length for Base"), WithChannels->bMotion);
			WithChannels->Select(0, false);
			TestTrue(TEXT("Motion length visible"), WithChannels->bMotion && WithChannels->TargetIntervals == WithChannels->End());
			auto Layout = PalmWindowContent(WithChannels, Preview);
			Layout->SlatePrepass(1.f);
			for (FVector2f Size : {FVector2f(1100, 720), FVector2f(740, 480)})
			{
				FArrangedChildren Columns(EVisibility::Visible);
				Layout->ArrangeChildren(FGeometry::MakeRoot(Size, FSlateLayoutTransform()), Columns);
				if (!TestEqual(TEXT("Viewport and tools columns"), Columns.Num(), 2))
					return false;
				for (int32 I : {0, 1})
				{
					FArrangedChildren Rows(EVisibility::Visible);
					Columns[I].Widget->ArrangeChildren(Columns[I].Geometry, Rows);
					TestTrue(TEXT("Both panes visible after resize"), Rows.Num() == 2
						&& Rows[0].Geometry.GetLocalSize().Y > 0 && Rows[1].Geometry.GetLocalSize().Y > 0);
				}
			}
		}
		if (!Edit->Original.IsValid())
			Edit->Rebuild(20);
		auto View = SNew(SPalmViewport, Edit, Scene);
		auto Client = View->GetViewportClient();
		Edit->Move(4, Edit->End() / 2);
		TestTrue(TEXT("Gizmo on selected joint"), Client->GetWidgetLocation().Equals(Edit->Hand->GetSocketLocation(Edit->Bone())));
		const FQuat Before = Edit->Rotation();
		FVector Drag(0.), Scale(0.);
		FRotator Delta(5., 0., 0.);
		TestTrue(TEXT("Rotate in viewport"), Client->InputWidgetDelta(Client->Viewport, EAxisList::X, Drag, Delta, Scale));
		TestTrue(TEXT("Rotation is pending"), Edit->Pending.IsSet() && !Edit->Rotation().Equals(Before) && Edit->History.IsEmpty());
		Edit->Preview(true);
		TestFalse(TEXT("Read-only preview"), Client->InputWidgetDelta(Client->Viewport, EAxisList::X, Drag, Delta, Scale));
		Edit->Preview(false);
		TestTrue(TEXT("Preview recorded one key"), Edit->HasKey() && Edit->History.Num() == 1);
		if (!Edit->Original.IsValid())
			PalmPanels::TestControls(*this, Edit);
		if (!FParse::Param(FCommandLine::Get(), TEXT("RenderOffscreen")))
			continue;
		Edit->Move(5, Edit->End() / 4);
		Edit->Key(Edit->Rotation());
		Edit->Move(4, Edit->End());
		Edit->Key(Edit->Rotation());
		Edit->Move(4, Edit->End() / 2);
		auto Content = PalmWindowContent(Edit, Scene);
		auto Window = SNew(SPalmWindow, Edit).ClientSize(Left ? FVector2D(1100, 720) : FVector2D(740, 480))[Content];
		FSlateApplication::Get().AddWindow(Window);
		ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, Window, Content, Left, Wait = 0]() mutable
		{
			if (++Wait < 15)
				return false;
			TArray<FColor> Pixels;
			FIntVector Size;
			if (TestTrue(TEXT("Rendered Edit Hand Pose"), FSlateApplication::Get().TakeScreenshot(Content, Pixels, Size)))
			{
				for (auto& Pixel : Pixels)
					Pixel.A = 255;
				TArray64<uint8> Png;
				FImageUtils::PNGCompressImageArray(Size.X, Size.Y, Pixels, Png);
				const FString Path = FPaths::ProjectDir() / "Out/HandEditor" / (Left ? TEXT("Left.png") : TEXT("Right.png"));
				TestTrue(TEXT("Saved grip view"), FFileHelper::SaveArrayToFile(Png, *Path));
			}
			Window->RequestDestroyWindow();
			return true;
		}));
	}
	return true;
}
#endif
