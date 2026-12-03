#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "DinoNightfallScreen.generated.h"

class UTextBlock;

/**
 * The last thing a lost run shows: black, and "The Dinosaurs have overwhelmed you" in red, fading
 * in. Shown as the nightfall fade reaches black (ADinoPlayerController::ShowNightfallScreen) and
 * taken down when the round-over menu opens, or a new lobby or round begins.
 *
 * Laid out in C++ like the other overlays, so there is no Blueprint to keep in step.
 */
UCLASS()
class DINOGAME_API UDinoNightfallScreen : public UUserWidget
{
	GENERATED_BODY()

public:
	static const TCHAR* Message;

protected:
	virtual void NativeOnInitialized() override;
	virtual void NativeConstruct() override;
	virtual void NativeTick(const FGeometry& MyGeometry, float InDeltaTime) override;

private:
	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> Text;

	/** Seconds since it went up, for the text's fade-in. */
	float Shown = 0.0f;
};
