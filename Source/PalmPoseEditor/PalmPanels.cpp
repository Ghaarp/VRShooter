#include "PalmPanels.h"

#include "PalmEdit.h"
#include "Animation/AnimData/IAnimationDataModel.h"
#include "Engine/SkeletalMesh.h"
#include "Rendering/DrawElements.h"
#include "Styling/AppStyle.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SSpinBox.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SLeafWidget.h"
#include "Widgets/Views/STreeView.h"

namespace
{
struct FBoneRow
{
	FName Name;
	int32 Joint = INDEX_NONE;
	TArray<TSharedPtr<FBoneRow>> Children;
};
using FRow = TSharedPtr<FBoneRow>;

class SPalmTree : public SCompoundWidget
{
#if WITH_DEV_AUTOMATION_TESTS
	friend void PalmPanels::TestControls(FAutomationTestBase&, TSharedRef<FPalmEdit>);
#endif
	TSharedPtr<FPalmEdit> Edit;
	TArray<FRow> Roots;
	TMap<FName, FRow> Rows;
	TSharedPtr<STreeView<FRow>> Tree;
	int32 Generation = INDEX_NONE;
	int32 Selected = INDEX_NONE;

	void Populate()
	{
		Generation = Edit->Generation;
		Selected = INDEX_NONE;
		Tree->ClearSelection();
		Tree->ClearExpandedItems();
		Roots.Reset();
		Rows.Reset();
		if (Edit->Mesh.IsValid() && Edit->Working.IsValid())
		{
			const auto& Ref = Edit->Mesh->GetRefSkeleton();
			const int32 Root = Ref.FindBoneIndex(Edit->bLeft ? TEXT("hand_l") : TEXT("hand_r"));
			for (int32 I = Root; I != INDEX_NONE && I < Ref.GetNum(); ++I)
			{
				FRow Parent;
				if (I != Root)
				{
					Parent = Rows.FindRef(Ref.GetBoneName(Ref.GetParentIndex(I)));
					if (!Parent)
						continue;
				}
				auto Row = MakeShared<FBoneRow>();
				Row->Name = Ref.GetBoneName(I);
				(Parent ? Parent->Children : Roots).Add(Row);
				Rows.Add(Row->Name, Row);
			}
			for (int32 I = 0; I < Palm::BoneCount; ++I)
				if (auto Row = Rows.FindRef(Palm::Bone(Edit->bLeft, I)))
					if (Palm::Finger(I) & Edit->Mask)
						Row->Joint = I;
			for (const auto& Pair : Rows)
				if (!Pair.Value->Children.IsEmpty())
					Tree->SetItemExpansion(Pair.Value, true);
		}
		Tree->RequestTreeRefresh();
	}

	void SyncSelection()
	{
		if (Generation != Edit->Generation)
			Populate();
		if (Selected == Edit->Joint)
			return;
		Selected = Edit->Joint;
		auto Row = Rows.FindRef(Edit->Bone());
		if (!Row || Row->Joint == INDEX_NONE)
			return;
		const auto& Ref = Edit->Mesh->GetRefSkeleton();
		int32 Parent = Ref.GetParentIndex(Ref.FindBoneIndex(Row->Name));
		while (Parent != INDEX_NONE)
		{
			auto Ancestor = Rows.FindRef(Ref.GetBoneName(Parent));
			if (!Ancestor)
				break;
			Tree->SetItemExpansion(Ancestor, true);
			Parent = Ref.GetParentIndex(Parent);
		}
		Tree->SetSelection(Row, ESelectInfo::Direct);
		Tree->RequestScrollIntoView(Row);
	}

public:
	SLATE_BEGIN_ARGS(SPalmTree) {}
	SLATE_END_ARGS()

