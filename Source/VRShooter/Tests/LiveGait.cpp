#include "Tests/LiveGait.h"

#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS

#include "Tests/LiveGaitModel.h"
#include "Tests/BodySupportFixture.h"
#include "Animation/AnimClassInterface.h"
#include "Animation/AnimNode_Root.h"
#include "Animation/AnimSequence.h"
#include "Animation/BlendSpace.h"
#include "Animation/UE5Skeleton/Locomotion/FootPoseBalance.h"
#include "Animation/UE5Skeleton/Locomotion/LocomotionAnimation.h"
#include "AssetCompilingManager.h"
#include "Components/CapsuleComponent.h"
#include "Engine/Engine.h"
#include "Engine/SkeletalMesh.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Misc/ConfigCacheIni.h"
#include "Player/Component/Locomotion/LocomotionComponent.h"
#include "Player/FlatScreenPlayer.h"

namespace LiveGait
{
bool FSettings::IsValid() const
{
	return FullRun > WalkSpeed
		&& FullRun <= MaxSpeed
		&& HalfLifeMs >= 0.
		&& HalfLifeMs <= 1000.;
}

bool FSettings::ParseNumber(FString Text, double& Value)
{
	Text.TrimStartAndEndInline();
	Text.ReplaceInline(TEXT(","), TEXT("."));
	for (TCHAR C : Text)
		if (FChar::IsDigit(C))
			return Text.IsNumeric() && LexTryParseString(Value, *Text) && FMath::IsFinite(Value);
	return false;
}

bool FSettings::Load(FString& Error)
{
	FConfigFile Preset;
	Preset.Read(FPaths::ProjectDir() / TEXT("Scripts/LiveGait/LiveGait.ini"));
	FString Run, HalfLife;
	FSettings Parsed;
	if (Preset.GetString(TEXT("LiveGait"), TEXT("FullRun"), Run)
		&& Preset.GetString(TEXT("LiveGait"), TEXT("HalfLifeMs"), HalfLife)
		&& ParseNumber(Run, Parsed.FullRun)
		&& ParseNumber(HalfLife, Parsed.HalfLifeMs)
		&& Parsed.IsValid())
	{
		*this = Parsed;
		return true;
	}
	Error = TEXT("Проверьте параметры Scripts/LiveGait/LiveGait.ini");
	return false;
}

namespace
{
constexpr int32 GameplayIndex = NumPanels;
constexpr int32 ControlIndex = GameplayIndex + 1;

const FName Bones[NumJoints] = {
	TEXT("pelvis"), TEXT("spine_02"), TEXT("spine_05"), TEXT("neck_01"), TEXT("head"),
	TEXT("thigh_l"), TEXT("calf_l"), TEXT("foot_l"), TEXT("ball_l"),
	TEXT("thigh_r"), TEXT("calf_r"), TEXT("foot_r"), TEXT("ball_r"),
	TEXT("upperarm_l"), TEXT("lowerarm_l"), TEXT("hand_l"),
	TEXT("upperarm_r"), TEXT("lowerarm_r"), TEXT("hand_r")
};

struct FSpace
{
	FName Name;
	bool bStanding;
	bool bBackward;
};

// The native update has already run here. The graph still has to read its exposed inputs.
struct FRootTap final : FAnimNode_Base
{
	FPoseLink* Link = nullptr;
	FPoseLink Original;
	FModel Model;
	int32 Variant = 0;
	float* X = nullptr;
	float* Y = nullptr;
	float* Rate = nullptr;
	FSpeedComponents* Direction = nullptr;
	int32 BoneIds[NumJoints] = {};
	FTransform MeshToFloor;
	FPanel Result;
	FSettings Settings;
	double Speed = 0., ForwardShare = 0.;
	int32 Updates = 0, Captures = 0;

