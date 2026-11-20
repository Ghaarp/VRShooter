#include "InteractiveSystem/Physics/ChaosCollisionIgnoreSubsystem.h"

#include "Chaos/Collision/CollisionConstraintFlags.h"
#include "Chaos/PBDRigidsEvolutionGBF.h"
#include "Chaos/SimCallbackObject.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/World.h"
#include "PBDRigidsSolver.h"
#include "Physics/Experimental/PhysScene_Chaos.h"
#include "PhysicsEngine/BodyInstance.h"
#include "PhysicsProxy/SingleParticlePhysicsProxy.h"

namespace
{
struct FBodyIdentity
{
	Chaos::FUniqueIdx Id;
	TSharedPtr<FProxyTimestampBase, ESPMode::ThreadSafe> Timestamp;

	bool operator==(const FBodyIdentity& Other) const { return Id == Other.Id && Timestamp == Other.Timestamp; }
};

struct FBodyPair
{
	FBodyIdentity First;
	FBodyIdentity Second;

	bool operator==(const FBodyPair& Other) const { return First == Other.First && Second == Other.Second; }
};

struct FPairInput : Chaos::FSimCallbackInput
{
	TArray<FBodyPair> Pairs;
	uint64 Revision = 0;
	void Reset() { Pairs.Reset(); Revision = 0; }
};

struct FActivePair
{
	FBodyPair Identity;
	Chaos::FGeometryParticleHandle* First = nullptr;
	Chaos::FGeometryParticleHandle* Second = nullptr;
};

struct FPhysicsPairs
{
	TArray<FActivePair> Active;
	TArray<FBodyPair> Desired;
	uint64 Revision = 0;

	void Clear(Chaos::FPBDRigidsSolver& Solver)
	{
		auto& Manager = Solver.GetEvolution()->GetBroadPhase().GetIgnoreCollisionManager();
		for (const FActivePair& Pair : Active)
			Manager.RemoveIgnoreCollisions(Pair.First, Pair.Second);
		Active.Reset();
		Desired.Reset();
	}

	static Chaos::FGeometryParticleHandle* Resolve(Chaos::FPBDRigidsSolver& Solver, const FBodyIdentity& Body)
	{
		Chaos::FSingleParticlePhysicsProxy* Proxy = Solver.GetParticleProxy_PT(Body.Id);
		// Timestamp ownership prevents a recycled UniqueIdx/proxy address matching an old body.
		return Proxy && Proxy->GetSyncTimestamp() == Body.Timestamp ? Proxy->GetHandle_LowLevel() : nullptr;
	}

	void Update(Chaos::FPBDRigidsSolver& Solver)
	{
		auto& Manager = Solver.GetEvolution()->GetBroadPhase().GetIgnoreCollisionManager();
		for (int32 Index = Active.Num() - 1; Index >= 0; --Index)
			if (!Desired.Contains(Active[Index].Identity))
			{
				Manager.RemoveIgnoreCollisions(Active[Index].First, Active[Index].Second);
				Active.RemoveAtSwap(Index);
			}
		for (const FBodyPair& Pair : Desired)
		{
			if (Active.ContainsByPredicate([&](const FActivePair& Entry) { return Entry.Identity == Pair; }))
				continue;
			Chaos::FGeometryParticleHandle* First = Resolve(Solver, Pair.First);
			Chaos::FGeometryParticleHandle* Second = Resolve(Solver, Pair.Second);
			if (First && Second)
			{
				Manager.AddIgnoreCollisions(First, Second);
				Active.Add({Pair, First, Second});
			}
		}
	}
};

class FPairCallback final : public Chaos::TSimCallbackObject<FPairInput, Chaos::FSimCallbackNoOutput,
	Chaos::ESimCallbackOptions::Presimulate | Chaos::ESimCallbackOptions::ParticleUnregister>
{
public:
	explicit FPairCallback(TSharedRef<FPhysicsPairs, ESPMode::ThreadSafe> InPairs) : Pairs(MoveTemp(InPairs)) {}

	virtual void OnPreSimulate_Internal() override
	{
		if (const FPairInput* Input = GetConsumerInput_Internal(); Input && Input->Revision != Pairs->Revision)
		{
			Pairs->Desired = Input->Pairs;
			Pairs->Revision = Input->Revision;
		}
		Pairs->Update(*static_cast<Chaos::FPBDRigidsSolver*>(GetSolver()));
	}

	virtual void OnParticleUnregistered_Internal(TArray<TTuple<Chaos::FUniqueIdx, Chaos::FSingleParticlePhysicsProxy*>>& Proxies) override
	{
		auto& Manager = static_cast<Chaos::FPBDRigidsSolver*>(GetSolver())->GetEvolution()->GetBroadPhase().GetIgnoreCollisionManager();
		for (int32 Index = Pairs->Active.Num() - 1; Index >= 0; --Index)
		{
			const FActivePair& Pair = Pairs->Active[Index];
			if (Proxies.ContainsByPredicate([&](const auto& Entry)
			{
				return Entry.Key == Pair.Identity.First.Id || Entry.Key == Pair.Identity.Second.Id;
			}))
			{
				// Cached handles are PT-only and valid until this pre-destruction callback.
				// Remove both directions; Chaos's actor-wide deletion only erases its own row.
				Manager.RemoveIgnoreCollisions(Pair.First, Pair.Second);
				Pairs->Active.RemoveAtSwap(Index);
			}
		}
	}

private:
	TSharedRef<FPhysicsPairs, ESPMode::ThreadSafe> Pairs;
};

struct FComponentPair
{
	TWeakObjectPtr<UPrimitiveComponent> First;
	TWeakObjectPtr<UPrimitiveComponent> Second;
	TSet<TWeakObjectPtr<UObject>> Owners;

