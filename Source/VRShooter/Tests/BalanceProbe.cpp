#include "Tests/BalanceProbe.h"

#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS

#include "Animation/AnimClassInterface.h"
#include "Animation/AnimData/IAnimationDataModel.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimNode_AssetPlayerBase.h"
#include "Animation/AnimNode_Root.h"
#include "Animation/AnimSequence.h"
#include "Animation/BlendSpace.h"
#include "Animation/UE5Skeleton/Locomotion/FootSupportBalance.h"
#include "Components/SkeletalMeshComponent.h"
#include "Misc/AutomationTest.h"
#include "UObject/UnrealType.h"
#include <cmath>

namespace
{
	double BalanceTime(double Time, double Delta, double Hz, bool bGame, double Frames, double Length, bool bLoop)
	{
		if (Frames == 0. || Delta == 0. || Length == 0.)
			return Time;
		if (!bLoop)
			return FMath::Clamp(Time + (bGame ? Frames * Delta : Frames / Hz * FMath::Sign(Delta)), 0., Length);

		double Seconds;
		if (bGame)
		{
			// Scale by a power of two to avoid overflow. Keep the low product bits across many cycles.
			int Exponent;
			const double Step = std::frexp(Delta, &Exponent);
			const double Period = std::ldexp(Length, -Exponent);
			const double High = Frames * Step;
			const double Low = std::fma(Frames, Step, -High);
			Seconds = std::ldexp(std::fmod(High, Period) + std::fmod(Low, Period), Exponent);
		}
		else
			Seconds = std::fmod(Frames, Length * Hz) / Hz * FMath::Sign(Delta);
		const double Wrapped = std::fmod(Time + Seconds, Length);
		return Wrapped < 0. ? Wrapped + Length : Wrapped;
	}

	struct FBalanceMix
	{
		double Weight = 0.;
		double Sum = 0.;

		void Add(double Contribution, double Value, bool bAuthored)
		{
			if (!bAuthored)
				return;
			Weight += Contribution;
			Sum += Contribution * Value;
		}

		double Value() const { return Weight > 0. ? FMath::Clamp(Sum / Weight, -1., 1.) : 0.; }
	};

	const FAnimTickRecord* BalanceRecord(UAnimInstance& Anim, const FAnimNode_AssetPlayerBase& Player)
	{
		const FDeltaTimeRecord* Clock = Player.GetDeltaTimeRecord();
		const FAnimTickRecord* Match = nullptr;
		const auto Scan = [&](const TArray<FAnimTickRecord>& Records)
		{
			for (const auto& Record : Records)
				if (Record.DeltaTimeRecord == Clock)
				{
					if (Match)
						return false;
					Match = &Record;
				}
			return true;
		};
		for (const auto& Group : Anim.GetSyncGroupMapRead())
			if (!Scan(Group.Value.ActivePlayers))
				return nullptr;
		return Scan(Anim.GetUngroupedActivePlayersRead()) ? Match : nullptr;
	}
}

// A cached pose can be updated at its largest consumer weight and evaluated in several branches.
// Pass a unit channel through the actual blends and remove it at the output of this test instance.
struct FBalanceProbe::FGraph
{
	struct FTap : FAnimNode_Base
	{
		FGraph& Graph;
		FPoseLink& Link;
		FPoseLink Original;
		FAnimNode_AssetPlayerBase* Player;
		FName Channel;
		float Weight = 0.f;

		FTap(FGraph& InGraph, FPoseLink& InLink, FAnimNode_AssetPlayerBase* InPlayer)
			: Graph(InGraph), Link(InLink), Original(InLink), Player(InPlayer),
			Channel(*FString::Printf(TEXT("__BenchBalance_%d"), Link.LinkID))
		{
			Link.SetLinkNode(this);
		}

		virtual ~FTap() override
		{
			if (Link.GetLinkNode() == this)
				Link.SetLinkNode(Original.GetLinkNode());
		}

		virtual void Initialize_AnyThread(const FAnimationInitializeContext& Context) override { Original.Initialize(Context); }
		virtual void CacheBones_AnyThread(const FAnimationCacheBonesContext& Context) override { Original.CacheBones(Context); }
		virtual void Update_AnyThread(const FAnimationUpdateContext& Context) override { Original.Update(Context); }

