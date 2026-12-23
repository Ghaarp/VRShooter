#if WITH_DEV_AUTOMATION_TESTS

#include "PalmEdit.h"
#include "PalmPanels.h"
#include "PalmKeys.h"
#include "Animation/Palms/PalmAnimator.h"
#include "Animation/AnimData/AttributeIdentifier.h"
#include "Animation/BuiltInAttributeTypes.h"
#include "Animation/AnimData/IAnimationDataController.h"
#include "Animation/AnimData/IAnimationDataModel.h"
#include "Animation/AnimCurveTypes.h"
#include "Animation/Skeleton.h"
#include "Engine/SimpleConstructionScript.h"
#include "Engine/SCS_Node.h"
#include "Engine/SkeletalMesh.h"
#include "InputAction.h"
#include "InputMappingContext.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Misc/AutomationTest.h"
#include "PackageTools.h"
#include "ScopedTransaction.h"
#include "Player/VRPlayer.h"
#include "Tests/PalmPoseFixture.h"
#include "UObject/SavePackage.h"

namespace
{
FQuat Bend(double Degrees)
{
	return FQuat(FVector::ForwardVector, FMath::DegreesToRadians(Degrees));
}

UInteractionPointSocket* Example(bool Left)
{
	auto* BP = LoadObject<UBlueprint>(nullptr, TEXT("/Game/Items/Weapons/Colt/BP_SemiAutoRevoler.BP_SemiAutoRevoler"));
	if (BP && BP->SimpleConstructionScript)
		for (auto* Entry : BP->SimpleConstructionScript->GetAllNodes())
			if (Entry->GetVariableName() == (Left ? TEXT("GripHandleLeft") : TEXT("GripHandleRight")))
				return Cast<UInteractionPointSocket>(Entry->ComponentTemplate);
	return nullptr;
}

const FPalmChannel* IndexMotion(const UInteractionPointSocket* Socket)
{
	return Socket ? Socket->HandPose.Channels.FindByPredicate([](const FPalmChannel& C)
	{
		return C.Mode == EPalmSampling::SequenceTime && C.Fingers == (1 << int32(EPalmFinger::Index));
	}) : nullptr;
}

UAnimSequence* CurveClip(USkeletalMesh* PreviewMesh, int32 Frames, double Angle)
{
	auto* Seq = PalmKeys::Create(GetTransientPackage(), NAME_None, PreviewMesh, Frames, FFrameRate(24, 1));
	IAnimationDataController::FScopedBracket Scope(Seq->GetController(), FText::FromString("Test fixture"), false);
	for (int32 I : {4, 8, 12, 16})
		PalmKeys::Write(*Seq, Palm::Bone(true, I), 0, Bend(Angle), true);
	return Seq;
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FPalmChannels, "VRShooter.Palms.Channels",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FPalmChannels::RunTest(const FString&)
{
	auto* PreviewMesh = PalmFixture::LeftPreview();
	if (!TestNotNull(TEXT("Left preview mesh"), PreviewMesh))
		return false;
	FPalmPose Pose;
	Pose.BasePose = CurveClip(PreviewMesh, 1, 0);
	auto* Touch = CurveClip(PreviewMesh, 1, 10);
	auto* Motion = CurveClip(PreviewMesh, 20, 10);
	const FName Bone = Palm::Bone(true, 4);
	PalmKeys::Write(*Motion, Bone, 10, Bend(40), false);
	PalmKeys::Write(*Motion, Bone, 20, Bend(50), false);
	FPalmChannel C;
	C.Fingers = 2;
	C.InputAction = NewObject<UInputAction>();
	C.InputAction->ValueType = EInputActionValueType::Axis1D;
	C.TouchPose = Touch;
	C.Animation = Motion;
	Palm::FBinding Binding;
	Palm::FRotations Result;
	TArray<FString> Diagnostics;
	auto Check = [&](float P, float Contact, int32 Joint, double Angle)
	{
		Diagnostics.Reset();
		TestTrue(TEXT("Usable base"), Binding.Bind(Pose, PreviewMesh, true, &Diagnostics));
		TArray<Palm::FSignal> Values;
		Values.Init({P, Contact}, Pose.Channels.Num());
		TestTrue(TEXT("Evaluated"), Binding.Evaluate(Result, Values));
		TestTrue(FString::Printf(TEXT("Joint %d expects %.1f degrees at %.2f / %.2f, got %.2f"),
			Joint, Angle, P, Contact, FMath::RadiansToDegrees(Result.Local[Joint].GetAngle())),
			Result.Local[Joint].AngularDistance(Bend(Angle)) < 0.001);
	};
	Pose.Channels = {C};
	Check(.5f, 1, 4, 30);
	Check(.5f, .5f, 4, 15);
	Pose.Channels[0].TouchPose = nullptr;
	Check(.5f, 0, 4, 25);
	Pose.Channels[0].Mode = EPalmSampling::SequenceTime;
	Check(-.2f, 0, 4, 0);
	Check(0, 1, 4, 10);
	Check(.5f, 1, 4, 40);
	Check(1.2f, 1, 4, 50);
	Check(1, 1, 4, 50);
	Check(0, 1, 4, 10);
	Check(0, 0, 4, 0);

	C.Fingers = 4 | 8;
	C.TouchPose = nullptr;
	C.Animation = Touch;
	Pose.Channels = {C, C};
	Pose.Channels[1].Fingers = 8 | 16;
	Pose.Channels[1].Animation = CurveClip(PreviewMesh, 1, 50);
	for (int32 Order = 0; Order < 2; ++Order)
	{
		Check(1, 1, 8, 10);
		Check(1, 1, 12, 0);
		Check(1, 1, 16, 50);
		TestTrue(TEXT("Both duplicate claims identify ring"), Diagnostics.Num() == 2 && Diagnostics[0].Contains("Ring") && Diagnostics[1].Contains("Ring"));
		Pose.Channels.Swap(0, 1);
	}
	Pose.Channels[1].Fingers = 16;
	Check(.5f, 1, 8, 5);
	Check(.5f, 1, 16, 25);
	TestTrue(TEXT("Reused action is legal"), Diagnostics.IsEmpty());
	Pose.Channels[1].TouchAction = C.InputAction;
	Check(1, 1, 16, 0);
	Check(1, 1, 12, 10);
	TestEqual(TEXT("Invalid touch isolated"), Diagnostics.Num(), 1);
	Pose.Channels[1].TouchAction = nullptr;
	Pose.Channels[1].Animation = nullptr;
	Check(1, 1, 16, 0);
	TestEqual(TEXT("Missing animation"), Diagnostics.Num(), 1);
	Pose.Channels[1].Fingers = 0;
	Check(1, 1, 16, 0);
	TestEqual(TEXT("Empty mask"), Diagnostics.Num(), 1);
	C.InputAction->ValueType = EInputActionValueType::Axis2D;
	Check(1, 1, 8, 0);
	TestFalse(TEXT("Reject unrelated mesh"), Binding.Bind(Pose, NewObject<USkeletalMesh>(), true));
	TestFalse(TEXT("Reject wrong side tracks"), Binding.Bind(Pose, PreviewMesh, false));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FPalmBlend, "VRShooter.Palms.Transitions",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FPalmBlend::RunTest(const FString&)
{
	auto* Settings = NewObject<UPalmSettings>();
	Settings->LoadConfig();
	TestTrue(TEXT("Durations loaded"), Settings->InstantGripSeconds > 0 && Settings->ReleaseSeconds > 0
		&& Settings->ApproachSeconds > 0 && Settings->WithdrawSeconds > 0);
	const FString Profile = TEXT("/interaction_profiles/oculus/touch_controller");
	const FKey Keys[] = {EKeys::OculusTouch_Left_Thumbstick_Touch, EKeys::ValveIndex_Right_Thumbstick_Touch};
	TestTrue(TEXT("Supported sensor"), UPalmAnimator::HasStickTouch(Profile, true, Keys));
	TestFalse(TEXT("Other hand"), UPalmAnimator::HasStickTouch(Profile, false, Keys));
	TestTrue(TEXT("Profile switched"), UPalmAnimator::HasStickTouch(TEXT("/interaction_profiles/valve/index_controller"), false, Keys));
	TestFalse(TEXT("Removed binding"), UPalmAnimator::HasStickTouch(Profile, true, {}));
	TestFalse(TEXT("Different profile"), UPalmAnimator::HasStickTouch(TEXT("unsupported"), true, Keys));
	Palm::FTransition A, B;
	Palm::FFrame Free, Held;
	Free.Weight = Held.Weight = 1.f;
	Free.Pose.Local[4] = Bend(10);
	Held.Pose.Local[4] = Bend(30);
	A.Update(Free, {}, false, 0, 0, *Settings);
	A.Update(Free, Held, true, .5f, 0, *Settings);
	TestTrue(TEXT("Attachment progress"), A.Displayed.Pose.Local[4].AngularDistance(Bend(20)) < .001);
	Free.Pose.Local[4] = Bend(20);
	Held.Pose.Local[4] = Bend(60);
	A.Update(Free, Held, false, .5f, 0, *Settings);
	TestTrue(TEXT("Both samples remain live"), A.Displayed.Pose.Local[4].AngularDistance(Bend(40)) < .001);
	A.Update(Free, {}, true, 0, Settings->ReleaseSeconds / 2, *Settings);
	B.Update(Free, Held, true, 1, Settings->InstantGripSeconds, *Settings);
	TestTrue(TEXT("Simultaneous release and grip"), A.Displayed.Pose.Local[4].AngularDistance(Bend(30)) < .001
		&& B.Displayed.Pose.Local[4].AngularDistance(Bend(60)) < .001);
	Settings->InstantGripSeconds = 0;
	Settings->ReleaseSeconds = 0;
	A.Update(Free, Held, true, 1, 0, *Settings);
	TestTrue(TEXT("Zero duration pickup"), A.Displayed.Pose.Local[4].AngularDistance(Bend(60)) < .001);
	A.Update(Free, {}, true, 0, 0, *Settings);
	TestTrue(TEXT("Zero duration release"), A.Displayed.Pose.Local[4].AngularDistance(Bend(20)) < .001);
	return true;
}

static FString FixtureFolder()
{
	const FString Root = TEXT("/PalmFixtures/");
	const FString Directory = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir() / "Out/Palms/Fixtures/");
	// Validation runs on the tick following SavePackage and still needs the mount.
	if (!FPackageName::MountPointExists(Root))
	{
		IFileManager::Get().MakeDirectory(*Directory, true);
		FPackageName::RegisterMountPoint(Root, Directory);
		FCoreDelegates::OnEnginePreExit.AddLambda([Root, Directory] { FPackageName::UnRegisterMountPoint(Root, Directory); });
	}
	return Root + FGuid::NewGuid().ToString();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FPalmAuthoring, "VRShooter.Palms.Authoring",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FPalmAuthoring::RunTest(const FString&)
{
	const FString Prefix = FixtureFolder();
	auto* PreviewMesh = PalmFixture::LeftPreview();
	if (!TestNotNull(TEXT("Left preview mesh"), PreviewMesh))
		return false;
	const FName Bone = Palm::Bone(true, 4);
	const FAnimationCurveIdentifier Curve(TEXT("Fixture"), ERawCurveTrackTypes::RCT_Float);
	for (bool bStatic : {true, false})
	{
		const FString Path = Prefix + (bStatic ? TEXT("/Still") : TEXT("/Motion"));
		const FString Name = FPackageName::GetLongPackageAssetName(Path);
		const int32 End = bStatic ? 1 : 20;
		auto* Clip = PalmKeys::Create(CreatePackage(*Path), *Name, PreviewMesh, End, FFrameRate(24, 1));
		Clip->SetFlags(RF_Public | RF_Standalone);
		auto& Controller = Clip->GetController();
		Controller.AddCurve(Curve, 4, false);
		Controller.SetCurveKey(Curve, FRichCurveKey(0, 3), false);
		Clip->Notifies.AddDefaulted_GetRef().NotifyName = TEXT("Keep");
		const FName Other = Palm::Bone(true, 8);
		const FName Constant = Palm::Bone(true, 5);
		PalmKeys::Write(*Clip, Other, 0, Bend(16), true);
		PalmKeys::Write(*Clip, Constant, 0, Bend(12), true);
		TArray<FTransform> Before;
		for (int32 I = 0; I <= End; ++I)
			Before.Add(FTransform(Bend(I), FVector(1., I, 2.), FVector(1., 1., 1.1)));
		PalmKeys::Update(*Clip, Bone, Before, false);
		TestTrue(TEXT("Set key"), PalmKeys::Write(*Clip, Bone, End / 2, Bend(40), bStatic));
		if (!bStatic)
		{
			PalmKeys::Write(*Clip, Constant, 10, Bend(15), false);
			PalmKeys::Write(*Clip, Bone, 0, Bend(10), false);
			PalmKeys::Write(*Clip, Bone, End, Bend(50), false);
		}
		if (!TestTrue(TEXT("Saved fixture"), PalmKeys::Save(*Clip)))
			return false;
		if (!TestTrue(TEXT("Fixture unloaded"), UPackageTools::UnloadPackages({Clip->GetOutermost()})))
			return false;
		Clip = LoadObject<UAnimSequence>(nullptr, *(Path + "." + Name));
		if (!TestNotNull(TEXT("Reopened animation"), Clip))
			return false;
		const auto* Model = Clip->GetDataModel();
		TestTrue(TEXT("Timing preserved"), Model->GetNumberOfFrames() == End && Model->GetFrameRate() == FFrameRate(24, 1));
		TestTrue(TEXT("Notify preserved"), Clip->Notifies.Num() == 1 && Clip->Notifies[0].NotifyName == TEXT("Keep"));
		TestTrue(TEXT("Curve preserved"), Model->FindFloatCurve(Curve) && Model->FindFloatCurve(Curve)->FloatCurve.Eval(0) == 3.f);
		TArray<FTransform> After;
		Model->GetBoneTrackTransforms(Bone, After);
		Palm::FClip Sampler;
		TestTrue(TEXT("Bind saved clip"), Sampler.Bind(Clip, PreviewMesh, true, Palm::All));
		for (int32 I = 0; I <= End; ++I)
		{
			Palm::FRotations Pose;
			Sampler.Sample(Pose, double(I) / End);
			const double Expected = bStatic || I == 10 ? 40 : I == 0 ? 10 : I == End ? 50 : I;
			TestTrue(TEXT("Only keyed samples changed"), Pose.Local[4].AngularDistance(Bend(Expected)) < .001);
			TestTrue(TEXT("Constant track expanded"), Pose.Local[5].AngularDistance(Bend(I == 10 ? 15 : 12)) < .001);
			TestTrue(TEXT("Middle preserved"), Pose.Local[8].AngularDistance(Bend(16)) < .001);
			TestTrue(TEXT("Scale and translation preserved"), After.IsValidIndex(I)
				&& After[I].GetTranslation().Equals(Before[I].GetTranslation(), .001)
				&& After[I].GetScale3D().Equals(Before[I].GetScale3D(), .001));
		}
		Palm::FRotations Half;
		Sampler.Sample(Half, .5);
		TestTrue(TEXT("Half pressure after reload"), Half.Local[4].AngularDistance(Bend(40)) < .001);
		if (bStatic)
			continue;
		auto* Socket = Example(true);
		if (!TestTrue(TEXT("Frame-local socket"), Socket && Socket->HandPose.Channels.Num() == 1))
			return false;
		TGuardValue<TObjectPtr<UAnimSequence>> Guard(Socket->HandPose.Channels[0].Animation, Clip);
		FPreviewScene Scene(FPreviewScene::ConstructionValues().ShouldSimulatePhysics(false).SetTransactional(false));
		FPalmEdit Edit;
		if (!TestTrue(TEXT("Open imported motion"), Edit.Identify(Socket) && Edit.Assemble(Scene)
			&& Edit.Select(0, false) && !Edit.bInterpolate && !Edit.Changed()))
			return false;
		TestTrue(TEXT("Frame 12 time"), Edit.Working->GetDataModel()->GetFrameRate().AsSeconds(12) == .5);
		TestTrue(TEXT("Imported length is read only"), Edit.TargetIntervals == 20 && !Edit.ResizeIssue.IsEmpty()
			&& !Edit.Resize(40, FPalmEdit::EResize::Rescale) && !Edit.Changed());
		for (int32 Joint : {4, 5, 6})
		{
			Edit.Move(Joint, 10);
			const FQuat Initial = Edit.Rotation();
			Edit.Key(Bend(58));
			Edit.Key(Bend(66));
			for (int32 I : {0, 9, 11, 20})
			{
				Edit.Move(Joint, I);
				const FQuat Expected = Joint == 4 ? After[I].GetRotation() : Joint == 5 ? Bend(12) : Initial;
				TestTrue(TEXT("Frame-local neighbors"), Edit.Rotation().AngularDistance(Expected) < .001);
			}
			TestTrue(TEXT("Delete restores edited sample"), Edit.Move(Joint, 10) && Edit.DeleteKey()
				&& Edit.Rotation().AngularDistance(Initial) < .001);
		}
		TestFalse(TEXT("Removed inherited track"), Edit.Working->GetDataModel()->IsValidBoneTrackName(Edit.Bone()));
		Socket->HandPose.Channels[0].Animation = nullptr;
		if (!TestTrue(TEXT("New hand motion"), Edit.Select(0, false) && Edit.ResizeIssue.IsEmpty()))
			return false;
		auto Refuse = [&]
		{
			TestTrue(TEXT("Unsupported content stays intact"), !Edit.Resize(10, FPalmEdit::EResize::Extend)
				&& !Edit.Status.IsEmpty() && !Edit.Changed() && Edit.LastFrame() == 1);
		};
		Edit.Working->Notifies.AddDefaulted();
		Refuse();
		Edit.Working->Notifies.Reset();
		Edit.Working->AuthoredSyncMarkers.AddDefaulted();
		Refuse();
		Edit.Working->AuthoredSyncMarkers.Reset();
		const FAnimationAttributeIdentifier Attribute(TEXT("Grip"), PreviewMesh->GetSkeleton()->GetReferenceSkeleton().FindBoneIndex(Bone),
			Bone, FFloatAnimationAttribute::StaticStruct());
		TestTrue(TEXT("Add timed attribute"), Edit.Working->GetController().AddAttribute(Attribute, false));
		Refuse();
		Edit.Select(0, false);
		Edit.Working->GetController().AddCurve(Curve, 0, false);
		Refuse();
		Edit.Select(0, false);
		PalmKeys::Write(*Edit.Working, Palm::Bone(true, 8), 0, Bend(20), true);
		Refuse();
		Edit.Select(0, false);
		TArray<FTransform> Moving;
		Edit.Working->GetDataModel()->GetBoneTrackTransforms(Edit.Bone(), Moving);
		const auto First = Moving[0];
		Moving.Init(First, 2);
		Moving[1].AddToTranslation(FVector::OneVector);
		PalmKeys::Update(*Edit.Working, Edit.Bone(), Moving, false);
		Refuse();
		Moving[1] = First;
		Moving[1].SetScale3D(FVector(1., 1., 1.5));
		PalmKeys::Update(*Edit.Working, Edit.Bone(), Moving, false);
		Refuse();
		TestTrue(TEXT("Static pose keeps one position"), Edit.Select(INDEX_NONE, false)
			&& !Edit.Resize(10, FPalmEdit::EResize::Extend) && Edit.End() == 0);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FPalmTimelineTest, "VRShooter.Palms.Timeline",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FPalmTimelineTest::RunTest(const FString&)
{
	for (const bool Left : {true, false})
	{
		auto* Socket = Example(Left);
		const auto* Motion = IndexMotion(Socket);
		if (!TestNotNull(TEXT("Timeline index motion"), Motion))
			return false;
		FPalmPose Temporary;
		Temporary.Channels.Add(*Motion);
		Temporary.BasePose = PalmFixture::Clip(Socket->GetSkeletalMeshAsset(), Left, Palm::All, .4, .4);
		Temporary.Channels[0].Animation = nullptr;
		TGuardValue<FPalmPose> Guard(Socket->HandPose, Temporary);
		FPreviewScene Scene(FPreviewScene::ConstructionValues().ShouldSimulatePhysics(false).SetTransactional(false));
		FPalmEdit Edit;
		if (!TestTrue(TEXT("New time-driven channel"), Edit.Identify(Socket) && Edit.Assemble(Scene)
			&& Edit.Select(0, false) && Edit.End() == 1 && Edit.Move(4, 1)))
			return false;
		if (!TestTrue(TEXT("New motion"), Edit.Rebuild(20) && Edit.Move(4, 10)))
			return false;
		const FQuat Seed = Edit.Rotation();
		const auto Wrist = Edit.Hand->GetSocketTransform(Left ? TEXT("hand_l") : TEXT("hand_r"));
		Edit.Rotate(Seed * Bend(15));
		Edit.Rotate(Seed);
		TestTrue(TEXT("Returning to initial angle adds no key"), Edit.Move(4, 9) && !Edit.Changed() && Edit.Move(4, 10));
		Edit.Rotate(Seed * Bend(60));
		TestFalse(TEXT("Masked joint refused"), Edit.Move(8, 10));
		TestFalse(TEXT("Invalid frame refused"), Edit.Move(4, 21));
		TestTrue(TEXT("Pending retained"), Edit.Pending && Edit.Joint == 4 && Edit.Frame == 10);
		TestTrue(TEXT("Key on joint change"), Edit.Move(5, 10) && Edit.History.Num() == 1);
		Edit.Rotate(Edit.Rotation() * Bend(15));
		TestTrue(TEXT("Key on frame change"), Edit.Move(5, 11) && Edit.History.Num() == 2);
		TestTrue(TEXT("No key on arrival"), !Edit.HasKey());
		TestTrue(TEXT("Seek second key"), Edit.Move(5, 10) && Edit.HasKey() && Edit.DeleteKey());
		TestTrue(TEXT("Other key survives"), Edit.Move(4, 10) && Edit.HasKey());
		Edit.Undo();
		TestTrue(TEXT("Undo restores other joint"), Edit.Move(5, 10) && Edit.HasKey());
		for (int32 I : {0, 5, 10, 15, 20})
		{
			Edit.Move(4, I);
			const double Angle = 6. * (10 - FMath::Abs(I - 10));
			TestTrue(TEXT("Key interpolation"), Edit.Rotation().AngularDistance(Seed * Bend(Angle)) < .001);
			TestEqual(TEXT("Only one explicit marker"), Edit.HasKey(), I == 10);
		}
		TestEqual(TEXT("Scrubbing leaves history alone"), Edit.History.Num(), 2);
		Edit.Move(4, 10);
		Edit.Key(Seed * Bend(75));
		TestEqual(TEXT("Replacement is unique"), Edit.Tracks.FindChecked(Edit.Bone()).Previous.Num(), 1);
		Edit.Undo();
		TestTrue(TEXT("Undo restores prior key"), Edit.Rotation().AngularDistance(Seed * Bend(60)) < .001);
		Edit.Rotate(Seed * Bend(35));
		Edit.Undo();
		TestTrue(TEXT("Undo pending keeps marker"), Edit.HasKey() && Edit.Rotation().AngularDistance(Seed * Bend(60)) < .001);
		Edit.Values[0].Pressure = .5f;
		TestTrue(TEXT("Preview at half"), Edit.Preview(true) && Edit.Rotation().AngularDistance(Seed * Bend(60)) < .001);
		TestFalse(TEXT("Preview cannot seek"), Edit.Move(4, 0));
		TestFalse(TEXT("Preview cannot delete"), Edit.DeleteKey());
		TestTrue(TEXT("Preview cannot resize"), !Edit.Resize(40, FPalmEdit::EResize::Rescale) && Edit.End() == 20);
		TestTrue(TEXT("Return to selected frame"), Edit.Preview(false) && Edit.Frame == 10 && Edit.Joint == 4);
		for (int32 I : {0, 20})
		{
			Edit.Move(4, I);
			TestTrue(TEXT("Explicit endpoint"), Edit.Key(Seed * Bend(30)) && Edit.HasKey());
			TestTrue(TEXT("Delete endpoint restores seed"), Edit.DeleteKey() && Edit.Rotation().AngularDistance(Seed) < .001);
		}
		TestTrue(TEXT("Remove final marker"), Edit.Move(4, 10) && Edit.DeleteKey() && !Edit.DeleteKey());
		for (int32 I : {0, 5, 10, 15, 20})
			TestTrue(TEXT("Seed restored"), Edit.Move(4, I) && Edit.Rotation().AngularDistance(Seed) < .001);
		TestTrue(TEXT("Pin unchanged value"), Edit.Key(Edit.Rotation()) && Edit.HasKey());
		TestTrue(TEXT("Wrist fixed"), Edit.Hand->GetSocketTransform(Left ? TEXT("hand_l") : TEXT("hand_r")).Equals(Wrist));
		TestTrue(TEXT("Discard restores original target"), Edit.Select(0, false) && !Edit.Changed() && !Edit.HasKey());
		using EResize = FPalmEdit::EResize;
		Edit.Move(4, 0);
		Edit.Key(Seed);
		Edit.Move(4, 1);
		Edit.Rotate(Seed * Bend(60));
		if (!TestTrue(TEXT("Stretch pending end"), Edit.Resize(20, EResize::Rescale)))
			return false;
		TestTrue(TEXT("Mapped markers and cursor"), Edit.Frame == 20 && Edit.HasKey() && Edit.History.Num() == 2);
		Edit.Move(4, 10);
		TestTrue(TEXT("Stretched midpoint"), Edit.Rotation().AngularDistance(Seed * Bend(30)) < .001);
		Edit.Values[0].Pressure = .5f;
		Edit.Preview(true);
		TestTrue(TEXT("Pressure maps full span"), Edit.Rotation().AngularDistance(Seed * Bend(30)) < .001);
		Edit.Preview(false);
		Edit.Undo();
		TestTrue(TEXT("Undo restores pending at prior frame"), Edit.Frame == 1 && Edit.End() == 1
			&& Edit.Pending && Edit.Rotation().AngularDistance(Seed * Bend(60)) < .001);
		Edit.Undo();
		Edit.Undo();
		TestFalse(TEXT("Earlier history still works"), Edit.Changed());
		for (int32 N : {0, 1, MAX_int32})
			TestTrue(TEXT("Refuse ineffective or unsafe sizes"), !Edit.Resize(N, EResize::Rescale) && !Edit.Changed());
		Edit.Resize(10, EResize::Extend);
		Edit.Move(4, 5);
		Edit.Key(Seed * Bend(60));
		Edit.Move(5, 10);
		Edit.Key(Bend(35));
		if (!TestTrue(TEXT("Extend two different ends"), Edit.Resize(20, EResize::Extend)))
			return false;
		TestTrue(TEXT("Cursor unchanged"), Edit.Joint == 5 && Edit.Frame == 10 && Edit.HasKey());
		for (int32 I = 0; I <= 20; ++I)
		{
			Edit.Move(4, I);
			const double Angle = 12. * FMath::Max(0, 5 - FMath::Abs(I - 5));
			TestTrue(TEXT("Old return and hold"), Edit.Rotation().AngularDistance(Seed * Bend(Angle)) < .001 && Edit.HasKey() == (I == 5));
			if (I >= 10)
				TestTrue(TEXT("Keyed end held"), Edit.Move(5, I) && Edit.Rotation().AngularDistance(Bend(35)) < .001 && Edit.HasKey() == (I == 10));
		}
		TestTrue(TEXT("Restore held end"), Edit.Key(Bend(55)) && Edit.DeleteKey() && Edit.Rotation().AngularDistance(Bend(35)) < .001);
		Edit.Move(5, 6);
		Edit.Key(Bend(15));
		Edit.Move(4, 5);
		TestTrue(TEXT("Shorten with shared frame"), Edit.Resize(10, EResize::Rescale)
			&& Edit.Frame == 3 && Edit.HasKey() && Edit.Move(5, 3) && Edit.HasKey());
		Edit.Select(0, false);
		Edit.Resize(20, EResize::Extend);
		Edit.Move(4, 2);
		Edit.Key(Bend(25));
		Edit.Move(4, 3);
		Edit.Rotate(Bend(50));
		const auto ModelId = Edit.Working->GetDataModel()->GenerateGuid();
		TestTrue(TEXT("Short Extend rejected"), !Edit.Resize(8, EResize::Extend));
		TestTrue(TEXT("Collision identified"), !Edit.Resize(8, EResize::Rescale)
			&& Edit.Status.Contains(Edit.Bone().ToString()) && Edit.Status.Contains(TEXT("2 and 3")));
		TestTrue(TEXT("Atomic failure"), Edit.Pending && Edit.Frame == 3 && Edit.History.Num() == 2
			&& Edit.Working->GetDataModel()->GenerateGuid() == ModelId);
		TestTrue(TEXT("Discard resize"), Edit.Select(0, false) && Edit.End() == 1 && !Edit.Changed());
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FPalmSocketAsset, "VRShooter.Palms.SocketAsset",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FPalmSocketAsset::RunTest(const FString&)
{
	const FString Folder = FixtureFolder();
	const FString File = Folder + "/BP_GripFixture";
	auto* Package = CreatePackage(*File);
	auto* BP = FKismetEditorUtilities::CreateBlueprint(AActor::StaticClass(), Package, TEXT("BP_GripFixture"), BPTYPE_Normal);
	auto* SCS = BP->SimpleConstructionScript.Get();
	auto* Root = SCS->CreateNode(USceneComponent::StaticClass(), TEXT("FixtureRoot"));
	SCS->AddNode(Root);
	auto* Parent = SCS->CreateNode(USceneComponent::StaticClass(), TEXT("RotatedParent"));
	Root->AddChildNode(Parent);
	const FTransform ParentTransform(FRotator(20., 45., 30.), FVector(8., 2., 4.), FVector(1.3, .9, 1.1));
	CastChecked<USceneComponent>(Parent->ComponentTemplate)->SetRelativeTransform(ParentTransform);
	const auto* Source = Example(true);
	const auto* LeftMotion = IndexMotion(Source);
	if (!TestTrue(TEXT("Paired source"), LeftMotion && Source->GetSkeletalMeshAsset()))
		return false;
	auto* Preview = Source->GetSkeletalMeshAsset();
	FPalmPose ExamplePose;
	ExamplePose.Channels.Add(*LeftMotion);
	PalmFixture::Populate(ExamplePose, Preview, true, true);
	auto MakeSocket = [&](const TCHAR* Name, double X)
	{
		auto* Entry = SCS->CreateNode(UInteractionPointSocket::StaticClass(), Name);
		auto* S = CastChecked<UInteractionPointSocket>(Entry->ComponentTemplate);
		Parent->AddChildNode(Entry);
		S->SetRelativeLocation(FVector(X, 6., 3.));
		S->SetSkeletalMeshAsset(Preview);
		S->SetHand(InteractablePointHand::Left);
		S->HandPose = ExamplePose;
		return S;
	};
	auto* Basic = MakeSocket(TEXT("Basic"), -12.);
	Basic->HandPose.Channels.Reset();
	auto* Dynamic = MakeSocket(TEXT("Dynamic"), 18.);
	auto* Motion = MakeSocket(TEXT("Timeline"), 6.);
	Motion->HandPose.Channels[0].Animation = nullptr;
	auto* Retimed = MakeSocket(TEXT("Retimed"), 11.);
	Retimed->HandPose.Channels[0].Animation = nullptr;
	auto* Right = MakeSocket(TEXT("GripHandleRight"), 24.);
	auto* RightSource = Example(false);
	const auto* RightMotion = IndexMotion(RightSource);
	if (!TestTrue(TEXT("Right source"), RightMotion && RightSource->GetSkeletalMeshAsset()))
		return false;
	Right->SetHand(InteractablePointHand::Right);
	Right->SetSkeletalMeshAsset(RightSource->GetSkeletalMeshAsset());
	Right->HandPose.Channels[0] = *RightMotion;
	Right->HandPose.BasePose = nullptr;
	Right->HandPose.Channels[0].Animation = nullptr;
	const auto Original = ExamplePose.Channels[0];
	if (!TestTrue(TEXT("Fixture clips"), ExamplePose.BasePose && Original.Animation && Original.Animation->GetDataModel()))
		return false;
	const auto OriginalData = Original.Animation->GetDataModel()->GenerateGuid();
	FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(BP);
	FKismetEditorUtilities::CompileBlueprint(BP);
	const FString Copy = Folder + "/AS_Copy";
	FGuid BasicId, DynamicId, MotionId, RightId, RetimedId;
	FQuat Seed, OldStart, RightSeed;
	{
		FPreviewScene Scene(FPreviewScene::ConstructionValues().ShouldSimulatePhysics(false).SetTransactional(false));
		FPalmEdit Edit, Other;
		if (!TestTrue(TEXT("Two sockets identified"), Edit.Identify(Dynamic) && Other.Identify(Basic) && Edit.NodeId != Other.NodeId))
			return false;
		BasicId = Other.NodeId;
		DynamicId = Edit.NodeId;
		if (!TestTrue(TEXT("Isolated scene"), Edit.Assemble(Scene) && Edit.Select(0, false)))
			return false;
		const FTransform Frame = Edit.Hand->GetSocketTransform(TEXT("hand_l"));
		const FTransform Pivot = Dynamic->GetRelativeTransform() * ParentTransform;
		const auto* Offset = CastChecked<UPalmPreviewPlacement>(Preview->GetAssetUserDataOfClass(UPalmPreviewPlacement::StaticClass()));
		TestTrue(TEXT("Scaled parent and left offset"), Edit.Hand->GetComponentTransform().Equals(Offset->MeshToWorld(Pivot), .0001));
		Edit.Joint = 4;
		Edit.Display();
		OldStart = Edit.Rotation();
		TestTrue(TEXT("Transient update refused"), Edit.Key(Bend(15)) && !Edit.Commit(FString()));
		TestTrue(TEXT("Failed update restored original"), OriginalData == Original.Animation->GetDataModel()->GenerateGuid()
			&& !UPalmKeyData::Find(Original.Animation) && Edit.Socket()->HandPose.Channels[0].Animation == Original.Animation);
		Edit.Undo();
		Edit.Frame = Edit.LastFrame();
		TestTrue(TEXT("Edited only working copy"), Edit.Key(Bend(65)));
		if (!TestTrue(TEXT("Bind copy"), Edit.Commit(Copy)))
		{
			AddError(Edit.Status);
			return false;
		}
		TestTrue(TEXT("Other socket keeps shared base"), Other.Socket()->HandPose.BasePose == ExamplePose.BasePose);
		TestTrue(TEXT("Original preserved"), OriginalData == Original.Animation->GetDataModel()->GenerateGuid());
		TestTrue(TEXT("Existing copy cannot be replaced by Save As"), !Edit.Commit(Copy)
			&& Edit.Socket()->HandPose.Channels[0].Animation == Edit.Original.Get() && !Edit.Changed());
		FPalmEdit NewMotion;
		if (!TestTrue(TEXT("Motion editor"), NewMotion.Identify(Motion) && NewMotion.Assemble(Scene) && NewMotion.Select(0, false)))
			return false;
		MotionId = NewMotion.NodeId;
		FPalmEdit RightEdit;
		if (!TestTrue(TEXT("Right editor"), RightEdit.Identify(Right) && RightEdit.Assemble(Scene) && RightEdit.Select(INDEX_NONE, false)
			&& RightEdit.Commit(Folder + "/AS_RightBase") && RightEdit.Select(0, false)))
			return false;
		RightId = RightEdit.NodeId;
		PalmPanels::TestCommands(*this, Right);
		for (auto* Active : {&RightEdit, &NewMotion})
		{
			auto& Peer = Active == &NewMotion ? RightEdit : NewMotion;
			const auto Unrelated = Peer.Hand->GetComponentTransform();
			const FTransform Start = Active->Hand->GetComponentTransform();
			const auto Initial = Active->Socket()->GetRelativeTransform();
			const FTransform Changed(FRotator(5., -20., 10.), FVector(10., 4., 1.), FVector(1., .8, 1.2));
			const auto* Placement = CastChecked<UPalmPreviewPlacement>(Active->Mesh->GetAssetUserDataOfClass(UPalmPreviewPlacement::StaticClass()));
			{
				FScopedTransaction Cancelled(FText::FromString("Temporary placement"));
				Active->Socket()->SetRelativeTransform(Changed);
				TestFalse(TEXT("Defer interactive change"), Active->RefreshPlacement());
				Active->Socket()->SetRelativeTransform(Initial);
				Cancelled.Cancel();
			}
			TestTrue(TEXT("Cancelled drag stays put"), !Active->RefreshPlacement() && Active->Hand->GetComponentTransform().Equals(Start));
			Active->Socket()->SetRelativeTransform(Changed);
			Active->Item->RerunConstructionScripts();
			TestTrue(TEXT("Reacquire and apply offset once"), Active->RefreshPlacement() && !Active->RefreshPlacement()
				&& Active->Hand->GetComponentTransform().Equals(Placement->MeshToWorld(Changed * ParentTransform), .0001));
			TestTrue(TEXT("Unrelated window unchanged"), !Peer.RefreshPlacement() && Peer.Hand->GetComponentTransform().Equals(Unrelated));
			Active->Socket()->SetRelativeTransform(Initial);
			TestTrue(TEXT("Restore selected socket"), Active->RefreshPlacement() && Active->Hand->GetComponentTransform().Equals(Start));
			{
				TGuardValue<EPalmSampling> Guard(Active->Socket()->HandPose.Channels[0].Mode, EPalmSampling::PoseWeight);
				TestTrue(TEXT("Incompatible motion blocked"), !Active->RefreshPlacement() && Active->bPlacementLost
					&& !Active->CanEdit() && !Active->Commit(Folder + "/WrongChannel"));
			}
			Active->RefreshPlacement();
		}
		TestEqual(TEXT("Right channel name"), RightEdit.SuggestedName(), FString(TEXT("AS_GripHandleRight_Channel0Pose")));
		RightEdit.Select(INDEX_NONE, false);
		TestEqual(TEXT("Base ignores assigned clip name"), RightEdit.SuggestedName(), FString(TEXT("AS_GripHandleRight_BasePose")));
		TestTrue(TEXT("Custom name preserved"), RightEdit.Original.IsValid() && RightEdit.Original->GetName() == TEXT("AS_RightBase"));
		if (!TestTrue(TEXT("Return to first channel"), RightEdit.Select(0, false)))
			return false;
		RightEdit.Rebuild(20);
		RightEdit.Move(4, 10);
		RightSeed = RightEdit.Rotation();
		RightEdit.Rotate(RightSeed * Bend(40));
		RightEdit.Move(5, 15);
		RightEdit.Rotate(RightEdit.Rotation() * Bend(15));
		if (!TestTrue(TEXT("Save right motion"), RightEdit.Commit(Folder + "/AS_RightMotion")))
			return false;
		NewMotion.Rebuild(20);
		NewMotion.Move(4, 10);
		Seed = NewMotion.Rotation();
		NewMotion.Rotate(Seed * Bend(60));
		if (!TestTrue(TEXT("Save new motion"), NewMotion.Commit(Folder + "/AS_Motion")))
			return false;
		TestTrue(TEXT("Interpolated copy"), NewMotion.bInterpolate && NewMotion.Move(4, 5)
			&& NewMotion.Rotation().AngularDistance(Seed * Bend(30)) < .001);
		using EResize = FPalmEdit::EResize;
		FPalmEdit Timed;
		if (!TestTrue(TEXT("Open length fixture"), Timed.Identify(Retimed) && Timed.Assemble(Scene) && Timed.Select(0, false)))
			return false;
		RetimedId = Timed.NodeId;
		Timed.Resize(10, EResize::Extend);
		Timed.Move(4, 5);
		Timed.Key(Seed * Bend(60));
		Timed.Move(5, 10);
		Timed.Key(Bend(35));
		if (!TestTrue(TEXT("Save before length update"), Timed.Commit(Folder + "/AS_Hold")))
			return false;
		auto* Shared = Timed.Original.Get();
		auto* Keys = UPalmKeyData::Find(Shared);
		const bool Dirty = Shared->GetOutermost()->IsDirty();
		const FFrameRate Rate = Shared->GetDataModel()->GetFrameRate();
		if (!TestTrue(TEXT("Resize after reload"), Timed.ResizeIssue.IsEmpty() && Timed.Resize(20, EResize::Extend)))
			return false;
		bool Wrote = false;
		TestFalse(TEXT("Simulate resized write failure"), Timed.UpdateOriginal([&](UAnimSequence& Clip)
		{
			Wrote = Clip.GetDataModel()->GetNumberOfFrames() == 20 && UPalmKeyData::Find(&Clip) != Keys;
			return false;
		}));
		TestTrue(TEXT("Source restored after failure"), Wrote && Shared->GetDataModel()->GetNumberOfFrames() == 10
			&& Shared->GetOutermost()->IsDirty() == Dirty && Keys && Keys == UPalmKeyData::Find(Shared) && Keys->Matches(*Shared));
		TestTrue(TEXT("Restore affected tracks"), Shared->GetDataModel()->GetBoneTrackTransform(Palm::Bone(true, 5), FFrameNumber(10)).GetRotation().AngularDistance(Bend(35)) < .001);
		TestTrue(TEXT("Occupied path keeps resize"), !Timed.Commit(Copy) && Timed.End() == 20 && Timed.CanUndo());
		if (!TestTrue(TEXT("Length-only update retry"), Timed.Commit(FString()) && Timed.Original.Get() == Shared && !Timed.Changed()))
			return false;
		TestTrue(TEXT("Hold after update"), Timed.Move(5, 18) && Timed.Rotation().AngularDistance(Bend(35)) < .001 && !Timed.HasKey());
		Timed.Move(6, 8);
		Timed.Key(Bend(22));
		TestTrue(TEXT("Unkeyed end survives other edits"), Timed.Move(4, 10) && Timed.Rotation().AngularDistance(Seed) < .001);
		Timed.Resize(10, EResize::Rescale);
		Timed.Resize(20, EResize::Rescale);
		if (!TestTrue(TEXT("Write remapped keys at same duration"), Timed.Commit(FString()) && Timed.Move(4, 6) && Timed.HasKey()))
			return false;
		Timed.Resize(10, EResize::Rescale);
		Timed.Move(5, 10);
		Timed.Key(Bend(65));
		if (!TestTrue(TEXT("Save resized copy"), Timed.Commit(Folder + "/AS_Resized") && Timed.Original.Get() != Shared))
			return false;
		TestTrue(TEXT("Shared clip retains length"), Shared->GetDataModel()->GetNumberOfFrames() == 20
			&& Timed.Working->GetDataModel()->GetFrameRate() == Rate && Timed.End() == 10);
		FPalmEdit Concurrent;
		if (!TestTrue(TEXT("Second editor"), Concurrent.Identify(Motion) && Concurrent.Assemble(Scene) && Concurrent.Select(0, false)))
			return false;
		TestTrue(TEXT("Mark same angle"), NewMotion.Move(5, 0) && NewMotion.Key(NewMotion.Rotation()) && NewMotion.Commit(FString()));
		TestTrue(TEXT("Refuse stale key data"), Concurrent.Key(Concurrent.Rotation()) && !Concurrent.Commit(FString()));
		FKismetEditorUtilities::CompileBlueprint(BP);
		if (!TestTrue(TEXT("Reacquire after compile"), Edit.Assemble(Scene) && Edit.Select(0, false)))
			return false;
		TestTrue(TEXT("Frame intact"), Edit.Hand->GetSocketTransform(TEXT("hand_l")).Equals(Frame));
		TestTrue(TEXT("Copy assigned only to selected property"), Edit.Original->GetOutermost()->GetName() == Copy
			&& Edit.Socket()->HandPose.BasePose == ExamplePose.BasePose);
		Edit.Frame = 0;
		Edit.Joint = 4;
		Edit.Key(Bend(75));
		TestTrue(TEXT("Discard"), Edit.Select(0, false) && !Edit.Changed());
		Edit.Frame = 0;
		Edit.Joint = 4;
		auto* PriorMarkers = UPalmKeyData::Find(Edit.Original.Get());
		const bool WasDirty = Edit.Original->GetOutermost()->IsDirty();
		Edit.Key(Bend(25));
		bool Attempted = false;
		TestFalse(TEXT("Simulated save failure"), Edit.UpdateOriginal([&](UAnimSequence& Changed)
		{
			Attempted = UPalmKeyData::Find(&Changed) != PriorMarkers;
			return false;
		}));
		TestTrue(TEXT("Restored source and key data"), Attempted && PriorMarkers
			&& UPalmKeyData::Find(Edit.Original.Get()) == PriorMarkers && PriorMarkers->Matches(*Edit.Original)
			&& Edit.Original->GetOutermost()->IsDirty() == WasDirty
			&& Edit.Original->GetDataModel()->GetBoneTrackTransform(Edit.Bone(), FFrameNumber(0)).GetRotation().AngularDistance(OldStart) < .001);
		if (!TestTrue(TEXT("Explicit update"), Edit.Key(Bend(20)) && Edit.Commit(FString())))
			return false;
		TestTrue(TEXT("Update keeps package and resets undo"), Edit.Original.IsValid()
			&& Edit.Original->GetOutermost()->GetName() == Copy && !Edit.CanUndo());
		Edit.Socket()->HandPose.Channels.Add(Original);
		Edit.Socket()->HandPose.Channels.Last().Fingers = 4;
		Edit.Socket()->HandPose.Channels.Last().Animation = PalmFixture::Clip(Preview, true, 4, 0., 1.);
		Edit.Socket()->HandPose.Channels.Last().Mode = EPalmSampling::PoseWeight;
		FPalmEdit Multi;
		if (!TestTrue(TEXT("Two-channel preview"), Multi.Identify(Edit.Socket()) && Multi.Assemble(Scene) && Multi.Select(INDEX_NONE, false)))
			return false;
		Multi.bPreview = true;
		Multi.Touches[0] = true;
		Multi.Values[1].Pressure = .5f;
		Multi.Display();
		const auto& Bones = Multi.Hand->BoneSpaceTransforms;
		const auto Middle = Bones[Multi.Hand->GetBoneIndex(Palm::Bone(true, 8))].GetRotation();
		TestTrue(TEXT("Contact on index"), Bones[Multi.Hand->GetBoneIndex(Palm::Bone(true, 4))].GetRotation().AngularDistance(Bend(20)) < .001);
		Multi.Values[1].Pressure = 0;
		Multi.Touches[0] = false;
		Multi.Display();
		TestTrue(TEXT("Reset restores middle"), Bones[Multi.Hand->GetBoneIndex(Palm::Bone(true, 8))].GetRotation().AngularDistance(Middle) > .01);
		Edit.Socket()->HandPose.Channels.Pop();
		Other.Socket()->HandPose.BasePose = nullptr;
		if (!TestTrue(TEXT("New static base"), Other.Assemble(Scene) && Other.Select(INDEX_NONE, false)))
			return false;
		Other.Joint = 4;
		Other.Rotate(Bend(35));
		Other.Preview(true);
		Other.Preview(false);
		TestTrue(TEXT("Preview keeps a key"), Other.HasKey() && Other.Rotation().AngularDistance(Bend(35)) < .001);
		Other.Undo();
		Other.Rotate(Bend(35));
		if (!TestTrue(TEXT("Save pending static rotation"), Other.Commit(Folder + "/AS_Base")))
			return false;
		Palm::FClip NewBase;
		TestTrue(TEXT("New base bound"), NewBase.Bind(Other.Socket()->HandPose.BasePose, Preview, true, Palm::All));
		Edit.Socket()->HandPose.BasePose = Other.Socket()->HandPose.BasePose;
		NewMotion.Socket()->HandPose.BasePose = Other.Socket()->HandPose.BasePose;
		for (double Fraction : {0., .5, 1.})
		{
			Palm::FRotations Saved;
			NewBase.Sample(Saved, Fraction);
			TestTrue(TEXT("New base constant"), Saved.Local[4].AngularDistance(Bend(35)) < .001);
		}
		USCS_Node* OtherNode = Other.Node();
		OtherNode->VariableGuid = DynamicId;
		TestNull(TEXT("Ambiguous ID refused"), Edit.Socket());
		TestTrue(TEXT("Ambiguous selection blocks editing"), !Edit.RefreshPlacement() && Edit.bPlacementLost && !Edit.CanEdit());
		TestTrue(TEXT("Missing socket cannot suggest or save"), Edit.SuggestedName().IsEmpty() && !Edit.Commit(Folder + "/Lost"));
		OtherNode->VariableGuid = BasicId;
	}
	const FString Filename = FPackageName::LongPackageNameToFilename(File, FPackageName::GetAssetPackageExtension());
	FSavePackageArgs Args;
	Args.TopLevelFlags = RF_Public | RF_Standalone;
	if (!TestTrue(TEXT("Save fixture"), UPackage::SavePackage(Package, BP, *Filename, Args)))
		return false;
	if (!TestTrue(TEXT("Unload socket fixture"), UPackageTools::UnloadPackages({Package, FindPackage(nullptr, *Copy),
		FindPackage(nullptr, *(Folder + "/AS_Hold")), FindPackage(nullptr, *(Folder + "/AS_Resized")),
		FindPackage(nullptr, *(Folder + "/AS_Motion")), FindPackage(nullptr, *(Folder + "/AS_Base")),
		FindPackage(nullptr, *(Folder + "/AS_RightMotion")), FindPackage(nullptr, *(Folder + "/AS_RightBase"))})))
		return false;
	BP = LoadObject<UBlueprint>(nullptr, *(File + TEXT(".BP_GripFixture")));
	FPalmEdit Reload;
	Reload.Blueprint = BP;
	Reload.NodeId = BasicId;
	if (!TestTrue(TEXT("Base-only reload"), Reload.Socket() && Reload.Socket()->HandPose.BasePose
		&& Reload.Socket()->HandPose.BasePose->GetOutermost()->GetName() == Folder + "/AS_Base"
		&& Reload.Socket()->HandPose.Channels.IsEmpty()))
		return false;
	Reload.NodeId = DynamicId;
	if (!TestTrue(TEXT("Index reload"), Reload.Socket() && Reload.Socket()->HandPose.Channels.Num() == 1))
		return false;
	const auto& C = Reload.Socket()->HandPose.Channels[0];
	TestTrue(TEXT("Channel serialized"), C.InputAction == Original.InputAction && C.TouchAction == Original.TouchAction
		&& C.Mode == Original.Mode && C.Fingers == Original.Fingers && C.Animation && C.Animation->GetOutermost()->GetName() == Copy);
	Palm::FClip Clip;
	Palm::FRotations Pose;
	Clip.Bind(C.Animation, Preview, true, C.Fingers);
	Clip.Sample(Pose, 0.);
	TestTrue(TEXT("Updated start"), Pose.Local[4].AngularDistance(Bend(20)) < .001);
	Clip.Sample(Pose, 1.);
	TestTrue(TEXT("Copied end"), Pose.Local[4].AngularDistance(Bend(65)) < .001);
	FPreviewScene Scene(FPreviewScene::ConstructionValues().ShouldSimulatePhysics(false).SetTransactional(false));
	if (!TestTrue(TEXT("Open saved existing motion"), Reload.Identify(Reload.Socket()) && Reload.Assemble(Scene) && Reload.Select(0, false)))
		return false;
	TestTrue(TEXT("Existing motion has both markers"), !Reload.bInterpolate && Reload.Move(4, 1)
		&& Reload.HasKey() && Reload.Move(4, 0) && Reload.HasKey());
	TestTrue(TEXT("Restore original after replacement and reload"), Reload.Key(Bend(90)) && Reload.DeleteKey()
		&& Reload.Rotation().AngularDistance(OldStart) < .001);
	Reload.NodeId = RetimedId;
	if (!TestTrue(TEXT("Reopen resized copy"), Reload.Identify(Reload.Socket()) && Reload.Assemble(Scene) && Reload.Select(0, false)))
		return false;
	TestTrue(TEXT("Reopened duration and keys"), Reload.End() == 10 && Reload.TargetIntervals == 10 && !Reload.Changed()
		&& Reload.Move(4, 3) && Reload.HasKey() && Reload.Rotation().AngularDistance(Seed * Bend(60)) < .001);
	TestTrue(TEXT("Override above implicit end"), Reload.Move(5, 10) && Reload.HasKey()
		&& Reload.Rotation().AngularDistance(Bend(65)) < .001 && Reload.DeleteKey() && Reload.Rotation().AngularDistance(Bend(35)) < .001);
	auto* Boundaries = UPalmKeyData::Find(Reload.Original.Get());
	if (!TestNotNull(TEXT("Boundary metadata"), Boundaries))
		return false;
	Boundaries->Tracks.FindChecked(Reload.Bone()).Boundaries.Add(11, FQuat::Identity);
	TestTrue(TEXT("Stale boundary blocked"), Reload.Select(0, false) && Reload.bInvalidData && !Reload.Resize(20, FPalmEdit::EResize::Extend));
	Reload.NodeId = BasicId;
	if (!TestTrue(TEXT("Reopen static"), Reload.Identify(Reload.Socket()) && Reload.Assemble(Scene) && Reload.Select(INDEX_NONE, false)))
		return false;
	TestTrue(TEXT("Delete single static marker"), Reload.End() == 0 && Reload.Move(4, 0) && Reload.HasKey() && Reload.DeleteKey());
	Palm::FClip Cleared;
	Cleared.Bind(Reload.Working.Get(), Preview, true, Palm::All);
	for (double Fraction : {0., .5, 1.})
	{
		Cleared.Sample(Pose, Fraction);
		TestTrue(TEXT("Constant after deletion"), Pose.Local[4].AngularDistance(Reload.Ref.Local[4]) < .001);
	}
	Reload.NodeId = RightId;
	if (!TestTrue(TEXT("Saved right hand"), Reload.Identify(Reload.Socket()) && Reload.Assemble(Scene) && Reload.Select(0, false)
		&& Reload.Move(5, 15) && Reload.HasKey() && Reload.Move(4, 10) && Reload.HasKey()))
		return false;
	for (float Input : {0.f, .5f, 1.f})
	{
		Reload.Values[0].Pressure = Input;
		Reload.Touches[0] = true;
		Reload.Preview(true);
		Reload.Display();
		const FQuat Expected = Input == .5f ? RightSeed * Bend(40) : RightSeed;
		TestTrue(TEXT("Saved right preview"), Reload.Rotation().AngularDistance(Expected) < .001);
	}
	Reload.NodeId = MotionId;
	if (!TestTrue(TEXT("Open saved new motion"), Reload.Identify(Reload.Socket()) && Reload.Assemble(Scene) && Reload.Select(0, false)
		&& Reload.bInterpolate && Reload.Move(4, 10) && Reload.HasKey()))
		return false;
	TestTrue(TEXT("Old seed after base changes"), Reload.DeleteKey() && Reload.Rotation().AngularDistance(Seed) < .001);
	TestTrue(TEXT("Save final deletion"), Reload.Move(5, 0) && Reload.DeleteKey() && Reload.Commit(FString())
		&& Reload.bInterpolate && !Reload.Changed() && Reload.Move(4, 10) && !Reload.HasKey());
	auto* Metadata = UPalmKeyData::Find(Reload.Original.Get());
	if (!TestNotNull(TEXT("Saved marker data"), Metadata))
		return false;
	Metadata->Model.Invalidate();
	TestTrue(TEXT("Stale model rejected"), Reload.Select(0, false) && Reload.bInvalidData);
	Metadata->Model = Reload.OriginalData;
	Metadata->Tracks.FindChecked(Reload.Bone()).Previous.Add(21, FQuat::Identity);
	TestTrue(TEXT("Out-of-range marker rejected"), Reload.Select(0, false) && Reload.bInvalidData && !Reload.bInterpolate);
	Metadata->Tracks.FindChecked(Palm::Bone(true, 4)).Previous.Reset();
	Metadata->Version = 0;
	TestTrue(TEXT("Unknown version cannot overwrite"), Reload.Select(0, false) && Reload.bInvalidData
		&& Reload.Key(Bend(25)) && !Reload.Commit(FString()));
	TestTrue(TEXT("Recover as a frame-local copy"), Reload.Commit(Folder + "/AS_Recovered") && !Reload.bInvalidData && !Reload.bInterpolate);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FPalmMeshPlacement, "VRShooter.Palms.MeshPlacement",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FPalmMeshPlacement::RunTest(const FString&)
{
	const auto* Class = LoadClass<AVRPlayer>(nullptr, TEXT("/Game/Player/BP_VRPlayer.BP_VRPlayer_C"));
	const auto* Player = Class ? Class->GetDefaultObject<AVRPlayer>() : nullptr;
	auto* Body = Player ? Player->GetMesh()->GetSkeletalMeshAsset() : nullptr;
	if (!TestNotNull(TEXT("VR character mesh"), Body))
		return false;

	auto* Other = NewObject<USkeletalMesh>();
	Other->SetSkeleton(NewObject<USkeleton>());
	for (bool Left : {true, false})
	{
		const auto* Animator = Left ? Player->LeftPalmAnimator.Get() : Player->RightPalmAnimator.Get();
		auto* Mesh = Animator ? Animator->PreviewHand.Get() : nullptr;
		if (!TestTrue(TEXT("Character preview"), Mesh && Mesh->GetSkeleton() == Body->GetSkeleton()))
			return false;
		const auto& Reference = Body->GetRefSkeleton();
		const auto& Hand = Mesh->GetRefSkeleton();
		if (!TestEqual(TEXT("Full skeleton"), Hand.GetNum(), Reference.GetNum()))
			return false;
		for (int32 I = 0; I < Hand.GetNum(); ++I)
			if (!TestTrue(Hand.GetBoneName(I).ToString(), Hand.GetBoneName(I) == Reference.GetBoneName(I)
				&& Hand.GetParentIndex(I) == Reference.GetParentIndex(I)
				&& Hand.GetRefBonePose()[I].Equals(Reference.GetRefBonePose()[I], 1.e-8)))
				return false;

		Palm::FClip Clip;
		auto* Keys = PalmFixture::Clip(Mesh, Left, 2, 0., 1.);
		TestTrue(TEXT("Accept matching hand keys"), Clip.Bind(Keys, Mesh, Left, 2));
		TestFalse(TEXT("Reject a different skeleton"), Clip.Bind(Keys, Other, Left, 2));
		auto* Socket = NewObject<UInteractionPointSocket>();
		Socket->SetHand(Left ? InteractablePointHand::Left : InteractablePointHand::Right);
		const FTransform Pivot(FRotator(30., -15., 23.), FVector(8., 21., -6.), FVector(.8, 1.2, .6));
		Socket->SetWorldTransform(Pivot);
		TestTrue(TEXT("Empty socket"), Socket->GetPreviewTransform().Equals(Pivot));
		Socket->SetSkeletalMeshAsset(Body);
		TestTrue(TEXT("Mesh without placement"), Socket->GetPreviewTransform().Equals(Pivot));
		// Wrist rotations measured in socket space before replacing the original previews.
		const FQuat Grip = Left ? FQuat(.5, .5, .5, .5) : FQuat(-.5, .5, -.5, .5);
		const FTransform Target = FTransform(Grip) * Pivot;
		Socket->SetSkeletalMeshAsset(Mesh);
		const int32 WristIndex = Hand.FindBoneIndex(Left ? TEXT("hand_l") : TEXT("hand_r"));
		if (!TestTrue(TEXT("Wrist available"), WristIndex != INDEX_NONE))
			return false;
		const FTransform Wrist = Hand.GetBoneAbsoluteTransform(WristIndex);
		TestTrue(TEXT("Preserve gameplay pivot"), Socket->GetComponentTransform().Equals(Pivot));
		TestTrue(TEXT("Preserve tracked frame"), (Socket->GetGripInPreviewSpace(Body) * Pivot).Equals(Target, .0001));
		TestTrue(TEXT("Preserve rendered wrist"), (Wrist * FTransform(Socket->GetRenderMatrix())).Equals(Target, .0001));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FPalmPreview, "VRShooter.Palms.Preview",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FPalmPreview::RunTest(const FString&)
{
	const auto* Class = LoadClass<AVRPlayer>(nullptr, TEXT("/Game/Player/BP_VRPlayer.BP_VRPlayer_C"));
	const auto* Pawn = Class ? Class->GetDefaultObject<AVRPlayer>() : nullptr;
	auto* IMC = LoadObject<UInputMappingContext>(nullptr, TEXT("/Game/Input/IMC_VR.IMC_VR"));
	if (!TestTrue(TEXT("Player and mappings"), Pawn && IMC && Pawn->LeftPalmAnimator != Pawn->RightPalmAnimator))
		return false;
	for (bool Left : {true,false})
	{
		auto* S = Example(Left);
		auto* Animator = Left ? Pawn->LeftPalmAnimator.Get() : Pawn->RightPalmAnimator.Get();
		if (!TestTrue(TEXT("Authored channels"), S && S->HandPose.Channels.Num() == 1 && Animator && Animator->FreeHand.Channels.Num() == 3))
			return false;
		auto* Preview = S->GetSkeletalMeshAsset();
		if (!TestTrue(TEXT("Matching preview"), Preview && Animator->PreviewHand == Preview))
			return false;
		FPalmPose Temporary = S->HandPose;
		PalmFixture::Populate(Temporary, Preview, Left, true);
		TGuardValue<FPalmPose> Guard(S->HandPose, Temporary);
		const auto& Channel = S->HandPose.Channels[0];
		if (!TestTrue(TEXT("Temporary channel clip"), Channel.Animation && Channel.Animation->GetDataModel()))
			return false;
		auto FreePose = Animator->FreeHand;
		PalmFixture::Populate(FreePose, Preview, Left, false);
		const auto& Free = FreePose.Channels;
		Palm::FBinding FreeBinding;
		if (!TestTrue(TEXT("Free pose valid"), FreeBinding.Bind(FreePose, Preview, Left)))
			return false;
		Palm::FRotations Neutral, Released, Touched, Fallback;
		FreeBinding.Evaluate(Neutral, {});
		TArray<Palm::FSignal> Signals = {{.5f, 1.f}, {}, {}};
		FreeBinding.Evaluate(Released, Signals);
		Signals[1] = {1.f, 1.f};
		FreeBinding.Evaluate(Touched, Signals);
		Signals[1] = Signals[0];
		FreeBinding.Evaluate(Fallback, Signals);
		TestTrue(TEXT("Supported but released thumb stays open during Grab"), Neutral.Local[0].Equals(Released.Local[0])
			&& !Neutral.Local[8].Equals(Released.Local[8]));
		TestTrue(TEXT("Unsupported thumb follows half Grab"), !Neutral.Local[0].Equals(Touched.Local[0])
			&& Fallback.Local[0].AngularDistance(FQuat::Slerp(Neutral.Local[0], Touched.Local[0], .5)) < .001);
		TestTrue(TEXT("Side and channel bindings"), Channel.Fingers == 2
			&& Channel.Mode == EPalmSampling::SequenceTime && Channel.InputAction == Free[2].InputAction
			&& Free[2].TouchAction == Channel.TouchAction && Free[0].InputAction == Animator->ThumbGrabFallback
			&& Free[0].Fingers == 28 && Free[1].Fingers == 1 && Free[2].Fingers == 2);
		for (auto* Action : {Free[1].InputAction.Get(), Channel.TouchAction.Get()})
		{
			int32 Mapped = 0;
			for (const auto& Entry : IMC->GetMappings())
				Mapped += Entry.Action == Action && Entry.Key.IsValid();
			TestTrue(TEXT("Boolean touch, two non-consuming bindings"), Mapped == 2 && Action && !Action->bConsumeInput && Action->ValueType == EInputActionValueType::Boolean);
		}
		FPreviewScene Scene(FPreviewScene::ConstructionValues().ShouldSimulatePhysics(false).SetTransactional(false));
		FPalmEdit Edit;
		if (!TestTrue(TEXT("Resolve template"), Edit.Identify(S)) || !TestTrue(TEXT("Assemble preview"), Edit.Assemble(Scene))
			|| !TestTrue(TEXT("Select index"), Edit.Select(0, false)))
			return false;
		const auto* Field = FindFProperty<FObjectPropertyBase>(Edit.Item->GetClass(), Edit.Node()->GetVariableName());
		auto* Instance = CastChecked<UInteractionPointSocket>(Field->GetObjectPropertyValue_InContainer(Edit.Item.Get()));
		TestTrue(TEXT("Full component transform once"), Edit.Hand->GetComponentTransform().Equals(Instance->GetPreviewTransform()));
		const FName Wrist = Left ? TEXT("hand_l") : TEXT("hand_r");
		const FTransform Initial = Edit.Hand->GetSocketTransform(Wrist);
		const FGuid Source = Channel.Animation->GetDataModel()->GenerateGuid();
		Edit.Joint = 4;
		Edit.Frame = Edit.LastFrame();
		Edit.Display();
		TestTrue(TEXT("Scrub is read only"), !Edit.Changed() && Edit.Working->GetDataModel()->GenerateGuid() == Source);
		Edit.Working->GetController().RemoveBoneTrack(Edit.Bone(), false);
		TestTrue(TEXT("Set working key"), Edit.Key(Bend(70)));
		Edit.Frame = 0;
		Edit.Display();
		Palm::FRotations BaseRotations;
		Palm::FClip Base;
		Base.Bind(S->HandPose.BasePose, Preview, Left, Palm::All);
		Base.Sample(BaseRotations, 0.);
		TestTrue(TEXT("New track inherits base outside keyed frame"), BaseRotations.Local[4].AngularDistance(Edit.Rotation()) < .001);
		TestFalse(TEXT("Overwrite refused"), Edit.Commit(Channel.Animation->GetOutermost()->GetName()));
		TestTrue(TEXT("Source unchanged"), Channel.Animation->GetDataModel()->GenerateGuid() == Source);
		Edit.Undo();
		Edit.Rebuild();
		TestTrue(TEXT("Undo restores source"), Edit.Working->GetDataModel()->GenerateGuid() == Source);
		Edit.bPreview = true;
		Palm::FBinding Binding;
		TestTrue(TEXT("Runtime binding"), Binding.Bind(S->HandPose, Preview, Left));
		for (float P : {0.f, .5f, 1.f, 0.f})
		{
			Edit.Values[0].Pressure = P;
			Edit.Touches[0] = true;
			Edit.Display();
			Palm::FRotations Result;
			Binding.Evaluate(Result, Edit.Values);
			for (int32 I = 0; I < Palm::BoneCount; ++I)
			{
				const int32 Index = Edit.Hand->GetBoneIndex(Palm::Bone(Left, I));
				TestTrue(TEXT("Preview matches evaluated local pose"), Result.Local[I].AngularDistance(Edit.Hand->BoneSpaceTransforms[Index].GetRotation()) < .001);
			}
			TestTrue(TEXT("Wrist fixed"), Edit.Hand->GetSocketTransform(Wrist).Equals(Initial));
		}
		Edit.NodeId.Invalidate();
		TestFalse(TEXT("Lost socket rejects save"), Edit.Commit(FString()));
	}
	return true;
}

#endif
