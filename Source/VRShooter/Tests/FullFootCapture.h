#pragma once

#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS

#include "Tests/BalanceProbe.h"
#include "Tests/SupportTerrain.h"
#include "Animation/AnimInstance.h"
#include "Misc/FileHelper.h"

// Each row is a locally validated request. Only the runner chooses file names.
struct FFullFootCapture
{
	bool bVR = false;
	bool bDynamic = false;
	int32 Speed = 0;
	int32 Angle = 0;
	double Offset = 0.;
	int32 Mask = 0;
	int32 Shorten = 0;
	int32 Baseline = 0;
	int32 FootRate = 0;
	double DegreesPerFrame = 0.;
	FSupportTerrain Terrain;
	FString Destination;
	TArray<FString> Samples;
	TArray<FString> Ends;

	// Bits 0..3 retain the balance experiment. Each footprint comparison runs one clock.
	static constexpr int32 ClipBoxes = 7 << 4;
	static constexpr int32 GameBoxes = 7 << 7;
	static constexpr int32 ClipTransfer = 7 << 10;
	static constexpr int32 GameTransfer = 7 << 13;
	static constexpr int32 ClipFinalZ = 7 << 16;
	static constexpr int32 GameFinalZ = 7 << 19;
	static constexpr int32 ClipLead = 7 << 22;
	static constexpr int32 ClipStrideAB = 3 << 25;
	static constexpr int32 ClipFootLock = 3 << 27;
	bool ComparesFootLock() const { return Mask == ClipFootLock; }
	bool RecordsStride() const { return Mask == ClipStrideAB || ComparesFootLock(); }
	bool ComparesLead() const { return Mask == ClipLead || RecordsStride(); }
	bool ComparesFinalZ() const { return Mask == ClipFinalZ || Mask == GameFinalZ || ComparesLead(); }
	bool ComparesTransfer() const { return Mask == ClipTransfer || Mask == GameTransfer || ComparesFinalZ(); }
	bool ComparesBoxes() const { return Mask == ClipBoxes || Mask == GameBoxes || ComparesTransfer(); }
	bool UsesGameClock(int32 Read) const { return Read == 3 || (Mask & (GameBoxes | GameTransfer | GameFinalZ)) != 0; }

	bool Parse(const FString& Row)
	{
		TArray<FString> Parts;
		Row.ParseIntoArray(Parts, TEXT(","), false);
		if (Parts.Num() != 17 && Parts.Num() != 18 && Parts.Num() != 22)
			return false;
		double V[22] = {};
		for (int32 I = 0; I < Parts.Num(); ++I)
			if (!LexTryParseString(V[I], *Parts[I]) || !FMath::IsFinite(V[I]) || (I != 15 && FMath::Abs(V[I]) > MAX_int32))
				return false;
		bVR = V[0] != 0.;
		Speed = int32(V[1]);
		Angle = int32(V[2]);
		bDynamic = V[3] != 0.;
		Terrain.bStairs = V[3] == 1.;
		Terrain.bHill = V[3] == 3.;
		Terrain.bDown = V[4] != 0.;
		Terrain.Count = int32(V[5]);
		Terrain.Seed = int32(V[6]);
		Terrain.Depth = {V[7], V[8]};
		Terrain.Height = {V[9], V[10]};
		Terrain.Gap = {V[11], V[12]};
		Terrain.Tilt = {V[13], V[14]};
		Offset = V[15];
		Mask = int32(V[16]);
		Shorten = int32(V[17]);
		if (Parts.Num() != (ComparesLead() ? 22 : ComparesTransfer() ? 18 : 17)
			|| Mask != V[16]
			|| V[3] != int32(V[3])
			|| V[3] < 0.
			|| V[3] > (ComparesLead() ? 3. : 2.))
			return false;
		if (ComparesLead())
		{
			FootRate = int32(V[18]);
			Terrain.SectionLength = V[19];
			Baseline = int32(V[20]);
			DegreesPerFrame = V[21];
			if (FootRate != V[18]
				|| FootRate < 1
				|| FootRate > 60
				|| Terrain.SectionLength != int32(V[19])
				|| Terrain.SectionLength < 100.
				|| Terrain.SectionLength > 600.
				|| Baseline != V[20]
				|| Baseline < 1
				|| Baseline > 45
				|| DegreesPerFrame < 1.
				|| DegreesPerFrame > 90.)
				return false;
		}
		if (ComparesTransfer()
			&& (Shorten != V[17]
				|| Shorten < 1
				|| Shorten > 45))
			return false;
		return (Speed == 150 || Speed == 300)
			&& Mask > 0
			&& (Mask <= 15 || ComparesBoxes())
			&& (!bDynamic || (Angle == 0 && Terrain.Count > 0 && Terrain.Count <= 50));
	}

	static uint32 Notifications(const UAnimInstance& Anim)
	{
		uint32 Hash = 0;
		for (const auto& Ref : Anim.NotifyQueue.AnimNotifies)
			if (const auto* Event = Ref.GetNotify())
				Hash = FCrc::StrCrc32(*Event->NotifyName.ToString(), Hash);
		return Hash;
	}

	bool Save() const
	{
		const auto Encoding = FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM;
		return FFileHelper::SaveStringArrayToFile(Samples, *(Destination + TEXT(".sources")), Encoding)
			&& FFileHelper::SaveStringArrayToFile(Ends, *(Destination + TEXT(".ends")), Encoding);
	}
};
#endif