	bool Matches(const UPrimitiveComponent* A, const UPrimitiveComponent* B) const
	{
		return (First == A && Second == B) || (First == B && Second == A);
	}
};

struct FBodyEndpoint
{
	Chaos::FPBDRigidsSolver* Solver;
	FBodyIdentity Identity;
};

void GatherBodies(UPrimitiveComponent* Component, TArray<FBodyEndpoint>& OutBodies)
{
	auto AddBody = [&](FBodyInstance* Body)
	{
		if (!Body || !Body->IsValidBodyInstance())
			return;
		if (Chaos::FSingleParticlePhysicsProxy* Proxy = Body->GetPhysicsActor())
			if (Chaos::FPBDRigidsSolver* Solver = Proxy->GetSolver<Chaos::FPBDRigidsSolver>())
				OutBodies.Add({Solver, {Proxy->GetGameThreadAPI().UniqueIdx(), Proxy->GetSyncTimestamp()}});
	};
	if (USkeletalMeshComponent* Skeletal = Cast<USkeletalMeshComponent>(Component); Skeletal && !Skeletal->bEnablePerPolyCollision)
	{
		for (FBodyInstance* Body : Skeletal->Bodies)
			AddBody(Body);
	}
	else
		AddBody(Component->GetBodyInstance());
}
}

struct FChaosCollisionIgnoreState
{
	TArray<FComponentPair> Requests;
	TMap<TWeakObjectPtr<UPrimitiveComponent>, FDelegateHandle> Bindings;
	Chaos::FPBDRigidsSolver* Solver = nullptr;
	FPairCallback* Callback = nullptr;
	TSharedPtr<FPhysicsPairs, ESPMode::ThreadSafe> PhysicsPairs;
	TArray<FBodyPair> LastSnapshot;
	uint64 Revision = 0;
	float TimeSinceRefresh = 0.f;
};

void FChaosCollisionIgnoreStateDeleter::operator()(FChaosCollisionIgnoreState* State) const { delete State; }

UChaosCollisionIgnoreSubsystem::UChaosCollisionIgnoreSubsystem() : State(new FChaosCollisionIgnoreState()) {}
UChaosCollisionIgnoreSubsystem::~UChaosCollisionIgnoreSubsystem() = default;

void UChaosCollisionIgnoreSubsystem::SetIgnored(UObject* Owner, UPrimitiveComponent* First, UPrimitiveComponent* Second, bool bIgnore)
{
	check(IsInGameThread());
	if (!IsValid(Owner)
		|| !IsValid(First)
		|| !IsValid(Second)
		|| First == Second)
		return;
	if (First->GetWorld() != GetWorld() || Second->GetWorld() != GetWorld())
		return;
	FComponentPair* Pair = State->Requests.FindByPredicate([&](const FComponentPair& Entry) { return Entry.Matches(First, Second); });
	if (!Pair && bIgnore)
	{
		Pair = &State->Requests.AddDefaulted_GetRef();
		Pair->First = First;
		Pair->Second = Second;
	}
	if (Pair)
	{
		if (bIgnore)
			Pair->Owners.Add(Owner);
		else
			Pair->Owners.Remove(Owner);
	}
	Refresh();
}

void UChaosCollisionIgnoreSubsystem::RemoveOwner(UObject* Owner)
{
	check(IsInGameThread());
	for (FComponentPair& Pair : State->Requests)
		Pair.Owners.Remove(Owner);
	Refresh();
}

int32 UChaosCollisionIgnoreSubsystem::GetRequestCount(const UPrimitiveComponent* First, const UPrimitiveComponent* Second) const
{
	const FComponentPair* Pair = State->Requests.FindByPredicate([&](const FComponentPair& Entry) { return Entry.Matches(First, Second); });
	return Pair ? Pair->Owners.Num() : 0;
}