	void Construct(const FArguments&, TSharedRef<FPalmEdit> Session)
	{
		Edit = Session;
		ChildSlot[SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight().Padding(8, 5)
			[SNew(STextBlock).Text(FText::FromString("Bone Tree")).Font(FAppStyle::GetFontStyle("NormalFontBold"))]
			+ SVerticalBox::Slot().FillHeight(1)
			[SAssignNew(Tree, STreeView<FRow>)
				.TreeItemsSource(&Roots)
				.SelectionMode(ESelectionMode::Single)
				.OnGetChildren_Lambda([](FRow Row, TArray<FRow>& Out) { Out.Append(Row->Children); })
				.OnGenerateRow_Lambda([](FRow Row, const TSharedRef<STableViewBase>& Owner) -> TSharedRef<ITableRow>
				{
					return SNew(STableRow<FRow>, Owner).ShowWires(true).Padding(FMargin(2, 1))
						[SNew(STextBlock).Text(FText::FromName(Row->Name)).IsEnabled(Row->Joint != INDEX_NONE)];
				})
				.OnSelectionChanged_Lambda([this](FRow Row, ESelectInfo::Type Reason)
				{
					if (Reason == ESelectInfo::Direct)
						return;
					if (Row && Generation == Edit->Generation)
						Edit->Move(Row->Joint, Edit->Frame);
					Selected = INDEX_NONE;
					if (Row)
						SyncSelection();
				})]];
		SyncSelection();
	}

	virtual void Tick(const FGeometry& Geometry, double Time, float Delta) override
	{
		SCompoundWidget::Tick(Geometry, Time, Delta);
		SyncSelection();
	}
};

class SPalmRuler : public SLeafWidget
{
#if WITH_DEV_AUTOMATION_TESTS
	friend void PalmPanels::TestControls(FAutomationTestBase&, TSharedRef<FPalmEdit>);
#endif
	TSharedPtr<FPalmEdit> Edit;
	static constexpr float Left = 158.f;
	static constexpr float Right = 22.f;
	static constexpr float RowHeight = 24.f;

	TSet<int32> Markers(bool bSummary) const
	{
		TSet<int32> Result;
		for (int32 I = 0; I < Palm::BoneCount; ++I)
		{
			if (!(Palm::Finger(I) & Edit->Mask) || (!bSummary && I != Edit->Joint))
				continue;
			if (auto* Track = Edit->Tracks.Find(Palm::Bone(Edit->bLeft, I)))
				for (const auto& Pair : Track->Previous)
					Result.Add(Pair.Key);
		}
		return Result;
	}

	float Spacing(const FGeometry& Geometry) const
	{
		return FMath::Max(1.f, float(Geometry.GetLocalSize().X) - Left - Right) / FMath::Max(1, Edit->End());
	}

	void Seek(const FGeometry& Geometry, FVector2D Local, bool bSnap)
	{
		const float Step = Spacing(Geometry);
		const double Pos = (Local.X - Left) / Step;
		int32 Frame = FMath::Clamp(FMath::RoundToInt(Pos), 0, Edit->End());
		if (bSnap && Local.Y >= RowHeight)
		{
			double Distance = 6.;
			for (int32 Marker : Markers(Local.Y < 2 * RowHeight))
			{
				const double D = FMath::Abs(Marker - Pos) * Step;
				if (D < Distance)
				{
					Distance = D;
					Frame = Marker;
				}
			}
		}
		Edit->Move(Edit->Joint, Frame);
	}

public:
	SLATE_BEGIN_ARGS(SPalmRuler) {}
	SLATE_END_ARGS()

	void Construct(const FArguments&, TSharedRef<FPalmEdit> Session)
	{
		Edit = Session;
		SetClipping(EWidgetClipping::ClipToBounds);
		SetToolTipText(FText::FromString("Click a key to seek. Drag across the ruler to scrub."));
	}

	virtual FVector2D ComputeDesiredSize(float) const override { return {400, RowHeight * 3}; }

	virtual FReply OnMouseButtonDown(const FGeometry& Geometry, const FPointerEvent& Event) override
	{
		const FVector2D Local = Geometry.AbsoluteToLocal(Event.GetScreenSpacePosition());
		if (Event.GetEffectingButton() != EKeys::LeftMouseButton || Local.X < Left - 6 || !Edit->CanEdit() || Edit->bStatic)
			return FReply::Unhandled();
		Seek(Geometry, Local, true);
		return FReply::Handled().CaptureMouse(SharedThis(this));
	}

	virtual FReply OnMouseMove(const FGeometry& Geometry, const FPointerEvent& Event) override
	{
		if (!HasMouseCapture())
			return FReply::Unhandled();
		Seek(Geometry, Geometry.AbsoluteToLocal(Event.GetScreenSpacePosition()), false);
		return FReply::Handled();
	}

