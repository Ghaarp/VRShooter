#include "Tests/LiveGait.h"

#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS

#include "Brushes/SlateRoundedBoxBrush.h"
#include "Containers/RingBuffer.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "Fonts/FontMeasure.h"
#include "Framework/Application/SlateApplication.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "InputCoreTypes.h"
#include "Layout/WidgetPath.h"
#include "Misc/CoreDelegates.h"
#include "Rendering/DrawElementTypes.h"
#include "Rendering/SlateRenderer.h"
#include "Styling/CoreStyle.h"
#include "UObject/Package.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Layout/SScaleBox.h"
#include "Widgets/SCanvas.h"
#include "Widgets/SWindow.h"
#include "Widgets/Text/STextBlock.h"

namespace LiveGait::Window
{
	const FLinearColor Background(FColor(11, 17, 26)), Card(FColor(24, 35, 49)), Grid(FColor(46, 63, 81));
	const FLinearColor Ink(FColor(240, 246, 255)), Muted(FColor(168, 188, 208)), Accent(FColor(139, 192, 255));
	const FLinearColor Mint(FColor(93, 231, 195)), Amber(FColor(255, 182, 104)), Alert(FColor(255, 134, 133));
	constexpr float StickX = 129.f, StickY = 298.f, StickRadius = 153.f;
	constexpr float ChartX = 264.f, ChartY = 672.f, ChartWidth = 876.f;
	constexpr int32 HistoryLimit = 900;

	struct FSample
	{
		FFrame Frame;
		FSettings Settings;
	};

	FSlateFontInfo Font(float Size, bool bBold = false)
	{
		return FCoreStyle::GetDefaultFontStyle(bBold ? TEXT("Bold") : TEXT("Regular"), Size);
	}

	struct FBoard
	{
		const FGeometry& Geometry;
		FSlateWindowElementList& Elements;
		int32 Layer;
		const FSlateFontMeasure& Measure = *FSlateApplication::Get().GetRenderer()->GetFontMeasureService();

		void Box(float X, float Y, float W, float H, FLinearColor Color, float Radius = 0.f) const
		{
			const FSlateRoundedBoxBrush Brush(FLinearColor::White, Radius);
			const FPaintGeometry Rect = Geometry.ToPaintGeometry(FVector2f(W, H), FSlateLayoutTransform(FVector2f(X, Y)));
			FSlateDrawElement::MakeBox(Elements, Layer, Rect, &Brush, ESlateDrawEffect::NoPixelSnapping, Color);
		}

		void Dot(FVector2f Point, float Radius, FLinearColor Color) const
		{
			Box(Point.X - Radius, Point.Y - Radius, Radius * 2, Radius * 2, Color, Radius);
		}

		void Line(TArray<FVector2f> Points, FLinearColor Color, float Width) const
		{
			FSlateDrawElement::MakeLines(Elements, Layer, Geometry.ToPaintGeometry(), MoveTemp(Points),
				ESlateDrawEffect::NoPixelSnapping, Color, true, Width);
		}

		void Label(float X, float Y, const FString& Text, FLinearColor Color, float Size = 10.5f,
			bool bBold = false, float Alignment = 0.f) const
		{
			const FSlateFontInfo Face = Font(Size, bBold);
			const FVector2f Extent(Measure.Measure(FStringView(Text), Face));
			const FVector2f Point(X - Alignment * Extent.X, Y - Extent.Y * .5f);
			FSlateDrawElement::MakeText(Elements, Layer + 1, Geometry.ToPaintGeometry(FSlateLayoutTransform(Point)),
				Text, Face, ESlateDrawEffect::None, Color);
		}

