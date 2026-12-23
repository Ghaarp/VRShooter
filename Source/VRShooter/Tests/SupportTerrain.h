#pragma once

#if WITH_DEV_AUTOMATION_TESTS

#include "CoreMinimal.h"

class ACharacter;
class UBoxComponent;
class FAutomationTestBase;
struct FAnchoredSlopeTrial;
struct FLegsIKData;
struct FLegSweep;

// One frozen animation pass, separate worlds and fresh filters for every comparison.
struct FSupportTerrain
{
	bool bStairs = false;
	bool bHill = false;
	bool bDown = false;
	bool bAnnotate = true;
	double SectionLength = 0.;
	int32 Count = 0;
	int32 Seed = 0;
	FVector2D Gap = FVector2D::ZeroVector;
	FVector2D Depth = FVector2D::ZeroVector;
	FVector2D Height = FVector2D::ZeroVector;
	FVector2D Tilt = FVector2D::ZeroVector;
	double EndX = 0.;
	FString Error;

	bool Build(ACharacter& Player, UBoxComponent& ExistingFloor, int32 Speed, double Y, bool bPreserveWalkableAngle = false);
	void Freeze();
	FVector BoxShift(const FAnchoredSlopeTrial& Trial, int32 Side, const FVector& Ball, double Alpha) const;
	FString Layout() const;
	static FString Columns();
	FString Sample(int32 Side) const;
	static bool Check(FAutomationTestBase& Test);

	bool Prepare(FAnchoredSlopeTrial& Trial, const ACharacter& Player, bool bReset, FLegSweep* Sweeps, FLegsIKData& Result);
	double SupportZ[2] = {};

private:
	struct FMark
	{
		double Lift = 0.;
		bool bContact = false;
		int32 Event = 0;
		double Fade = 1.;
		double Phase = -1.;
	};

	struct FTop
	{
		double Start;
		double End;
		double Z;
		double Pitch;
		double Thickness;
	};

	TArray<FTop> Tops;
	TArray<UBoxComponent*> Boxes;
	TArray<FMark> Marks[2];
	int32 First = 0;
	int32 Index = INDEX_NONE;
	int32 Surface[2] = {};
	double SurfaceZ[2] = {};
	int32 EdgeID[2] = {};
	int32 SweepID[2] = {};
	enum class ESweep { Accepted, Miss, Overlap, Unwalkable, OutsideRange, UnknownBox };
	ESweep SweepState[2] = {};
	double SweepNormalZ[2] = {};
	int32 FloorID = INDEX_NONE;
	int32 Reason = 0;
	bool bGrounded = false;
	TOptional<double> View;
	double LastBase = 0.;
	double Up = 0.;
	double Down = 0.;
	double Split = 0.;

	bool Generate(double Limit, double Angle, int32 Speed);
	int32 Trace(const ACharacter& Player, const FVector& XY, double Base, double& Z, int32& Edge) const;
};

#endif
