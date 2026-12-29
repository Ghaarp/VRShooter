#include "Animation/AnimNode_StateMachine.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCPlusJumpTest, "VRShooter.Player.Locomotion.CPlusJump",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCPlusJumpTest::RunTest(const FString& Parameters)
{
	using namespace ProductionGait;
	if (!TestFalse(TEXT("Simulated jump requires -nohmd"), GEngine->XRSystem.IsValid()))
		return false;

	const float Delta = BodyTestDeltaSeconds();
	const int32 Hz = FMath::RoundToInt(1.f / Delta);
	auto* Flat = LoadClass<AFlatScreenPlayer>(nullptr, TEXT("/Game/Player/BP_FlatScreenPlayer.BP_FlatScreenPlayer_C"));
	auto* VR = LoadClass<AVRPlayer>(nullptr, TEXT("/Game/Player/BP_VRPlayer.BP_VRPlayer_C"));
	if (!TestTrue(TEXT("Gameplay pawns and supported jump rate"), Flat
		&& VR
		&& (Hz == 60 || Hz == 90)))
		return false;

	TGuardValue<uint64> FrameGuard(GFrameCounter, GFrameCounter);
	for (bool bVR : {false, true})
	for (float Speed : {150.f, 225.f})
	for (bool bLeft : {true, false})
	{
		const FString Label = FString::Printf(TEXT("%s %d Hz %.0f cm/s %s "), bVR ? TEXT("VR") : TEXT("Flat"),
			Hz, Speed, bLeft ? TEXT("LF") : TEXT("RF"));
		TSharedPtr<FTrackedHead, ESPMode::ThreadSafe> Head = bVR ? MakeShared<FTrackedHead, ESPMode::ThreadSafe>().ToSharedPtr() : nullptr;
		TGuardValue<TSharedPtr<IXRTrackingSystem, ESPMode::ThreadSafe>> XRGuard(GEngine->XRSystem, Head);
		FGaitWorld Scene(bVR ? VR : Flat, bVR);
		auto* Player = Scene.Player;
		if (!TestNotNull(Label + TEXT("spawn"), Player))
			return false;
		auto* Movement = Cast<UPlayerMovementComponent>(Player->GetCharacterMovement());
		auto* Loco = Player->FindComponentByClass<ULocomotionComponent>();
		auto* Anim = Cast<ULocomotionAnimation>(Player->GetMesh()->GetAnimInstance());
		if (!TestTrue(Label + TEXT("live animation"), Movement && Loco && Anim))
			return false;

		const auto* States = Anim->GetStateMachineInstanceFromName(TEXT("JumpLandStates"));
		const auto* Takeoff = Anim->GetStateMachineInstanceFromName(TEXT("Jump pose"));
		const auto* GroundY = FindFProperty<FFloatProperty>(Anim->GetClass(), TEXT("Walkrun"));
		const auto* JumpY = FindFProperty<FFloatProperty>(Anim->GetClass(), TEXT("JumpWalkRun"));
		const auto* Saved = FindFProperty<FFloatProperty>(Anim->GetClass(), TEXT("BodyPositionSaved"));
		if (!TestTrue(Label + TEXT("jump states and inputs"), States
			&& Takeoff
			&& GroundY
			&& JumpY
			&& Saved)
			|| !TestFalse(Label + TEXT("takeoff blends on entry"), Takeoff->bSkipFirstUpdateTransition))
			return false;

		const auto Tick = [&]()
		{
			if (Movement->IsMovingOnGround() && Speed > Movement->GetMaxSpeed())
				Movement->UpdateSprintInput(FVector2D(0., 1.), FVector2D(0., 1.), true);
			Player->AddMovementInput(FVector::ForwardVector * (Speed / Movement->GetMaxSpeed()));
			Scene.Tick(Delta);
		};
		// Wait for the requested side of the evaluated stride instead of assuming a fixed period.
		float Balance = 0.f;
		int32 Approach = 0;
		for (; Approach < 3 * Hz; ++Approach)
		{
			Tick();
			Balance = FootSupport::ReadBalance([Anim](FName Name, float& Value) { return Anim->GetCurveValue(Name, Value); });
			if (Approach >= Hz && (bLeft ? -Balance : Balance) > 0.5f)
				break;
		}
		if (!TestTrue(Label + TEXT("moving support before takeoff"), Approach < 3 * Hz && Movement->IsMovingOnGround()
			&& States->GetCurrentStateName() == TEXT("Grounded")))
			return false;
		const float ExpectedGround = FMath::Max(0.f, (Speed / Loco->GetScaleRatio() - 150.f) / 150.f);
		const bool bRun = Speed > 150.f;
		const float ExpectedJump = bRun ? 1.f : 0.f;
		if (!TestEqual(Label + TEXT("approach speed"), Loco->GetSpeed(), Speed, 0.01f)
			|| !TestEqual(Label + TEXT("ground blend"), GroundY->GetPropertyValue_InContainer(Anim), ExpectedGround, 0.005f)
			|| !TestEqual(Label + TEXT("binary jump input on ground"), JumpY->GetPropertyValue_InContainer(Anim), ExpectedJump))
			return false;

		Player->Jump();
		bool bDescent = false, bLanding = false, bRecovered = false;
		bool bInactive = false, bResumed = false;
		TMap<FName, float> Clips;
		const auto Collect = [&Clips](const TArray<FAnimTickRecord>& Ticks)
		{
			for (const auto& TickRecord : Ticks)
				if (TickRecord.SourceAsset && TickRecord.EffectiveBlendWeight > 0.f)
					Clips.FindOrAdd(TickRecord.SourceAsset->GetFName()) += TickRecord.EffectiveBlendWeight;
		};
		for (int32 Frame = 0; Frame < 4 * Hz; ++Frame)
		{
			Tick();
			const float Binary = Loco->GetSpeed() / Loco->GetScaleRatio() > 150.f ? 1.f : 0.f;
			if (!TestEqual(Label + TEXT("binary jump input through recovery"), JumpY->GetPropertyValue_InContainer(Anim), Binary))
				return false;

			Clips.Reset();
			Collect(Anim->GetUngroupedActivePlayersRead());
			for (const auto& Group : Anim->GetSyncGroupMapRead())
				Collect(Group.Value.ActivePlayers);
			const FName State = States->GetCurrentStateName();
			const auto& Gait = Anim->GetGaitResult();
			if (Movement->IsFalling() && Anim->GetGaitTravel().Walk == 0.)
			{
				bInactive = true;
				TestTrue(Label + TEXT("no stale ground history in flight"), Anim->GetStride() == 0.f && Gait.PlayRate == 0.f);
			}
			if (bInactive && !bResumed && Gait.Target > 0.)
			{
				bResumed = true;
				TestTrue(Label + TEXT("moving ground players return on landing"), Movement->IsMovingOnGround());
				TestEqual(Label + TEXT("landing filters from zero"), double(Anim->GetStride()),
					Gait.Target * (1. - FMath::Exp2(-Delta / .06)), .0001);
			}
			if (Frame == 0)
			{
				Player->StopJumping();
				if (!TestTrue(Label + TEXT("immediate jump"), Movement->IsFalling() && Movement->Velocity.Z > 0. && State == TEXT("Jumped"))
					|| !TestEqual(Label + TEXT("saved last grounded balance"), Saved->GetPropertyValue_InContainer(Anim), Balance, 0.001f)
					|| !TestEqual(Label + TEXT("binary jump input at launch"), JumpY->GetPropertyValue_InContainer(Anim), ExpectedJump))
					return false;

				// The embedded jump graph uses four sequence players. X = -1 selects LF and +1 selects RF.
				const float WalkL = Clips.FindRef(TEXT("AS_Neutral_JumpWalk_LF"));
				const float WalkR = Clips.FindRef(TEXT("AS_Neutral_JumpWalk_RF"));
				const float RunL = Clips.FindRef(TEXT("AS_Neutral_JumpRun_LF"));
				const float RunR = Clips.FindRef(TEXT("AS_Neutral_JumpRun_RF"));
				const float Left = bRun ? RunL : WalkL;
				const float Right = bRun ? RunR : WalkR;
				if (!TestTrue(Label + TEXT("dominant takeoff clip"), bLeft ? Left > Right : Right > Left)
					|| !TestEqual(Label + TEXT("no other gait at takeoff"), bRun ? WalkL + WalkR : RunL + RunR, 0.f)
					|| !TestEqual(Label + TEXT("takeoff side blend"), (Right - Left) / (Right + Left), FMath::Clamp(Balance, -1.f, 1.f), 0.002f))
					return false;
				AddInfo(Label + FString::Printf(TEXT("approach %d frames, balance %.4f, walk LF/RF %.6f/%.6f, run LF/RF %.6f/%.6f"),
					Approach + 1, Balance, WalkL, WalkR, RunL, RunR));
			}
			if (Movement->IsFalling() && Movement->Velocity.Z < 0. && State == TEXT("Jumped"))
				bDescent |= Takeoff->GetCurrentStateName() == TEXT("Loop")
					&& (Clips.Contains(TEXT("AS_Neutral_FallLoop")) || Clips.Contains(TEXT("AS_Neutral_FallLoop_Fast")));
			if (bDescent && Movement->IsMovingOnGround() && State == TEXT("LandMovement"))
				bLanding |= Clips.Contains(TEXT("AS_Neutral_Land_Light_Additive")) || Clips.Contains(TEXT("AS_Neutral_Land_Heavy_Additive"));
			if (bLanding && State == TEXT("Grounded") && Anim->HasMovementPhase())
			{
				bRecovered = true;
				break;
			}
		}
		TestTrue(Label + TEXT("fall loop during descent"), bDescent);
		TestTrue(Label + TEXT("ground deactivates then resumes"), bInactive && bResumed);
		TestTrue(Label + TEXT("moving landing with additive clip"), bLanding);
		TestTrue(Label + TEXT("grounded cadence resumes"), bRecovered);
	}
	return !HasAnyErrors();
}
