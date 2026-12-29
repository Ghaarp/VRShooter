#include "Tests/LiveGait.h"

#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS

#include "HAL/FileManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "UObject/GarbageCollection.h"
#include "UObject/UObjectGlobals.h"

namespace LiveGait::Trial
{
	constexpr const TCHAR* Names[NumPanels + 1] = { TEXT("A"), TEXT("B"), TEXT("C"), TEXT("C+"), TEXT("Gameplay") };

	static bool Valid(const FPanel& Panel)
	{
		for (const FVector2D& Joint : Panel.Joints)
			if (Joint.ContainsNaN())
				return false;
		for (double Value : { Panel.Stride, Panel.RequestedY, Panel.AppliedY, Panel.PlayRate, Panel.WalkWeight,
			Panel.RunWeight, Panel.StepCm, Panel.PelvisDelta, Panel.Phase, Panel.Cadence, Panel.Slip[0], Panel.Slip[1] })
			if (!FMath::IsFinite(Value))
				return false;
		return Panel.Joints[Head].Y > Panel.Joints[Pelvis].Y && Panel.Phase <= 1.;
	}

	static double MaxJointDelta(const FPanel& First, const FPanel& Second)
	{
		double Result = 0.;
		for (int32 J = 0; J < NumJoints; ++J)
			Result = FMath::Max(Result, FVector2D::Distance(First.Joints[J], Second.Joints[J]));
		return Result;
	}

	struct FObservations
	{
		int32 TimedChanges = 0;
		bool bWrap = false, bCadence = false, bContact = false, bMissingContact = false;

