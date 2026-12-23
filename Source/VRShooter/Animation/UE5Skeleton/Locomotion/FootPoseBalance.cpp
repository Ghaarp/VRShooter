#include "Animation/UE5Skeleton/Locomotion/FootPoseBalance.h"

#include "Animation/AnimClassInterface.h"
#include "Animation/AnimInstanceProxy.h"
#include "Animation/AnimNode_AssetPlayerBase.h"
#include "Animation/AnimNode_LinkedInputPose.h"
#include "Animation/AnimSequence.h"
#include "Animation/BlendSpace.h"
#include "Animation/UE5Skeleton/Locomotion/FootSupportBalance.h"
#include "Animation/UE5Skeleton/Locomotion/LocomotionAnimation.h"
#include "Misc/ScopeExit.h"
#include "UObject/UnrealType.h"
#include <cmath>

namespace FootSupport
{
	bool FPoseBalance::Add(UAnimSequence* Clip, double Weight, double Time, double Delta, bool bLoop)
	{
		if (!Clip
			|| !Clip->GetSkeleton()
			|| !FMath::IsFinite(Weight)
			|| Weight <= 0.
			|| !FMath::IsFinite(Time)
			|| !FMath::IsFinite(Delta)
			|| !FMath::IsFinite(Clip->GetPlayLength())
			|| Clip->GetPlayLength() < 0.f)
			return false;

		Coverage += Weight;
		Time = FMath::Clamp(Time, 0., double(Clip->GetPlayLength()));
		const bool bPrimary = Clip->HasCurveData(BalanceName, false);
		const FName Curve = bPrimary ? BalanceName : Clip->HasCurveData(LegacyName, false) ? LegacyName : NAME_None;
		Samples.Add(FPoseSample{Clip, Curve, Time, Weight, Delta, bLoop});
		if (Curve.IsNone())
			return true;

		const FFrameRate Rate = Clip->GetSamplingFrameRate();
		if (Rate.Numerator <= 0 || Rate.Denominator <= 0)
			return false;
		const double Value = Clip->EvaluateCurveData(Curve, FAnimExtractContext(Time), false);
		if (!FMath::IsFinite(Value))
			return false;

		// The ABP selects one channel for the entire pose. Legs select a track per clip.
		if (bPrimary && !bHasPrimary)
		{
			bHasPrimary = true;
			Rebuilt = 0.;
		}
		if (bPrimary == bHasPrimary)
			Rebuilt += Weight * Value;
		Direct += Weight * Value;
		TrackWeight += Weight;
		return true;
	}

	void FPoseBalance::Finish(float Evaluated)
	{
		bComplete = FMath::IsNearlyEqual(Coverage, 1., 0.001) && FMath::IsNearlyEqual(Rebuilt, double(Evaluated), 0.001);
		Direct = TrackWeight > 0. ? FMath::Clamp(Direct / TrackWeight, -1., 1.) : 0.;
	}

	static double OffsetTime(const FPoseSample& Sample, const UAnimSequence& Clip, double Frames)
	{
		const double Length = Clip.GetPlayLength();
		if (Sample.Delta == 0. || Length == 0.)
			return Sample.Time;
		const double Hz = Clip.GetSamplingFrameRate().AsDecimal();
		if (!Sample.bLoop)
			return FMath::Clamp(Sample.Time + Frames / Hz * FMath::Sign(Sample.Delta), 0., Length);

		// Reduce in frame units first to retain the current time even for very large offsets.
		const double Offset = std::fmod(Frames, Length * Hz) / Hz * FMath::Sign(Sample.Delta);
		const double Wrapped = std::fmod(Sample.Time + Offset, Length);
		return Wrapped < 0. ? Wrapped + Length : Wrapped;
	}

	float FPoseBalance::Read(float SignedFrames, float Evaluated) const
	{
		if (!FMath::IsFinite(Evaluated))
			return 0.f;
		if (!bComplete || !FMath::IsFinite(SignedFrames) || !FMath::IsNearlyEqual(Rebuilt, double(Evaluated), 0.001))
			return Evaluated;
		if (SignedFrames == 0.f || TrackWeight == 0.)
			return float(Direct);

		double Sum = 0.;
		for (const FPoseSample& Sample : Samples)
		{
			if (Sample.Curve.IsNone())
				continue;
			const UAnimSequence* Clip = Sample.Clip.Get();
			if (!Clip)
				return Evaluated;
			const double Time = OffsetTime(Sample, *Clip, SignedFrames);
			const double Value = Clip->EvaluateCurveData(Sample.Curve, FAnimExtractContext(Time), false);
			if (!FMath::IsFinite(Value))
				return Evaluated;
			Sum += Sample.Weight * Value;
		}
		return float(FMath::Clamp(Sum / TrackWeight, -1., 1.));
	}

	// Update weights lose secondary users of cached poses. Send unit curves through the same
	// blends as the pose and remove them at the root before it leaves this instance.
	struct FPlayerChannel final : FAnimNode_Base
	{
		FAnimNode_AssetPlayerBase* Player = nullptr;
		FName Name;
		float Weight = 0.f;
		bool bWritten = false;