		virtual void Evaluate_AnyThread(FPoseContext& Output) override
		{
			Original.Evaluate(Output);
			if (Player)
			{
				if (!Output.ExpectsAdditivePose())
					Output.Curve.Set(Channel, 1.f);
				return;
			}

			for (const auto& Tap : Graph.Taps)
				if (Tap->Player)
				{
					Tap->Weight = Output.Curve.Get(Tap->Channel);
					Output.Curve.InvalidateCurveWeight(Tap->Channel);
				}
			Graph.bEvaluated = true;
		}
	};

	UAnimInstance* Anim = nullptr;
	TArray<TUniquePtr<FTap>> Taps;
	bool bEvaluated = false;
};

FBalanceProbe::FBalanceProbe() = default;

FBalanceProbe::~FBalanceProbe()
{
	if (Graph)
		Graph->Anim->GetOwningComponent()->HandleExistingParallelEvaluationTask(true, true);
}

bool FBalanceProbe::Bind(UAnimInstance& Anim)
{
	check(IsInGameThread());
	const auto* Class = IAnimClassInterface::GetFromClass(Anim.GetClass());
	if (Graph || !Class || Anim.IsTemplate() || !Anim.GetOwningComponent())
	{
		Error = TEXT("Expected one initialized animation instance");
		return false;
	}
	Anim.GetOwningComponent()->HandleExistingParallelEvaluationTask(true, true);
	auto Bound = MakeUnique<FGraph>();
	Bound->Anim = &Anim;
	const auto& Nodes = Class->GetAnimNodeProperties();
	FPoseLink* Root = nullptr;
	for (const FStructProperty* Node : Nodes)
	{
		void* Instance = Node->ContainerPtrToValuePtr<void>(&Anim);
		if (Node->Struct == FAnimNode_Root::StaticStruct())
		{
			auto* Output = static_cast<FAnimNode_Root*>(Instance);
			if (Output->GetName() == TEXT("AnimGraph"))
				Root = &Output->Result;
		}

		// Linked inputs hold the live copies of the parent layer's pose links.
		for (TFieldIterator<FStructProperty> Field(Node->Struct); Field; ++Field)
		{
			if (Field->Struct != FPoseLink::StaticStruct())
				continue;
			auto* Link = Field->ContainerPtrToValuePtr<FPoseLink>(Instance);
			if (!Nodes.IsValidIndex(Link->LinkID))
				continue;
			const auto* Source = Nodes[Link->LinkID];
			if (!Source->Struct->IsChildOf(FAnimNode_AssetPlayerBase::StaticStruct()))
				continue;
			auto* Player = Source->ContainerPtrToValuePtr<FAnimNode_AssetPlayerBase>(&Anim);
			if (Link->GetLinkNode() && Link->GetLinkNode() != Player)
				continue;
			Bound->Taps.Add(MakeUnique<FGraph::FTap>(*Bound, *Link, Player));
		}
	}
	if (!Root || Bound->Taps.IsEmpty())
	{
		Error = TEXT("Missing graph output or player links");
		return false;
	}
	Bound->Taps.Add(MakeUnique<FGraph::FTap>(*Bound, *Root, nullptr));
	Graph = MoveTemp(Bound);
	return true;
}

