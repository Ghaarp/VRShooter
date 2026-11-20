// Fill out your copyright notice in the Description page of Project Settings.

#include "NiagaraBulletTracer.h"
#include "Components/AudioComponent.h"
#include "NiagaraComponent.h"

namespace
{
const FName BeamEndParameter(TEXT("User.BeamEnd"));
const FName DestroyBulletParameter(TEXT("User.DestroyBullet"));
}

ANiagaraBulletTracer::ANiagaraBulletTracer()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = false;

	Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	SetRootComponent(Root);

	Tracer = CreateDefaultSubobject<UNiagaraComponent>(TEXT("Tracer"));
	Tracer->bAutoActivate = false;
	Tracer->SetupAttachment(Root);

	HitSound = CreateDefaultSubobject<UAudioComponent>(TEXT("HitSound"));
	HitSound->SetupAttachment(Tracer);
	HitSound->bAutoActivate = false;
}

void ANiagaraBulletTracer::BeginPlay()
{
	Super::BeginPlay();
	if (IsValid(Tracer))
	{
		Tracer->SetAutoDestroy(false);
		Tracer->OnSystemFinished.AddDynamic(this, &ANiagaraBulletTracer::OnTracerFinished);
	}
}

void ANiagaraBulletTracer::ActivateActor(FVector InitialPosition, FVector InputEndPosition)
{
	if (bIsActivated || !IsValid(Tracer) || !Tracer->GetAsset())
		return;

	if (IsValid(HitSound))
		HitSound->Stop();
	SetActorLocation(InitialPosition);
	EndPosition = InputEndPosition;
	DistanceToTarget = FVector::Dist(InitialPosition, EndPosition);
	Traveled = 0.f;
	Lifetime = 0.f;
	bReachedEndpoint = false;

	Tracer->SetWorldRotation((EndPosition - InitialPosition).Rotation());
	Tracer->SetVariablePosition(BeamEndParameter, FVector::ZeroVector);
	Tracer->SetVariableBool(DestroyBulletParameter, false);
	Tracer->SetVisibility(true);
	bIsActivated = true;
	SetActorTickEnabled(true);
	Tracer->Activate(true);
}

void ANiagaraBulletTracer::OnTracerFinished(UNiagaraComponent* FinishedComponent)
{
	bIsActivated = false;
	SetActorTickEnabled(false);
	FinishedComponent->SetVisibility(false);
}

void ANiagaraBulletTracer::PlayEndSound()
{
	if (!IsValid(HitSound))
		return;
	HitSound->SetWorldLocation(EndPosition);
	HitSound->Activate(true);
	HitSound->FadeOut(2.f, 0.f, EAudioFaderCurve::Linear);
}

void ANiagaraBulletTracer::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	if (!bIsActivated)
		return;
	if (!IsValid(Tracer))
	{
		bIsActivated = false;
		SetActorTickEnabled(false);
		return;
	}

	if (!bReachedEndpoint)
	{
		Traveled = FMath::Min(Traveled + BeamSpeed * DeltaTime, DistanceToTarget);
		Tracer->SetVariablePosition(BeamEndParameter, FVector(Traveled, 0, 0));
		if (Traveled >= DistanceToTarget)
		{
			bReachedEndpoint = true;
			PlayEndSound();
			Tracer->SetVariableBool(DestroyBulletParameter, true);
		}
	}

	Lifetime += DeltaTime;
	if (Lifetime >= GetMaxLifetime())
	{
		Tracer->DeactivateImmediate();
		if (bIsActivated)
			OnTracerFinished(Tracer);
	}
}
