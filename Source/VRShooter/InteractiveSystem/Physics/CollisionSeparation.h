#pragma once

class UPrimitiveComponent;

namespace InteractionCollision
{
// Direct geometry test, independent of query channels, overlap events and pair ignores.
// Missing physics state is not proof of separation; retry after recreation.
bool AreComponentsSeparated(UPrimitiveComponent* First, UPrimitiveComponent* Second);
}
