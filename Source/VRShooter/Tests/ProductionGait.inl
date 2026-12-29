#include "XRTrackingSystemBase.h"

namespace ProductionGait
{
class FTrackedHead final : public FXRTrackingSystemBase
{
public:
	FTrackedHead() : FXRTrackingSystemBase(nullptr) {}
	FVector Head = FVector(0., 0., 174.);
	virtual FName GetSystemName() const override { return TEXT("ProductionGait"); }
	virtual int32 GetXRSystemFlags() const override { return 0; }
	virtual bool EnumerateTrackedDevices(TArray<int32>& Devices, EXRTrackedDeviceType Type) override
	{
		if (Type == EXRTrackedDeviceType::Any || Type == EXRTrackedDeviceType::HeadMountedDisplay)
			Devices.Add(HMDDeviceId);
		return !Devices.IsEmpty();
	}
	virtual bool GetCurrentPose(int32 DeviceId, FQuat& Orientation, FVector& Position) override
	{
		Orientation = FQuat::Identity;
		Position = Head;
		return DeviceId == HMDDeviceId;
	}
	virtual float GetWorldToMetersScale() const override { return 100.f; }
	virtual EHMDTrackingOrigin::Type GetTrackingOrigin() const override { return EHMDTrackingOrigin::Stage; }
	virtual bool IsHeadTrackingAllowed() const override { return false; }
	virtual void ResetOrientationAndPosition(float Yaw) override {}
};

struct FGaitWorld
{
	UWorld* World;
	ACharacter* Player;
	UBoxComponent* Ground;

	explicit FGaitWorld(UClass* PlayerClass, bool bVR)
	{
		const auto Init = UWorld::InitializationValues().CreatePhysicsScene(true).CreateNavigation(false).CreateAISystem(false);
		World = UWorld::CreateWorld(EWorldType::Game, false, MakeUniqueObjectName(GetTransientPackage(), UWorld::StaticClass()),
			nullptr, true, ERHIFeatureLevel::Num, &Init);
		GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
		World->InitializeActorsForPlay(FURL());
		Player = World->SpawnActor<ACharacter>(PlayerClass, FVector(0., bVR ? 0. : 600., 98.), FRotator::ZeroRotator);
		if (!Player)
			return;
		Ground = BodySupportFixture::AddBox(*Player, FVector(0., 0., -50.), FVector(5000., 5000., 50.), FRotator::ZeroRotator, ECC_Camera);
		APlayerController* Controller = World->SpawnActor<APlayerController>();
		Controller->SetAsLocalPlayerController();
		Controller->Possess(Player);
		World->BeginPlay();
		if (!Player->HasActorBegunPlay())
			Player->DispatchBeginPlay();
	}

	void Tick(float Delta)
	{
		++GFrameCounter;
		World->Tick(LEVELTICK_All, Delta);
	}

	// Short approach, climb, landing, descent and runout in the direction of input.
	void AddGradePair(FVector Direction, int32 Degrees = 20)
	{
		const double Rise = 180. * FMath::Tan(FMath::DegreesToRadians(double(Degrees)));
		const FVector Start = Player->GetActorLocation() * FVector(1., 1., 0.);
		const auto Add = [&](double Distance, double Pitch, double Width, double Height)
		{
			const FRotator Rotation(Pitch, Direction.Rotation().Yaw, 0.);
			const FVector Center = Start + Direction * Distance + FVector::UpVector * Height - Rotation.RotateVector(FVector::UpVector) * 10.;
			BodySupportFixture::AddBox(*Player, Center, FVector(Width / Rotation.Vector().Size2D(), 200., 10.), Rotation, ECC_Camera);
		};
		Add(290., Degrees, 90., Rise / 2.);
		Add(445., 0., 65., Rise);
		Add(600., -Degrees, 90., Rise / 2.);
	}

	~FGaitWorld()
	{
		World->DestroyWorld(false);
		GEngine->DestroyWorldContext(World);
	}
};

struct FStrideChecks
{
	TMap<FName, uint8> Windows;
	double MaxError = 0.;
	bool bFinite = true;

	void Inspect(ULocomotionAnimation& Anim, double Distance, double Grade)
	{
		const double Start = Distance < 490. ? 200. : 510.;
		const double Progress = Distance - Start;
		const uint8 Window = Grade > 19. ? (Progress < 40. ? 1 : Progress > 90. && Progress < 165. ? 2 : 0)
			: Grade == 0. && Progress >= 180. && Progress < 220. ? 4 : 0;
		const double Stride = Anim.GetStride();
		const auto InspectTicks = [&](const TArray<FAnimTickRecord>& Ticks)
		{
			for (const auto& Tick : Ticks)
			{
				const auto* Space = Cast<UBlendSpace>(Tick.SourceAsset);
				if (!Space || Space->GetBlendParameter(0).DisplayName != TEXT("Stride"))
					continue;
				const auto& Axis = Space->GetBlendParameter(0);
				if (Stride < Axis.Min || Stride > Axis.Max)
					continue;
				const auto* Filter = Tick.BlendSpace.BlendFilter;
				const double Input = Tick.BlendSpace.BlendSpacePositionX;
				if (!Filter || !FMath::IsFinite(Input) || !FMath::IsFinite(Stride) || !FMath::IsFinite(Filter->GetFilterLastOutput().X))
				{
					bFinite = false;
					continue;
				}
				MaxError = FMath::Max3(MaxError, FMath::Abs(Input - Stride), FMath::Abs(Filter->GetFilterLastOutput().X - Stride));
				Windows.FindOrAdd(Space->GetFName()) |= Window << (Start == 200. ? 0 : 3);
			}
		};
		for (const auto& Group : Anim.GetSyncGroupMapRead())
			InspectTicks(Group.Value.ActivePlayers);
		InspectTicks(Anim.GetUngroupedActivePlayersRead());
	}
};

// Toggle only the foot sweep channel. The capsule and camera keep their original floor.
struct FTraceCourse
{
	UBoxComponent* Low = nullptr;
	UBoxComponent* High = nullptr;
	UBoxComponent* Drop = nullptr;
	UBoxComponent* Below = nullptr;
	UBoxComponent* Overlap = nullptr;
	UBoxComponent* Visible[2] = {};