bool FBalanceProbe::Read(double Frames, bool bGameFrames, double Raw)
{
	check(IsInGameThread());
	Error.Reset();
	Sources = TEXT("[]");
	Direct = Shifted = Rebuilt = 0.;
	InputStride = BlendStride = -1.;
	bValidCurve = false;
	const auto Fail = [&](FString Message)
	{
		Error = MoveTemp(Message);
		return false;
	};
	if (!Graph || !Graph->bEvaluated || !FMath::IsFinite(Frames) || !FMath::IsFinite(Raw))
		return Fail(TEXT("Missing current pose or invalid balance input"));
	Graph->bEvaluated = false;

	FString Rows;
	FBalanceMix Current, Advanced, Primary, Legacy;
	double Coverage = 0.;
	for (const auto& Tap : Graph->Taps)
	{
		if (!Tap->Player || Tap->Weight == 0.f)
			continue;

		const auto* Tick = BalanceRecord(*Graph->Anim, *Tap->Player);
		if (!Tick
			|| Tick->SourceAsset != Tap->Player->GetAnimAsset()
			|| !Tick->TimeAccumulator
			|| !FMath::IsFinite(Tap->Weight)
			|| Tap->Weight < 0.f)
			return Fail(FString::Printf(TEXT("Inconsistent tick for player %d"), Tap->Link.LinkID));

		const auto Accumulate = [&](const UAnimSequence* Clip, double SampleWeight, double Time, double Delta)
		{
			if (!Clip || !FMath::IsFinite(Time) || !FMath::IsFinite(Delta))
				return Fail(TEXT("Invalid sequence or sample time"));
			const double Length = Clip->GetPlayLength();
			const double Hz = Clip->GetSamplingFrameRate().AsDecimal();
			if (Length < 0. || !FMath::IsFinite(Length) || Hz <= 0. || !FMath::IsFinite(Hz))
				return Fail(TEXT("Invalid clip duration or sampling rate"));
			Time = FMath::Clamp(Time, 0., Length);
			const double At = BalanceTime(Time, Delta, Hz, bGameFrames, Frames, Length, Tick->bLooping);
			const double W = SampleWeight * Tap->Weight;
			Coverage += W;
			const bool bPrimary = Clip->HasCurveData(FootSupport::BalanceName, false);
			const bool bLegacy = Clip->HasCurveData(FootSupport::LegacyName, false);
			const FName Name = bPrimary ? FootSupport::BalanceName : bLegacy ? FootSupport::LegacyName : NAME_None;
			double Value = 0., Ahead = 0., Ref = 0., RefAhead = 0.;
			if (!Name.IsNone())
			{
				Value = Clip->EvaluateCurveData(Name, FAnimExtractContext(Time), false);
				Ahead = At == Time ? Value : Clip->EvaluateCurveData(Name, FAnimExtractContext(At), false);
				const auto* Model = Clip->GetDataModel();
				const auto* Authored = Model ? Model->GetFloatCurves().FindByPredicate(
					[Name](const FFloatCurve& Curve) { return Curve.GetName() == Name; }) : nullptr;
				if (!Authored)
					return Fail(TEXT("No matching authoring data"));
				Ref = Authored->Evaluate(float(Time));
				RefAhead = Authored->Evaluate(float(At));
				if (!FMath::IsNearlyEqual(Value, Ref, 0.001) || !FMath::IsNearlyEqual(Ahead, RefAhead, 0.001))
					return Fail(FString::Printf(TEXT("Source mismatch %s at %.8g/%.8g (%.8g/%.8g vs %.8g/%.8g)"),
						*Clip->GetName(), Time, At, Value, Ahead, Ref, RefAhead));
				Current.Add(W, Value, true);
				Advanced.Add(W, Ahead, true);
				Primary.Add(W, Value, bPrimary);
				Legacy.Add(W, Value, !bPrimary && bLegacy);
			}
			if (!Rows.IsEmpty())
				Rows += TEXT(",");
			Rows.Appendf(TEXT("{\"player\":%d,\"clip\":\"%s\",\"pw\":%.17g,\"sw\":%.17g,\"w\":%.17g,"
				"\"time\":%.17g,\"shiftedTime\":%.17g,\"delta\":%.17g,\"length\":%.17g,\"hz\":%.17g,"
				"\"loop\":%d,\"curve\":\"%s\",\"value\":%.17g,\"shifted\":%.17g,\"ref\":%.17g,\"refShifted\":%.17g}"),
				Tap->Link.LinkID, *Clip->GetPathName().ReplaceCharWithEscapedChar(), double(Tap->Weight), SampleWeight, W,
				Time, At, Delta, Length, Hz, int32(Tick->bLooping), Name.IsNone() ? TEXT("") : *Name.ToString(),
				Value, Ahead, Ref, RefAhead);
			return true;
		};
		if (const auto* Space = Cast<UBlendSpace>(Tick->SourceAsset))
		{
			if (Space == StrideSpace)
			{
				if (!Tick->BlendSpace.BlendFilter)
					return Fail(TEXT("No Stride filter state"));
				InputStride = Tick->BlendSpace.BlendSpacePositionX;
				BlendStride = Tick->BlendSpace.BlendFilter->GetFilterLastOutput().X;
			}
			const auto* Samples = Tick->BlendSpace.BlendSampleDataCache;
			if (!Samples)
				return Fail(TEXT("No Blend Space samples"));
			for (const auto& Sample : *Samples)
			{
				if (Sample.GetClampedWeight() <= 0.f)
					continue;
				if (!Space->GetBlendSamples().IsValidIndex(Sample.SampleDataIndex) || !Sample.PerBoneBlendData.IsEmpty())
					return Fail(TEXT("Invalid index or unsupported per-bone blend"));
				const auto& Binding = Space->GetBlendSample(Sample.SampleDataIndex);
				if (!Accumulate(Binding.Animation.Get(), Sample.GetClampedWeight(), Sample.Time, Sample.DeltaTimeRecord.Delta))
					return false;
			}
		}
		else if (!Accumulate(Cast<UAnimSequence>(Tick->SourceAsset), 1., *Tick->TimeAccumulator, Tick->DeltaTimeRecord->Delta))
			return false;
	}

	Sources = TEXT("[") + Rows + TEXT("]");
	Rebuilt = Primary.Weight > 0. ? Primary.Sum : Legacy.Sum;
	if (!FMath::IsNearlyEqual(Coverage, 1., 0.001) || !FMath::IsNearlyEqual(Rebuilt, Raw, 0.001))
		return Fail(FString::Printf(TEXT("Unsupported blend coverage %.9g, rebuilt %.9g vs %.9g: %s"),
			Coverage, Rebuilt, Raw, *Sources));
	bValidCurve = Current.Weight > 0.;
	Direct = Current.Value();
	Shifted = Advanced.Value();
	return true;
}