		void Record(FString& Csv, const FPanel& Panel, const FPanel& Prev, bool bHasPrev)
		{
			const bool bChanged = !Prev.Leader.IsNone() && !Panel.Leader.IsNone()
				&& (Prev.Player != Panel.Player || Prev.Leader != Panel.Leader);
			// Signed shortest phase change in cycles. -1 denotes a missing interval.
			const bool bTimed = Panel.Phase >= 0. && Prev.Phase >= 0.;
			const double Phase = Panel.Phase - Prev.Phase;
			const double PhaseDelta = bTimed ? Phase - FMath::RoundToDouble(Phase) : -1.;
			const bool bMeasured = Panel.Cadence > 0. && Prev.Cadence > 0.;
			const double CadenceDelta = bMeasured ? FMath::Abs(Panel.Cadence - Prev.Cadence) : -1.;
			const double PoseDelta = bHasPrev ? MaxJointDelta(Panel, Prev) : -1.;
			TimedChanges += bChanged && bTimed;
			bWrap |= bTimed && Phase < -0.5;
			bCadence |= Panel.Cadence > 0.;
			bContact |= Panel.Slip[0] >= 0. || Panel.Slip[1] >= 0.;
			bMissingContact |= Panel.Slip[0] < 0. || Panel.Slip[1] < 0.;

			Csv.Appendf(TEXT("%.7f,%.7f,%.7f,%.7f,%.7f,%.7f,%.6f,%.6f,%.6f,%.8f,%.8f,%.5f,%.5f,%.5f,%.5f,")
				TEXT("%s,%s,%s,%d,%d,%d,%d,%.7f,%.7f,%d"),
				Panel.Stride, Panel.RequestedY, Panel.AppliedY, Panel.PlayRate, Panel.WalkWeight, Panel.RunWeight,
				Panel.StepCm, Panel.PelvisDelta, PoseDelta, Panel.Phase, PhaseDelta, Panel.Cadence, CadenceDelta,
				Panel.Slip[0], Panel.Slip[1], *Panel.Player.ToString(), *Panel.Leader.ToString(), *Panel.Predicted.ToString(),
				int32(bChanged), int32(Panel.bMismatch), int32(Panel.bSaturated), int32(Panel.bBackward),
				Panel.PredictedForward, Panel.MeasuredForward, int32(Panel.DirectionMismatch()));
			for (const FVector2D& Joint : Panel.Joints)
				Csv.Appendf(TEXT(",%.6f,%.6f"), Joint.X, Joint.Y);
			Csv += TEXT("\n");
		}
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLiveGaitComparisonTest, "VRShooter.LiveGait.Comparison",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FLiveGaitComparisonTest::RunTest(const FString& Parameters)
{
	using namespace LiveGait;
	using namespace LiveGait::Trial;
	// Repeat the same approved trials regardless of the interactive user's local settings.
	const FSettings Preset{300., 80.};
	const bool bBaseline = FParse::Param(FCommandLine::Get(), TEXT("CPlusBaseline"));
	FString Run;
	const bool bCapture = FParse::Value(FCommandLine::Get(), TEXT("CPlusOut="), Run);
	if (bCapture && !TestTrue(TEXT("Use a fresh C+ stage name"),
		!Run.IsEmpty() && Run == FPaths::GetCleanFilename(Run) && !Run.Contains(TEXT(".."))))
		return false;
	const FString Folder = FPaths::ProjectDir() / TEXT("Out/CPlusGait") / (bCapture ? Run : FString(TEXT("Latest")));
	const FString File = Folder / TEXT("Comparison.csv");
	if (bCapture && !TestFalse(TEXT("Refusing to overwrite gait capture ") + File, FPaths::FileExists(File)))
		return false;
	FString Error;

	FString Csv = TEXT("Hz,HalfLifeMs,FullRun,Segment,Frame,Time,Speed,Travel,Panel,Stride,RequestedY,AppliedY,PlayRate,")
		TEXT("WalkWeight,RunWeight,StepCm,PelvisDelta,MaxJointDelta,Phase,PhaseDelta,Cadence,CadenceDelta,SlipL,SlipR,")
		TEXT("Player,Leader,Predicted,LeaderChanged,Mismatch,Saturated,Backward,PredictedForward,MeasuredForward,DirectionMismatch");
	for (int32 J = 0; J < NumJoints; ++J)
		Csv.Appendf(TEXT(",Joint%dX,Joint%dZ"), J, J);
	Csv += TEXT("\n");
	TGuardValue<uint64> FrameGuard(GFrameCounter, GFrameCounter);
	FSession Session;
	TArray<FPanel> GameplayReference;
	const auto Replay = [&](int32 Hz, double HalfLifeMs)
	{
		const FSettings Settings{ Preset.FullRun, HalfLifeMs };
		const float Delta = 1.f / Hz;
		const FString Label = FString::Printf(TEXT("%d Hz %.2f ms "), Hz, HalfLifeMs);
		if (!Session.Reset(Error, true))
		{
			AddError(Label + Error);
			return false;
		}
		LiveGait::FFrame Prev;
		TestFalse(TEXT("Reject speed outside the stick"), Session.Advance(MaxSpeed + 1., Delta, Settings, Prev, Error));
		FObservations Observed[NumPanels + 1];
		if (HalfLifeMs == Preset.HalfLifeMs)
			GameplayReference.Reset();
		bool bClipped = false;
		const auto Drive = [&](const TCHAR* Segment, double Target, int32 Frames, bool bSweep = false)
		{
			const double From = Prev.Speed;
			double HistoricalPeak = 0., GameplayPeak = 0., GameplayJointPeak = 0.;
			for (int32 I = 1; I <= Frames; ++I)
			{
				const double Speed = bSweep ? FMath::Lerp(From, Target, double(I) / Frames) : Target;
				const FString At = Label + FString::Printf(TEXT("%s frame %lld "), Segment, Prev.Index + 1);
				LiveGait::FFrame Frame;
				const uint64 EngineFrame = ++GFrameCounter;
				if (!Session.Advance(Speed, Delta, Settings, Frame, Error))
				{
					AddError(At + Error);
					return false;
				}
				if (!TestEqual(At + TEXT("single engine frame"), GFrameCounter, EngineFrame)
					|| !TestEqual(At + TEXT("continuous index"), Frame.Index, Prev.Index + 1)
					|| !TestEqual(At + TEXT("elapsed time"), Frame.Time, Prev.Time + Delta, 1.e-7)
					|| !TestEqual(At + TEXT("signed command"), Frame.Speed, Speed, 1.e-7)
					|| !TestEqual(At + TEXT("signed ground travel"), Frame.Travel, Prev.Travel + Speed * Delta, 1.e-6))
					return false;

				for (int32 P = 0; P <= NumPanels; ++P)
				{
					const FPanel& Panel = P == NumPanels ? Frame.Gameplay : Frame.Panels[P];
					const FPanel& Last = P == NumPanels ? Prev.Gameplay : Prev.Panels[P];
					if (!TestTrue(At + Names[P] + TEXT(" finite pose and metrics"), Valid(Panel)))
						return false;
					if (Prev.Index > 0 && !TestEqual(At + Names[P] + TEXT(" vertical change"), Panel.PelvisDelta,
						Panel.Joints[Pelvis].Y - Last.Joints[Pelvis].Y, 1.e-4))
						return false;
					if (Speed * Prev.Speed < 0.)
						TestTrue(At + Names[P] + TEXT(" active across reversal"), Last.Phase >= 0. && Panel.Phase >= 0.);
					if (Panel.Phase < 0.)
						TestTrue(At + Names[P] + TEXT(" no fabricated WalkRun"), Panel.AppliedY < 0.);
					if (Panel.MeasuredForward >= 0.)
					{
						const double Run = Panel.RunWeight / (Panel.RunWeight + Panel.WalkWeight);
						const double UpperStep = Panel.Stride * FMath::Lerp(85., 140., Run);
						TestTrue(At + Names[P] + TEXT(" step within source travel"), Panel.StepCm <= UpperStep + 0.001);
					}
					if (Panel.Predicted.IsNone())
						TestFalse(At + Names[P] + TEXT(" no prediction at rest or on A"), Panel.bMismatch);
					else
						TestEqual(At + Names[P] + TEXT(" leader mismatch"), Panel.bMismatch, Panel.Predicted != Panel.Leader);
					if (I == Frames && Speed == -MaxSpeed)
						TestTrue(At + Names[P] + TEXT(" backward clips"), Panel.bBackward && Panel.RunWeight > 0.);
					if (I == Frames && !bSweep && Speed == 0.)
						TestTrue(At + Names[P] + TEXT(" idle"), Panel.WalkWeight + Panel.RunWeight < 0.001 && Panel.Cadence < 0.);
					Csv.Appendf(TEXT("%d,%.4f,%.4f,%s,%lld,%.8f,%.8f,%.8f,%s,"),
						Hz, HalfLifeMs, Settings.FullRun, Segment, Frame.Index, Frame.Time, Speed, Frame.Travel, Names[P]);
					Observed[P].Record(Csv, Panel, Last, Prev.Index > 0);
				}

				const auto& [A, B, C, Plus] = Frame.Panels;
				const FPanel& Game = Frame.Gameplay;
				if (HalfLifeMs == Preset.HalfLifeMs)
					GameplayReference.Add(Game);
				else
				{
					const FPanel& Reference = GameplayReference[int32(Frame.Index - 1)];
					TestEqual(At + TEXT("gameplay pose independent of bench smoothing"), MaxJointDelta(Game, Reference), 0., 0.001);
					TestEqual(At + TEXT("gameplay phase independent of bench smoothing"), Game.Phase, Reference.Phase, 1.e-5);
				}
				if (bBaseline)
					TestEqual(At + TEXT("historical pose vs original gameplay"), MaxJointDelta(A, Game), 0., 0.001);
				HistoricalPeak = FMath::Max(HistoricalPeak, FMath::Abs(A.PelvisDelta));
				GameplayPeak = FMath::Max(GameplayPeak, FMath::Abs(Game.PelvisDelta));
				if (Prev.Index > 0)
					GameplayJointPeak = FMath::Max(GameplayJointPeak, MaxJointDelta(Game, Prev.Gameplay));
				if (FMath::Abs(Prev.Speed) == 150. && FMath::Abs(Speed) == 151.)
				{
					TestEqual(At + TEXT("A baseline walk"), Prev.Panels[0].Stride, 1., 1.e-4);
					TestEqual(At + TEXT("A baseline run"), A.Stride, 151. / MaxSpeed, 1.e-4);
					TestEqual(At + TEXT("B continuous stride"), B.Stride, Prev.Panels[1].Stride, 0.01);
				}
				const double Blend = FMath::Clamp((FMath::Abs(Speed) - WalkSpeed) / (Settings.FullRun - WalkSpeed), 0., 1.);
				TestEqual(At + TEXT("B speed blend"), B.RequestedY, Blend, 1.e-5);
				TestEqual(At + TEXT("C+ gait"), Plus.RequestedY, C.RequestedY, 1.e-5);
				TestEqual(At + TEXT("C+ stride"), Plus.Stride, C.Stride, 1.e-5);
				TestEqual(At + TEXT("C+ nominal step"), Plus.StepCm, C.StepCm, 0.001);
				TestEqual(At + TEXT("C+ saturation"), Plus.bSaturated, C.bSaturated);
				bClipped |= C.bSaturated;
				if (HalfLifeMs == 0.)
				{
					TestEqual(At + TEXT("C stride"), C.Stride, B.Stride, 1.e-5);
					TestEqual(At + TEXT("C gait input"), C.RequestedY, B.RequestedY, 1.e-5);
					TestEqual(At + TEXT("C evaluated gait"), C.AppliedY, B.AppliedY, 1.e-5);
					TestEqual(At + TEXT("C rate"), C.PlayRate, B.PlayRate, 1.e-5);
					TestEqual(At + TEXT("C walk weight"), C.WalkWeight, B.WalkWeight, 1.e-5);
					TestEqual(At + TEXT("C run weight"), C.RunWeight, B.RunWeight, 1.e-5);
					TestEqual(At + TEXT("C step"), C.StepCm, B.StepCm, 0.001);
					TestEqual(At + TEXT("C phase"), C.Phase, B.Phase, 1.e-5);
					TestEqual(At + TEXT("C cadence"), C.Cadence, B.Cadence, 0.001);
					TestEqual(At + TEXT("C pose"), MaxJointDelta(C, B), 0., 0.001);
				}
				else if (Speed != 0. && Prev.Speed != 0.)
				{
					const double Alpha = 1. - FMath::Exp2(-1000. * Delta / HalfLifeMs);
					TestEqual(At + TEXT("C elapsed time"), C.RequestedY,
						FMath::Lerp(Prev.Panels[2].RequestedY, Blend, Alpha), 1.e-5);
				}
				if (HasAnyErrors())
					return false;
				Prev = Frame;
			}
			const bool bCrossing = !bSweep && FMath::Abs(Target) == 151.;
			const bool bReversalOrStop = !bSweep && From != 0. && From * Target <= 0.;
			if (bCrossing || bReversalOrStop)
				AddInfo(Label + FString::Printf(TEXT("%s |delta| cm/frame: pelvis A %.6f, gameplay %.6f, gameplay joint %.6f"),
					Segment, HistoricalPeak, GameplayPeak, GameplayJointPeak));
			if (bCrossing && !bBaseline)
				return TestTrue(Label + Segment + TEXT(" lower gameplay pelvis peak than A"), GameplayPeak < HistoricalPeak);
			return true;
		};

		if (!Drive(TEXT("idle"), 0., Hz)
			|| !Drive(TEXT("fraction"), 137.25, Hz)
			|| !Drive(TEXT("walk"), 150., Hz)
			|| !Drive(TEXT("cross"), 151., Hz)
			|| !Drive(TEXT("sprint"), MaxSpeed, 2 * Hz)
			|| !Drive(TEXT("reverse"), -MaxSpeed, 2 * Hz))
			return false;
		CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);
		// At 250 cm/s per second both grids land on 0, 150 and 300 cm/s in each direction.
		const int32 SweepFrames = FMath::RoundToInt(2. * MaxSpeed * Hz / 250.);
		if (!Drive(TEXT("reverseBack"), MaxSpeed, 2 * Hz)
			|| !Drive(TEXT("sweepDown"), -MaxSpeed, SweepFrames, true)
			|| !Drive(TEXT("walkBack"), -150., Hz)
			|| !Drive(TEXT("crossBack"), -151., Hz)
			|| !Drive(TEXT("fractionBack"), -137.25, Hz)
			|| !Drive(TEXT("sprintBack"), -MaxSpeed, Hz)
			|| !Drive(TEXT("sweepUp"), MaxSpeed, SweepFrames, true)
			|| !Drive(TEXT("release"), 0., Hz))
			return false;

		TestEqual(Label + TEXT("saturation only with smoothing"), bClipped, HalfLifeMs > 0.);
		for (int32 P = 0; P <= NumPanels; ++P)
		{
			const auto& Stats = Observed[P];
			TestTrue(Label + Names[P] + TEXT(" measured phase on leader change"), Stats.TimedChanges > 0);
			TestTrue(Label + Names[P] + TEXT(" observed phase wrap"), Stats.bWrap);
			TestTrue(Label + Names[P] + TEXT(" measured cadence"), Stats.bCadence);
			TestTrue(Label + Names[P] + TEXT(" estimated and missing contact"), Stats.bContact && Stats.bMissingContact);
		}
		return !HasAnyErrors();
	};
	for (int32 Hz : { 60, 90 })
		if (!Replay(Hz, Preset.HalfLifeMs) || !Replay(Hz, 0.))
			return false;

	IFileManager::Get().MakeDirectory(*Folder, true);
	TestTrue(TEXT("Write comparison frames"), FFileHelper::SaveStringToFile(Csv, *File,
		FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM, &IFileManager::Get(), bCapture ? FILEWRITE_NoReplaceExisting : 0));
	return !HasAnyErrors();
}

#endif