		void Pose(float X, float Y, const FPanel& Panel, double Travel)
		{
			// One design pixel per centimetre. Only the ground travels, in the opposite direction.
			const FVector2f Origin(X + 116, Y + 244);
			Box(X + 10, Y + 41, 212, 226, Background, 7);
			const float Offset = float(FMath::Fmod(Travel, 50.));
			for (int32 I = -15; I <= 15; ++I)
			{
				const float Tick = Origin.X + 10 * I - Offset;
				if (Tick < X + 14 || Tick > X + 218)
					continue;
				const bool bMajor = I % 5 == 0;
				if (bMajor)
					Box(Tick, Y + 49, 1, 195, Card);
				Box(Tick, Origin.Y, bMajor ? 2 : 1, bMajor ? 12 : 5, bMajor ? Muted : Grid);
			}
			for (int32 I = 1; I <= 3; ++I)
				Box(X + 15, Origin.Y - 50 * I, 202, 1, Card);
			Box(X + 14, Origin.Y, 204, 1, Muted);

			FVector2f Joint[NumJoints];
			for (int32 I = 0; I < NumJoints; ++I)
				Joint[I] = Origin + FVector2f(float(Panel.Joints[I].X), -float(Panel.Joints[I].Y));

			auto Limb = [&](EJoint Root, EJoint Middle, EJoint End, FLinearColor Color, float Width)
			{
				Line({Joint[Root], Joint[Middle], Joint[End]}, Color, Width);
				++Layer;
				Dot(Joint[Middle], Width * .8f, Color);
				Dot(Joint[End], Width * .65f, Color);
				Dot(Joint[Middle], Width * .35f, Background);
				++Layer;
			};
			Limb(RShoulder, RElbow, RWrist, Muted * .55f, 4);
			Limb(RHip, RKnee, RAnkle, Amber, 6);
			Line({Joint[Pelvis], Joint[RHip]}, Amber, 5);
			Line({Joint[RAnkle], Joint[RBall]}, Amber, 7);
			Dot(Joint[RBall], 3.5f, Amber);
			++Layer;
			Line({Joint[Pelvis], Joint[Spine], Joint[Chest], Joint[Neck], Joint[Head]}, Muted, 8);
			Line({Joint[RShoulder], Joint[Chest], Joint[LShoulder]}, Muted, 6);
			Dot(Joint[Head], 10, Ink);
			// Keep the far leg visible even when the projection of both legs coincides.
			Limb(LHip, LKnee, LAnkle, Mint, 4);
			Line({Joint[Pelvis], Joint[LHip]}, Mint, 4);
			Line({Joint[LAnkle], Joint[LBall]}, Mint, 4);
			Dot(Joint[LBall], 2.5f, Mint);
			++Layer;
			Dot(Joint[Pelvis], 7, Ink);
			Dot(Joint[Pelvis], 3, Background);
			Limb(LShoulder, LElbow, LWrist, Ink, 4);
		}

		void PanelAt(int32 Index, const FFrame& Frame)
		{
			constexpr const TCHAR* Keys[] = { TEXT("A"), TEXT("B"), TEXT("C"), TEXT("C+") };
			constexpr const TCHAR* Titles[] = { TEXT("Исходный граф"), TEXT("По скорости"), TEXT("Сглаживание"), TEXT("Единый период") };
			const FLinearColor Colors[] = { Ink, Accent, Mint, Amber };
			const float X = 255.f + 511.f * (Index % 2), Y = 58.f + 290.f * (Index / 2);
			const FPanel& P = Frame.Panels[Index];
			Box(X, Y, 500, 279, Card, 10);
			Box(X + 10, Y + 8, 36, 25, Colors[Index], 6);
			Label(X + 28, Y + 20, Keys[Index], Background, 12, true, .5f);
			Label(X + 56, Y + 20, Titles[Index], Ink, 12, true);
			if (P.bSaturated)
				Label(X + 230, Y + 20, TEXT("Предел шага"), Amber, 10.5f, true);
			if (P.bMismatch)
				Label(X + 486, Y + 20, TEXT("Лидер не совпал"), Alert, 10.5f, true, 1);
			else if (P.DirectionMismatch())
				Label(X + 486, Y + 20, TEXT("Вес направлений"), Alert, 10.5f, true, 1);
			Pose(X, Y, P, Frame.Travel);

			const float Left = X + 236, Right = X + 486;
			auto Metric = [&](float Row, const TCHAR* Name, const FString& Value, FLinearColor Color = Ink)
			{
				Label(Left, Y + Row, Name, Muted);
				Label(Right, Y + Row, Value, Color, 10.5f, true, 1);
			};
			auto Observed = [](double Value)
			{
				return Value < 0. ? FString(TEXT("—")) : FString::Printf(TEXT("%.1f"), Value);
			};
			auto Asset = [](FName Name) { return Name.IsNone() ? FString(TEXT("—")) : Name.ToString(); };

			Label(Left, Y + 49, TEXT("Stride"), Muted);
			Label(Left + 111, Y + 49, FString::Printf(TEXT("%.3f"), P.Stride), Ink, 10.5f, true, 1);
			Label(Left + 132, Y + 49, TEXT("PlayRate"), Muted);
			Label(Right, Y + 49, FString::Printf(TEXT("%.3f"), P.PlayRate), Ink, 10.5f, true, 1);
			const FString Applied = P.AppliedY < 0. ? FString(TEXT("—")) : FString::Printf(TEXT("%.3f"), P.AppliedY);
			Metric(69, TEXT("WalkRun  вход / итог"), FString::Printf(TEXT("%.3f / %s"), P.RequestedY, *Applied), Accent);
			Metric(89, TEXT("Вес ходьбы / бега"), FString::Printf(TEXT("%.1f%% / %.1f%%"), 100 * P.WalkWeight, 100 * P.RunWeight));
			Box(Left, Y + 102, Right - Left, 1, Grid);
			Metric(116, TEXT("Шаг (расч.), см"), Observed(P.StepCm));
			Metric(136, TEXT("Темп, шаг/мин"), Observed(P.Cadence));
			Metric(156, TEXT("Таз по Z, см/кадр"), Frame.Index > 1 ? FString::Printf(TEXT("%+.2f"), P.PelvisDelta) : FString(TEXT("—")));
			Label(Left, Y + 176, TEXT("Снос (оц.), см/с"), Muted);
			Label(Right - 64, Y + 176, Observed(P.Slip[0]), Mint, 10.5f, true, 1);
			Label(Right, Y + 176, Observed(P.Slip[1]), Amber, 10.5f, true, 1);
			Box(Left, Y + 189, Right - Left, 1, Grid);
			Metric(203, TEXT("Фаза цикла"), P.Phase < 0. ? FString(TEXT("—")) : FString::Printf(TEXT("%.3f"), P.Phase));
			Metric(223, TEXT("Лидер"), Asset(P.Player));
			Metric(243, TEXT("Клип (оц.)"), Asset(P.Leader), P.bMismatch ? Alert : Ink);
			Metric(263, TEXT("Прогноз"), Asset(P.Predicted), P.bMismatch ? Alert : Muted);
		}

