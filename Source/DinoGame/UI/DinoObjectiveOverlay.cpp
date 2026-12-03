#include "UI/DinoObjectiveOverlay.h"

#include "Blueprint/WidgetTree.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/ProgressBar.h"
#include "Components/SizeBox.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "DinoCharacter.h"
#include "DinoGame.h"
#include "DinoGameState.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerState.h"
#include "Objectives/DinoBoatPart.h"
#include "Objectives/DinoObjectiveRules.h"
#include "Objectives/DinoUseComponent.h"

namespace
{
	// Distinct names: a unity build compiles the overlays' .cpp files as one.
	UTextBlock* MakeObjectiveText(UWidgetTree& Tree, int32 FontSize)
	{
		UTextBlock* Text = Tree.ConstructWidget<UTextBlock>(UTextBlock::StaticClass());
		FSlateFontInfo Font = Text->GetFont();
		Font.Size = FontSize;
		Text->SetFont(Font);
		Text->SetColorAndOpacity(FSlateColor(FLinearColor(0.95f, 0.95f, 0.9f)));
		Text->SetJustification(ETextJustify::Center);
		Text->SetShadowOffset(FVector2D(1.0f, 1.0f));
		return Text;
	}

	/** Puts Content on the canvas, centred horizontally, its anchor at the top or bottom edge. */
	void PlaceCentred(UCanvasPanel& Canvas, UWidget* Content, bool bTop, float Offset)
	{
		if (UCanvasPanelSlot* PanelSlot = Canvas.AddChildToCanvas(Content))
		{
			const float Edge = bTop ? 0.0f : 1.0f;
			PanelSlot->SetAnchors(FAnchors(0.5f, Edge));
			PanelSlot->SetAlignment(FVector2D(0.5f, Edge));
			PanelSlot->SetAutoSize(true);
			PanelSlot->SetPosition(FVector2D(0.0f, bTop ? Offset : -Offset));
		}
	}
}

void UDinoObjectiveOverlay::NativeOnInitialized()
{
	Super::NativeOnInitialized();

	UCanvasPanel* Canvas = WidgetTree->ConstructWidget<UCanvasPanel>(UCanvasPanel::StaticClass());
	WidgetTree->RootWidget = Canvas;

	Objective = MakeObjectiveText(*WidgetTree, 18);
	PlaceCentred(*Canvas, Objective, true, 30.0f);

	UVerticalBox* Bottom = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass());
	Prompt = MakeObjectiveText(*WidgetTree, 16);
	if (UVerticalBoxSlot* PanelSlot = Bottom->AddChildToVerticalBox(Prompt))
	{
		PanelSlot->SetHorizontalAlignment(HAlign_Center);
	}
	USizeBox* BarSize = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
	BarSize->SetWidthOverride(260.0f);
	BarSize->SetHeightOverride(8.0f);
	Hold = WidgetTree->ConstructWidget<UProgressBar>(UProgressBar::StaticClass());
	Hold->SetFillColorAndOpacity(FLinearColor(0.95f, 0.8f, 0.45f));
	BarSize->SetContent(Hold);
	if (UVerticalBoxSlot* PanelSlot = Bottom->AddChildToVerticalBox(BarSize))
	{
		PanelSlot->SetHorizontalAlignment(HAlign_Center);
		PanelSlot->SetPadding(FMargin(0.0f, 6.0f, 0.0f, 0.0f));
	}
	PlaceCentred(*Canvas, Bottom, false, 170.0f);

	SetVisibility(ESlateVisibility::HitTestInvisible);
}

void UDinoObjectiveOverlay::NativeTick(const FGeometry& MyGeometry, float InDeltaTime)
{
	Super::NativeTick(MyGeometry, InDeltaTime);

	const UWorld* World = GetWorld();
	const ADinoGameState* GameState = World ? World->GetGameState<ADinoGameState>() : nullptr;
	const APlayerController* Owner = GetOwningPlayer();
	const ADinoCharacter* Me = Owner ? Cast<ADinoCharacter>(Owner->GetPawn()) : nullptr;

	// The objective line: the same stage for everyone, worded for whether you carry the part.
	FString Line;
	if (GameState)
	{
		const ADinoBoatPart* Part = GameState->GetObjectivePart();
		const ADinoCharacter* Carrier = Part ? Part->GetCarrier() : nullptr;
		const APlayerState* CarrierState = Carrier ? Carrier->GetPlayerState() : nullptr;
		Line = DinoObjectiveRules::ObjectiveText(GameState->GetObjectiveStage(), Carrier && Carrier == Me,
			CarrierState ? CarrierState->GetPlayerName() : FString(TEXT("someone")));
	}
	if (Line != ShownObjective)
	{
		ShownObjective = Line;
		Objective->SetText(FText::FromString(Line));
		UE_LOG(LogDinoGame, Log, TEXT("Objective shown: \"%s\"."), *Line);
	}

	// The prompt and the hold bar: only for a player on their feet in their own body.
	const UDinoUseComponent* Hands = Me && Me->IsStanding() ? Me->GetUse() : nullptr;
	const FString PromptText = Hands ? Hands->GetPrompt() : FString();
	Prompt->SetText(FText::FromString(PromptText));
	Prompt->SetVisibility(PromptText.IsEmpty() ? ESlateVisibility::Collapsed : ESlateVisibility::HitTestInvisible);

	const float Progress = Hands ? Hands->GetUseProgress() : 0.0f;
	Hold->SetPercent(Progress);
	if (UWidget* BarHolder = Hold->GetParent())
	{
		BarHolder->SetVisibility(Progress > 0.0f ? ESlateVisibility::HitTestInvisible : ESlateVisibility::Hidden);
	}
}