	bool Bind(ULocomotionAnimation& Anim)
	{
		const auto* Class = IAnimClassInterface::GetFromClass(Anim.GetClass());
		if (!Class || Anim.IsTemplate())
			return false;
		for (const auto* Field : Class->GetAnimNodeProperties())
			if (Field->Struct == FAnimNode_Root::StaticStruct())
			{
				auto* Root = Field->ContainerPtrToValuePtr<FAnimNode_Root>(&Anim);
				if (Root->GetName() == TEXT("AnimGraph"))
					Link = &Root->Result;
			}
		auto Float = [&Anim](const TCHAR* Name)
		{
			const auto* Field = FindFProperty<FFloatProperty>(Anim.GetClass(), Name);
			return Field ? Field->ContainerPtrToValuePtr<float>(&Anim) : nullptr;
		};
		X = Float(TEXT("Stride"));
		Y = Float(TEXT("Walkrun"));
		Rate = Float(TEXT("PlayRate"));
		const auto* Components = FindFProperty<FStructProperty>(Anim.GetClass(), TEXT("SpeedComponents"));
		if (!Link
			|| !X
			|| !Y
			|| !Rate
			|| !Components
			|| Components->Struct != FSpeedComponents::StaticStruct())
			return false;
		Direction = Components->ContainerPtrToValuePtr<FSpeedComponents>(&Anim);
		Original = *Link;
		Link->SetLinkNode(this);
		return true;
	}

	virtual void Initialize_AnyThread(const FAnimationInitializeContext& Context) override { Original.Initialize(Context); }
	virtual void CacheBones_AnyThread(const FAnimationCacheBonesContext& Context) override { Original.CacheBones(Context); }

	virtual void Update_AnyThread(const FAnimationUpdateContext& Context) override
	{
		++Updates;
		const double Sum = Direction->Forward + Direction->Backward;
		ForwardShare = Sum > UE_SMALL_NUMBER ? FMath::Clamp(Direction->Forward / Sum, 0., 1.) : double(Speed >= 0.);
		if (Variant < NumPanels)
		{
			Model.Update(Variant, Speed, ForwardShare, Context.GetDeltaTime(), Settings, Result);
			*X = float(Result.Stride);
			*Y = float(Result.RequestedY);
			*Rate = float(Result.PlayRate);
		}
		Original.Update(Context);
	}

	virtual void Evaluate_AnyThread(FPoseContext& Output) override
	{
		Original.Evaluate(Output);
		FCSPose<FCompactPose> Pose;
		Pose.InitPose(Output.Pose);
		const auto& Container = Output.Pose.GetBoneContainer();
		for (int32 I = 0; I < NumJoints; ++I)
		{
			const auto Index = Container.MakeCompactPoseIndex(FMeshPoseBoneIndex(BoneIds[I]));
			if (Index.GetInt() == INDEX_NONE)
				return;
			const FVector P = MeshToFloor.TransformPosition(Pose.GetComponentSpaceTransform(Index).GetLocation());
			Result.Joints[I] = FVector2D(P.X, P.Z);
		}
		++Captures;
	}
};

struct FObservation
{
	FName LastMarker;
	double LastCrossing = -1.;
	double StepsPerMinute = -1.;

	void Record(const FAnimGroupInstance* Group, double Now, float Delta, FPanel& Panel)
	{
		if (!Group || !Group->bCanUseMarkerSync || !Group->MarkerTickContext.IsMarkerSyncEndValid())
		{
			*this = {};
			return;
		}
		const auto& End = Group->MarkerTickContext.GetMarkerSyncEndPosition();
		const auto& Start = Group->MarkerTickContext.GetMarkerSyncStartPosition();
		if (Start.PreviousMarkerName != LastMarker || Start.NextMarkerName == NAME_None)
		{
			LastCrossing = -1.;
			StepsPerMinute = -1.;
		}
		if (End.PreviousMarkerName != Start.PreviousMarkerName && End.PreviousMarkerName == Start.NextMarkerName)
		{
			const double Before = 1. - Start.PositionBetweenMarkers;
			const double After = End.PositionBetweenMarkers;
			const double Cross = Now - Delta * After / FMath::Max(Before + After, UE_SMALL_NUMBER);
			if (LastCrossing >= 0. && Cross > LastCrossing)
				StepsPerMinute = 60. / (Cross - LastCrossing);
			LastCrossing = Cross;
		}
		LastMarker = End.PreviousMarkerName;
		Panel.Cadence = StepsPerMinute;
	}
};

double FootSlip(FVector2D Previous, FVector2D Current, double FloorLimit, double TravelDelta, double Delta)
{
	return FMath::Max(Previous.Y, Current.Y) <= FloorLimit ? FMath::Abs(Current.X - Previous.X + TravelDelta) / Delta : -1.;
}

struct FInstance
{
	struct FTravelClip
	{
		bool bRun, bBackward;
		double StepCm;
	};