		void Axis(double Speed, bool bPaused, bool bDragging) const
		{
			Box(14, 58, 230, 569, Card, 10);
			const FLinearColor Color = bPaused ? Amber : Mint;
			Label(StickX, 78, bPaused ? TEXT("СКОРОСТЬ В КАДРЕ") : TEXT("СКОРОСТЬ"), Muted, 9.5f, true, .5f);
			Label(StickX, 105, FString::Printf(TEXT("%+.2f см/с"), Speed), Color, 19, true, .5f);
			Box(26, 127, 206, 343, Background, 8);
			Box(StickX - 7, StickY - StickRadius, 14, StickRadius * 2, Grid, 7);
			const float Handle = StickY - StickRadius * float(Speed / MaxSpeed);
			if (Handle != StickY)
				Box(StickX - 4, FMath::Min(StickY, Handle), 8, FMath::Abs(StickY - Handle), Color, 4);
			for (int32 I = -7; I <= 7; ++I)
			{
				const float Y = StickY - StickRadius * I / 7;
				const bool bMajor = I == 0 || FMath::Abs(I) == 3 || FMath::Abs(I) == 7;
				Box(80, Y, bMajor ? 21 : 9, 1, bMajor ? Muted : Grid);
				if (bMajor)
					Label(72, Y, I ? FString::Printf(TEXT("%+d"), I * 50) : FString(TEXT("0")), Ink, 11, true, 1);
			}
			Label(162, StickY - StickRadius, TEXT("Вперёд"), Muted);
			Label(162, StickY, TEXT("Стоп"), Muted);
			Label(162, StickY + StickRadius, TEXT("Назад"), Muted);
			Box(StickX - 25, Handle - 15, 50, 30, bDragging ? Ink : Color, 12);
			for (int32 I = -1; I <= 1; ++I)
				Box(StickX - 9, Handle + I * 5 - 1, 18, 2, Card, 1);
			Label(27, 554, TEXT("Полный бег, см/с"), Muted);
			Label(27, 597, TEXT("Полуспад, мс"), Muted);
		}