	virtual FReply OnMouseButtonUp(const FGeometry&, const FPointerEvent& Event) override
	{
		if (HasMouseCapture() && Event.GetEffectingButton() == EKeys::LeftMouseButton)
			return FReply::Handled().ReleaseMouseCapture();
		return FReply::Unhandled();
	}

	virtual int32 OnPaint(const FPaintArgs&, const FGeometry& Geometry, const FSlateRect&,
		FSlateWindowElementList& Out, int32 Layer, const FWidgetStyle&, bool) const override
	{
		const auto Font = FAppStyle::GetFontStyle("SmallFont");
		const auto* Brush = FAppStyle::GetBrush("WhiteBrush");
		const auto Effects = Edit->CanEdit() ? ESlateDrawEffect::None : ESlateDrawEffect::DisabledEffect;
		const float Width = Geometry.GetLocalSize().X;
		const float Height = RowHeight * 3;
		auto Box = [&](int32 Z, float X, float Y, float W, float H, FLinearColor Color)
		{
			FSlateDrawElement::MakeBox(Out, Layer + Z, Geometry.ToPaintGeometry(FVector2f(W,H),
				FSlateLayoutTransform(FVector2f(X,Y))), Brush, Effects, Color);
		};
		auto Label = [&](float X, float Y, const FString& Text)
		{
			FSlateDrawElement::MakeText(Out, Layer + 2, Geometry.ToPaintGeometry(FVector2f(Left, RowHeight),
				FSlateLayoutTransform(FVector2f(X,Y))), Text, Font, Effects, FLinearColor(.8f,.8f,.8f));
		};
		Box(0, 0, 0, Width, Height, FLinearColor(.018f,.018f,.018f));
		Box(0, 0, RowHeight, Width, RowHeight - 1, FLinearColor(.038f,.038f,.038f));
		Box(0, 0, RowHeight * 2, Width, RowHeight, FLinearColor(.025f,.055f,.085f));
		Label(8, 5, Edit->bStatic ? TEXT("Static pose") : Edit->bInterpolate ? TEXT("Interpolated") : TEXT("Frame by frame"));
		Label(8, RowHeight + 5, TEXT("Hand"));
		Label(8, RowHeight * 2 + 5, Edit->Bone().ToString());
		const float Step = Spacing(Geometry);
		const int32 End = Edit->End();
		const int32 Stride = FMath::Max(1, FMath::CeilToInt(44.f / Step));
		auto TickMark = [&](int32 I)
		{
			const float X = Left + I * Step;
			Box(1, X, RowHeight - 5, 1, Height - RowHeight + 5, FLinearColor(.1f,.1f,.1f));
			const auto Text = FString::FromInt(I);
			Label(X - 3.f * Text.Len(), 3, Text);
		};
		for (int32 I = 0; I <= End - Stride; I += Stride)
			TickMark(I);
		TickMark(End);
		for (bool Summary : {true, false})
		{
			const FLinearColor Color = Summary ? FLinearColor(.77f,.8f,.85f) : FLinearColor(.08f,.52f,1.f);
			const float Y = RowHeight * (Summary ? 1.5f : 2.5f);
			for (int32 I : Markers(Summary))
			{
				const float X = Left + I * Step;
				FSlateDrawElement::MakeRotatedBox(Out, Layer + 3, Geometry.ToPaintGeometry(FVector2f(8,8),
					FSlateLayoutTransform(FVector2f(X - 4, Y - 4))), Brush, Effects, PI / 4.f, TOptional<FVector2f>(),
					FSlateDrawElement::RelativeToElement, Color);
			}
		}
		const float Cursor = Left + Edit->Frame * Step;
		const FLinearColor Orange(1.f,.31f,.04f);
		Box(4, Cursor - 1, RowHeight - 6, 2, Height - RowHeight + 6, Orange);
		Box(4, Cursor - 5, RowHeight - 6, 10, 4, Orange);
		return Layer + 4;
	}
};
}

TSharedRef<SWidget> PalmPanels::Tree(TSharedRef<FPalmEdit> Edit)
{
	return SNew(SPalmTree, Edit);
}