	void Build(FGaitWorld& Scene)
	{
		Scene.Ground->SetCollisionResponseToChannel(ECC_Visibility, ECR_Ignore);
		const auto Strip = [&](double Sign, double Top, double HalfZ = 3.)
		{
			const double Y = Scene.Player->GetActorLocation().Y + Sign * 55.;
			auto* Box = BodySupportFixture::AddBox(*Scene.Player, FVector(0., Y, Top - HalfZ),
				FVector(4500., 50., HalfZ), FRotator::ZeroRotator, ECC_Pawn);
			Box->SetCollisionResponseToAllChannels(ECR_Ignore);
			return Box;
		};
		Low = Strip(-1., 0.);
		High = Strip(1., 30.);
		Drop = Strip(-1., -36.);
		Below = Strip(1., -160.);
		Overlap = Strip(1., 115., 32.);
	}

	void Update(int32 Frame, int32 Hz)
	{
		UBoxComponent* Left = Low;
		UBoxComponent* Right = High;
		if (Frame == Hz / 2 || (Frame >= Hz && Frame < 2 * Hz))
			Right = nullptr;
		if (Frame >= 2 * Hz && Frame < 3 * Hz)
			Left = nullptr;
		if (Frame >= 3 * Hz && Frame < 4 * Hz)
			Left = Right = nullptr;
		if (Frame >= 4 * Hz && Frame < 4 * Hz + 8)
			(Frame % 2 ? Left : Right) = nullptr;
		if (Frame >= 5 * Hz && Frame < 6 * Hz)
			Left = Drop;
		if (Frame >= 7 * Hz && Frame < 7 * Hz + Hz / 2)
			Right = Below;
		if (Frame >= 8 * Hz && Frame < 8 * Hz + Hz / 2)
			Right = Overlap;
		for (int32 Side = 0; Side < 2; ++Side)
		{
			auto* Next = Side ? Right : Left;
			if (Next == Visible[Side])
				continue;
			if (Visible[Side])
				Visible[Side]->SetCollisionResponseToChannel(ECC_Visibility, ECR_Ignore);
			Visible[Side] = Next;
			if (Next)
				Next->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
		}
	}

