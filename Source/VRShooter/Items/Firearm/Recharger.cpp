#include "Items/Firearm/Recharger.h"

#include "InteractiveSystem/Component/InteractionPoint.h"
#include "InteractiveSystem/Player/Component/ItemSlot.h"

bool IRecharger::RequestRechargeAttachment(UItemSlot& Target, bool bInstant)
{
	UInteractionPoint* Point = GetRechargeAttachmentPoint(Target);
	if (!IsValid(Point)
		|| !Point->IsInteractionEnabled()
		|| !Target.IsInteractionEnabled()
		|| !Target.IsAvailableForInteraction()
		|| Point->GetWorld() != Target.GetWorld()
		|| Point->GetInteractablePointType() != Target.GetInteractablePointType())
		return false;

	Target.SetRequestedInteractionPoint(TScriptInterface<IInteractableSlavePoint>(Point), bInstant);
	return Target.GetRequestedInteractionPoint() == Point;
}