		void Timeline(const TRingBuffer<FSample>& History, int32 Selected, bool bPaused) const
		{
			Box(14, 639, 1252, 67, Card, 10);
			Box(ChartX - 8, ChartY - 24, ChartWidth + 16, 48, Background, 6);
			if (History.IsEmpty())
				return;
			Box(ChartX, ChartY, ChartWidth, 1, Grid);
			const float Spacing = ChartWidth / FMath::Max(1, History.Num() - 1);
			TArray<FVector2f> Points;
			Points.Reserve(History.Num());
			for (int32 I = 0; I < History.Num(); ++I)
				Points.Emplace(ChartX + I * Spacing, ChartY - 19 * float(History[I].Frame.Speed / MaxSpeed));
			const FVector2f Marker = Points[Selected];
			if (Points.Num() > 1)
				Line(MoveTemp(Points), Mint, 1.8f);
			Box(Marker.X - 1, ChartY - 22, 2, 44, bPaused ? Amber : Ink);
			Dot(Marker, 4, bPaused ? Amber : Ink);
		}
	};

	class SBench final : public SCompoundWidget
	{
	public:
		SLATE_BEGIN_ARGS(SBench) {}
		SLATE_END_ARGS()

		void Construct(const FArguments&, UGameViewportClient* Viewport)
		{
			ForceVolatile(true);
			ButtonStyle.SetNormal(FSlateRoundedBoxBrush(Grid, 7.f))
				.SetHovered(FSlateRoundedBoxBrush(FLinearColor(FColor(62, 85, 110)), 7.f))
				.SetPressed(FSlateRoundedBoxBrush(Background, 7.f));
			const auto Controls = SNew(SCanvas);
			ChildSlot[Controls];

			auto Button = [&](float X, float Y, float Width, TAttribute<FText> Caption, const TCHAR* Tip,
				FOnClicked Click, TAttribute<bool> Enabled)
			{
				Controls->AddSlot().Position(FVector2D(X, Y)).Size(FVector2D(Width, 38))
				[
					SNew(SButton).ButtonStyle(&ButtonStyle).IsFocusable(false)
					.Cursor(EMouseCursor::Hand).ToolTipText(FText::FromString(Tip))
					.IsEnabled(Enabled).OnClicked(Click).HAlign(HAlign_Center).VAlign(VAlign_Center)
					[
						SNew(STextBlock).Font(Font(11, true)).ColorAndOpacity(Ink).Text(Caption)
					]
				];
			};
			const auto Live = TAttribute<bool>::CreateLambda([this] { return !bPaused && !History.IsEmpty(); });
			Button(26, 483, 130, TAttribute<FText>::CreateLambda([this]
				{ return FText::FromString(bHold ? TEXT("Зафиксировано") : TEXT("Фиксировать")); }),
				TEXT("Оставлять скорость после отпускания мыши. Клавиша H"),
				FOnClicked::CreateSP(this, &SBench::ToggleHold), Live);
			Button(164, 483, 68, FText::FromString(TEXT("Ноль")), TEXT("Отпустить стик и сбросить скорость. Клавиша 0"),
				FOnClicked::CreateSP(this, &SBench::Zero), true);
			Button(26, 653, 117, TAttribute<FText>::CreateLambda([this]
				{ return FText::FromString(bPaused ? TEXT("Продолжить") : TEXT("Пауза")); }),
				TEXT("Пауза или возврат к последнему кадру. Пробел"),
				FOnClicked::CreateSP(this, &SBench::TogglePause),
				TAttribute<bool>::CreateLambda([this] { return !History.IsEmpty(); }));
			Button(150, 653, 42, FText::FromString(TEXT("−1")), TEXT("Предыдущий кадр. Стрелка влево"),
				FOnClicked::CreateSP(this, &SBench::Step, -1), TAttribute<bool>::CreateLambda([this] { return Selected > 0; }));
			Button(199, 653, 42, FText::FromString(TEXT("+1")), TEXT("Следующий кадр. Стрелка вправо"),
				FOnClicked::CreateSP(this, &SBench::Step, 1),
				TAttribute<bool>::CreateLambda([this] { return Selected + 1 < History.Num(); }));
			Button(1163, 653, 91, FText::FromString(TEXT("Сброс")), TEXT("Заново запустить все графы в покое и очистить историю"),
				FOnClicked::CreateSP(this, &SBench::Restart), true);

			auto Field = [&](float Y, bool bRun, const TCHAR* Tip)
			{
				Controls->AddSlot().Position(FVector2D(159, Y)).Size(FVector2D(73, 32))
				[
					SNew(SEditableTextBox).Font(Font(11, true)).Justification(ETextJustify::Center)
					.ToolTipText(FText::FromString(Tip)).SelectAllTextWhenFocused(true)
					.IsEnabled(Live).ClearKeyboardFocusOnCommit(false)
					.Text_Lambda([this, bRun]
					{
						const FSettings& S = bPaused ? History[Selected].Settings : Settings;
						return FText::FromString(FString::SanitizeFloat(bRun ? S.FullRun : S.HalfLifeMs, 0));
					})
					.OnTextCommitted(this, &SBench::Commit, bRun)
				];
			};
			Field(538, true, TEXT("Порог полного бега для B, C и C+. Больше 150 и не выше 350 см/с"));
			Field(581, false, TEXT("Время сокращения разницы WalkRun вдвое для C и C+. От 0 до 1000 мс"));

			Viewport->OnTick().AddSP(this, &SBench::Advance);
			Viewport->OnCloseRequested().AddSPLambda(this, [this](FViewport*) { Shutdown(); });
			FSlateApplication::Get().OnApplicationActivationStateChanged().AddSP(this, &SBench::ActivationChanged);
			FCoreDelegates::OnEnginePreExit.AddSP(this, &SBench::Shutdown);
		}

