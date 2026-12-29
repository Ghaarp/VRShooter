#include "Tests/LiveGaitModel.h"

#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS

#include "Animation/AnimSequence.h"
#include "Animation/BlendSpace.h"
#include "Animation/UE5Skeleton/Locomotion/LocomotionAnimation.h"
#include "Curves/CurveFloat.h"
#include "Misc/AutomationTest.h"
#include "UObject/UnrealType.h"

namespace LiveGait
{
namespace
{
enum ECorner { WalkPose, Walk, RunPose, Run };

// The diagonal joins full walk to the zero-stride run pose.
struct FWeights
{
	double Values[4];

	FWeights(double X, double Y)
	{
		Values[Walk] = FMath::Min(X, 1. - Y);
		Values[Run] = X - Values[Walk];
		Values[WalkPose] = 1. - Y - Values[Walk];
		Values[RunPose] = Y - Values[Run];
	}
};

double CurveStride(const FRichCurve& Curve, double Ratio)
{
	const float Input = float(FMath::Min(Ratio, 1.));
	const float Value = Curve.Eval(Input);
	return FMath::IsFinite(Value) ? FMath::Clamp(Value, Input, 1.f) : Input;
}
}

bool FModel::FDirection::Init(UBlendSpace& Space)
{
	if (Space.GetBlendSamples().Num() != 4
		|| Space.GetBlendParameter(0).DisplayName != TEXT("Stride")
		|| Space.GetBlendParameter(1).DisplayName != TEXT("WalkRun")
		|| Space.TargetWeightInterpolationSpeedPerSec != 0.f
		|| !Space.GetUniqueMarkerNames())
		return false;

	int32 Corner[4];
	for (int32 I = 0; I < 4; ++I)
	{
		const FBlendSample& Sample = Space.GetBlendSample(I);
		const FVector& P = Sample.SampleValue;
		if (!Sample.Animation
			|| Sample.bUseSingleFrameForBlending
			|| (P.X != 0. && P.X != 1.)
			|| (P.Y != 0. && P.Y != 1.))
			return false;
		Corner[I] = int32(P.X) + 2 * int32(P.Y);
		FClip& Clip = Clips[Corner[I]];
		// All historical sample rates were one. Playback normalization must not change travel.
		const double Rate = FMath::Abs(double(Sample.Animation->RateScale));
		if (!Clip.Name.IsNone() || !FMath::IsFinite(Rate) || Rate == 0.)
			return false;
		Clip.Name = Sample.Animation->GetFName();
		Clip.Period = Sample.Animation->GetPlayLength() / Rate;
		Clip.bMarkers = !Sample.Animation->AuthoredSyncMarkers.IsEmpty();
		if (!FMath::IsFinite(Clip.Period)
			|| Clip.Period <= 0.
			|| (P.X == 1. && !Clip.bMarkers))
			return false;
	}

	// Check corners, edges, both interiors and their shared boundary against UE. The
	// first sample in an equal-weight pair sets the marker leader at that edge.
	TArray<FBlendSampleData> Samples;
	for (double X : { 0., 0.25, 0.5, 0.75, 1. })
		for (double Y : { 0., 0.25, 0.5, 0.75, 1. })
		{
			int32 Triangle = INDEX_NONE;
			if (!Space.GetSamplesFromBlendInput(FVector(X, Y, 0.), Samples, Triangle, true))
				return false;
			double Actual[4] = {};
			for (const auto& Sample : Samples)
				Actual[Corner[Sample.SampleDataIndex]] = Sample.GetClampedWeight();
			const FWeights Expected(X, Y);
			for (int32 I = 0; I < 4; ++I)
				if (!FMath::IsNearlyEqual(Actual[I], Expected.Values[I], 1.e-5))
					return false;
			if (Samples.Num() == 2 && Samples[0].GetClampedWeight() == Samples[1].GetClampedWeight())
				WinsTie[Corner[Samples[0].SampleDataIndex]][Corner[Samples[1].SampleDataIndex]] = true;
		}
	return true;
}

const FModel::FClip* FModel::FDirection::Leader(double X, double Y) const
{
	const FWeights Weights{float(X), float(Y)};
	int32 Best = INDEX_NONE;
	for (int32 I = 0; I < 4; ++I)
	{
		const float Weight = float(Weights.Values[I]);
		if (!Clips[I].bMarkers || Weight <= ZERO_ANIMWEIGHT_THRESH)
			continue;
		if (Best == INDEX_NONE
			|| Weight > float(Weights.Values[Best])
			|| (Weight == float(Weights.Values[Best]) && WinsTie[I][Best]))
			Best = I;
	}
	return Best == INDEX_NONE ? nullptr : &Clips[Best];
}

bool FModel::Init(ULocomotionAnimation& Anim, FString& Error)
{
	check(IsInGameThread());
	const auto Reference = [&Anim](const TCHAR* Name)
	{
		const auto* Field = FindFProperty<FFloatProperty>(Anim.GetClass(), Name);
		return Field ? Field->GetPropertyValue_InContainer(&Anim) : 0.f;
	};
	const auto Curve = [&Anim](const TCHAR* Name)
	{
		const auto* Field = FindFProperty<FObjectProperty>(Anim.GetClass(), Name);
		return Field ? Cast<UCurveFloat>(Field->GetObjectPropertyValue_InContainer(&Anim)) : nullptr;
	};
	WalkReference = Reference(TEXT("AnimWalkingSpeed"));
	RunReference = Reference(TEXT("AnimRunningSpeed"));
	const auto* Walking = Curve(TEXT("WalkingStrideCurve"));
	const auto* Running = Curve(TEXT("RunningStrideCurve"));
	if (WalkReference != WalkSpeed
		|| RunReference != MaxSpeed
		|| !Walking
		|| !Running
		|| !Walking->FloatCurve.GetNumKeys()
		|| !Running->FloatCurve.GetNumKeys())
	{
		Error = TEXT("Проверьте скорости ходьбы и бега и кривые Stride в AnimBP");
		return false;
	}
	WalkCurve = Walking->FloatCurve;
	RunCurve = Running->FloatCurve;
	FilteredY = 0.;
	for (TFieldIterator<FObjectProperty> Field(ULocomotionAnimation::StaticClass()); Field; ++Field)
	{
		if (!Field->PropertyClass->IsChildOf(UBlendSpace::StaticClass()) || !Field->GetName().EndsWith(TEXT("Standing")))
			continue;
		auto* Space = Cast<UBlendSpace>(Field->GetObjectPropertyValue_InContainer(&Anim));
		FDirection Direction;
		if (!Space || !Direction.Init(*Space))
		{
			Error = FString::Printf(TEXT("Проверьте треугольники, клипы и маркеры %s"), *Field->GetName());
			return false;
		}
		if (Field->GetFName() == TEXT("BSForwardStanding"))
			Forward = Direction;
		if (Field->GetFName() == TEXT("BSBackwardStanding"))
			Backward = Direction;
	}
	return Forward.Clips[Walk].Period > 0. && Backward.Clips[Walk].Period > 0.;
}

double FModel::WalkPeriod() const
{
	return Forward.Clips[Walk].Period;
}

double FModel::StepLength(double X, double Y, double ForwardShare) const
{
	const double WalkTime = FMath::Lerp(Backward.Clips[Walk].Period, Forward.Clips[Walk].Period, ForwardShare);
	const double RunTime = FMath::Lerp(Backward.Clips[Run].Period, Forward.Clips[Run].Period, ForwardShare);
	const FWeights Weights(X, Y);
	return 0.5 * (Weights.Values[Walk] * WalkReference * WalkTime + Weights.Values[Run] * RunReference * RunTime);
}

void FModel::Update(int32 Variant, double SignedSpeed, double ForwardShare, double Delta, const FSettings& Settings, FPanel& Panel)
{
	const double Speed = FMath::Abs(SignedSpeed);
	if (Variant == 0)
	{
		// Reproduce the original flat, unit-scale graph's binary gait with float inputs.
		const bool bRunning = float(Speed) > WalkReference;
		const float Ratio = float(Speed) / float(bRunning ? RunReference : WalkReference);
		Panel.RequestedY = bRunning ? 1. : 0.;
		Panel.Stride = Ratio > 0.f ? CurveStride(bRunning ? RunCurve : WalkCurve, Ratio) : 0.;
		Panel.PlayRate = Panel.Stride > 0. ? Ratio / float(Panel.Stride) : 0.f;
		return;
	}

	const double Y = FMath::Clamp((Speed - WalkReference) / (Settings.FullRun - WalkReference), 0., 1.);
	const double Alpha = Variant == 1 || Settings.HalfLifeMs == 0. ? 1. : 1. - FMath::Exp2(-1000. * Delta / Settings.HalfLifeMs);
	FilteredY = Alpha == 1. ? Y : FMath::Lerp(FilteredY, Y, Alpha);
	Panel.RequestedY = FilteredY;
	Panel.bSaturated = false;
	Panel.Predicted = NAME_None;
	if (Speed == 0.)
	{
		Panel.Stride = Panel.StepCm = Panel.PlayRate = 0.;
		return;
	}

	const double WalkX = CurveStride(WalkCurve, Speed / WalkReference);
	const double RunX = CurveStride(RunCurve, FMath::Max(Speed, Settings.FullRun) / RunReference);
	Panel.Stride = FMath::Lerp(WalkX, RunX, Y);
	if (FilteredY != Y)
	{
		// Invert distance on either side of X = 1 - Y, keeping the original clip travel for C+.
		const double Target = StepLength(Panel.Stride, Y, ForwardShare);
		const double WalkStep = StepLength(1., 0., ForwardShare);
		const double RunStep = StepLength(1., 1., ForwardShare);
		const double Split = 1. - FilteredY;
		const double AtSplit = Split * WalkStep;
		const double X = Target <= AtSplit ? Target / WalkStep : Split + (Target - AtSplit) / RunStep;
		Panel.bSaturated = X > 1. + UE_DOUBLE_SMALL_NUMBER;
		Panel.Stride = FMath::Min(1., X);
	}

	Panel.StepCm = StepLength(Panel.Stride, FilteredY, ForwardShare);
	const FDirection& Direction = ForwardShare >= 0.5 ? Forward : Backward;
	const FClip* Leader = Direction.Leader(Panel.Stride, FilteredY);
	Panel.Predicted = Leader ? Leader->Name : NAME_None;
	const double Period = Variant == 3 ? WalkPeriod() : Leader ? Leader->Period : 0.;
	Panel.PlayRate = Panel.StepCm > 0. ? Speed * Period / (2. * Panel.StepCm) : 0.;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLiveGaitModelTest, "VRShooter.LiveGait.Model",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FLiveGaitModelTest::RunTest(const FString& Parameters)
{
	auto* Class = LoadClass<ULocomotionAnimation>(nullptr,
		TEXT("/Game/PlayerAnimation/ABP_LocomotionReworked.ABP_LocomotionReworked_C"));
	if (!TestNotNull(TEXT("Shared locomotion class"), Class))
		return false;
	FModel Model;
	FString Error;
	if (!Model.Init(*Class->GetDefaultObject<ULocomotionAnimation>(), Error))
	{
		AddError(Error);
		return false;
	}

	const FSettings Settings{300., 80.};
	FPanel P;
	Model.Update(1, 225., 1., 0.08, Settings, P);
	TestEqual(TEXT("Mid-band Y"), P.RequestedY, 0.5);
	TestEqual(TEXT("Mid-band stride"), P.Stride, 13. / 14., 1.e-6);
	TestEqual(TEXT("Forward cycle"), P.StepCm * 2., 205., 0.001);
	TestEqual(TEXT("Walk leads at mid-band"), P.PlayRate, 225. * Model.WalkPeriod() / 205., 1.e-5);
	Model.Update(1, -225., 0., 0.08, Settings, P);
	TestEqual(TEXT("Backward cycle"), P.StepCm * 2., 185., 0.001);
	TestEqual(TEXT("Mixed direction cycle"), Model.StepLength(P.Stride, P.RequestedY, 0.25) * 2., 190., 0.001);
	TestEqual(TEXT("Triangle boundary"), Model.StepLength(0.75, 0.25, 1.), 63.75, 0.001);

	Model.Update(1, 0., 1., 0.08, Settings, P);
	Model.Update(2, 350., 1., 0.08, Settings, P);
	TestEqual(TEXT("One half-life"), P.RequestedY, 0.5);
	TestTrue(TEXT("Limited by full stride"), P.bSaturated && P.Stride == 1.);
	TestEqual(TEXT("Clipped forward cycle"), P.StepCm * 2., 225., 0.001);
	Model.Update(2, 150., 1., 0.08, Settings, P);
	TestEqual(TEXT("Distance above the diagonal"), P.StepCm, 85., 0.001);
	TestEqual(TEXT("Run segment inversion"), P.Stride, 0.75 + 42.5 / 280., 1.e-6);
	Model.Update(2, 37.5, 1., 0.08, Settings, P);
	TestEqual(TEXT("Walk segment inversion"), P.Stride, 0.5, 1.e-6);
	Model.Update(2, -350., 0., 0.08, {300., 0.}, P);
	TestEqual(TEXT("Backward run at zero half-life"), P.PlayRate, 1., 1.e-6);
	Model.Update(3, -350., 0., 0.08, {300., 0.}, P);
	TestEqual(TEXT("Normalized period preserves backward travel"), P.StepCm * 2., 350. * 2. / 3., 0.001);
	TestEqual(TEXT("Normalized backward run rate"), P.PlayRate, 1.7, 1.e-5);
	Model.Update(3, 0., 0., 0.08, Settings, P);
	TestTrue(TEXT("Release stops travel"), P.Stride == 0. && P.StepCm == 0. && P.PlayRate == 0.);
	return true;
}
}

#endif