	AFlatScreenPlayer* Owner = nullptr;
	ULocomotionAnimation* Anim = nullptr;
	ULocomotionComponent* Motion = nullptr;
	FRootTap Tap;
	TMap<const UBlendSpace*, FSpace> Spaces;
	TMap<const UAnimSequence*, FTravelClip> TravelClips;
	FObservation Cadence;
	FPanel Previous;
	double ContactHeight[2] = {};

	bool SetupSpaces()
	{
		FConfigFile History;
		if (Tap.Variant == 0)
			History.Read(FPaths::ProjectDir() / TEXT("Scripts/LiveGait/LiveGait.ini"));
		const auto* Marker = FindFProperty<FIntProperty>(UBlendSpace::StaticClass(), TEXT("SampleIndexWithMarkers"));
		const auto* Samples = FindFProperty<FArrayProperty>(UBlendSpace::StaticClass(), TEXT("SampleData"));
		if (!Marker || !Samples)
			return false;
		for (TFieldIterator<FObjectProperty> Field(ULocomotionAnimation::StaticClass()); Field; ++Field)
		{
			if (!Field->PropertyClass->IsChildOf(UBlendSpace::StaticClass()))
				continue;
			auto* Source = Cast<UBlendSpace>(Field->GetObjectPropertyValue_InContainer(Anim));
			if (!Source || Source->GetBlendParameter(0).DisplayName != TEXT("Stride"))
				continue;
			const bool bStanding = Field->GetName().EndsWith(TEXT("Standing"));
			const bool bBackward = Field->GetName().StartsWith(TEXT("BSBackward"));
			auto* Space = Source;
			if (Tap.Variant < NumPanels)
			{
				Space = DuplicateObject<UBlendSpace>(Source, GetTransientPackage());
				if (!Space)
					return false;
				// Duplication clears marker selection during PostLoad.
				Marker->CopyCompleteValue_InContainer(Space, Source);
				if (bStanding)
				{
					auto& Filter = Space->InterpolationParam[1];
					Filter.InterpolationTime = 0.f;
					if (Tap.Variant == 0)
					{
						Filter.InterpolationType = EFilterInterpolationType::BSIT_Cubic;
						if (!History.GetFloat(TEXT("HistoricalWalkRunSeconds"), *Source->GetName(), Filter.InterpolationTime)
							|| !FMath::IsFinite(Filter.InterpolationTime) || Filter.InterpolationTime <= 0.f)
							return false;
					}
				}
				auto& Data = *Samples->ContainerPtrToValuePtr<TArray<FBlendSample>>(Space);
				for (FBlendSample& Sample : Data)
				{
					if (!Sample.Animation || Sample.Animation->RateScale <= 0.f)
						return false;
					Sample.RateScale = 1.f;
					if (Tap.Variant != 3)
						continue;
					Sample.RateScale = float(Sample.Animation->GetPlayLength() / (Sample.Animation->RateScale * Tap.Model.WalkPeriod()));
					if (!FMath::IsNearlyEqual(Sample.Animation->GetPlayLength() / (Sample.Animation->RateScale * Sample.RateScale),
						Tap.Model.WalkPeriod(), 0.00001))
						return false;
				}
				Field->SetObjectPropertyValue_InContainer(Anim, Space);
			}
			const auto* Names = Source->GetUniqueMarkerNames();
			const auto* CopyNames = Space->GetUniqueMarkerNames();
			if ((Names == nullptr) != (CopyNames == nullptr) || (Names && *Names != *CopyNames)
				|| Space->GetBlendSamples().Num() != Source->GetBlendSamples().Num())
				return false;
			Spaces.Add(Space, { Source->GetFName(), bStanding, bBackward });
			for (int32 I = 0; I < Space->GetBlendSamples().Num(); ++I)
			{
				const auto& Sample = Space->GetBlendSample(I);
				if (!Sample.Animation || Sample.Animation != Source->GetBlendSample(I).Animation)
					return false;
				if (bStanding && Sample.SampleValue.X == 1.)
					TravelClips.Add(Sample.Animation.Get(), { Sample.SampleValue.Y == 1., bBackward,
						Tap.Model.StepLength(1., Sample.SampleValue.Y, bBackward ? 0. : 1.) });
			}
		}
		return Spaces.Num() == 12;
	}