	bool Matches(const FLegSweep& Foot, int32 Side) const
	{
		const auto* Box = Visible[Side];
		if (!Box || Box == Below)
			return !Foot.Hit.bBlockingHit && !Foot.Clearance.IsSet();
		if (Box == Overlap)
			return Foot.Hit.bStartPenetrating && !Foot.Clearance.IsSet();
		return Foot.Hit.GetComponent() == Box && Foot.Bottom.IsSet() && Foot.Clearance.IsSet();
	}
};

enum class ERoute { Pivot, Hill, Stairs, Ramp, Directions, Traces, GradePair, Step, Contour, Turns, Sprint, Lower, Restart, RampSprint };

struct FCase
{
	const TCHAR* Name;
	int32 Before, After, Takes;
	ERoute Route = ERoute::Pivot;
	int32 Pitch = 0;
};

static bool PrepareTerrain(FGaitWorld& Scene, const FCase& Scenario, FSupportTerrain& Terrain, float Delta, int32 Hz)
{
	if (Scenario.Route != ERoute::Ramp
		&& Scenario.Route != ERoute::RampSprint
		&& Scenario.Route != ERoute::Contour
		&& Scenario.Route != ERoute::Stairs
		&& Scenario.Route != ERoute::Hill)
		return true;
	Scene.Tick(Delta);
	const double Y = Scene.Player->GetActorLocation().Y;
	if (Scenario.Route == ERoute::Ramp || Scenario.Route == ERoute::Contour || Scenario.Route == ERoute::RampSprint)
	{
		const FVector Center(0., Y, 2000.);
		const FRotator Rotation = Scenario.Route == ERoute::Contour ? FRotator(0., 0., Scenario.Pitch) : FRotator(Scenario.Pitch, 0., 0.);
		const double HalfLength = Scenario.Route == ERoute::RampSprint ? 4000. : 2600.;
		BodySupportFixture::AddBox(*Scene.Player, Center, FVector(HalfLength, 300., 12.), Rotation, ECC_Camera);
		Scene.Player->SetActorLocation(Center + FVector::UpVector * 130., false, nullptr, ETeleportType::TeleportPhysics);
	}
	else
	{
		Terrain.bStairs = Scenario.Route == ERoute::Stairs;
		Terrain.bHill = !Terrain.bStairs;
		Terrain.bDown = Scenario.Pitch < 0;
		Terrain.Count = Terrain.bStairs ? 8 : 15;
		Terrain.Seed = 1;
		Terrain.SectionLength = 300.;
		Terrain.Depth = Terrain.bStairs ? FVector2D(40., 40.) : FVector2D(35., 60.);
		Terrain.Height = Terrain.bStairs ? FVector2D(16., 16.) : FVector2D(10., 27.);
		if (!Terrain.bStairs)
		{
			Terrain.Gap = {45., 120.};
			Terrain.Tilt = {-12., 12.};
		}
		if (!Terrain.Build(*Scene.Player, *Scene.Ground, Scenario.Before, Y, true))
			return false;
	}
	for (int32 Frame = 0; Frame < Hz; ++Frame)
		Scene.Tick(Delta);
	return true;
}

static FString MovementClock(const FAnimGroupInstance* Group)
{
	if (!Group || !Group->ActivePlayers.IsValidIndex(Group->GroupLeaderIndex))
		return TEXT(",None,None,None,None,-1,None,None,-1");
	const auto& Leader = Group->ActivePlayers[Group->GroupLeaderIndex];
	const UBlendSpace* Space = Cast<UBlendSpace>(Leader.SourceAsset);
	FName ClipName;
	if (Space && Leader.BlendSpace.BlendSampleDataCache && Group->bCanUseMarkerSync)
	{
		// UE chooses the first highest-weight marker sample in the leading player.
		float Best = 0.f;
		for (const auto& Sample : *Leader.BlendSpace.BlendSampleDataCache)
		{
			const auto* Clip = Space->GetBlendSample(Sample.SampleDataIndex).Animation.Get();
			if (Clip && Sample.GetClampedWeight() > Best && !Clip->AuthoredSyncMarkers.IsEmpty())
			{
				ClipName = Clip->GetFName();
				Best = Sample.GetClampedWeight();
			}
		}
	}
	FString Clock = FString::Printf(TEXT(",%s,%s"), *GetNameSafe(Space), *ClipName.ToString());
	if (!Group->bCanUseMarkerSync || !Group->MarkerTickContext.IsMarkerSyncEndValid())
		return Clock + TEXT(",None,None,-1,None,None,-1");
	for (const auto& Marker : {Group->MarkerTickContext.GetMarkerSyncStartPosition(), Group->MarkerTickContext.GetMarkerSyncEndPosition()})
		Clock.Appendf(TEXT(",%s,%s,%.9f"), *Marker.PreviousMarkerName.ToString(), *Marker.NextMarkerName.ToString(), Marker.PositionBetweenMarkers);
	return Clock;
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FProductionGaitTest, "VRShooter.Movement.BodyMesh.ProductionGait",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FProductionGaitTest::RunTest(const FString& Parameters)
{
	using namespace ProductionGait;
	if (!TestFalse(TEXT("Simulated gait requires -nohmd"), GEngine->XRSystem.IsValid()))
		return false;
	UClass* VR = LoadClass<AVRPlayer>(nullptr, TEXT("/Game/Player/BP_VRPlayer.BP_VRPlayer_C"));
	UClass* Flat = LoadClass<AFlatScreenPlayer>(nullptr, TEXT("/Game/Player/BP_FlatScreenPlayer.BP_FlatScreenPlayer_C"));
	const float Delta = BodyTestDeltaSeconds();
	const int32 Hz = FMath::RoundToInt(1.f / Delta);
	if (!TestTrue(TEXT("Gameplay profiles and supported rate"), VR && Flat && (Hz == 60 || Hz == 90)))
		return false;
	TGuardValue<uint64> FrameGuard(GFrameCounter, GFrameCounter);
	const bool bBenchCopies = FParse::Param(FCommandLine::Get(), TEXT("BenchStrideCopies"));
	const bool bTraceCourse = FParse::Param(FCommandLine::Get(), TEXT("LegTraceCourse"));
	FString Stage;
	const bool bCapture = FParse::Value(FCommandLine::Get(), TEXT("CPlusOut="), Stage);
	const bool bCheckCeiling = FParse::Param(FCommandLine::Get(), TEXT("CPlusCheckCeiling"));
	const bool bTraceCapture = !bCapture && bTraceCourse && FParse::Value(FCommandLine::Get(), TEXT("LegTraceOut="), Stage);
	const bool bRecording = bCapture || bTraceCapture;
	if (bRecording && !TestTrue(TEXT("Use a fresh gameplay stage name"), !Stage.IsEmpty()
		&& Stage == FPaths::GetCleanFilename(Stage)
		&& !Stage.Contains(TEXT(".."))
		&& !bBenchCopies
		&& (!bCapture || !bTraceCourse)))
		return false;
	const bool bBaseline = FParse::Param(FCommandLine::Get(), TEXT("ObstacleBaseline"));
	const FString Folder = bCapture ? FPaths::ProjectDir() / TEXT("Out/CPlusGait") / Stage
		: FPaths::ProjectDir() / (bTraceCourse ? TEXT("Out/LegTraceTransitions") : TEXT("Out/ObstacleLegIK"))
			/ (bTraceCapture ? Stage : FString(bBaseline ? TEXT("Before") : TEXT("After")));
	const FString File = Folder / FString::Printf(TEXT("%s%d.csv"), bBenchCopies ? TEXT("copies") : TEXT("game"), Hz);
	if (bRecording && !TestFalse(TEXT("Refusing to overwrite gameplay capture ") + File, FPaths::FileExists(File)))
		return false;
	TArray<FString> Rows;
	Rows.Add(TEXT("mode,hz,scenario,take,frame,side,input,vx,x,phase,scale,pelz,hit,hold,lift,cx,cy,cz,desiredz,aimz,ballx,bally,ballz,post,pre,reach,eye,")
		TEXT("grounded,applied,suspended,anchored,direct,used,aimx,aimy,controlshift,ground,releasez,pelvisadjust,pelvisrequest,")
		TEXT("clearance,surfacez,sweeps,grade,stride,y,vy,viewz,reachcm,crouch,rootz,orbitz,cameraz,collision"));
	if (bTraceCourse || bCapture)
		Rows.Last() += TEXT(",startpen,viewref,travel");
	if (bRecording)
		Rows.Last() += TEXT(",targetworldz,basez,bodyalpha");
	if (bCapture)
		Rows.Last() += TEXT(",leader,clip,startprev,startnext,startpos,endprev,endnext,endpos,walkrun,playrate,stand,animcrouch,cap,ceiling,z,")
			TEXT("feetinterp,pelvisinterp,split,limit,contact,prehipx,prehipy,prehipz,prekneex,prekneey,prekneez,preanklex,preankley,preanklez,")
			TEXT("preballx,prebally,preballz,hipx,hipy,hipz,kneex,kneey,kneez,anklex,ankley,anklez,")
			TEXT("previous,level,target,alpha,reset,achieved,requested,maximum,dt");
	TArray<FCase> Cases = {{TEXT("run"), 300, -300, 4}, {TEXT("walk"), 150, -150, 1},
		{TEXT("stop"), 300, 0, 1}, {TEXT("walkrun"), 150, 300, 1}, {TEXT("runwalk"), 300, 150, 1},
		{TEXT("hillRun"), 300, 300, 1, ERoute::Hill}, {TEXT("hillWalk"), 150, 150, 1, ERoute::Hill},
		{TEXT("up"), 300, 300, 1, ERoute::Ramp, 30}, {TEXT("down"), 300, 300, 1, ERoute::Ramp, -30},
		{TEXT("stairsUp"), 150, 150, 1, ERoute::Stairs, 1}, {TEXT("stairsDown"), 150, 150, 1, ERoute::Stairs, -1},
		{TEXT("directions"), 150, 150, 7, ERoute::Directions},
		{TEXT("traceIdle"), 0, 0, 1, ERoute::Traces}, {TEXT("traceWalk"), 150, 150, 1, ERoute::Traces},
		{TEXT("traceRun"), 300, 300, 1, ERoute::Traces}};
	if (bCapture)
		Cases.Append({{TEXT("grade35"), 300, 300, 1, ERoute::GradePair, 35},
			{TEXT("grade40"), 300, 300, 1, ERoute::GradePair, 40},
			{TEXT("gradeWalk"), 150, 150, 1, ERoute::GradePair, 40},
			{TEXT("step"), 300, 300, 1, ERoute::Step},
			{TEXT("contour"), 225, 225, 1, ERoute::Contour, 35},
			{TEXT("turns"), 225, 225, 1, ERoute::Turns},
			{TEXT("sprintReverse"), 450, -300, 1, ERoute::Sprint},
			{TEXT("sprintSmooth"), 450, -300, 1, ERoute::Sprint, 180},
			{TEXT("sprintStop"), 450, 0, 1, ERoute::Sprint},
			{TEXT("sprintCrouch"), 450, 450, 1, ERoute::Lower},
			{TEXT("equalCrouch"), 120, 120, 1, ERoute::Lower},
			// Append these controls after the original 128 passes. Filter on scenario in game{Hz}.csv.
			{TEXT("strideRestart"), 300, -300, 1, ERoute::Restart},
			{TEXT("strideSprint40"), 450, 450, 1, ERoute::RampSprint, 40}});
	FStrideChecks StrideChecks;
	for (const FCase& Scenario : Cases)
	for (bool bVR : {true, false})
	for (int32 Take = 0; Take < Scenario.Takes; ++Take)
	{
		const bool bTraces = Scenario.Route == ERoute::Traces;
		const bool bRampSprint = Scenario.Route == ERoute::RampSprint;
		const bool bRestart = Scenario.Route == ERoute::Restart;
		if ((bTraces && !bTraceCourse) || (bRampSprint && !bVR))
			continue;
		if (bBenchCopies && (Scenario.Route == ERoute::Directions
			|| Scenario.Route == ERoute::Stairs
			|| (Scenario.Route == ERoute::Ramp && (!bVR || Hz != 90))))
			continue;
		TSharedPtr<FTrackedHead, ESPMode::ThreadSafe> Head = bVR ? MakeShared<FTrackedHead, ESPMode::ThreadSafe>().ToSharedPtr() : nullptr;
		TGuardValue<TSharedPtr<IXRTrackingSystem, ESPMode::ThreadSafe>> XRGuard(GEngine->XRSystem, Head);
		FGaitWorld Scene(bVR ? VR : Flat, bVR);
		auto* Player = Scene.Player;
		if (!TestNotNull(TEXT("Spawn gameplay pawn"), Player))
			return false;
		auto* Movement = CastChecked<UPlayerMovementComponent>(Player->GetCharacterMovement());
		auto* IK = Player->FindComponentByClass<ULegsIKComponent>();
		auto* Mesh = Player->GetMesh();
		auto* Anim = Cast<ULocomotionAnimation>(Mesh->GetAnimInstance());
		auto* Locomotion = Player->FindComponentByClass<ULocomotionComponent>();
		const auto* Boom = bVR ? nullptr : Player->FindComponentByClass<UFlatCameraBoomComponent>();
		const auto* Camera = CastChecked<ABasicPlayer>(Player)->GetCamera();
		if (!TestTrue(TEXT("Gameplay camera"), Camera && (bVR || Boom)))
			return false;
		if (!TestTrue(TEXT("Gameplay solver and unmodified profiles"), IK && !IK->SlopeTrial && Anim && Locomotion
			&& BodySupportFixture::UsesTemplateRates(*Player)))
			return false;
		const UCurveFloat* Curve = nullptr;
		float Maximum = 0.f;
		TArray<const FFloatProperty*, TInlineAllocator<4>> GaitFields;
		if (bCapture)
		{
			const auto* CurveProperty = FindFProperty<FObjectProperty>(Anim->GetClass(), TEXT("SlopeStrideCurve"));
			Curve = CurveProperty ? Cast<UCurveFloat>(CurveProperty->GetObjectPropertyValue_InContainer(Anim)) : nullptr;
			if (!TestNotNull(TEXT("Saved slope curve"), Curve))
				return false;
			const auto* RateLimit = FindFProperty<FFloatProperty>(Anim->GetClass(), TEXT("MaxPlayRate"));
			if (!TestNotNull(TEXT("Ground playback limit"), RateLimit))
				return false;
			Maximum = RateLimit->GetPropertyValue_InContainer(Anim);
			TestEqual(TEXT("Saved maximum playback"), Maximum, 3.f);
			for (const TCHAR* Name : {TEXT("Walkrun"), TEXT("PlayRate"), TEXT("Stand"), TEXT("Crouch")})
			{
				const auto* Field = FindFProperty<FFloatProperty>(Anim->GetClass(), Name);
				if (!TestNotNull(Name, Field))
					return false;
				GaitFields.Add(Field);
			}
		}
		if (bTraces && !Scenario.Before)
			AddInfo(FString::Printf(TEXT("%s trace profile feet %g pelvis %g split %g reach %g"), bVR ? TEXT("VR") : TEXT("Flat"),
				IK->FeetInterpolationSpeed, IK->PelvisInterpolationSpeed, IK->MaximumFootHeightDifferencePercent, IK->MaximumLegIKReachPercent));
		if (!bVR && FMath::Max(Scenario.Before, Scenario.After) > Movement->MaxWalkSpeed)
			Movement->UpdateSprintInput(FVector2D(0., 1.), FVector2D(0., 1.), true);
		const bool bPivot = Scenario.Route == ERoute::Pivot;
		const bool bDirections = Scenario.Route == ERoute::Directions;
		const bool bPair = Scenario.Route == ERoute::GradePair;
		const bool bStep = Scenario.Route == ERoute::Step;
		const bool bLower = Scenario.Route == ERoute::Lower;
		const bool bSprint = bRampSprint || Scenario.Route == ERoute::Sprint || (bLower && Scenario.Before > Movement->MaxWalkSpeed);
		const bool bFirstTurn = bPivot && bVR && Hz == 90 && Scenario.Takes == 4 && !Take;
		// The archived test used transient Blend Spaces. Keep this diagnostic run separate from the saved assets.
		if (bBenchCopies)
		{
			FSlopeStrideProbe Probe;
			Probe.Anim = Anim;
			const auto* Binding = FindFProperty<FObjectProperty>(Anim->GetClass(), TEXT("BSForwardStanding"));
			auto* Source = Binding ? Cast<UBlendSpace>(Binding->GetObjectPropertyValue_InContainer(Anim)) : nullptr;
			if (!TestTrue(TEXT("Historical Stride copies"), Source && Probe.ConfigureStrideFilter(true) && Probe.ForwardSpace != Source))
				return false;
			if (bFirstTurn)
			{
				const auto* Before = Source->GetUniqueMarkerNames();
				const auto* Copy = Probe.ForwardSpace->GetUniqueMarkerNames();
				AddInfo(FString::Printf(TEXT("Unique forward sync markers in saved space %d and transient copy %d"),
					Before ? Before->Num() : 0, Copy ? Copy->Num() : 0));
			}
		}
		const FString Label = FString::Printf(TEXT("%s %s %d "), bVR ? TEXT("VR") : TEXT("Flat"), Scenario.Name, Take);
		const double Walkable = Movement->GetWalkableFloorAngle();
		FSupportTerrain Terrain;
		if (!PrepareTerrain(Scene, Scenario, Terrain, Delta, Hz))
		{
			AddError(Label + Terrain.Error);
			return false;
		}
		const FVector Spawn = Player->GetActorLocation();
		FTraceCourse Traces;
		if (bTraces)
			Traces.Build(Scene);
		const FVector Direction = bDirections ? FRotator(0., Take == 6 ? 90. : 60. * Take, 0.).Vector() : FVector::ForwardVector;
		if (bDirections)
			Scene.AddGradePair(Direction);
		if (bPair)
			Scene.AddGradePair(Direction, Scenario.Pitch);
		if (bStep)
			BodySupportFixture::AddBox(*Player, FVector(480., Spawn.Y, 15.), FVector(150., 300., 15.), FRotator::ZeroRotator, ECC_Camera);
		const int32 Warmup = bPivot ? 2 * Hz + Take * Hz / 5 : bDirections ? Hz : bPair || bStep ? Hz / 3 : 4 * Hz / 3;
		const int32 Budget = Terrain.EndX > 0. ? FMath::CeilToInt((Terrain.EndX / Scenario.Before * 3. + 5.) * Hz)
			: Hz * (bPivot ? 3 : bDirections ? 7 : bTraces ? 10 : bPair || bLower ? 6 : 4);
		double LastX = Spawn.X, LastPelvis = 0., LastKnee = 0.;
		double MaxEye = 0., MaxReach = 0., MaxXY = 0., MaxCrouch = 0., MaxRamp = 0.;
		double OrbitOffset = 0., MaxOrbitError = 0.;
		int32 Stalled = 0, Active = 0, BadSweeps = 0;
		bool bMatchedTurn = false;
		for (int32 Frame = -Warmup; Frame < Budget; ++Frame)
		{
			int32 Input = Frame < Hz ? Scenario.Before : Scenario.After;
			if (bRestart)
			{
				// Idle warm-up, recorded rest, forward, 100 ms of braking, restart, reverse and stop.
				Input = Frame < 2 * Hz ? Scenario.Before : Scenario.After;
				if (Frame < Hz / 10 || (Frame >= Hz && Frame < Hz + Hz / 10) || Frame >= 3 * Hz)
					Input = 0;
			}
			if (bTraces)
				Traces.Update(Frame, Hz);
			if (bDirections)
			{
				if (Head)
					Head->Head.Z = 174. - 38. * FMath::Clamp(FMath::Min(Frame, 6 * Hz - Frame) / double(Hz), 0., 1.);
				else if (!Frame && Movement->GetNavAgentPropertiesRef().bCanCrouch)
					Player->Crouch();
				else if (Frame == 5 * Hz && Movement->IsCrouching())
					Player->UnCrouch();
				if (Frame == 6 * Hz)
					IK->ResetLegInterpolation();
			}
			// Only the tracked pawn lowers its head. Flat is the standing control at its authored caps.
			if (bLower && Head)
				Head->Head.Z = 174. - 62. * FMath::Clamp(FMath::Min(Frame - Hz, 4 * Hz - Frame) / double(Hz), 0., 1.);
			if (bSprint)
			{
				const bool bTurn = Scenario.Route == ERoute::Sprint && Scenario.Pitch != 0;
				const double Yaw = Scenario.Pitch * FMath::Clamp(Frame / double(Hz) - 1., 0., 1.);
				const FVector Axis = bTurn ? FRotator(0., Yaw, 0.).Vector() : Direction * FMath::Sign(Input);
				const FVector2D Stick(Axis.Y, Axis.X);
				Movement->UpdateSprintInput(Stick, Stick, Frame < 0 || (bLower && Frame == 5 * Hz));
				Player->AddMovementInput(Axis);
			}
			else if (Scenario.Route == ERoute::Turns)
			{
				const double Yaw = Frame < Hz ? 0. : Frame < 2 * Hz ? 90. : Frame < 3 * Hz ? 45. : -135.;
				Player->AddMovementInput(FRotator(0., Yaw, 0.).Vector() * (Input / Movement->GetMaxSpeed()));
			}
			else if (!bPivot || Frame >= -4 * Hz / 3 - Take * Hz / 5)
				Player->AddMovementInput(Direction * (Input / Movement->GetMaxSpeed()));
			const int32 Solves = IK->GetLegSolveCount();
			const float Previous = Anim->GetStride();
			Scene.Tick(Delta);
			if (Frame < 0)
				continue;
			if (bSprint && Frame == 0)
				TestEqual(Label + TEXT("reached authored sprint speed"), Player->GetVelocity().Size2D(), double(Movement->MaxRunningSpeed), 0.01);
			const bool bCheckRestart = bSprint && bLower && bVR;
			if (bCheckRestart && Frame == 5 * Hz - 1)
				TestEqual(Label + TEXT("requires fresh sprint press"), Movement->GetMaxSpeed(), Movement->MaxWalkSpeed);
			if (bCheckRestart && Frame == 5 * Hz)
				TestEqual(Label + TEXT("fresh sprint press"), Movement->GetMaxSpeed(), Movement->MaxRunningSpeed);
			const bool bGrounded = Movement->IsMovingOnGround();
			if (IK->GetLegSolveCount() != Solves + 1 || ((bPivot || bRestart || bRampSprint) && !bGrounded))
			{
				AddError(FString::Printf(TEXT("Unexpected gait solve %s VR=%d take=%d frame=%d"), Scenario.Name, int32(bVR), Take, Frame));
				return false;
			}
			const auto* Group = Anim->GetSyncGroupMapRead().Find(TEXT("MovementSyncGroup"));
			const double Phase = Group && Group->ActivePlayers.IsValidIndex(Group->GroupLeaderIndex) ? Group->AnimLengthRatio : -1.;
			const double Pelvis = Mesh->GetSocketLocation(TEXT("pelvis")).Z;
			const auto* Pawn = Cast<AVRPlayer>(Player);
			double Travel = 0.;
			if ((bTraceCourse || bCapture) && Pawn)
			{
				const auto* Rig = Pawn->GetVRBodyMesh()->GetMeshBodyRig();
				if (!Rig || !Rig->GetBoundedViewHeight().IsSet())
				{
					AddError(Label + TEXT("missing VR centering"));
					return false;
				}
				Travel = *Rig->GetBoundedViewHeight() - Rig->GetUncenteredViewLocation().Z - Rig->GetAppliedTorsoZ();
			}
			const double RootZ = Mesh->GetSocketLocation(TEXT("root")).Z;
			// The arm stores the actual sweep origin before the temporary root offset is restored.
			const double OrbitZ = Boom ? Boom->PreviousArmOrigin.Z : 0.;
			if (Boom)
			{
				if (!Frame)
					OrbitOffset = OrbitZ - RootZ;
				MaxOrbitError = FMath::Max(MaxOrbitError, FMath::Abs(OrbitZ - RootZ - OrbitOffset));
			}
			const FVector EyeLocation = Pawn ? Camera->GetComponentLocation() : FVector::ZeroVector;
			const double Eye = Pawn ? (EyeLocation - Mesh->GetSocketLocation(Pawn->GetVRViewSocketName())).GetAbsMax() : 0.;
			MaxEye = FMath::Max(MaxEye, Eye);
			const FVector Position = Player->GetActorLocation();
			const double Grade = Locomotion->GetTravelSlope().Degrees.Get(-1.);
			if (bRestart)
			{
				if (Frame == Hz / 10 - 1 || Frame == Hz + Hz / 10 - 1 || Frame == Budget - 1)
					TestTrue(Label + TEXT("full stop"), Player->GetVelocity().IsNearlyZero());
				if (Frame == Hz / 10 || Frame == Hz + Hz / 10)
					TestTrue(Label + TEXT("forward acceleration from rest"), Player->GetVelocity().X > 0. && Player->GetVelocity().X < Input);
				if (Frame == Hz - 1 || Frame == 2 * Hz - 1 || Frame == 3 * Hz - 1)
					TestEqual(Label + TEXT("reached signed speed"), Player->GetVelocity().X, double(Input), 0.01);
			}
			if (bRampSprint && (!FMath::IsNearlyEqual(Grade, double(Scenario.Pitch), 0.01)
				|| !FMath::IsNearlyEqual(Player->GetVelocity().X, double(Scenario.Before), 0.01)))
			{
				AddError(Label + FString::Printf(TEXT("unexpected grade %.6f or forward speed %.6f at %d"), Grade, Player->GetVelocity().X, Frame));
				return false;
			}
			const double Ceiling = bCapture && Grade >= 0. ? Curve->GetFloatValue(Grade) : 1.;
			const auto& Request = Anim->GetGaitRequest();
			const auto& Result = Anim->GetGaitResult();
			if (bCapture && bCheckCeiling)
			{
				const double From = Anim->DidResetGait() ? 0. : Previous;
				const double Alpha = 1. - FMath::Exp2(-Delta / .06);
				const double Target = FMath::Min(Result.Level, Ceiling);
				const double Expected = From + (Target - From) * Alpha;
				const double Speed = Locomotion->GetSpeed() / Locomotion->GetScaleRatio();
				const double Distance = Anim->GetGaitTravel().Distance(Anim->GetStride(), GaitFields[0]->GetPropertyValue_InContainer(Anim));
				const double Rate = Distance > 0. ? Speed * (34. / 30.) / Distance : 0.;
				const double Applied = GaitFields[1]->GetPropertyValue_InContainer(Anim);
				if (!FMath::IsNearlyEqual(Request.PreviousX, From, 1.e-6)
					|| !FMath::IsNearlyEqual(Request.Alpha, Alpha, 1.e-6)
					|| !FMath::IsNearlyEqual(Result.Target, Target, 1.e-5)
					|| !FMath::IsNearlyEqual(Anim->GetStride(), Expected, 1.e-5)
					|| FMath::Abs(Anim->GetStride() - Target) > FMath::Abs(From - Target) + 1.e-6
					|| !FMath::IsNearlyEqual(Result.RequestedRate, Rate, 1.e-5)
					|| !FMath::IsNearlyEqual(Applied, FMath::Min(Rate, double(Maximum)), 1.e-5))
				{
					AddError(Label + FString::Printf(TEXT("frame %d from %.6f target %.6f grade bound %.6f stride %.6f expected %.6f rate %.6f requested %.6f"),
						Frame, From, Result.Target, Ceiling, Anim->GetStride(), Expected, Applied, Rate));
					return false;
				}
			}
			const double Crouch = Locomotion->GetHeightValue().CrouchDelta;
			MaxCrouch = FMath::Max(MaxCrouch, Crouch);
			if (bDirections)
				StrideChecks.Inspect(*Anim, (Position - Spawn) | Direction, Grade);
			if (Scenario.Route == ERoute::Ramp && bVR)
				MaxRamp = FMath::Max(MaxRamp, FMath::Abs(EyeLocation.Z - IK->GetLastViewSupportZ() - Head->Head.Z));
			if (bFirstTurn && Frame == 90)
			{
				TestEqual(TEXT("First reversal input velocity"), Player->GetVelocity().X, 223.911109, 0.001);
				TestEqual(TEXT("First reversal scale"), Mesh->GetComponentScale().Z, 174. / 168., 0.00001);
				bMatchedTurn = FMath::IsNearlyEqual(Phase, 0.824690402, 0.00001);
				AddInfo(FString::Printf(TEXT("First reversal phase %.9f, B 0.824690402"), Phase));
				if (Phase >= 0.)
					AddInfo(FString::Printf(TEXT("Marker sync available to reversal leader %d"), int32(Group->ActivePlayers[Group->GroupLeaderIndex].bCanUseMarkerSync)));
				if (bBenchCopies)
					TestTrue(TEXT("Historical reversal phase"), bMatchedTurn);
			}
			if (bFirstTurn && Frame == 126)
			{
				AddInfo(FString::Printf(TEXT("Frame 126 pelvis step %.6f cm"), FMath::Abs(Pelvis - LastPelvis)));
				if (bMatchedTurn)
					TestTrue(TEXT("Frame 126 pelvis step below 1 cm"), FMath::Abs(Pelvis - LastPelvis) < 1.);
			}
			LastPelvis = Pelvis;
			Active += IK->GetLastSweep(true).bMovingSolve;
			FString Clock;
			if (bCapture)
			{
				Clock = MovementClock(Group);
				for (const auto* Field : GaitFields)
					Clock.Appendf(TEXT(",%.9f"), Field->GetPropertyValue_InContainer(Anim));
				Clock.Appendf(TEXT(",%.9f,%.9f,%.9f,%.9f,%.9f,%.9f,%.9f"), Movement->GetMaxSpeed(), Ceiling, Position.Z,
					IK->FeetInterpolationSpeed, IK->PelvisInterpolationSpeed, IK->MaximumFootHeightDifferencePercent, IK->MaximumLegIKReachPercent);
			}
			for (int32 Side = 0; Side < 2; ++Side)
			{
				const auto& Foot = IK->GetLastSweep(Side == 0);
				if (bTraces && (!bGrounded || !Traces.Matches(Foot, Side) || Foot.bTerrainSuspended != (Traces.Visible[0] == Traces.Drop)))
				{
					AddError(Label + FString::Printf(TEXT("unexpected trace frame %d side %d start %s hit %s penetrating %d suspended %d"),
						Frame, Side, *Foot.Start.ToString(), *GetNameSafe(Foot.Hit.GetComponent()), Foot.Hit.bStartPenetrating, Foot.bTerrainSuspended));
					return false;
				}
				const FVector Ball = Mesh->GetSocketLocation(Side ? TEXT("ball_r") : TEXT("ball_l"));
				const FVector Hip = Mesh->GetSocketLocation(Side ? TEXT("thigh_r") : TEXT("thigh_l"));
				const FVector Knee = Mesh->GetSocketLocation(Side ? TEXT("calf_r") : TEXT("calf_l"));
				const FVector Ankle = Mesh->GetSocketLocation(Side ? TEXT("foot_r") : TEXT("foot_l"));
				const double Length = FVector::Dist(Hip, Knee) + FVector::Dist(Knee, Ankle);
				const double Reach = FVector::Dist(Hip, Ankle) / Length;
				const double ReachError = FVector::Dist(Hip, Ankle) - .99 * Length;
				const FVector Centered = Foot.AnkleTarget + (Foot.AnimatedBall - Foot.AnimatedAnkle);
				const double Post = SupportKneeBend(Hip, Knee, Ankle);
				if (bGrounded)
				{
					MaxReach = FMath::Max(MaxReach, ReachError);
					MaxXY = FMath::Max(MaxXY, FVector::Dist2D(Centered, Foot.ControlBall));
					BadSweeps += Foot.SweepCount != 1;
				}
				if (bFirstTurn && Side == 1)
				{
					if (Frame == 232)
					{
						AddInfo(FString::Printf(TEXT("Frame 232 right knee change %.6f degrees"), FMath::Abs(Post - LastKnee)));
						if (bMatchedTurn)
							TestTrue(TEXT("Frame 232 right knee change below 1 degree"), FMath::Abs(Post - LastKnee) < 1.);
					}
					LastKnee = Post;
				}
				Rows.Add(FString::Printf(TEXT("%s,%d,%s,%d,%d,%d,%d,%.9f,%.9f,%.9f,%.9f,%.9f,%d,%d,%.9f,%.9f,%.9f,%.9f,")
					TEXT("%.9f,%.9f,%.9f,%.9f,%.9f,%.9f,%.9f,%.9f,%.9f"),
					bVR ? TEXT("VR") : TEXT("Flat"), Hz, Scenario.Name, Take, Frame, Side, Input, Player->GetVelocity().X,
					Player->GetActorLocation().X, Phase, Mesh->GetComponentScale().Z, Pelvis, int32(Foot.Bottom.IsSet()),
					int32(Foot.bStance), Foot.Lift, Centered.X, Centered.Y, Centered.Z, Foot.RequestedZ, Foot.ControlBall.Z,
					Ball.X, Ball.Y, Ball.Z, Post,
					SupportKneeBend(Foot.AnimatedHip, Foot.AnimatedKnee, Foot.AnimatedAnkle), Reach, Eye));
				Rows.Last().Appendf(TEXT(",%d,%d,%d,%d,%.9f,%.9f,%.9f,%.9f,%.9f,%.9f,%.9f,%.9f,%.9f,%d,%.9f,%d,%.9f,%.9f,%.9f,%.9f,%.9f,%.9f,%.9f"),
					int32(bGrounded), int32(Foot.bMovingSolve), int32(Foot.bTerrainSuspended), int32(Foot.SupportAnkle.IsSet()),
					Foot.Direct, Foot.Shifted, Foot.ControlBall.X, Foot.ControlBall.Y, Foot.PelvisOffset, Foot.GroundZ, Foot.ReleaseZ,
					Foot.PelvisAdjust, Foot.PelvisRequest, int32(Foot.Clearance.IsSet()), Foot.Clearance.Get(0.), Foot.SweepCount,
					Grade, Anim->GetStride(), Position.Y, Player->GetVelocity().Y, EyeLocation.Z, ReachError, Crouch);
				Rows.Last().Appendf(TEXT(",%.9f,%.9f,%.9f,%d"), RootZ, OrbitZ, Boom ? Camera->GetComponentLocation().Z : 0.,
					int32(Boom && Boom->IsCollisionFixApplied()));
				if (bTraceCourse || bCapture)
					Rows.Last().Appendf(TEXT(",%d,%.9f,%.9f"), int32(Foot.Hit.bStartPenetrating), IK->GetLastViewSupportZ(), Travel);
				if (bRecording)
					Rows.Last().Appendf(TEXT(",%.9f,%.9f,%.9f"), Foot.TargetWorldZ, Mesh->GetComponentLocation().Z, Foot.BodyAlpha);
				if (bCapture)
				{
					Rows.Last() += Clock;
					Rows.Last().Appendf(TEXT(",%d"), int32(Foot.bAnimatedContact));
					for (const auto& Point : {Foot.AnimatedHip, Foot.AnimatedKnee, Foot.AnimatedAnkle, Foot.AnimatedBall, Hip, Knee, Ankle})
						Rows.Last().Appendf(TEXT(",%.9f,%.9f,%.9f"), Point.X, Point.Y, Point.Z);
					Rows.Last().Appendf(TEXT(",%.9f,%.9f,%.9f,%.9f,%d,%.9f,%.9f,%.9f,%.9f"),
						Request.PreviousX, Result.Level, Result.Target, Request.Alpha, int32(Anim->DidResetGait()),
						Result.Achieved, Result.RequestedRate, Maximum, Delta);
				}
			}
			if (Terrain.EndX <= 0.)
				continue;
			Stalled = Position.X <= LastX + UE_KINDA_SMALL_NUMBER ? Stalled + 1 : 0;
			LastX = Position.X;
			if (Position.X >= Terrain.EndX || Stalled >= Hz)
				break;
		}
		if (Terrain.EndX > 0. && LastX < Terrain.EndX)
		{
			AddInfo(FString::Printf(TEXT("%sblocked at X %.2f of %.2f"), *Label, LastX, Terrain.EndX));
			// The leading capsule edge meets the first 45 degree section before the center crosses the seam.
			const double DistanceToSeam = Terrain.EndX - 12. * Terrain.SectionLength - LastX;
			TestTrue(Label + TEXT("stopped at the steep grade"), Terrain.bHill && Stalled >= Hz
				&& FMath::Abs(DistanceToSeam) <= Player->GetCapsuleComponent()->GetScaledCapsuleRadius());
		}
		if (bTraces && !Scenario.Before)
			TestEqual(Label + TEXT("stationary solver"), Active, 0);
		else
			TestTrue(Label + TEXT("active moving solver"), Active > 0);
		TestEqual(Label + TEXT("walkable angle"), double(Movement->GetWalkableFloorAngle()), Walkable);
		TestEqual(Label + TEXT("one sweep per grounded foot"), BadSweeps, 0);
		TestTrue(Label + TEXT("centered XY"), MaxXY <= 0.001);
		TestTrue(Label + TEXT("grounded reach"), MaxReach <= 0.01);
		TestTrue(Label + TEXT("eye alignment"), MaxEye <= 0.02);
		if (Boom)
			TestTrue(Label + TEXT("camera orbit follows published root"), MaxOrbitError <= 0.02);
		if ((bDirections || bLower) && bVR)
			TestTrue(Label + TEXT("real crouching blend"), MaxCrouch > 0.1);
		if (Scenario.Route == ERoute::Ramp && bVR)
			TestTrue(Label + TEXT("stable ramp reference"), MaxRamp <= 0.1);
	}
	if (!bBenchCopies)
	{
		TestTrue(TEXT("C++ stride matches Blend Space input and output"), StrideChecks.bFinite && StrideChecks.MaxError <= 0.00001);
		TestEqual(TEXT("All locomotion Blend Spaces"), StrideChecks.Windows.Num(), 12);
		for (const auto& Pair : StrideChecks.Windows)
			TestEqual(Pair.Key.ToString() + TEXT(" grade entry, steady and exit uphill and downhill"), int32(Pair.Value), 63);
	}
	IFileManager::Get().MakeDirectory(*Folder, true);
	return TestTrue(TEXT("Gameplay gait saved"), FFileHelper::SaveStringArrayToFile(Rows, *File,
		FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM, &IFileManager::Get(), bRecording ? FILEWRITE_NoReplaceExisting : FILEWRITE_None));
}
