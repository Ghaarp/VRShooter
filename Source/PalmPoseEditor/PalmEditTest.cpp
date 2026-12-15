#if WITH_DEV_AUTOMATION_TESTS

#include "PalmEdit.h"
#include "PalmKeys.h"
#include "Animation/Palms/PalmAnimator.h"
#include "Animation/AnimData/IAnimationDataController.h"
#include "Animation/AnimData/IAnimationDataModel.h"
#include "Animation/AnimCurveTypes.h"
#include "Engine/SimpleConstructionScript.h"
#include "Engine/SCS_Node.h"
#include "Engine/SkeletalMesh.h"
#include "InputAction.h"
#include "InputMappingContext.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Misc/AutomationTest.h"
#include "PackageTools.h"
#include "Player/VRPlayer.h"
#include "Tests/PalmPoseFixture.h"
#include "UObject/SavePackage.h"

namespace
{
FQuat Bend(double Degrees)
{
	return FQuat(FVector::ForwardVector, FMath::DegreesToRadians(Degrees));
}

USkeletalMesh* XRHand(bool Left)
{
	const FString Name = Left ? TEXT("SKM_MannyXR_left") : TEXT("SKM_MannyXR_right");
	return LoadObject<USkeletalMesh>(nullptr, *(TEXT("/Game/XRMannequins/Meshes/") + Name + "." + Name));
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

UAnimSequence* CurveClip(USkeletalMesh* XR, int32 Frames, double Angle)
{
	auto* Seq = PalmKeys::Create(GetTransientPackage(), NAME_None, XR, Frames, FFrameRate(24, 1));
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
	auto* XR = XRHand(true);
	if (!TestNotNull(TEXT("Left XR mesh"), XR))
		return false;
	FPalmPose Pose;
	Pose.BasePose = CurveClip(XR, 1, 0);
	auto* Touch = CurveClip(XR, 1, 10);
	auto* Motion = CurveClip(XR, 20, 10);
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
		TestTrue(TEXT("Usable base"), Binding.Bind(Pose, XR, true, &Diagnostics));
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
	Pose.Channels[1].Animation = CurveClip(XR, 1, 50);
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
	TestFalse(TEXT("Reject wrong side tracks"), Binding.Bind(Pose, XR, false));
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
	auto* XR = XRHand(true);
	const FName Bone = Palm::Bone(true, 4);
	const FAnimationCurveIdentifier Curve(TEXT("Fixture"), ERawCurveTrackTypes::RCT_Float);
	for (bool bStatic : {true, false})
	{
		const FString Path = Prefix + (bStatic ? TEXT("/Still") : TEXT("/Motion"));
		const FString Name = FPackageName::GetLongPackageAssetName(Path);
		const int32 End = bStatic ? 1 : 20;
		auto* Clip = PalmKeys::Create(CreatePackage(*Path), *Name, XR, End, FFrameRate(24, 1));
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
		TestTrue(TEXT("Bind saved clip"), Sampler.Bind(Clip, XR, true, Palm::All));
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
	CastChecked<USceneComponent>(Parent->ComponentTemplate)->SetRelativeRotation(FRotator(20., 45., 30.));
	const auto* Source = Example(true);
	if (!TestTrue(TEXT("Paired source"), Source && Source->GetSkeletalMeshAsset() && Source->HandPose.Channels.Num() == 1))
		return false;
	auto* Preview = Source->GetSkeletalMeshAsset();
	FPalmPose ExamplePose = Source->HandPose;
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
	const auto Original = ExamplePose.Channels[0];
	if (!TestTrue(TEXT("Fixture clips"), ExamplePose.BasePose && Original.Animation && Original.Animation->GetDataModel()))
		return false;
	const auto OriginalData = Original.Animation->GetDataModel()->GenerateGuid();
	FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(BP);
	FKismetEditorUtilities::CompileBlueprint(BP);
	const FString Copy = Folder + "/AS_Copy";
	FGuid BasicId, DynamicId;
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
		const FTransform Pivot(FRotator(20., 45., 30.), FRotator(20., 45., 30.).RotateVector(FVector(18., 6., 3.)));
		TestTrue(TEXT("Parent rotates the selected grip"), Frame.Equals(Dynamic->GetGripInPreviewSpace(Preview) * Pivot, .0001));
		Edit.Joint = 4;
		Edit.Frame = Edit.LastFrame();
		TestTrue(TEXT("Edited only working copy"), Edit.Key(Bend(65)));
		if (!TestTrue(TEXT("Bind copy"), Edit.Commit(Copy)))
		{
			AddError(Edit.Status);
			return false;
		}
		TestTrue(TEXT("Other socket keeps shared base"), Other.Socket()->HandPose.BasePose == ExamplePose.BasePose);
		TestTrue(TEXT("Original preserved"), OriginalData == Original.Animation->GetDataModel()->GenerateGuid());
		FKismetEditorUtilities::CompileBlueprint(BP);
		if (!TestTrue(TEXT("Reacquire after compile"), Edit.Assemble(Scene) && Edit.Select(0, false)))
			return false;
		TestTrue(TEXT("Frame intact"), Edit.Hand->GetSocketTransform(TEXT("hand_l")).Equals(Frame));
		TestTrue(TEXT("Copy assigned only to selected property"), Edit.Original->GetOutermost()->GetName() == Copy
			&& Edit.Socket()->HandPose.BasePose == ExamplePose.BasePose);
		Edit.Frame = 0;
		Edit.Joint = 4;
		Edit.Key(Bend(75));
		TestTrue(TEXT("Discard"), Edit.Select(0, false) && Edit.Keys.IsEmpty());
		Edit.Frame = 0;
		Edit.Joint = 4;
		if (!TestTrue(TEXT("Explicit update"), Edit.Key(Bend(20)) && Edit.Commit(FString())))
			return false;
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
		TestFalse(TEXT("Unkeyed change blocks saving"), Other.Commit(Folder + "/Pending"));
		Other.bPreview = true;
		Other.Display();
		Other.bPreview = false;
		Other.Display();
		TestTrue(TEXT("Pending edit survives preview"), Other.Rotation().AngularDistance(Bend(35)) < .001);
		if (!TestTrue(TEXT("Save new static pose"), Other.Key(Other.Rotation()) && Other.Commit(Folder + "/AS_Base")))
			return false;
		Palm::FClip NewBase;
		TestTrue(TEXT("New base bound"), NewBase.Bind(Other.Socket()->HandPose.BasePose, Preview, true, Palm::All));
		Edit.Socket()->HandPose.BasePose = Other.Socket()->HandPose.BasePose;
		for (double Fraction : {0., .5, 1.})
		{
			Palm::FRotations Saved;
			NewBase.Sample(Saved, Fraction);
			TestTrue(TEXT("New base constant"), Saved.Local[4].AngularDistance(Bend(35)) < .001);
		}
		USCS_Node* OtherNode = Other.Node();
		OtherNode->VariableGuid = DynamicId;
		TestNull(TEXT("Ambiguous ID refused"), Edit.Socket());
		OtherNode->VariableGuid = BasicId;
	}
	const FString Filename = FPackageName::LongPackageNameToFilename(File, FPackageName::GetAssetPackageExtension());
	FSavePackageArgs Args;
	Args.TopLevelFlags = RF_Public | RF_Standalone;
	if (!TestTrue(TEXT("Save fixture"), UPackage::SavePackage(Package, BP, *Filename, Args)))
		return false;
	if (!TestTrue(TEXT("Unload socket fixture"), UPackageTools::UnloadPackages({Package})))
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

	for (bool Left : {true, false})
	{
		const auto* Animator = Left ? Player->LeftPalmAnimator.Get() : Player->RightPalmAnimator.Get();
		auto* Mesh = Animator ? Animator->PreviewHand.Get() : nullptr;
		auto* XR = XRHand(Left);
		if (!TestTrue(TEXT("Character preview"), Mesh && XR && Mesh->GetSkeleton() == Body->GetSkeleton()))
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
		TestFalse(TEXT("Reject legacy hand keys"), Clip.Bind(PalmFixture::Clip(XR, Left, 2, 0., 1.), Mesh, Left, 2));
		auto* Socket = NewObject<UInteractionPointSocket>();
		Socket->SetHand(Left ? InteractablePointHand::Left : InteractablePointHand::Right);
		const FTransform Pivot(FRotator(30., -15., 23.), FVector(8., 21., -6.), FVector(.8, 1.2, .6));
		Socket->SetWorldTransform(Pivot);
		TestTrue(TEXT("Empty socket"), Socket->GetPreviewTransform().Equals(Pivot));
		Socket->SetSkeletalMeshAsset(XR);
		TestTrue(TEXT("Legacy preview"), Socket->GetPreviewTransform().Equals(Pivot));
		const FTransform Target = Socket->GetGripInPreviewSpace(Body) * Pivot;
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
		TestTrue(TEXT("Scrub is read only"), Edit.Keys.IsEmpty() && Edit.Working->GetDataModel()->GenerateGuid() == Source);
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
		Edit.Keys.Reset();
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