	bool Bind(int32 Variant, FString& Error)
	{
		auto* Mesh = Owner->GetMesh();
		Mesh->HandleExistingParallelEvaluationTask(true, true);
		Mesh->bEnableUpdateRateOptimizations = false;
		Mesh->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
		Anim = Cast<ULocomotionAnimation>(Mesh->GetAnimInstance());
		Motion = Owner->FindComponentByClass<ULocomotionComponent>();
		if (!Anim || !Motion || !FMath::IsNearlyEqual(Owner->GetScaleRatio(), 1.f))
			return false;
		Owner->GetCharacterMovement()->SetMovementMode(MOVE_Walking);
		Anim->NativeBeginPlay();
		Tap.Variant = Variant;
		if (Variant == ControlIndex)
			return true;
		if (Variant < NumPanels)
			Anim->SetGaitPreview(true);
		for (int32 I = 0; I < NumJoints; ++I)
		{
			Tap.BoneIds[I] = Mesh->GetBoneIndex(Bones[I]);
			if (Tap.BoneIds[I] == INDEX_NONE)
				return false;
		}
		Tap.MeshToFloor = Mesh->GetRelativeTransform();
		Tap.MeshToFloor.AddToTranslation(FVector::UpVector * Owner->GetCapsuleComponent()->GetScaledCapsuleHalfHeight());
		return Tap.Model.Init(*Anim, Error) && SetupSpaces() && Tap.Bind(*Anim);
	}

