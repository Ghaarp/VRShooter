#include "Animation/UE5Skeleton/Locomotion/FootPoseBalance.h"

#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS

#include "Animation/AnimData/IAnimationDataController.h"
#include "Animation/AnimSequence.h"
#include "Animation/Skeleton.h"
#include "Animation/UE5Skeleton/Locomotion/FootSupportBalance.h"
#include "Animation/UE5Skeleton/Locomotion/LocomotionAnimation.h"
#include "Engine/Engine.h"
#include "GameFramework/PlayerController.h"
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "Player/FlatScreenPlayer.h"
#include "Tests/BodySupportFixture.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFootPoseBalanceTest, "VRShooter.Movement.BodyMesh.FootPoseBalance.Clips",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFootPoseBalanceTest::RunTest(const FString& Parameters)
{
	using namespace FootSupport;
	auto* Skeleton = LoadObject<USkeleton>(nullptr, TEXT("/Game/LocomotionPack/Demo/Characters/Mannequins/Meshes/SK_Mannequin.SK_Mannequin"));
	if (!TestNotNull(TEXT("Load the skeleton required by the animation data controller"), Skeleton))
		return false;
	const auto MakeClip = [this, Skeleton](FName Name, float Start, float End, int32 Hz = 30)
	{
		auto* Clip = NewObject<UAnimSequence>(GetTransientPackage(), NAME_None, RF_Transient);
		Clip->SetSkeleton(Skeleton);
		auto& Controller = Clip->GetController();
		IAnimationDataController::FScopedBracket Scope(Controller, FText::FromString(TEXT("Temporary balance samples")), false);
		Controller.InitializeModel();
		Controller.ResetModel(false);
		Controller.SetFrameRate(FFrameRate(Hz, 1), false);
		Controller.SetNumberOfFrames(FFrameNumber(Hz), false);
		if (!Name.IsNone())
		{
			const FAnimationCurveIdentifier Id(Name, ERawCurveTrackTypes::RCT_Float);
			TestTrue(TEXT("Create a transient float curve"), Controller.AddCurve(Id, AACF_DefaultCurve, false));
			TestTrue(TEXT("Set linear keys"), Controller.SetCurveKeys(Id, {FRichCurveKey(0.f, Start), FRichCurveKey(1.f, End)}, false));
		}
		Controller.NotifyPopulated();
		return Clip;
	};
	auto* Primary = MakeClip(BalanceName, 0.8f, 0.8f);
	auto* Missing = MakeClip(NAME_None, 0.f, 0.f);
	auto* Zero = MakeClip(BalanceName, 0.f, 0.f);
	auto* Legacy = MakeClip(LegacyName, -0.8f, -0.8f);
	if (HasAnyErrors())
		return false;

	const auto Mix = [this](UAnimSequence* First, UAnimSequence* Second, float Raw, float Expected)
	{
		FPoseBalance Pose;
		TestTrue(TEXT("First source"), Pose.Add(First, 0.25, 0.25, 0.011, true));
		TestTrue(TEXT("Second source"), Pose.Add(Second, 0.75, 0.5, 0.016, false));
		Pose.Finish(Raw);
		TestTrue(TEXT("Reconstruct the unnormalized ABP channel"), Pose.bComplete);
		TestEqual(TEXT("Direct load"), Pose.Read(0.f, Raw), Expected, 0.001f);
		TestEqual(TEXT("Constant shifted load"), Pose.Read(-2.5f, Raw), Expected, 0.001f);
		TestEqual(TEXT("Different evaluated input falls back"), Pose.Read(3.f, -0.33f), -0.33f);
	};
	Mix(Primary, Missing, 0.2f, 0.8f);
	Mix(Primary, Zero, 0.2f, 0.2f);
	Mix(Primary, Legacy, 0.2f, -0.4f);
	Mix(Legacy, Primary, 0.6f, 0.4f);
	Mix(Legacy, Missing, -0.2f, -0.8f);
	Mix(Missing, Missing, 0.f, 0.f);

	FPoseBalance Overshoot;
	Overshoot.Add(MakeClip(BalanceName, 1.5f, -0.5f, 24), 1., 0.125, 0.011, false);
	Overshoot.Finish(1.25f);
	TestTrue(TEXT("Compare with the unrestricted ABP value"), Overshoot.bComplete);
	TestEqual(TEXT("Clamp the direct result"), Overshoot.Read(0.f, 1.25f), 1.f);
	TestEqual(TEXT("An overshooting source still advances"), Overshoot.Read(9.f, 1.25f), 0.5f, 0.001f);

	auto* Ramp = MakeClip(BalanceName, 0.f, 1.f, 24);
	const auto CheckClock = [this, Ramp](double Delta, float Frames, bool bLoop, float Expected)
	{
		FPoseBalance Pose;
		if (!TestTrue(TEXT("Add a timed sample"), Pose.Add(Ramp, 1., 0.25, Delta, bLoop)))
			return;
		Pose.Finish(0.25f);
		TestTrue(TEXT("Linear sample at original time"), Pose.bComplete);
		TestEqual(TEXT("Advance fractional source frames"), Pose.Read(Frames, 0.25f), Expected, 0.001f);
		TestEqual(TEXT("Preserve original time"), Pose.Samples[0].Time, 0.25);
	};
	CheckClock(1. / 90., 1.5f, true, 0.3125f);
	CheckClock(1. / 60., -1.5f, true, 0.1875f);
	CheckClock(-1. / 90., 9.f, true, 0.875f);
	CheckClock(-1. / 90., 9.f, false, 0.f);
	CheckClock(1. / 90., 36.f, false, 1.f);
	CheckClock(0., 12.f, true, 0.25f);
	CheckClock(1. / 90., MAX_flt, true, 0.25f);
	FPoseBalance Partial;
	TestFalse(TEXT("Reject missing clips"), Partial.Add(nullptr, 1., 0., 1., true));
	Partial.Add(Primary, 0.25, 0., 1., true);
	Partial.Finish(0.2f);
	TestFalse(TEXT("Reject incomplete pose coverage"), Partial.bComplete);
	TestEqual(TEXT("Unsupported blend uses evaluated channel"), Partial.Read(3.f, 0.2f), 0.2f);
	return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFootPoseGraphTest, "VRShooter.Movement.BodyMesh.FootPoseBalance.Graph",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFootPoseGraphTest::RunTest(const FString& Parameters)
{
	auto* PlayerClass = LoadClass<AFlatScreenPlayer>(nullptr, TEXT("/Game/Player/BP_FlatScreenPlayer.BP_FlatScreenPlayer_C"));
	if (!TestNotNull(TEXT("Real desktop pawn"), PlayerClass))
		return false;
	TGuardValue<uint64> FrameGuard(GFrameCounter, GFrameCounter);
	const auto Settings = UWorld::InitializationValues().CreatePhysicsScene(true).CreateNavigation(false).CreateAISystem(false);
	auto* World = UWorld::CreateWorld(EWorldType::Game, false, MakeUniqueObjectName(GetTransientPackage(), UWorld::StaticClass()),
		nullptr, true, ERHIFeatureLevel::Num, &Settings);
	GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
	ON_SCOPE_EXIT
	{
		World->DestroyWorld(false);
		GEngine->DestroyWorldContext(World);
	};
	World->InitializeActorsForPlay(FURL());
	AFlatScreenPlayer* Players[2];
	ULocomotionAnimation* Anims[2];
	for (int32 I = 0; I < 2; ++I)
	{
		Players[I] = World->SpawnActor<AFlatScreenPlayer>(PlayerClass, FVector(0., I ? -500. : 500., 98.), FRotator::ZeroRotator);
		if (!TestNotNull(TEXT("Spawn a graph owner"), Players[I]))
			return false;
		auto* Controller = World->SpawnActor<APlayerController>();
		Controller->SetAsLocalPlayerController();
		Controller->Possess(Players[I]);
		Anims[I] = Cast<ULocomotionAnimation>(Players[I]->GetMesh()->GetAnimInstance());
		if (!TestNotNull(TEXT("Use the saved locomotion graph"), Anims[I]))
			return false;
	}
	BodySupportFixture::AddBox(*Players[0], FVector(0., 0., -50.), FVector(2000., 2000., 50.), FRotator::ZeroRotator, ECC_Camera);
	World->BeginPlay();
	for (auto* Player : Players)
		if (!Player->HasActorBegunPlay())
			Player->DispatchBeginPlay();
	TestTrue(TEXT("Independent graph buffers"), &Anims[0]->GetSupportSources() != &Anims[1]->GetSupportSources());

	int32 Shifted = 0;
	int32 Mixed = 0;
	for (int32 Frame = 0; Frame < 180; ++Frame)
	{
		if (Frame == 65 || Frame == 66)
			Players[0]->GetMesh()->SetForceRefPose(Frame == 65);
		if (Frame == 118)
			Anims[1]->InitializeAnimation(true);
		Players[0]->AddMovementInput(FVector::ForwardVector);
		Players[1]->AddMovementInput(Frame < 80 ? -FVector::ForwardVector : -FVector::RightVector);
		++GFrameCounter;
		if (Frame == 45)
			TestFalse(TEXT("No earlier source before this frame's evaluation"), Anims[0]->HasCurrentSupportSources());
		World->Tick(LEVELTICK_All, 1.f / 90.f);
		if (Frame < 30)
			continue;
		for (auto* Anim : Anims)
		{
			if (Anim == Anims[0] && Frame == 65)
			{
				TestFalse(TEXT("Forced reference pose clears the sample"), Anim->HasCurrentSupportSources());
				TestFalse(TEXT("Forced reference pose clears the leader"), Anim->HasMovementPhase());
				TestEqual(TEXT("Missing sample falls back to this frame's input"), Anim->GetSupportBalanceAtOffset(4.f, 0.42f), 0.42f);
				continue;
			}
			const auto& Pose = Anim->GetSupportSources();
			const auto* Group = Anim->GetSyncGroupMapRead().Find(TEXT("MovementSyncGroup"));
			const bool bMoving = Group && Group->ActivePlayers.IsValidIndex(Group->GroupLeaderIndex);
			if (!TestEqual(TEXT("Only a current leader supplies phase"), Anim->HasMovementPhase(), bMoving))
				return false;
			const float Raw = FootSupport::ReadBalance([Anim](FName Name, float& Value) { return Anim->GetCurveValue(Name, Value); });
			if (!TestTrue(FString::Printf(TEXT("Frame %d coverage %.6f raw %.6f rebuilt %.6f"), Frame, Pose.Coverage, Raw, Pose.Rebuilt),
				Anim->HasCurrentSupportSources()))
				return false;
			TArray<FName> Names;
			Anim->GetAllCurveNames(Names);
			TestFalse(TEXT("No weight channels reach other consumers"), Names.ContainsByPredicate(
				[](FName Name) { return Name.ToString().StartsWith(TEXT("__VRLocomotionWeight_")); }));
			double Sum = 0., Weight = 0.;
			for (const auto& Sample : Pose.Samples)
			{
				if (Sample.Curve.IsNone())
					continue;
				const auto* Clip = Sample.Clip.Get();
				const auto* Model = Clip ? Clip->GetDataModel() : nullptr;
				const auto* Curve = Model ? Model->FindFloatCurve(FAnimationCurveIdentifier(Sample.Curve, ERawCurveTrackTypes::RCT_Float)) : nullptr;
				if (!TestNotNull(TEXT("Original curve"), Curve))
					return false;
				const double Length = Clip->GetPlayLength();
				double Time = Sample.Time + 1.5 * FMath::Sign(Sample.Delta) / Clip->GetSamplingFrameRate().AsDecimal();
				if (Sample.bLoop && Sample.Delta != 0. && Length > 0.)
					Time -= Length * FMath::FloorToDouble(Time / Length);
				Sum += Sample.Weight * Curve->Evaluate(float(FMath::Clamp(Time, 0., Length)));
				Weight += Sample.Weight;
			}
			const float Expected = Weight > 0. ? float(FMath::Clamp(Sum / Weight, -1., 1.)) : 0.f;
			if (!TestEqual(TEXT("Shifted balance matches the original tracks"), Anim->GetSupportBalanceAtOffset(1.5f, Raw), Expected, 0.001f))
				return false;
			Shifted += bMoving && FMath::Abs(Expected - Pose.Direct) > 0.001;
			Mixed += bMoving && Pose.Samples.Num() > 2;
		}
	}
	TestTrue(TEXT("Exercise shifted moving clips"), Shifted > 0);
	TestTrue(TEXT("Exercise mixed moving sources"), Mixed > 0);
	return !HasAnyErrors();
}

#endif
