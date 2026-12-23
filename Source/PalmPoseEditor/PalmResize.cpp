#include "PalmEdit.h"

#include "PalmKeys.h"
#include "Animation/AnimData/IAnimationDataController.h"
#include "Animation/AnimData/IAnimationDataModel.h"

FString FPalmEdit::CheckMotion(const UAnimSequence& Clip) const
{
	if (!bMotion
		|| !bInterpolate
		|| bInvalidData
		|| bStatic)
		return TEXT("Resize requires an interpolated Sequence Time clip with valid hand keys.");
	const auto* Model = Clip.GetDataModel();
	if (Model->GetNumberOfFloatCurves()
		|| Model->GetNumberOfTransformCurves()
		|| Model->GetNumberOfAttributes()
		|| !Clip.Notifies.IsEmpty()
		|| !Clip.AuthoredSyncMarkers.IsEmpty())
		return TEXT("Resize cannot retime curves, attributes, events or sync markers.");

	TArray<FName> Names;
	Model->GetBoneTrackNames(Names);
	if (Names.IsEmpty() || Names.Num() != Tracks.Num())
		return TEXT("Resize requires a complete set of hand tracks.");
	for (FName Name : Names)
	{
		bool bSupported = false;
		for (int32 I = 0; I < Palm::BoneCount; ++I)
			if ((Palm::Finger(I) & Mask) && Name == Palm::Bone(bLeft, I))
			{
				bSupported = true;
				break;
			}
		if (!bSupported || !Tracks.Contains(Name))
			return FString::Printf(TEXT("Resize cannot retime track %s outside this channel."), *Name.ToString());
		TArray<FTransform> Samples;
		Model->GetBoneTrackTransforms(Name, Samples);
		if (Samples.Num() != 1 && Samples.Num() != Model->GetNumberOfKeys())
			return TEXT("Invalid hand sample count.");
		for (const auto& Sample : Samples)
			if (Sample.GetTranslation() != Samples[0].GetTranslation() || Sample.GetScale3D() != Samples[0].GetScale3D())
				return TEXT("Resize requires constant bone offsets and scales.");
	}
	return {};
}

namespace
{
int32 Remap(int32 Frame, int32 OldEnd, int32 NewEnd)
{
	return int32((int64(Frame) * NewEnd + OldEnd / 2) / OldEnd);
}

void Extend(FPalmKeyTrack& Track, TArray<FTransform>& Samples, int32 End)
{
	const int32 OldEnd = Samples.Num() - 1;
	const FTransform Last = Samples.Last();
	if (!Track.Previous.IsEmpty() || !Track.Boundaries.IsEmpty())
	{
		// Moving an unkeyed endpoint would stretch the existing return to the seed.
		if (!Track.Previous.Contains(OldEnd))
			Track.Boundaries.Add(OldEnd, Last.GetRotation());
		if (!Last.GetRotation().Equals(Track.Seed, 0.))
			Track.Boundaries.Add(End, Last.GetRotation());
	}
	Samples.Reserve(End + 1);
	while (Samples.Num() <= End)
		Samples.Add(Last);
}

FString Rescale(FName Name, FPalmKeyTrack& Track, TArray<FTransform>& Samples, int32 End)
{
	const int32 OldEnd = Samples.Num() - 1;
	TMap<int32, int32> Sources;
	for (const auto& Key : Track.Previous)
	{
		const int32 At = Remap(Key.Key, OldEnd, End);
		if (const auto* Other = Sources.Find(At))
			return FString::Printf(TEXT("%s: frames %d and %d both map to frame %d."),
				*Name.ToString(), FMath::Min(*Other, Key.Key), FMath::Max(*Other, Key.Key), At);
		Sources.Add(At, Key.Key);
	}

	TMap<int32, int32> Implicit;
	for (const auto& Boundary : Track.Boundaries)
	{
		const int32 At = Remap(Boundary.Key, OldEnd, End);
		// The original endpoints (including implicit seeds) win at either end.
		if ((At == 0 && Boundary.Key != 0) || (At == End && Boundary.Key != OldEnd))
			continue;
		const auto* Existing = Implicit.Find(At);
		auto Distance = [&](int32 Frame) { return FMath::Abs(int64(Frame) * End - int64(At) * OldEnd); };
		if (!Existing || Distance(Boundary.Key) < Distance(*Existing)
			|| (Distance(Boundary.Key) == Distance(*Existing) && Boundary.Key > *Existing))
			Implicit.Add(At, Boundary.Key);
	}

	auto Previous = MoveTemp(Track.Previous);
	auto Boundaries = MoveTemp(Track.Boundaries);
	TArray<FTransform> Mapped;
	Mapped.Init(Samples[0], End + 1);
	for (const auto& Pair : Sources)
	{
		Mapped[Pair.Key] = Samples[Pair.Value];
		Track.Previous.Add(Pair.Key, Previous[Pair.Value]);
	}
	for (const auto& Pair : Implicit)
		Track.Boundaries.Add(Pair.Key, Boundaries[Pair.Value]);
	Track.Interpolate(Mapped);
	Samples = MoveTemp(Mapped);
	return {};
}
}