		virtual void Evaluate_AnyThread(FPoseContext& Output) override
		{
			Player->Evaluate_AnyThread(Output);
			if (!Output.ExpectsAdditivePose())
			{
				Output.Curve.Set(Name, 1.f);
				bWritten = true;
			}
		}
	};

	struct FLocomotionProxy final : FAnimInstanceProxy
	{
		using FAnimInstanceProxy::FAnimInstanceProxy;

		TMap<int32, FPlayerChannel> Players;
		TArray<FPoseLink*> Links;
		TArray<TArray<FPoseLink>*> LinkArrays;
		FPoseBalance Pose;
		uint64 Frame = MAX_uint64;
		bool bPending = false;

		void Bind(UAnimInstance& Anim)
		{
			Players.Reset();
			Links.Reset();
			LinkArrays.Reset();
			const auto* Class = IAnimClassInterface::GetFromClass(Anim.GetClass());
			if (!Class)
				return;
			const auto& Nodes = Class->GetAnimNodeProperties();
			for (int32 Id = 0; Id < Nodes.Num(); ++Id)
			{
				const FStructProperty* Node = Nodes[Id];
				if (!Node->Struct->IsChildOf(FAnimNode_AssetPlayerBase::StaticStruct()))
					continue;
				auto& Channel = Players.Add(Id);
				Channel.Player = Node->ContainerPtrToValuePtr<FAnimNode_AssetPlayerBase>(&Anim);
				Channel.Name = FName(*FString::Printf(TEXT("__VRLocomotionWeight_%d"), Id));
			}
			for (const FStructProperty* Node : Nodes)
			{
				void* Instance = Node->ContainerPtrToValuePtr<void>(&Anim);
				for (TFieldIterator<FStructProperty> Field(Node->Struct); Field; ++Field)
				{
					if (Field->Struct != FPoseLink::StaticStruct())
						continue;
					auto* Link = Field->ContainerPtrToValuePtr<FPoseLink>(Instance);
					// Keep live input copies through relinks and unresolved IDs through deferred init.
					if (Players.Contains(Link->LinkID) || Node->Struct == FAnimNode_LinkedInputPose::StaticStruct())
						Links.Add(Link);
				}
				// Blend lists and embedded Blend Space graphs own arrays of sample links.
				// Keep the array field itself so a resize cannot invalidate a cached element.
				for (TFieldIterator<FArrayProperty> Field(Node->Struct); Field; ++Field)
				{
					const auto* Inner = CastField<FStructProperty>(Field->Inner);
					if (Inner && Inner->Struct == FPoseLink::StaticStruct())
						LinkArrays.Add(Field->ContainerPtrToValuePtr<TArray<FPoseLink>>(Instance));
				}
			}
		}

		virtual void Uninitialize(UAnimInstance* Anim) override
		{
			Links.Reset();
			LinkArrays.Reset();
			Players.Reset();
			Pose = FPoseBalance();
			bPending = false;
			FAnimInstanceProxy::Uninitialize(Anim);
		}

		virtual void PreUpdate(UAnimInstance* Anim, float Delta) override
		{
			Frame = MAX_uint64;
			FAnimInstanceProxy::PreUpdate(Anim, Delta);
		}

		virtual void PreEvaluateAnimation(UAnimInstance* Anim) override
		{
			FAnimInstanceProxy::PreEvaluateAnimation(Anim);
			// A forced reference pose skips Evaluate_WithRoot but still reaches PostEvaluate.
			bPending = false;
			Pose = FPoseBalance();
		}

		void SetChannels(bool bEnable)
		{
			const auto Assign = [this, bEnable](FPoseLink& Link)
			{
				auto* Channel = Players.Find(Link.LinkID);
				if (!Channel)
					return;
				if (bEnable && Link.GetLinkNode() == Channel->Player)
					Link.SetLinkNode(Channel);
				else if (!bEnable && Link.GetLinkNode() == Channel)
					Link.SetLinkNode(Channel->Player);
			};
			for (FPoseLink* Link : Links)
				Assign(*Link);
			for (auto* Array : LinkArrays)
				for (FPoseLink& Link : *Array)
					Assign(Link);
		}

		virtual bool Evaluate_WithRoot(FPoseContext& Output, FAnimNode_Base* Root) override
		{
			if (Root != GetRootNode() || !Root)
				return false;

			for (auto& Pair : Players)
				Pair.Value.bWritten = false;
			SetChannels(true);
			ON_SCOPE_EXIT { SetChannels(false); };

			EvaluateAnimationNode_WithRoot(Output, Root);
			for (auto& Pair : Players)
			{
				auto& Channel = Pair.Value;
				if (!Channel.bWritten)
					continue;
				Channel.Weight = Output.Curve.Get(Channel.Name);
				Output.Curve.InvalidateCurveWeight(Channel.Name);
			}
			bPending = true;
			return true;
		}

		bool IsCurrent() const
		{
			return Frame == GFrameCounter && Pose.Generation == uint32(GetEvaluationCounter().Get());
		}

		void Collect(float Evaluated);
	};

