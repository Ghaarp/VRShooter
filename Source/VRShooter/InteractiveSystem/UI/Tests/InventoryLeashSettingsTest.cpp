#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "InteractiveSystem/UI/InventoryInteractionUIComponent.h"
#include "Player/VRPlayer.h"
#include "Tests/InventoryTestTypes.h"
#include "Camera/CameraComponent.h"
#include "Components/WidgetComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInstanceConstant.h"
#include "UObject/UnrealType.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FInventoryLeashSettingsTest, "VRShooter.Interaction.UI.InventoryLeashSettings",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FInventoryLeashSettingsTest::RunTest(const FString& Parameters)
{
	const auto Init = UWorld::InitializationValues().CreatePhysicsScene(true).ShouldSimulatePhysics(true)
		.EnableTraceCollision(true).CreateNavigation(false).CreateAISystem(false);
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, MakeUniqueObjectName(GetTransientPackage(), UWorld::StaticClass()),
		nullptr, true, ERHIFeatureLevel::Num, &Init);
	GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
	World->InitializeActorsForPlay(FURL());
	UClass* Class = LoadClass<AVRPlayer>(nullptr, TEXT("/Game/Player/BP_VRPlayer.BP_VRPlayer_C"));
	AVRPlayer* Player = Class ? World->SpawnActor<AVRPlayer>(Class) : nullptr;
	if (!TestNotNull(TEXT("Saved VR player Blueprint spawns"), Player))
	{
		World->DestroyWorld(false);
		GEngine->DestroyWorldContext(World);
		return false;
	}
	APlayerController* Controller = World->SpawnActor<APlayerController>();
	Controller->SetAsLocalPlayerController();
	Controller->Possess(Player);
	const TInlineComponentArray<UInventorySlot*> Slots(Player);
	for (UInventorySlot* Slot : Slots)
	{
		Slot->SetSocketName(NAME_None);
		Slot->InteractionSocketName = NAME_None;
	}
	Player->DispatchBeginPlay();
	Player->GetCamera()->SetWorldLocationAndRotation(FVector(-100., 0., 100.), FRotator::ZeroRotator);
	const TInlineComponentArray<UHandSlot*> Hands(Player);
	for (UHandSlot* Hand : Hands)
		Hand->SetWorldLocation(FVector(100., 0., 100.));
	for (int32 Index = 0; Index < Slots.Num(); ++Index)
	{
		Slots[Index]->SetWorldLocation(FVector(100., 0., 100.));
		Slots[Index]->SetInteractionRange(64.f);
		AInventoryTestItem* Item = World->SpawnActor<AInventoryTestItem>(FVector(1000. + Index * 500., 0., 100.), FRotator::ZeroRotator);
		FindFProperty<FBoolProperty>(UInteractionPoint::StaticClass(), TEXT("bIsMainPoint"))->SetPropertyValue_InContainer(Item->Grip, true);
		Item->DispatchBeginPlay();
		Slots[Index]->SetRequestedInteractionPoint(TScriptInterface<IInteractableSlavePoint>(Item->Outer), true);
		Item->Outer->ReconcileAttachment();
		TestTrue(TEXT("Fixture stores a real item in every inventory slot"), Slots[Index]->IsWeldedTo(Item->Outer));
	}
	FStructProperty* Property = FindFProperty<FStructProperty>(AVRPlayer::StaticClass(), TEXT("InventoryLeashSettings"));
	FInventoryLeashSettings& Settings = *Property->ContainerPtrToValuePtr<FInventoryLeashSettings>(Player);
	Settings.Distance = 180.f;
	Settings.SlotAnchorRadius = 40.f;
	Settings.LabelWidth = 20.f;
	Settings.LabelHeight = 4.f;
	Settings.LabelGap = 2.f;
	Settings.LabelFont.Size = 32;
	Settings.LineThickness = 0.35f;
	Settings.LineThicknessPercent = 150.f;
	Settings.Color = FLinearColor(0.2f, 0.7f, 1.f, 1.f);
	Settings.LabelResolution = 512;
	Settings.SortPriority = 1234;
	const TInlineComponentArray<UInventoryInteractionUIComponent*> Callouts(Player);
	TestEqual(TEXT("All four native slot leashes inherit from the saved Blueprint"), Callouts.Num(), 4);
	for (const UInventoryInteractionUIComponent* UI : Callouts)
		AddInfo(FString::Printf(TEXT("Existing component settings: %s distance=%.1f radius=%.1f font=%.1f thickness=%.2f color=%s"),
			*UI->GetName(), UI->Distance, UI->SlotAnchorRadius, UI->LabelFont.Size, UI->LineThickness, *UI->Color.ToString()));
	TArray<TWeakObjectPtr<UWidgetComponent>> InitialLabels;
	UMaterialInterface* ValidOverlayParent = nullptr;
	auto FindVisual = [&](const UInventoryInteractionUIComponent* UI, const TCHAR* Suffix) -> UPrimitiveComponent*
	{
		const FString Prefix = UI->GetName() + Suffix;
		for (UPrimitiveComponent* Component : TInlineComponentArray<UPrimitiveComponent*>(Player))
			if (Component->GetName().StartsWith(Prefix))
				return Component;
		return nullptr;
	};
	auto CheckGeometry = [&](UInventoryInteractionUIComponent* UI)
	{
		UI->TickComponent(0.01f, LEVELTICK_All, nullptr);
		TestTrue(TEXT("Real VR inventory leash remains available"), UI->IsCalloutVisible());
		UStaticMeshComponent* Line = Cast<UStaticMeshComponent>(FindVisual(UI, TEXT("_Underline")));
		if (!TestNotNull(TEXT("Slot renders its underline"), Line))
			return;
		const double HalfLength = Line->GetStaticMesh()->GetBounds().BoxExtent.Z * Line->GetComponentScale().Z;
		const FVector Joint = Player->GetCamera()->GetComponentTransform().InverseTransformPosition(Line->GetComponentLocation() - Line->GetUpVector() * HalfLength);
		TestTrue(TEXT("Every rendered joint uses the player's current plane distance"), FMath::IsNearlyEqual(Joint.X, double(Settings.Distance), 0.001));
		TestTrue(TEXT("Every rendered joint uses the player's current circular radius"), FMath::IsNearlyEqual(FVector2D(Joint.Y, Joint.Z).Size(), double(Settings.SlotAnchorRadius), 0.001));
		TestTrue(TEXT("All rendered lines use the shared thickness multiplier"), FMath::IsNearlyEqual(
			Line->GetStaticMesh()->GetBounds().BoxExtent.X * 2. * Line->GetComponentScale().X,
			double(Settings.LineThickness * Settings.LineThicknessPercent / 100.f), 0.001));
		TestEqual(TEXT("Shared sort priority reaches rendered meshes"), Line->TranslucencySortPriority, Settings.SortPriority);
		UMaterialInstanceDynamic* Material = Cast<UMaterialInstanceDynamic>(Line->GetMaterial(0));
		if (TestNotNull(TEXT("Rendered line uses a material instance"), Material))
		{
			FLinearColor Tint;
			Material->GetVectorParameterValue(FMaterialParameterInfo(TEXT("TintColorAndOpacity")), Tint);
			TestTrue(TEXT("Shared color reaches the material"), Tint.Equals(Settings.Color));
			if (Settings.OverlayMaterial)
				TestTrue(TEXT("Changing shared overlay rebuilds the rendered material"), Material->Parent == Settings.OverlayMaterial);
			ValidOverlayParent = Material->GetMaterial();
		}
	};
	for (UInventoryInteractionUIComponent* UI : Callouts)
	{
		CheckGeometry(UI);
		InitialLabels.Add(Cast<UWidgetComponent>(FindVisual(UI, TEXT("_Label"))));
	}
	Settings.Distance = 220.f;
	Settings.SlotAnchorRadius = 60.f;
	Settings.Color = FLinearColor::Green;
	Settings.LabelFont.Size = 48;
	if (ValidOverlayParent)
	{
		UMaterialInstanceConstant* Overlay = NewObject<UMaterialInstanceConstant>(Player);
		Overlay->SetParentEditorOnly(ValidOverlayParent);
		Settings.OverlayMaterial = Overlay;
	}
	for (UInventoryInteractionUIComponent* UI : Callouts)
		CheckGeometry(UI);
	for (const TWeakObjectPtr<UWidgetComponent>& Label : InitialLabels)
		TestFalse(TEXT("Font and overlay changes invalidate every old Slate label"), Label.IsValid());
	World->DestroyWorld(false);
	GEngine->DestroyWorldContext(World);
	return true;
}

#endif