bool FPalmEdit::Resize(int32 Intervals, EResize Operation)
{
	if (!CanEdit())
		return Fail(TEXT("Select a valid motion in Edit mode."));
	const FString Issue = CheckMotion(*Working);
	if (!Issue.IsEmpty())
		return Fail(Issue);
	const int32 OldEnd = LastFrame();
	const bool bExtend = Operation == EResize::Extend;
	if (Intervals < 1 || OldEnd < 1 || (bExtend && Intervals < OldEnd))
		return Fail(TEXT("Choose a positive interval count. Use Rescale to shorten a clip."));
	if (Intervals == OldEnd)
		return false;
	if (Pending && !Tracks.Contains(Bone()))
		return Fail(TEXT("Set a key on the missing finger track before resizing."));
	// Keep the full set of dense transforms within a signed 32-bit byte count.
	if ((int64(Intervals) + 1) * int64(sizeof(FTransform)) * Tracks.Num() > MAX_int32)
		return Fail(TEXT("Too many intervals for the hand tracks."));

	auto NextTracks = Tracks;
	TStrongObjectPtr<UAnimSequence> Next(DuplicateObject<UAnimSequence>(Working.Get(), GetTransientPackage(),
		MakeUniqueObjectName(GetTransientPackage(), UAnimSequence::StaticClass(), TEXT("PalmWork"))));
	if (!Next.IsValid())
		return Fail(TEXT("Cannot create the resized working copy."));
	{
		auto& Controller = Next->GetController();
		IAnimationDataController::FScopedBracket Scope(Controller, NSLOCTEXT("Palm", "Resize", "Resize hand motion"), false);
		Controller.SetNumberOfFrames(FFrameNumber(Intervals), false);
		if (Next->GetDataModel()->GetNumberOfFrames() != Intervals)
			return Fail(TEXT("The animation model rejected this length."));
		for (auto& Pair : NextTracks)
		{
			auto& Track = Pair.Value;
			TArray<FTransform> Samples;
			Working->GetDataModel()->GetBoneTrackTransforms(Pair.Key, Samples);
			if (Samples.Num() == 1)
			{
				const auto Initial = Samples[0];
				Samples.Init(Initial, OldEnd + 1);
			}
			if (Pending && Pair.Key == Bone())
			{
				Track.Previous.FindOrAdd(Frame, Samples[Frame].GetRotation());
				Samples[Frame].SetRotation(*Pending);
				Track.Interpolate(Samples);
			}
			if (bExtend)
				Extend(Track, Samples, Intervals);
			else
			{
				const FString Conflict = Rescale(Pair.Key, Track, Samples, Intervals);
				if (!Conflict.IsEmpty())
					return Fail(Conflict);
			}
			if (!PalmKeys::Update(*Next, Pair.Key, Samples, false))
				return Fail(TEXT("Could not write resized finger samples."));
		}
	}

	auto Before = MakeShared<FBeforeResize>();
	Before->Clip = MoveTemp(Working);
	Before->Tracks = MoveTemp(Tracks);
	Before->Pending = Pending;
	Before->RotationStart = RotationStart;
	Before->Joint = Joint;
	History.Add({NAME_None, Frame, FQuat::Identity, {}, Before});
	Working = MoveTemp(Next);
	Tracks = MoveTemp(NextTracks);
	Pending.Reset();
	Frame = bExtend ? Frame : Remap(Frame, OldEnd, Intervals);
	TargetIntervals = Intervals;
	ResizeIssue.Reset();
	Status = TEXT("Resized working motion");
	Display();
	return true;
}