bool FBalanceProbe::Check(FAutomationTestBase& Test)
{
	FBalanceProbe Empty;
	Test.TestFalse(TEXT("No current graph is unsupported"), Empty.Read(0., false, 0.));
	FBalanceMix Mix;
	Mix.Add(0.6, 0., false);
	Test.TestEqual(TEXT("Missing curves give neutral shares"), Mix.Value(), 0.);
	Mix.Add(0.2, 0.6, true);
	Test.TestEqual(TEXT("Preserve partial amplitude"), Mix.Value(), 0.6, 1.e-9);
	Mix.Add(0.1, -0.6, true);
	Test.TestEqual(TEXT("Opposing sources"), Mix.Value(), 0.2, 1.e-9);
	Mix.Add(0.1, 0., true);
	Test.TestEqual(TEXT("Include authored zero"), Mix.Value(), 0.15, 1.e-9);
	Mix.Add(0.1, -1.6, true);
	Test.TestEqual(TEXT("Clamp only after mixing"), Mix.Value(), -0.2, 1.e-9);
	Mix.Add(1., 2., true);
	Test.TestEqual(TEXT("Clamp combined value"), Mix.Value(), 1.);

	const FName A(TEXT("__BenchBalance_A")), B(TEXT("__BenchBalance_B"));
	FBlendedHeapCurve First, Second, Combined, Reused;
	First.Set(A, 1.f);
	Second.Set(B, 1.f);
	Combined.Lerp(First, Second, 0.25f);
	Reused.Lerp(First, Combined, 0.5f);
	Test.TestEqual(TEXT("Both cached branches contribute"), Reused.Get(A), 0.875f);
	Test.TestEqual(TEXT("Distinct players retain separate weights"), Reused.Get(B), 0.125f);

	const auto CheckTime = [&](double At, double Delta, double Hz, bool bGame, double Frames, bool bLoop, double Expected)
	{
		Test.TestEqual(TEXT("Balance sample time"), BalanceTime(At, Delta, Hz, bGame, Frames, 1., bLoop), Expected, 1.e-9);
	};
	CheckTime(0.25, 0.5 / 60., 24., false, 1.5, true, 0.3125);
	CheckTime(0.25, 0.5 / 60., 24., true, 1.5, true, 0.2625);
	CheckTime(0.25, 1.5 / 90., 48., true, -1.5, true, 0.225);
	CheckTime(0.25, -1. / 90., 48., false, 18., true, 0.875);
	CheckTime(0.75, -0.25, 30., true, -41.5, true, 0.125);
	CheckTime(0.75, -0.25, 30., true, 41.5, true, 0.375);
	CheckTime(0.75, -0.25, 30., true, 41.5, false, 0.);
	CheckTime(0.75, -0.25, 30., true, -41.5, false, 1.);
	CheckTime(1., 0.25, 30., false, 0., true, 1.);
	CheckTime(0.25, 0., 30., false, 5., true, 0.25);
	CheckTime(0.5, 0.25, 30., true, 1.e100, true, 0.5);
	CheckTime(0.25, 0.25, 30., false, 9007199254740990., true, 0.25);
	CheckTime(0.25, 0.25, 30., false, 9007199254740991., true, 0.25 + 1. / 30.);
	CheckTime(0.25, 0.375, 30., true, 9007199254740991., true, 0.875);
	return !Test.HasAnyErrors();
}

#endif
