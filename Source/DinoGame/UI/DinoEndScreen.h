#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "DinoEndScreen.generated.h"

class UTextBlock;

/**
 * The last thing a run shows: black, and one line fading in - "The Dinosaurs have overwhelmed you"
 * in red when the night takes the party, "The boat part is secured" when they win. Shown as the
 * screen's fade reaches black (ADinoPlayerController::ShowEndScreen) and taken down when the
 * round-over menu opens, or a new lobby or round begins.
 *
 * Laid out in C++ like the other overlays, so there is no Blueprint to keep in step.
 */
UCLASS()
class DINOGAME_API UDinoEndScreen : public UUserWidget
{
	GENERATED_BODY()

public:
	static const TCHAR* NightfallMessage;
	static const FLinearColor NightfallColour;
	static const TCHAR* WonMessage;
	static const FLinearColor WonColour;

	/** What it says, and in what colour. Set before it goes up. */
	void SetEnding(const FString& Message, const FLinearColor& Colour);

	const FString& GetMessage() const { return Message; }

protected:
	virtual void NativeOnInitialized() override;
	virtual void NativeConstruct() override;
	virtual void NativeTick(const FGeometry& MyGeometry, float InDeltaTime) override;

private:
	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> Text;

	FString Message;
	FLinearColor Colour = FLinearColor::White;

	/** Seconds since it went up, for the text's fade-in. */
	float Shown = 0.0f;
};