		virtual FVector2D ComputeDesiredSize(float) const override { return FVector2D(1280, 720); }
		virtual bool SupportsKeyboardFocus() const override { return true; }

	private:
		FButtonStyle ButtonStyle;
		FSettings Settings;
		TUniquePtr<FSession> Session;
		TRingBuffer<FSample> History{HistoryLimit};
		int32 Selected = 0;
		uint64 LastFrame = MAX_uint64;
		double Speed = 0.;
		bool bHold = false, bPaused = false, bDragging = false, bSeeking = false, bReset = true;
		FString Error, Warning;

		void Advance(float Delta)
		{
			if (LastFrame == GFrameCounter || IsEngineExitRequested())
				return;
			LastFrame = GFrameCounter;

			if (bReset)
			{
				bReset = false;
				Session = MakeUnique<FSession>();
				if ((!Settings.IsValid() && !Settings.Load(Error)) || !Session->Reset(Error))
					Fail();
				return;
			}
			if (!Session || bPaused)
				return;
			if (!FSlateApplication::Get().IsActive() || !FMath::IsFinite(Delta) || Delta > .25f)
			{
				Cancel();
				return;
			}
			if (Delta <= 0.f)
				return;

			FSample Sample;
			Sample.Settings = Settings;
			if (!Session->Advance(Speed, Delta, Settings, Sample.Frame, Error))
			{
				Fail();
				return;
			}
			if (History.Num() == HistoryLimit)
				History.PopFront();
			Selected = History.Add(MoveTemp(Sample));
		}

		void Cancel()
		{
			bHold = bDragging = bSeeking = false;
			Speed = 0.;
			if (HasMouseCapture())
				FSlateApplication::Get().ReleaseAllPointerCapture();
		}

		void Shutdown()
		{
			bReset = false;
			Cancel();
			Session.Reset();
		}

		void Fail()
		{
			UE_LOG(LogTemp, Error, TEXT("vr.LiveGait: %s"), *Error);
			Shutdown();
			Selected = 0;
			History.Reset();
		}

		void ActivationChanged(bool bActive)
		{
			if (!bActive)
				Cancel();
		}

		virtual void OnFocusChanging(const FWeakWidgetPath&, const FWidgetPath& NewPath, const FFocusEvent&) override
		{
			if (!NewPath.ContainsWidget(this))
				Cancel();
		}

		virtual void OnMouseCaptureLost(const FCaptureLostEvent&) override
		{
			// A normal release has already cleared the drag flag and may intentionally leave a hold.
			if (bDragging || bSeeking)
			{
				bHold = bDragging = bSeeking = false;
				Speed = 0.;
			}
		}

		void Commit(const FText& Text, ETextCommit::Type Reason, bool bRun)
		{
			if (Reason == ETextCommit::OnCleared || bPaused || History.IsEmpty())
				return;
			FSettings Proposed = Settings;
			if (!FSettings::ParseNumber(Text.ToString(), bRun ? Proposed.FullRun : Proposed.HalfLifeMs) || !Proposed.IsValid())
			{
				Cancel();
				Warning = bRun ? TEXT("Нужно 150 < бег ≤ 350 см/с") : TEXT("Нужно от 0 до 1000 мс");
			}
			else
			{
				Settings = Proposed;
				Warning.Reset();
			}
			if (Reason == ETextCommit::OnEnter)
				FSlateApplication::Get().SetKeyboardFocus(SharedThis(this));
		}

