#include "UI/DinoEndScreen.h"

#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/TextBlock.h"

const TCHAR* UDinoEndScreen::NightfallMessage = TEXT("The Dinosaurs have overwhelmed you");
const FLinearColor UDinoEndScreen::NightfallColour(0.75f, 0.05f, 0.03f);
const TCHAR* UDinoEndScreen::WonMessage = TEXT("The boat part is secured");
const FLinearColor UDinoEndScreen::WonColour(0.95f, 0.8f, 0.45f);

namespace
{
	constexpr float TextFadeInSeconds = 1.5f;
}

void UDinoEndScreen::SetEnding(const FString& InMessage, const FLinearColor& InColour)
{
	Message = InMessage;
	Colour = InColour;
	if (Text)
	{
		Text->SetText(FText::FromString(Message));
		Text->SetColorAndOpacity(FSlateColor(Colour));
	}
}

void UDinoEndScreen::NativeOnInitialized()
{
	Super::NativeOnInitialized();

	// Black behind the text, so the screen is black whatever the camera fade is doing.
	UBorder* Black = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass());
	Black->SetBrushColor(FLinearColor::Black);
	Black->SetHorizontalAlignment(HAlign_Center);
	Black->SetVerticalAlignment(VAlign_Center);
	WidgetTree->RootWidget = Black;

	Text = WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass());
	FSlateFontInfo Font = Text->GetFont();
	Font.Size = 44;
	Text->SetFont(Font);
	Text->SetJustification(ETextJustify::Center);
	Black->SetContent(Text);
	SetEnding(Message, Colour);

	SetVisibility(ESlateVisibility::HitTestInvisible);
}

void UDinoEndScreen::NativeConstruct()
{
	Super::NativeConstruct();
	Shown = 0.0f;
	if (Text)
	{
		Text->SetRenderOpacity(0.0f);
	}
}

void UDinoEndScreen::NativeTick(const FGeometry& MyGeometry, float InDeltaTime)
{
	Super::NativeTick(MyGeometry, InDeltaTime);
	if (Text && Shown < TextFadeInSeconds)
	{
		Shown += InDeltaTime;
		Text->SetRenderOpacity(FMath::Clamp(Shown / TextFadeInSeconds, 0.0f, 1.0f));
	}
}