	static bool AddPlayer(FPoseBalance& Pose, const FAnimTickRecord& Tick, double Weight)
	{
		if (const auto* Space = Cast<UBlendSpace>(Tick.SourceAsset))
		{
			const auto* Samples = Tick.BlendSpace.BlendSampleDataCache;
			if (!Samples)
				return false;
			for (const auto& Sample : *Samples)
			{
				if (Sample.GetClampedWeight() <= 0.f)
					continue;
				if (!Space->GetBlendSamples().IsValidIndex(Sample.SampleDataIndex) || !Sample.PerBoneBlendData.IsEmpty())
					return false;
				auto* Clip = Space->GetBlendSample(Sample.SampleDataIndex).Animation.Get();
				if (!Pose.Add(Clip, Sample.GetClampedWeight() * Weight, Sample.Time, Sample.DeltaTimeRecord.Delta, Tick.bLooping))
					return false;
			}
			return true;
		}
		return Pose.Add(Cast<UAnimSequence>(Tick.SourceAsset), Weight, *Tick.TimeAccumulator, Tick.DeltaTimeRecord->Delta, Tick.bLooping);
	}

	void FLocomotionProxy::Collect(float Evaluated)
	{
		if (!bPending)
			return;
		bPending = false;
		if (!GetUpdateCounter().IsSynchronized_Frame(GetEvaluationCounter()))
			return;

		Frame = GFrameCounter;
		Pose.Generation = uint32(GetEvaluationCounter().Get());
		static const FName MovementGroup(TEXT("MovementSyncGroup"));
		const auto& Groups = GetSyncGroupMapRead();
		if (const auto* Group = Groups.Find(MovementGroup))
			Pose.bHasMovementPhase = Group->ActivePlayers.IsValidIndex(Group->GroupLeaderIndex)
				&& FMath::IsFinite(Group->AnimLengthRatio) && Group->AnimLengthRatio >= 0.f;

		// Delta records identify node clocks, including multiple players using the same asset.
		TMap<const FDeltaTimeRecord*, const FAnimTickRecord*, TInlineSetAllocator<16>> Ticks;
		const auto Index = [&Ticks](const TArray<FAnimTickRecord>& Records)
		{
			for (const auto& Record : Records)
				if (Record.DeltaTimeRecord)
					Ticks.Add(Record.DeltaTimeRecord, Ticks.Contains(Record.DeltaTimeRecord) ? nullptr : &Record);
		};
		for (const auto& Group : Groups)
			Index(Group.Value.ActivePlayers);
		Index(GetUngroupedActivePlayersRead());

		for (const auto& Pair : Players)
		{
			const auto& Channel = Pair.Value;
			if (!Channel.bWritten || Channel.Weight == 0.f)
				continue;
			const auto* Tick = Ticks.FindRef(Channel.Player->GetDeltaTimeRecord());
			if (!Tick
				|| Tick->SourceAsset != Channel.Player->GetAnimAsset()
				|| !Tick->TimeAccumulator
				|| !AddPlayer(Pose, *Tick, Channel.Weight))
				return;
		}
		Pose.Finish(Evaluated);
	}
}

FAnimInstanceProxy* ULocomotionAnimation::CreateAnimInstanceProxy()
{
	return new FootSupport::FLocomotionProxy(this);
}

void ULocomotionAnimation::NativeLinkedAnimationLayersInitialized()
{
	Super::NativeLinkedAnimationLayersInitialized();
	GetProxyOnGameThread<FootSupport::FLocomotionProxy>().Bind(*this);
}

void ULocomotionAnimation::NativePostEvaluateAnimation()
{
	Super::NativePostEvaluateAnimation();
	const float Evaluated = FootSupport::ReadBalance([this](FName Name, float& Value) { return GetCurveValue(Name, Value); });
	GetProxyOnGameThread<FootSupport::FLocomotionProxy>().Collect(Evaluated);
}

bool ULocomotionAnimation::HasMovementPhase() const
{
	const auto& Proxy = GetProxyOnGameThread<FootSupport::FLocomotionProxy>();
	return Proxy.IsCurrent() && Proxy.Pose.bHasMovementPhase;
}

float ULocomotionAnimation::GetSupportBalanceAtOffset(float SignedFrames, float EvaluatedBalance) const
{
	const auto& Proxy = GetProxyOnGameThread<FootSupport::FLocomotionProxy>();
	if (!Proxy.IsCurrent())
		return FMath::IsFinite(EvaluatedBalance) ? EvaluatedBalance : 0.f;
	return Proxy.Pose.Read(SignedFrames, EvaluatedBalance);
}

#if WITH_DEV_AUTOMATION_TESTS
bool ULocomotionAnimation::HasCurrentSupportSources() const
{
	const auto& Proxy = GetProxyOnGameThread<FootSupport::FLocomotionProxy>();
	return Proxy.IsCurrent() && Proxy.Pose.bComplete;
}

const FootSupport::FPoseBalance& ULocomotionAnimation::GetSupportSources() const
{
	return GetProxyOnGameThread<FootSupport::FLocomotionProxy>().Pose;
}
#endif
