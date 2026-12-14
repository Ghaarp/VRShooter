#pragma once

#include "Components/BoxComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/World.h"
#include "GameFramework/Character.h"
#include "Misc/AutomationTest.h"
#include "Player/Component/IK/LegsIKComponent.h"
#include "UObject/UnrealType.h"

namespace BodySupportFixture
{
	inline constexpr double StepHeight = 45.;
	inline constexpr double SoleTolerance = 0.5;

	inline bool UsesTemplateRates(const AActor& Player)
	{
		const auto* IK = Player.FindComponentByClass<ULegsIKComponent>();
		const auto* Defaults = Player.GetClass()->GetDefaultObject<AActor>()->FindComponentByClass<ULegsIKComponent>();
		return IK && Defaults && IK->FeetInterpolationSpeed == Defaults->FeetInterpolationSpeed
			&& IK->PelvisInterpolationSpeed == Defaults->PelvisInterpolationSpeed;
	}

	inline UBoxComponent* AddBox(ACharacter& Player, FVector Center, FVector Extent, const FRotator& Rotation, ECollisionChannel IgnoredChannel)
	{
		AActor* Actor = Player.GetWorld()->SpawnActor<AActor>();
		auto* Box = NewObject<UBoxComponent>(Actor);
		Actor->AddInstanceComponent(Box);
		Actor->SetRootComponent(Box);
		Box->SetBoxExtent(Extent);
		Box->SetCollisionProfileName(TEXT("BlockAll"));
		Box->SetCollisionResponseToChannel(IgnoredChannel, ECR_Ignore);
		Box->SetWorldLocationAndRotation(Center, Rotation);
		Box->SetMobility(EComponentMobility::Static);
		Box->RegisterComponent();
		return Box;
	}

	inline UBoxComponent* AddStep(ACharacter& Player, const FLegSweep& Left, const FLegSweep& Right,
		double FloorZ, bool bCoverLowerFoot)
	{
		const FVector Direction = (Right.Start - Left.Start).GetSafeNormal2D();
		const double LeftExtent = FMath::Abs(Direction | Left.Rotation.GetAxisX()) * Left.Extent.X
			+ FMath::Abs(Direction | Left.Rotation.GetAxisY()) * Left.Extent.Y
			+ FMath::Abs(Direction | Left.Rotation.GetAxisZ()) * Left.Extent.Z;
		FVector StepCenter = Left.Start + Direction * (LeftExtent + 51.);
		StepCenter.Z = FloorZ + StepHeight * 0.5;
		AddBox(Player, StepCenter, FVector(50., 70., StepHeight * 0.5), Direction.Rotation(), ECC_Pawn);

		// Hold the movement floor at the upper level while the feet query the split visible surface.
		const FVector MovementFloor(Player.GetActorLocation().X, Player.GetActorLocation().Y, StepCenter.Z);
		AddBox(Player, MovementFloor, FVector(100., 100., StepHeight * 0.5), FRotator::ZeroRotator, ECC_Visibility);
		Player.SetActorLocation(Player.GetActorLocation() + FVector(0., 0., StepHeight), false, nullptr, ETeleportType::TeleportPhysics);

		return bCoverLowerFoot
			? AddBox(Player, MovementFloor, FVector(80., 80., StepHeight * 0.5), FRotator::ZeroRotator, ECC_Pawn)
			: nullptr;
	}

	inline UBoxComponent* AddStep(ACharacter& Player, const ULegsIKComponent& IK, double FloorZ, bool bCoverLowerFoot)
	{
		return AddStep(Player, IK.GetLastSweep(true), IK.GetLastSweep(false), FloorZ, bCoverLowerFoot);
	}

	inline void CheckFeet(FAutomationTestBase& Test, const ACharacter& Player, const ULegsIKComponent& IK, double FloorZ)
	{
		for (bool bLeft : {true, false})
		{
			const double SurfaceZ = FloorZ + (bLeft ? 0. : StepHeight);
			const FName Sole = bLeft ? TEXT("ball_l") : TEXT("ball_r");
			const auto& Sample = IK.GetLastSweep(bLeft);
			const double SoleZ = Player.GetMesh()->GetSocketLocation(Sole).Z;
			const FString Side = FString::Printf(TEXT("%s role %d"), *Sole.ToString(), int32(Player.GetLocalRole()));
			const bool bHit = Sample.Bottom.IsSet() && FMath::IsNearlyEqual(*Sample.Bottom, SurfaceZ, SoleTolerance);
			Test.TestTrue(FString::Printf(TEXT("%s swept its support surface (hit=%d, Z=%.3f, end=%.3f, expected=%.3f cm)"),
				*Side, Sample.Hit.IsValidBlockingHit(), Sample.Bottom.Get(-1.), Sample.End.Z, SurfaceZ), bHit);
			Test.TestTrue(Side + TEXT(" retained its ankle contact target through the pelvis solve"),
				Sample.SupportAnkle.IsSet() && FMath::IsNearlyEqual(
					Sample.SupportAnkle->Z, Player.GetMesh()->GetSocketLocation(bLeft ? TEXT("foot_l") : TEXT("foot_r")).Z, SoleTolerance));
			Test.TestTrue(FString::Printf(TEXT("%s sole is on the surface (%.3f vs %.3f cm)"), *Side, SoleZ, SurfaceZ),
				FMath::IsNearlyEqual(SoleZ, SurfaceZ, SoleTolerance));
		}
	}
}