	bool Inspect(FPanel& P, double Now, float Delta, FString& Error)
	{
		if (!Anim->HasCurrentSupportSources())
		{
			Error = TEXT("Нет данных текущей позы");
			return false;
		}
		double WeightedStep = 0., ForwardWeight = 0.;
		for (const auto& Entry : Anim->GetSupportSources().Samples)
			if (const auto* Clip = TravelClips.Find(Entry.Clip.Get()))
			{
				(Clip->bRun ? P.RunWeight : P.WalkWeight) += Entry.Weight;
				WeightedStep += Clip->StepCm * Entry.Weight;
				if (!Clip->bBackward)
					ForwardWeight += Entry.Weight;
			}
		// Moving samples sum to X in either triangle. Remove idle blend while
		// retaining each direction's own filtered walk/run contributions.
		const double Moving = P.WalkWeight + P.RunWeight;
		P.PredictedForward = Tap.ForwardShare;
		if (Moving > 0.)
		{
			P.StepCm = WeightedStep * P.Stride / Moving;
			P.MeasuredForward = ForwardWeight / Moving;
		}
		else
			P.StepCm = P.Stride > 0. ? -1. : 0.;

		const auto* Group = Anim->GetSyncGroupMapRead().Find(TEXT("MovementSyncGroup"));
		if (Group && Group->ActivePlayers.IsValidIndex(Group->GroupLeaderIndex))
		{
			P.Phase = Group->AnimLengthRatio;
			float Largest = -1.f;
			for (const auto& Tick : Group->ActivePlayers)
			{
				const auto* Space = Cast<UBlendSpace>(Tick.SourceAsset);
				if (!Space)
					continue;
				auto* Info = Spaces.Find(Space);
				if (!Info || !Tick.BlendSpace.BlendFilter || !Tick.BlendSpace.BlendSampleDataCache)
				{
					Error = TEXT("Неожиданный Blend Space или потеря данных");
					return false;
				}
				const auto& BS = Tick.BlendSpace;
				if (!FMath::IsNearlyEqual(BS.BlendSpacePositionX, P.Stride, 0.0001)
					|| !FMath::IsNearlyEqual(Tick.PlayRateMultiplier, P.PlayRate, 0.0001)
					|| (Info->bStanding && !FMath::IsNearlyEqual(BS.BlendSpacePositionY, P.RequestedY, 0.0001)))
				{
					Error = FString::Printf(TEXT("%s: входы %.4f/%.4f/%.4f, ожидались %.4f/%.4f/%.4f"),
						*Info->Name.ToString(), BS.BlendSpacePositionX, BS.BlendSpacePositionY, Tick.PlayRateMultiplier,
						P.Stride, P.RequestedY, P.PlayRate);
					return false;
				}
				if (Info->bStanding && Tick.EffectiveBlendWeight > Largest)
				{
					Largest = Tick.EffectiveBlendWeight;
					P.AppliedY = BS.BlendFilter->GetFilterLastOutput().Y;
					P.bBackward = Info->bBackward;
				}
				if (&Tick != &Group->ActivePlayers[Group->GroupLeaderIndex])
					continue;
				P.Player = Info->Name;
				// UE chooses the first maximum among the samples that have sync markers.
				float Best = 0.f;
				for (const auto& Sample : *BS.BlendSampleDataCache)
				{
					auto* Clip = Space->GetBlendSample(Sample.SampleDataIndex).Animation.Get();
					if (Group->bCanUseMarkerSync && Sample.GetClampedWeight() > Best && !Clip->AuthoredSyncMarkers.IsEmpty())
					{
						Best = Sample.GetClampedWeight();
						P.Leader = Clip->GetFName();
					}
				}
			}
		}
		P.bMismatch = !P.Predicted.IsNone() && P.Leader != P.Predicted;
		Cadence.Record(Tap.Speed != 0. ? Group : nullptr, Now, Delta, P);
		return true;
	}

	bool Step(const FSettings& Settings, FFrame& Frame, float Delta, FString& Error)
	{
		auto* Mesh = Owner->GetMesh();
		if (Mesh->GetAnimInstance() != Anim || (Tap.Link && Tap.Link->GetLinkNode() != &Tap))
			return false;

		Owner->GetCharacterMovement()->Velocity = FVector(Frame.Speed, 0., 0.);
		Motion->RefreshAnimationState();
		if (!FMath::IsNearlyEqual(Motion->GetSpeed(), FMath::Abs(Frame.Speed), 0.001)
			|| (FMath::Abs(Frame.Speed) > 0.001 && !FMath::IsNearlyEqual(Motion->GetForwardSpeed(), FMath::Sign(Frame.Speed), 0.001)))
		{
			Error = TEXT("Скорость графа отличается от команды");
			return false;
		}
		Tap.Updates = Tap.Captures = 0;
		Tap.Speed = Frame.Speed;
		Tap.Settings = Settings;
		Tap.Result = {};
		Mesh->TickAnimation(Delta, false);
		Mesh->RefreshBoneTransforms();
		Mesh->HandleExistingParallelEvaluationTask(true, true);
		if (!Tap.Link)
			return true;
		if (Tap.Updates != 1 || Tap.Captures != 1)
		{
			Error = FString::Printf(TEXT("Ожидалась одна поза, обновлений %d, поз %d"), Tap.Updates, Tap.Captures);
			return false;
		}
		FPanel& P = Tap.Variant == GameplayIndex ? Frame.Gameplay : Frame.Panels[Tap.Variant];
		P = Tap.Result;
		// Gameplay can publish its inputs after the root tap's update returns.
		P.Stride = *Tap.X;
		P.RequestedY = *Tap.Y;
		P.PlayRate = *Tap.Rate;
		for (const FVector2D& Joint : P.Joints)
			if (Joint.ContainsNaN())
				return false;
		if (!Inspect(P, Frame.Time, Delta, Error))
			return false;
		if (Frame.Index == 1)
		{
			// A low toe is only a contact estimate. Calibrate to the initial idle pose.
			const double Band = GetDefault<ULegsIKComponent>()->AnimatedSoleContactTolerance;
			ContactHeight[0] = P.Joints[LBall].Y + Band;
			ContactHeight[1] = P.Joints[RBall].Y + Band;
		}
		else
		{
			P.PelvisDelta = P.Joints[Pelvis].Y - Previous.Joints[Pelvis].Y;
			for (int32 Side = 0; Side < 2; ++Side)
			{
				const int32 Foot = Side ? RBall : LBall;
				P.Slip[Side] = FootSlip(Previous.Joints[Foot], P.Joints[Foot], ContactHeight[Side], Frame.Speed * Delta, Delta);
			}
		}
		Previous = P;
		return true;
	}
};
}

struct FSession::FScene
{
	UWorld* World = nullptr;
	FInstance Instances[ControlIndex + 1];
	int32 Count = NumPanels;
	int64 Frame = 0;
	double Time = 0., Travel = 0.;

