#include "InteractiveSystem/Physics/ItemCollisionIgnores.h"

#include "Components/CapsuleComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "InteractiveSystem/Physics/ChaosCollisionIgnoreSubsystem.h"
#include "InteractiveSystem/Physics/CollisionSeparation.h"

void FItemCollisionIgnores::FPair::RestoreMovementIgnores() const
{
	if (UPrimitiveComponent* OtherComponent = Other.Get())
		OtherComponent->IgnoreComponentWhenMoving(Body.Get(), bOtherIgnoredBody);
	if (UPrimitiveComponent* BodyComponent = Body.Get())
		BodyComponent->IgnoreComponentWhenMoving(Other.Get(), bBodyIgnoredOther);
}

void FItemCollisionIgnores::Update(AActor& Item, TConstArrayView<UPrimitiveComponent*> Capsules,
	TConstArrayView<UPrimitiveComponent*> Hands, TConstArrayView<UPrimitiveComponent*> Bodies)
{
	UWorld* World = Item.GetWorld();
	if (!World)
		return;

	// Hands release independently. Capsule exclusions survive the last active grip or session.
	for (FPair& Pair : Pairs)
		Pair.bReleased = !Hands.Contains(Pair.Other.Get())
			&& (Capsules.IsEmpty() || !Pair.Other.IsValid() || !Pair.Other->IsA<UCapsuleComponent>());

	auto* Registry = World->GetSubsystem<UChaosCollisionIgnoreSubsystem>();
	for (const auto Endpoints : {Capsules, Hands})
		for (UPrimitiveComponent* Other : Endpoints)
			for (UPrimitiveComponent* Body : Bodies)
			{
				if (Pairs.ContainsByPredicate([&](const FPair& Pair) { return Pair.Other == Other && Pair.Body == Body; }))
					continue;
				FPair& Pair = Pairs.AddDefaulted_GetRef();
				Pair.Other = Other;
				Pair.Body = Body;
				Pair.bOtherIgnoredBody = Other->GetMoveIgnoreComponents().Contains(Body);
				Pair.bBodyIgnoredOther = Body->GetMoveIgnoreComponents().Contains(Other);
				Other->IgnoreComponentWhenMoving(Body, true);
				Body->IgnoreComponentWhenMoving(Other, true);
				if (Registry)
					Registry->SetIgnored(&Item, Other, Body, true);
			}
}

void FItemCollisionIgnores::RestoreSeparated(AActor& Item)
{
	for (int32 Index = Pairs.Num() - 1; Index >= 0; --Index)
	{
		const FPair& Pair = Pairs[Index];
		UPrimitiveComponent* Other = Pair.Other.Get();
		UPrimitiveComponent* Body = Pair.Body.Get();
		if (Other && Body && (!Pair.bReleased || !InteractionCollision::AreComponentsSeparated(Other, Body)))
			continue;
		if (UWorld* World = Item.GetWorld())
			if (auto* Registry = World->GetSubsystem<UChaosCollisionIgnoreSubsystem>())
				Registry->SetIgnored(&Item, Other, Body, false);
		Pair.RestoreMovementIgnores();
		Pairs.RemoveAtSwap(Index);
	}
}

void FItemCollisionIgnores::Clear(AActor& Item)
{
	// Component EndPlay can reach the item after its world is gone.
	if (UWorld* World = Item.GetWorld())
		if (auto* Registry = World->GetSubsystem<UChaosCollisionIgnoreSubsystem>())
			Registry->RemoveOwner(&Item);
	for (const FPair& Pair : Pairs)
		if (Pair.Other.IsValid() && Pair.Body.IsValid())
			Pair.RestoreMovementIgnores();
	Pairs.Reset();
}
