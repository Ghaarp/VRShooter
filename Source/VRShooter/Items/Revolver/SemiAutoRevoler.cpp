#include "Items/Revolver/SemiAutoRevoler.h"

void ASemiAutoRevoler::BeginPlay()
{
	Super::BeginPlay();
	if (HasAuthority())
	{
		NotifyBoltEnd(true);
		NotifyBoltEnd(false);
	}
}

void ASemiAutoRevoler::StartAutomaticStroke(float Elapsed)
{
	if (GetShootComponent())
		CycleRemaining = GetShootComponent()->GetShotInterval() - Elapsed;
}

void ASemiAutoRevoler::TickBolt(float DeltaSeconds)
{
	if (!IsAutomaticStrokeActive())
		return;
	CycleRemaining -= DeltaSeconds;
	if (CycleRemaining <= 0.f)
	{
		NotifyBoltEnd(true);
		NotifyBoltEnd(false);
	}
}