	~FScene()
	{
		for (auto& Item : Instances)
			if (IsValid(Item.Owner))
			{
				Item.Owner->GetMesh()->HandleExistingParallelEvaluationTask(true, true);
				if (Item.Tap.Link && Item.Tap.Link->GetLinkNode() == &Item.Tap)
					Item.Tap.Link->SetLinkNode(Item.Tap.Original.GetLinkNode());
				Item.Tap.Link = nullptr;
			}
		if (World)
		{
			World->DestroyWorld(false);
			GEngine->DestroyWorldContext(World);
		}
	}

	bool Create(bool bCheckControl, FString& Error)
	{
		auto* Class = LoadClass<AFlatScreenPlayer>(nullptr, TEXT("/Game/Player/BP_FlatScreenPlayer.BP_FlatScreenPlayer_C"));
		if (!Class)
			return false;
		const auto Init = UWorld::InitializationValues().CreatePhysicsScene(true).CreateNavigation(false).CreateAISystem(false);
		World = UWorld::CreateWorld(EWorldType::Game, false, MakeUniqueObjectName(GetTransientPackage(), UWorld::StaticClass()),
			nullptr, true, ERHIFeatureLevel::Num, &Init);
		if (!World)
			return false;
		World->SetShouldTick(false);
		GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
		World->InitializeActorsForPlay(FURL());
		Count = bCheckControl ? ControlIndex + 1 : NumPanels;
		for (int32 I = 0; I < Count; ++I)
		{
			auto* Pawn = World->SpawnActor<AFlatScreenPlayer>(Class, FVector(0., 350. * I, 98.), FRotator::ZeroRotator);
			if (!Pawn)
				return false;
			Instances[I].Owner = Pawn;
		}
		BodySupportFixture::AddBox(*Instances[0].Owner, FVector(0., 0., -50.), FVector(2000., 2000., 50.), FRotator::ZeroRotator, ECC_Camera);
		FAssetCompilingManager::Get().FinishAllCompilation();
		// The separate world never advances gameplay or runs its mesh-owned IK.
		for (int32 I = 0; I < Count; ++I)
			if (!Instances[I].Bind(I, Error))
			{
				Error = FString::Printf(TEXT("Граф %d не готов. %s"), I + 1, *Error);
				return false;
			}
		return true;
	}

