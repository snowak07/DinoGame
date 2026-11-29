#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "UI/DinoNameplateRules.h"
#include "DinoNameplates.generated.h"

class ADinoCharacter;
class UDinoMicIcon;
class UCanvasPanel;
class UTextBlock;
class UWidget;

/**
 * Teammates' names over their heads, for the teammates you could see right now
 * (DinoNameplateRules::Decide). Red with "DOWNED" and their bleed-out while down. A microphone
 * beside the name lights up while you can hear them talking (UDinoMicIcon).
 *
 * Laid out in C++ (WidgetTree->ConstructWidget) like the other overlays, so there is no Blueprint
 * to keep in step. Entirely local: every machine decides from what it sees, so nothing replicates
 * for it beyond what already does (names, vitals, voices).
 *
 * Range and fade are dino.Nameplate.* (docs/CONSOLE.md).
 */
UCLASS()
class DINOGAME_API UDinoNameplates : public UUserWidget
{
	GENERATED_BODY()

public:
	/** One line per teammate, for DinoSelfCheck: "Sam: shown, 12 m" / "Alex: out of sight, 18 m". */
	FString DescribePlates() const;

protected:
	virtual void NativeOnInitialized() override;
	virtual void NativeTick(const FGeometry& MyGeometry, float InDeltaTime) override;

private:
	struct FPlate
	{
		TWeakObjectPtr<ADinoCharacter> Character;

		// Kept alive by the widget tree they are built in, not by these pointers.
		UWidget* Root = nullptr;
		UTextBlock* Name = nullptr;
		UTextBlock* Downed = nullptr;
		UDinoMicIcon* Mic = nullptr;

		DinoNameplateRules::EPlateVisibility Visibility = DinoNameplateRules::EPlateVisibility::NoBody;
		float Distance = 0.0f;
		bool bInSight = false;
		double NextSightCheck = 0.0;
		double LastLoud = -1.0;
		bool bSpeaking = false;

		// For the log: each of these is logged the first time it happens, per teammate.
		bool bLoggedShown = false;
		bool bLoggedDowned = false;
		bool bLoggedSpeaking = false;
	};

	FPlate& FindOrAddPlate(ADinoCharacter& Character);
	void UpdatePlate(FPlate& Plate, const FVector& ViewLocation, const AActor* Viewer, double Now);

	/** Nothing but the target itself between the camera and its head or middle. */
	bool CanSee(const FVector& From, const ADinoCharacter& Target, const AActor* Viewer) const;

	UPROPERTY(Transient)
	TObjectPtr<UCanvasPanel> Canvas;

	TArray<FPlate> Plates;
};