		FReply Focus()
		{
			return FReply::Handled().SetUserFocus(SharedThis(this));
		}

		FReply Restart()
		{
			Cancel();
			bPaused = false;
			bReset = true;
			Selected = 0;
			History.Reset();
			Warning.Reset();
			Error.Reset();
			return Focus();
		}

		FReply Zero()
		{
			Cancel();
			return Focus();
		}

		FReply ToggleHold()
		{
			if (!bPaused && !History.IsEmpty())
			{
				bHold = !bHold;
				if (!bHold && !bDragging)
					Speed = 0.;
			}
			return Focus();
		}

		FReply TogglePause()
		{
			if (!History.IsEmpty())
			{
				if (bDragging || bSeeking)
					Cancel();
				bPaused = !bPaused;
				Selected = History.Num() - 1;
			}
			return Focus();
		}

		FReply Step(int32 Count)
		{
			if (!History.IsEmpty())
			{
				if (bDragging || bSeeking)
					Cancel();
				bPaused = true;
				Selected = FMath::Clamp(Selected + Count, 0, History.Num() - 1);
			}
			return Focus();
		}

		virtual FReply OnKeyDown(const FGeometry&, const FKeyEvent& KeyEvent) override
		{
			if (!HasKeyboardFocus())
				return FReply::Unhandled();
			const FKey Key = KeyEvent.GetKey();
			if (Key == EKeys::Left || Key == EKeys::Right)
				return Step(Key == EKeys::Left ? -1 : 1);
			if (Key == EKeys::Zero)
				return Zero();
			if (!KeyEvent.IsRepeat() && Key == EKeys::H)
				return ToggleHold();
			if (!KeyEvent.IsRepeat() && Key == EKeys::SpaceBar)
				return TogglePause();
			return FReply::Unhandled();
		}

		void Drag(FVector2D Position)
		{
			if (Position.ContainsNaN())
				Cancel();
			else if (bDragging)
				Speed = FMath::Clamp((StickY - Position.Y) / StickRadius, -1., 1.) * MaxSpeed;
			else if (bSeeking)
				Selected = FMath::RoundToInt(FMath::Clamp((Position.X - ChartX) / ChartWidth, 0., 1.) * (History.Num() - 1));
		}

		virtual FReply OnMouseButtonDown(const FGeometry& Geometry, const FPointerEvent& Event) override
		{
			if (Event.GetEffectingButton() != EKeys::LeftMouseButton || History.IsEmpty())
				return FReply::Unhandled();
			const FVector2D Point = Geometry.AbsoluteToLocal(Event.GetScreenSpacePosition());
			bSeeking = FMath::Abs(Point.Y - ChartY) <= 24 && Point.X >= ChartX - 8 && Point.X <= ChartX + ChartWidth + 8;
			if (bSeeking)
				bPaused = true;
			bDragging = !bPaused && FMath::Abs(Point.X - StickX) <= 103 && FMath::Abs(Point.Y - StickY) <= StickRadius + 18;
			Drag(Point);
			if (bDragging || bSeeking)
				return Focus().CaptureMouse(SharedThis(this));
			return Focus();
		}

		virtual FReply OnMouseMove(const FGeometry& Geometry, const FPointerEvent& Event) override
		{
			if (!HasMouseCapture())
				return FReply::Unhandled();
			Drag(Geometry.AbsoluteToLocal(Event.GetScreenSpacePosition()));
			return FReply::Handled();
		}

		virtual FReply OnMouseButtonUp(const FGeometry& Geometry, const FPointerEvent& Event) override
		{
			if (Event.GetEffectingButton() != EKeys::LeftMouseButton || !HasMouseCapture())
				return FReply::Unhandled();
			Drag(Geometry.AbsoluteToLocal(Event.GetScreenSpacePosition()));
			if (bDragging && !bHold)
				Speed = 0.;
			bDragging = bSeeking = false;
			return FReply::Handled().ReleaseMouseCapture();
		}

