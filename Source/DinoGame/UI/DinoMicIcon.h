#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "Styling/SlateBrush.h"
#include "DinoMicIcon.generated.h"

/**
 * A small microphone, drawn rather than loaded: capsule, cradle, stand and base. Dim while quiet,
 * lit while the player is heard talking.
 *
 * Drawn in NativePaint so there is no texture or font glyph to import, cook, or find missing in a
 * packaged build - the default font has no microphone symbol. Takes its size from whatever holds
 * it (a size box in UDinoNameplates); the shape scales to fit.
 */
UCLASS()
class DINOGAME_API UDinoMicIcon : public UUserWidget
{
	GENERATED_BODY()

public:
	UDinoMicIcon(const FObjectInitializer& ObjectInitializer);

	void SetLit(bool bInLit) { bLit = bInLit; }
	bool IsLit() const { return bLit; }

	static const FLinearColor LitColour;
	static const FLinearColor QuietColour;

protected:
	virtual int32 NativePaint(const FPaintArgs& Args, const FGeometry& AllottedGeometry, const FSlateRect& MyCullingRect,
		FSlateWindowElementList& OutDrawElements, int32 LayerId, const FWidgetStyle& InWidgetStyle, bool bParentEnabled) const override;

private:
	bool bLit = false;

	/**
	 * The capsule: a fully rounded box, white, tinted when drawn. A plain FSlateBrush set up in the
	 * constructor, because generated code needs every member default-constructible and
	 * FSlateRoundedBoxBrush is not. Its corner radius follows the capsule's width at each paint.
	 */
	mutable FSlateBrush CapsuleBrush;
};
