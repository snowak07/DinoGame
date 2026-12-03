#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "DinoObjectiveOverlay.generated.h"

class UProgressBar;
class UTextBlock;

/**
 * The run's objective as one line at the top of the screen ("Find the generator and start it"),
 * and at the bottom the use prompt for what the player looks at or carries ("Hold E to start the
 * generator"), with a bar while a hold fills. No markers: finding things is the game (GDD).
 *
 * Entirely local, from what already replicates: the stage and the part on ADinoGameState, the
 * prompt and hold from the player's own UDinoUseComponent. Laid out in C++ like the other overlays.
 */
UCLASS()
class DINOGAME_API UDinoObjectiveOverlay : public UUserWidget
{
	GENERATED_BODY()

public:
	/** The objective line as shown now, for DinoSelfCheck. */
	const FString& GetObjectiveText() const { return ShownObjective; }

protected:
	virtual void NativeOnInitialized() override;
	virtual void NativeTick(const FGeometry& MyGeometry, float InDeltaTime) override;

private:
	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> Objective;

	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> Prompt;

	UPROPERTY(Transient)
	TObjectPtr<UProgressBar> Hold;

	FString ShownObjective;
};