TSharedRef<SWidget> PalmPanels::Timeline(TSharedRef<FPalmEdit> Edit)
{
	auto Controls = SNew(SHorizontalBox);
	Controls->AddSlot().AutoWidth().VAlign(VAlign_Center).Padding(6,0)
		[SNew(STextBlock).Text(FText::FromString("Frame"))];
	Controls->AddSlot().AutoWidth()
		[SNew(SBox).WidthOverride(60)
			[SNew(SSpinBox<int32>).MinValue(0).MaxValue_Lambda([Edit] { return TOptional<int32>(Edit->End()); })
				.IsEnabled_Lambda([Edit] { return Edit->CanEdit() && !Edit->bStatic; })
				.Value_Lambda([Edit] { return Edit->Frame; })
				.OnValueChanged_Lambda([Edit](int32 Frame) { Edit->Move(Edit->Joint, Frame); })]];
	Controls->AddSlot().FillWidth(1).VAlign(VAlign_Center).Padding(6,0)
		[SNew(STextBlock).Text_Lambda([Edit]
		{
			const double Time = Edit->Working.IsValid() ? Edit->Working->GetDataModel()->GetFrameRate().AsSeconds(Edit->Frame) : 0.;
			return FText::FromString(FString::Printf(TEXT("/ %d     %.3f s"), Edit->End(), Time));
		})];
	auto Button = [&](const TCHAR* Name, auto Enabled, auto Action)
	{
		Controls->AddSlot().AutoWidth().Padding(2,0)
			[SNew(SButton).Text(FText::FromString(Name)).IsEnabled_Lambda(Enabled)
				.OnClicked_Lambda([Action] { Action(); return FReply::Handled(); })];
	};
	Button(TEXT("Set Key"), [Edit] { return Edit->CanEdit(); }, [Edit] { Edit->Key(Edit->Rotation()); });
	Button(TEXT("Delete Key"), [Edit] { return Edit->CanEdit() && Edit->HasKey() && !Edit->Pending; }, [Edit] { Edit->DeleteKey(); });
	Button(TEXT("Undo"), [Edit] { return Edit->CanUndo(); }, [Edit] { Edit->Undo(); });
	auto Length = SNew(SHorizontalBox)
		.Visibility_Lambda([Edit] { return Edit->bMotion ? EVisibility::Visible : EVisibility::Collapsed; })
		.IsEnabled_Lambda([Edit] { return Edit->CanEdit() && !Edit->bResizeBlocked; });
	Length->AddSlot().AutoWidth().VAlign(VAlign_Center).Padding(6,0)
		[SNew(STextBlock).Text(FText::FromString("Target intervals"))];
	Length->AddSlot().AutoWidth()
		[SNew(SBox).WidthOverride(76)
			[SNew(SSpinBox<int32>).Tag("PalmIntervals").MinSliderValue(1)
				.Value_Lambda([Edit] { return Edit->TargetIntervals; })
				.OnValueChanged_Lambda([Edit](int32 Count)
				{
					Edit->TargetIntervals = Count;
					if (!Edit->bResizeBlocked)
						Edit->ResizeIssue.Reset();
				})]];
	auto ResizeButton = [&](const TCHAR* Name, const TCHAR* Help, FPalmEdit::EResize Mode)
	{
		Length->AddSlot().AutoWidth().Padding(3,0)
			[SNew(SButton).Text(FText::FromString(Name)).ToolTipText(FText::FromString(Help))
				.OnClicked_Lambda([Edit, Mode]
				{
					if (Edit->TargetIntervals != Edit->End() && !Edit->Resize(Edit->TargetIntervals, Mode))
						Edit->ResizeIssue = Edit->Status;
					return FReply::Handled();
				})];
	};
	ResizeButton(TEXT("Extend"), TEXT("Keep every frame and hold the final pose."), FPalmEdit::EResize::Extend);
	ResizeButton(TEXT("Rescale"), TEXT("Spread the keys over the new length, or shorten the motion."), FPalmEdit::EResize::Rescale);
	return SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight()
			[SNew(STextBlock).AutoWrapText(true).Text(FText::FromString("Socket missing or changed. Reopen Edit Hand Pose before saving."))
				.Visibility_Lambda([Edit] { return Edit->bPlacementLost ? EVisibility::Visible : EVisibility::Collapsed; })]
		+ SVerticalBox::Slot().AutoHeight().Padding(3,5)[Controls]
		+ SVerticalBox::Slot().AutoHeight().Padding(3,0,3,3)[Length]
		+ SVerticalBox::Slot().AutoHeight()
			[SNew(STextBlock).AutoWrapText(true).Text_Lambda([Edit] { return FText::FromString(Edit->ResizeIssue); })
				.Visibility_Lambda([Edit] { return Edit->ResizeIssue.IsEmpty() ? EVisibility::Collapsed : EVisibility::Visible; })]
		+ SVerticalBox::Slot().AutoHeight()[SNew(SPalmRuler, Edit)];
}