		virtual int32 OnPaint(const FPaintArgs& Args, const FGeometry& Geometry, const FSlateRect& Cull,
			FSlateWindowElementList& Elements, int32 Layer, const FWidgetStyle& Style, bool bParentEnabled) const override
		{
			FBoard Board{Geometry, Elements, Layer};
			Board.Box(0, 0, 1280, 720, Background);
			Board.Label(16, 29, TEXT("Сравнение походок"), Ink, 16, true);
			Board.Label(240, 30, TEXT("Вид сбоку  /  до IK"), Muted, 11);
			Board.Dot({411, 30}, 5, Mint);
			Board.Label(423, 30, TEXT("Левая"), Ink);
			Board.Dot({492, 30}, 5, Amber);
			Board.Label(504, 30, TEXT("Правая"), Ink);
			Board.Label(580, 30, TEXT("Сетка 50 см     — нет замера"), Muted);
			Board.Axis(bPaused ? History[Selected].Frame.Speed : Speed, bPaused, bDragging);
			Board.Timeline(History, Selected, bPaused);

			if (History.IsEmpty())
			{
				Board.Label(760, 306, Error.IsEmpty() ? TEXT("Подготовка графов") : TEXT("Сравнение остановлено"),
					Error.IsEmpty() ? Muted : Alert, 16, true, .5f);
				if (!Error.IsEmpty())
				{
					Board.Label(760, 342, Error, Ink, 11, false, .5f);
					Board.Label(760, 380, TEXT("Нажмите «Сброс» для повторного запуска"), Muted, 11, false, .5f);
				}
			}
			else
			{
				const FFrame& Frame = History[Selected].Frame;
				if (!Warning.IsEmpty())
					Board.Label(StickX, 529, Warning, Alert, 9.5f, true, .5f);
				else if (bPaused)
					Board.Label(StickX, 529, FString::Printf(TEXT("После паузы  %+.2f см/с"), Speed), Amber, 9.5f, true, .5f);
				Board.Dot({837, 30}, 5, bPaused ? Amber : Mint);
				Board.Label(851, 30, bPaused ? TEXT("ПАУЗА") : TEXT("ЗАПИСЬ"), bPaused ? Amber : Mint, 10.5f, true);
				Board.Label(1264, 30, FString::Printf(TEXT("Кадр %lld / %lld      %.3f с"), Frame.Index,
					History.Last().Frame.Index, Frame.Time), Ink, 11, true, 1);
				for (int32 I = 0; I < NumPanels; ++I)
					Board.PanelAt(I, Frame);
			}
			return SCompoundWidget::OnPaint(Args, Geometry, Cull, Elements, Board.Layer + 2, Style, bParentEnabled);
		}
	};

	void Open(UWorld* World)
	{
		static TWeakPtr<SBench> Active;
		if (Active.IsValid())
			return;
		UGameViewportClient* Viewport = World ? World->GetGameViewport() : nullptr;
		APlayerController* Controller = World ? World->GetFirstPlayerController() : nullptr;
		if (!Viewport
			|| !Controller
			|| GIsEditor
			|| !FSlateApplication::IsInitialized()
			|| !FParse::Param(FCommandLine::Get(), TEXT("game"))
			|| World->GetNetMode() != NM_Standalone
			|| World->GetPackage()->GetName() != TEXT("/Engine/Maps/Entry"))
		{
			UE_LOG(LogTemp, Error, TEXT("vr.LiveGait requires the local Entry viewport. Use Scripts/LiveGait/LiveGait.cmd."));
			return;
		}

		const TSharedRef<SBench> Bench = SNew(SBench, Viewport);
		Active = Bench;
		Viewport->AddViewportWidgetContent(SNew(SScaleBox).Stretch(EStretch::ScaleToFit)[Bench]);
		Viewport->bDisableWorldRendering = true;
		Controller->SetShowMouseCursor(true);
		Controller->SetInputMode(FInputModeUIOnly().SetWidgetToFocus(Bench).SetLockMouseToViewportBehavior(EMouseLockMode::DoNotLock));
		FSlateApplication::Get().SetKeyboardFocus(Bench);
		if (const TSharedPtr<SWindow> Window = Viewport->GetWindow())
			Window->SetTitle(FText::FromString(TEXT("VRShooter  /  Сравнение походок")));
	}

	static FAutoConsoleCommand Command(TEXT("vr.LiveGait"), TEXT("Compare four live pre-IK gait responses in Entry."),
		FConsoleCommandWithWorldDelegate::CreateStatic(&Open));
}

#endif
