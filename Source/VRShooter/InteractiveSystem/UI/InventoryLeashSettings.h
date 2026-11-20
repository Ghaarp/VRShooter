#pragma once

#include "CoreMinimal.h"
#include "Fonts/SlateFontInfo.h"
#include "InventoryLeashSettings.generated.h"

class UMaterialInterface;

/** Shared presentation for all four inventory-slot Leashes. Distances are physical centimeters. */
USTRUCT(BlueprintType)
struct VRSHOOTER_API FInventoryLeashSettings
{
	GENERATED_BODY()

	FInventoryLeashSettings();

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Layout", meta=(ClampMin="10.0", Units="cm"))
	float Distance = 100.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Layout", meta=(ClampMin="0.0", Units="cm"))
	float SlotAnchorRadius = 25.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Layout", meta=(ClampMin="0.0", Units="Percent"))
	float AnchorRadiusPercent = 100.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Layout", meta=(ClampMin="5.0", ClampMax="75.0"))
	FVector2D SafeHalfAngles = FVector2D(35., 25.);

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Text", meta=(ClampMin="1.0", Units="cm"))
	float LabelWidth = 28.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Text", meta=(ClampMin="0.1", Units="cm"))
	float LabelHeight = 5.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Text")
	FSlateFontInfo LabelFont;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Text", meta=(ClampMin="0.0"))
	float LabelPaddingSpaces = 1.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Text", meta=(ClampMin="0.0", Units="cm"))
	float LabelGap = 1.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Lines", meta=(ClampMin="0.01", Units="cm"))
	float LineThickness = 0.15f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Lines", meta=(ClampMin="1.0", Units="Percent"))
	float LineThicknessPercent = 100.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Lines")
	FLinearColor Color = FLinearColor::White;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Rendering", meta=(ClampMin="64", ClampMax="2048"))
	int32 LabelResolution = 1024;

	/** Precompiled translucent Widget3DPassThrough-compatible overlay material. Required for cooked builds. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Rendering")
	TObjectPtr<UMaterialInterface> OverlayMaterial;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Rendering")
	int32 SortPriority = 10000;
};
