#include "PalmEdit.h"

#include "ContentBrowserModule.h"
#include "DetailCategoryBuilder.h"
#include "DetailLayoutBuilder.h"
#include "DetailWidgetRow.h"
#include "IContentBrowserSingleton.h"
#include "IDetailCustomization.h"
#include "InputAction.h"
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

	UE::Widget::EWidgetMode GetWidgetMode() const override
	{
		return Edit->Hand.IsValid() && Edit->Working.IsValid() && !Edit->bPreview
			? UE::Widget::WM_Rotate : UE::Widget::WM_None;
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
		auto* Hand = Edit->Hand.Get();
		if (!Hand || Edit->bPreview || Axis == EAxisList::None || Rotation.IsNearlyZero())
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
		if ((Edit->Pending || !Edit->Keys.IsEmpty()) && FMessageDialog::Open(EAppMsgType::YesNo,
			FText::FromString("Discard this working copy and switch animations?")) != EAppReturnType::Yes)
			return;
		Edit->Select(Channel, Touch);
	}

	void SaveAs()
	{
		FSaveAssetDialogConfig Config;
		Config.DefaultPath = FPackageName::GetLongPackagePath(Edit->Blueprint->GetOutermost()->GetName());
		Config.DefaultAssetName = TEXT("AS_HandPose");
		Config.AssetClassNames.Add(UAnimSequence::StaticClass()->GetClassPathName());
		auto& Browser = FModuleManager::LoadModuleChecked<FContentBrowserModule>("ContentBrowser").Get();
		const FString Path = Browser.CreateModalSaveAssetDialog(Config);
		if (!Path.IsEmpty())
			Edit->Commit(FPackageName::ObjectPathToPackageName(Path));
	}

	void StepJoint(int32 Delta)
	{
		if (Edit->Pending)
		{
			Edit->Fail(TEXT("Set or discard the pending rotation before switching joints."));
			return;
		}
		for (int32 I = 0; I < Palm::BoneCount; ++I)
		{
			Edit->Joint = (Edit->Joint + Delta + Palm::BoneCount) % Palm::BoneCount;
			if (Palm::Finger(Edit->Joint) & Edit->Mask)
				break;
		}
		Edit->Display();
	}

	void Recompiled(UBlueprint*)
	{
		if (!Edit->Assemble(*Scene) || !Edit->Select(Edit->Channel, Edit->bTouch))
			Edit->Fail(TEXT("Selection changed during compilation. Close and reopen."));
		else
			Edit->Status = TEXT("Blueprint recompiled. Reloaded saved poses.");
	}