	bool CheckControl(const FFrame& Out, FString& Error) const
	{
		auto* Mesh = Instances[ControlIndex].Owner->GetMesh();
		const auto& BonesLocal = Mesh->GetBoneSpaceTransformsView();
		const auto& Skeleton = Mesh->GetSkeletalMeshAsset()->GetRefSkeleton();
		const FRootTap& Tap = Instances[GameplayIndex].Tap;
		for (int32 J = 0; J < NumJoints; ++J)
		{
			const int32 Bone = Tap.BoneIds[J];
			FTransform Joint = BonesLocal[Bone];
			for (int32 Parent = Skeleton.GetParentIndex(Bone); Parent != INDEX_NONE; Parent = Skeleton.GetParentIndex(Parent))
				Joint *= BonesLocal[Parent];
			const FVector V = Tap.MeshToFloor.TransformPosition(Joint.GetLocation());
			if (!FVector2D(V.X, V.Z).Equals(Out.Gameplay.Joints[J], 0.02))
			{
				Error = FString::Printf(TEXT("Gameplay vs control: %s, кадр %lld"), *Bones[J].ToString(), Out.Index);
				return false;
			}
		}
		return true;
	}
};

FSession::FSession() = default;
FSession::~FSession() = default;

bool FSession::Reset(FString& Error, bool bCheckControl)
{
	Error.Reset();
	Scene.Reset();
	auto NewScene = MakeUnique<FScene>();
	if (!NewScene->Create(bCheckControl, Error))
	{
		if (Error.IsEmpty())
			Error = TEXT("Не удалось создать мир для сравнения");
		return false;
	}
	Scene = MoveTemp(NewScene);
	return true;
}

bool FSession::Advance(double Speed, float Delta, const FSettings& Settings, FFrame& Out, FString& Error)
{
	Error.Reset();
	if (!Scene
		|| !Settings.IsValid()
		|| !FMath::IsFinite(Speed)
		|| FMath::Abs(Speed) > MaxSpeed
		|| !FMath::IsFinite(Delta)
		|| Delta <= 0.f)
	{
		Error = TEXT("Стенд не готов или параметры вне диапазона");
		return false;
	}
	FFrame Next;
	Next.Index = ++Scene->Frame;
	Next.Speed = Speed;
	Next.Time = Scene->Time += Delta;
	Next.Travel = Scene->Travel += Speed * Delta;
	for (int32 I = 0; I < Scene->Count; ++I)
		if (!Scene->Instances[I].Step(Settings, Next, Delta, Error))
		{
			Error = FString::Printf(TEXT("Граф %d, кадр %lld. %s"), I + 1, Next.Index, *Error);
			Scene.Reset();
			return false;
		}
	if (Scene->Count > NumPanels && !Scene->CheckControl(Next, Error))
	{
		Scene.Reset();
		return false;
	}
	Out = Next;
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLiveGaitContactTest, "VRShooter.LiveGait.Contact",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FLiveGaitContactTest::RunTest(const FString& Parameters)
{
	FSession Empty;
	FFrame Output;
	FString Error;
	FSettings Settings;
	if (!TestTrue(TEXT("Bench preset"), Settings.Load(Error)))
		return false;
	TestFalse(TEXT("Reject a missing graph"), Empty.Advance(0., 1.f / 90.f, Settings, Output, Error));
	double Number = 0.;
	TestTrue(TEXT("Fractional preset"), FSettings::ParseNumber(TEXT(" 130,5 "), Number) && Number == 130.5);
	for (const TCHAR* Invalid : {TEXT(""), TEXT("."), TEXT("+"), TEXT("NaN"), TEXT("42ms"), TEXT("2.0.5")})
		TestFalse(TEXT("Reject malformed number"), FSettings::ParseNumber(Invalid, Number));
	Settings.FullRun = WalkSpeed;
	TestFalse(TEXT("Reject a zero-width blend band"), Settings.IsValid());
	const FVector2D Toe(10., 4.);
	TestEqual(TEXT("Ground travel cancels planted motion"), FootSlip(Toe, {8., 4.}, 5., 2., 0.01), 0.);
	TestEqual(TEXT("Backward step slides one cm"), FootSlip(Toe, {11., 4.}, 5., -2., 0.01), 100.);
	TestEqual(TEXT("Lift is not measured as contact"), FootSlip(Toe, {10., 6.}, 5., 0., 0.01), -1.);
	return true;
}
}

#endif
