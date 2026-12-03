#include "UI/DinoNightfallScreen.h"

#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/TextBlock.h"

const TCHAR* UDinoNightfallScreen::Message = TEXT("The Dinosaurs have overwhelmed you");

namespace
{
	constexpr float TextFadeInSeconds = 1.5f;
	const FLinearColor NightfallRed(0.75f, 0.05f, 0.03f);
}

void UDinoNightfallScreen::NativeOnInitialized()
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
	Text->SetColorAndOpacity(FSlateColor(NightfallRed));
	Text->SetJustification(ETextJustify::Center);
	Text->SetText(FText::FromString(Message));
	Black->SetContent(Text);

	SetVisibility(ESlateVisibility::HitTestInvisible);
}

void UDinoNightfallScreen::NativeConstruct()
{
	Super::NativeConstruct();
	Shown = 0.0f;
	if (Text)
	{
		Text->SetRenderOpacity(0.0f);
	}
}

void UDinoNightfallScreen::NativeTick(const FGeometry& MyGeometry, float InDeltaTime)
{
	Super::NativeTick(MyGeometry, InDeltaTime);
	if (Text && Shown < TextFadeInSeconds)
	{
		Shown += InDeltaTime;
		Text->SetRenderOpacity(FMath::Clamp(Shown / TextFadeInSeconds, 0.0f, 1.0f));
	}
}