void UChaosCollisionIgnoreSubsystem::Refresh()
{
	check(IsInGameThread());
	State->TimeSinceRefresh = 0.f;
	for (FComponentPair& Pair : State->Requests)
		for (auto Owner = Pair.Owners.CreateIterator(); Owner; ++Owner)
			if (!Owner->IsValid())
				Owner.RemoveCurrent();
	State->Requests.RemoveAll([](const FComponentPair& Pair) { return !Pair.First.IsValid() || !Pair.Second.IsValid() || Pair.Owners.IsEmpty(); });
	TSet<TWeakObjectPtr<UPrimitiveComponent>> Components;
	TArray<FBodyPair> Snapshot;
	for (const FComponentPair& Pair : State->Requests)
	{
		Components.Add(Pair.First);
		Components.Add(Pair.Second);
		TArray<FBodyEndpoint> FirstBodies, SecondBodies;
		GatherBodies(Pair.First.Get(), FirstBodies);
		GatherBodies(Pair.Second.Get(), SecondBodies);
		for (const FBodyEndpoint& First : FirstBodies)
			for (const FBodyEndpoint& Second : SecondBodies)
			{
				if (First.Solver != Second.Solver || First.Identity == Second.Identity)
					continue;
				if (!State->Callback)
				{
					State->Solver = First.Solver;
					State->PhysicsPairs = MakeShared<FPhysicsPairs, ESPMode::ThreadSafe>();
					State->Callback = State->Solver->CreateAndRegisterSimCallbackObject_External<FPairCallback>(State->PhysicsPairs.ToSharedRef());
				}
				if (State->Solver == First.Solver)
				{
					const bool bOrdered = First.Identity.Id.Idx < Second.Identity.Id.Idx;
					Snapshot.AddUnique(bOrdered ? FBodyPair{First.Identity, Second.Identity} : FBodyPair{Second.Identity, First.Identity});
				}
			}
	}
	for (auto Binding = State->Bindings.CreateIterator(); Binding; ++Binding)
		if (!Components.Contains(Binding.Key()))
		{
			if (UPrimitiveComponent* Component = Binding.Key().Get())
			{
				Component->OnComponentPhysicsStateChanged.RemoveDynamic(this, &ThisClass::OnPhysicsStateChanged);
				if (USkeletalMeshComponent* Skeletal = Cast<USkeletalMeshComponent>(Component))
					Skeletal->UnregisterOnPhysicsCreatedDelegate(Binding.Value());
			}
			Binding.RemoveCurrent();
		}
	for (const TWeakObjectPtr<UPrimitiveComponent>& Entry : Components)
		if (!State->Bindings.Contains(Entry))
		{
			UPrimitiveComponent* Component = Entry.Get();
			Component->OnComponentPhysicsStateChanged.AddUniqueDynamic(this, &ThisClass::OnPhysicsStateChanged);
			FDelegateHandle Handle;
			if (USkeletalMeshComponent* Skeletal = Cast<USkeletalMeshComponent>(Component))
				Handle = Skeletal->RegisterOnPhysicsCreatedDelegate(FOnSkelMeshPhysicsCreated::CreateUObject(this, &ThisClass::Refresh));
			State->Bindings.Add(Entry, Handle);
		}
	if (State->Callback && Snapshot != State->LastSnapshot)
	{
		FPairInput* Input = State->Callback->GetProducerInputData_External();
		Input->Pairs = Snapshot;
		Input->Revision = ++State->Revision;
		State->LastSnapshot = MoveTemp(Snapshot);
	}
}

void UChaosCollisionIgnoreSubsystem::OnPhysicsStateChanged(UPrimitiveComponent* Component, EComponentPhysicsStateChange Change)
{
	Refresh();
}

void UChaosCollisionIgnoreSubsystem::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	if (State->Requests.IsEmpty())
		return;

	// Physics-state delegates cover normal recreation. The periodic pass catches
	// bodies published later, while weak endpoints and owners are pruned promptly.
	constexpr float RefreshInterval = 0.25f;
	State->TimeSinceRefresh += DeltaTime;
	if (State->TimeSinceRefresh >= RefreshInterval || State->Requests.ContainsByPredicate([](const FComponentPair& Pair)
	{
		if (!Pair.First.IsValid() || !Pair.Second.IsValid())
			return true;
		for (const TWeakObjectPtr<UObject>& Owner : Pair.Owners)
			if (!Owner.IsValid())
				return true;
		return false;
	}))
		Refresh();
}

TStatId UChaosCollisionIgnoreSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UChaosCollisionIgnoreSubsystem, STATGROUP_Tickables);
}

void UChaosCollisionIgnoreSubsystem::Deinitialize()
{
	State->Requests.Reset();
	Refresh();
	if (State->Callback)
	{
		// The solver owns callback lifetime. The queued clear owns only PT data, never UObjects/proxies.
		auto PhysicsPairs = State->PhysicsPairs;
		auto* Solver = State->Solver;
		Solver->EnqueueCommandImmediate([PhysicsPairs, Solver]() { PhysicsPairs->Clear(*Solver); });
		Solver->UnregisterAndFreeSimCallbackObject_External(State->Callback);
		State->Callback = nullptr;
		State->Solver = nullptr;
	}
	Super::Deinitialize();
}