public:
	SLATE_BEGIN_ARGS(SPalmTools) {}
	SLATE_END_ARGS()

	void Construct(const FArguments&, TSharedRef<FPalmEdit> Session, TSharedRef<FPreviewScene> Preview)
	{
		Edit = Session;
		Scene = Preview;
		Edit->Blueprint->OnCompiled().AddSP(this, &SPalmTools::Recompiled);
		ChildSlot[SNew(SScrollBox) + SScrollBox::Slot()[SAssignNew(Tools, SVerticalBox)]];
		Label(FText::FromString(Edit->Socket()->GetName()));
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
		Row(Button("Edit", [this] { Edit->bPreview = false; Edit->Display(); }),
			Button("Preview", [this] { Edit->bPreview = true; Edit->Display(); }));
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
				.IsEnabled_Lambda([this] { return !Edit->bPreview && Edit->Working.IsValid(); })
				.Value_Lambda([this, Axis] { return Edit->Rotation().Rotator().GetComponentForAxis(Axis); })
				.OnValueChanged_Lambda([this, Axis](double Value)
				{
					auto Rotation = Edit->Rotation().Rotator();
					Rotation.SetComponentForAxis(Axis, Value);
					Edit->Rotate(Rotation.Quaternion());
				}));
		}
		Row(Button("Set Key", [this]
			{
				if (Edit->Hand.IsValid())
					Edit->Key(Edit->Rotation());
			}),
			Button("Undo key", [this]
			{
				if (Edit->Pending)
					Edit->Pending.Reset();
				else if (!Edit->Keys.IsEmpty())
					Edit->Keys.Pop();
				if (Edit->Working.IsValid())
					Edit->Rebuild();
			}));
		Label(TAttribute<FText>::CreateLambda([this]
		{
			const double Time = Edit->Working.IsValid() ? Edit->Working->GetDataModel()->GetFrameRate().AsSeconds(Edit->Frame) : 0.;
			return FText::FromString(FString::Printf(TEXT("Frame %d / %d     %.3f s"), Edit->Frame, Edit->LastFrame(), Time));
		}));
		Tools->AddSlot().AutoHeight().Padding(6, 2)[SNew(SSlider)
			.IsEnabled_Lambda([this] { return !Edit->bPreview && !Edit->bStatic && !Edit->Pending; })
			.Value_Lambda([this] { return float(Edit->Frame) / FMath::Max(1, Edit->LastFrame()); })
			.OnValueChanged_Lambda([this](float V) { Edit->Frame = FMath::RoundToInt(V * Edit->LastFrame()); Edit->Display(); })];
		Row(SNew(STextBlock).Text(FText::FromString("New clip intervals")),
			SNew(SSpinBox<int32>).MinValue(1).MaxValue(TOptional<int32>())
			.IsEnabled_Lambda([this] { return Edit->Working.IsValid() && !Edit->Original.IsValid() && Edit->Keys.IsEmpty() && !Edit->Pending; })
			.Value_Lambda([this] { return Edit->NewFrames; })
			.OnValueCommitted_Lambda([this](int32 N, ETextCommit::Type)
			{
				if (Edit->Original.IsValid() || !Edit->Keys.IsEmpty())
					return;
				Edit->NewFrames = N;
				Edit->bStatic = N == 1 && (Edit->Channel == INDEX_NONE || Edit->bTouch ||
					(Edit->Socket() && Edit->Socket()->HandPose.Channels.IsValidIndex(Edit->Channel)
					&& Edit->Socket()->HandPose.Channels[Edit->Channel].Mode == EPalmSampling::PoseWeight));
				Edit->Rebuild();
			}));
		Row(Button("Save As", [this] { if (Edit->Blueprint.IsValid()) SaveAs(); }),
			Button("Update original", [this]
			{
				if (FMessageDialog::Open(EAppMsgType::YesNo, FText::FromString("Update the original animation for every user of this asset?")) == EAppReturnType::Yes)
					Edit->Commit(FString());
			}));
		for (int32 I = 0; I < Channels.Num(); ++I)
		{
			Label(FText::FromString(FString::Printf(TEXT("%d   %s"), I, *GetNameSafe(Channels[I].InputAction))));
			Row(SNew(SSlider).Value_Lambda([this,I] { return Edit->Values[I].Pressure; })
				.OnValueChanged_Lambda([this,I](float V)
				{
					Edit->Values[I].Pressure = V;
					Edit->bPreview = true;
					Edit->Display();
				}),
				SNew(SCheckBox).IsChecked_Lambda([this,I] { return Edit->Touches[I] ? ECheckBoxState::Checked : ECheckBoxState::Unchecked; })
				.OnCheckStateChanged_Lambda([this,I](ECheckBoxState State)
				{
					Edit->Touches[I] = State == ECheckBoxState::Checked;
					Edit->bPreview = true;
					Edit->Display();
				})[SNew(STextBlock).Text(FText::FromString("Touch"))]);
		}
		Tools->AddSlot().AutoHeight().Padding(6)[Button("Reset preview", [this]
		{
			Edit->Values.Init({}, Edit->Values.Num());
			Edit->Touches.Init(false, Edit->Touches.Num());
			Edit->bPreview = true;
			Edit->Display();
		})];
		Label(TAttribute<FText>::CreateLambda([this] { return FText::FromString(Edit->Status + "\n" + Edit->Diagnostics); }));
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
					FSlateApplication::Get().AddWindow(SNew(SWindow).Title(FText::FromString("Edit Hand Pose")).ClientSize(FVector2D(1100, 720))
						[SNew(SSplitter)
						+ SSplitter::Slot().Value(.7f)[SNew(SPalmViewport, Edit, Scene)]
						+ SSplitter::Slot().Value(.3f)[SNew(SPalmTools, Edit, Scene)]]);
				return FReply::Handled();
			})];
	}
};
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
#include "Engine/SimpleConstructionScript.h"
#include "Engine/SCS_Node.h"
#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FPalmViewportTest, "VRShooter.Palms.Viewport",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FPalmViewportTest::RunTest(const FString&)
{
	auto* BP = LoadObject<UBlueprint>(nullptr, TEXT("/Game/Items/Weapons/Colt/BP_SemiAutoRevoler.BP_SemiAutoRevoler"));
	auto Edit = MakeShared<FPalmEdit>();
	auto Scene = MakeShared<FPreviewScene>(FPreviewScene::ConstructionValues().ShouldSimulatePhysics(false).SetTransactional(false));
	for (auto* Entry : BP->SimpleConstructionScript->GetAllNodes())
		if (Entry->GetVariableName() == TEXT("GripHandleLeft"))
			Edit->Identify(Cast<UInteractionPointSocket>(Entry->ComponentTemplate));
	if (!TestTrue(TEXT("Assemble the editing session"), Edit->Assemble(*Scene) && Edit->Select(0, false)))
		return false;
	auto View = SNew(SPalmViewport, Edit, Scene);
	auto Tools = SNew(SPalmTools, Edit, Scene);
	auto Client = View->GetViewportClient();
	TestTrue(TEXT("Gizmo on selected joint"), Client->GetWidgetLocation().Equals(Edit->Hand->GetSocketLocation(Edit->Bone())));
	const FQuat Before = Edit->Rotation();
	FVector Drag(0.), Scale(0.);
	FRotator Delta(5., 0., 0.);
	TestTrue(TEXT("Rotate in viewport"), Client->InputWidgetDelta(Client->Viewport, EAxisList::X, Drag, Delta, Scale));
	TestTrue(TEXT("Rotation is pending"), Edit->Pending.IsSet() && !Edit->Rotation().Equals(Before) && Edit->Keys.IsEmpty());
	Edit->bPreview = true;
	TestFalse(TEXT("Read-only preview"), Client->InputWidgetDelta(Client->Viewport, EAxisList::X, Drag, Delta, Scale));
	return true;
}
#endif