#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"

void PalmPanels::TestControls(FAutomationTestBase& Test, TSharedRef<FPalmEdit> Edit)
{
	auto Panel = SNew(SPalmTree, Edit);
	auto Ruler = SNew(SPalmRuler, Edit);
	const bool LeftHand = Edit->bLeft;
	Test.TestTrue(TEXT("Only active wrist"), Panel->Roots.Num() == 1
		&& Panel->Roots[0]->Name == (LeftHand ? TEXT("hand_l") : TEXT("hand_r"))
		&& !Panel->Rows.Contains(LeftHand ? TEXT("hand_r") : TEXT("hand_l")));
	auto Select = [&](int32 Joint)
	{
		Panel->Tree->SetSelection(Panel->Rows.FindChecked(Palm::Bone(LeftHand, Joint)), ESelectInfo::OnMouseClick);
	};
	const auto Cursor = Edit->Frame;
	Select(5);
	Test.TestTrue(TEXT("Click phalanx"), Edit->Joint == 5 && Edit->Frame == Cursor);
	Select(8);
	Test.TestTrue(TEXT("Disabled row keeps selection"), Edit->Joint == 5 && Panel->Tree->IsItemSelected(Panel->Rows.FindChecked(Edit->Bone())));
	Edit->Key(Edit->Rotation());
	Test.TestTrue(TEXT("Summary merges markers"), Ruler->Markers(true).Num() == 1 && Ruler->Markers(false).Contains(Cursor));
	Edit->DeleteKey();
	Test.TestTrue(TEXT("Summary retains other marker"), Ruler->Markers(true).Contains(Cursor) && Ruler->Markers(false).IsEmpty());
	const auto Geometry = FGeometry::MakeRoot(FVector2f(780,72), FSlateLayoutTransform());
	const auto Start = SPalmRuler::Left;
	const float End = Start + Ruler->Spacing(Geometry) * Edit->End();
	Ruler->Seek(Geometry, {Start, 10}, false);
	Test.TestEqual(TEXT("Scrub start"), Edit->Frame, 0);
	Ruler->Seek(Geometry, {End, 10}, false);
	Test.TestEqual(TEXT("Scrub end"), Edit->Frame, Edit->End());
	Ruler->Seek(Geometry, {Start + Cursor * Ruler->Spacing(Geometry) + 2, 36}, true);
	Test.TestTrue(TEXT("Summary seeks only"), Edit->Joint == 5 && Edit->Frame == Cursor);
	Select(4);
	Ruler->Seek(Geometry, {End, 60}, true);
	Ruler->Seek(Geometry, {Start + Cursor * Ruler->Spacing(Geometry), 60}, true);
	Test.TestTrue(TEXT("Seek selected marker"), Edit->HasKey() && Edit->Frame == Cursor);
	const auto Rotation = Edit->Rotation();
	const auto StaleRow = Panel->Rows.FindChecked(Palm::Bone(LeftHand, 5));
	Test.TestTrue(TEXT("Switch to base"), Edit->Select(INDEX_NONE, false));
	Panel->Tree->SetSelection(StaleRow, ESelectInfo::OnMouseClick);
	Panel->SyncSelection();
	Test.TestTrue(TEXT("Base refreshed mask and selection"), Edit->Joint == 0
		&& Panel->Rows.FindChecked(Palm::Bone(LeftHand, 8))->Joint == 8);
	Test.TestTrue(TEXT("Reload channel"), Edit->Select(0, false));
	Panel->SyncSelection();
	Test.TestTrue(TEXT("Channel reloaded cleanly"), Ruler->Markers(true).IsEmpty()
		&& Panel->Rows.FindChecked(Palm::Bone(LeftHand, 8))->Joint == INDEX_NONE);
	Edit->Rebuild(20);
	Edit->Move(4, Cursor);
	Edit->Key(Rotation);
}
#endif
