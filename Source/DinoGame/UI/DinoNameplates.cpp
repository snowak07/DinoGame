#include "UI/DinoNameplates.h"

#include "UI/DinoMicIcon.h"

#include "Blueprint/WidgetLayoutLibrary.h"
#include "Blueprint/WidgetTree.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/CapsuleComponent.h"
#include "Components/HorizontalBox.h"
#include "Components/HorizontalBoxSlot.h"
#include "Components/SizeBox.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "DinoCharacter.h"
#include "DinoDowned.h"
#include "DinoGame.h"
#include "DinoHealthRules.h"
#include "EngineUtils.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerState.h"
#include "Online/DinoVoiceTalker.h"
#include "DinoPlayerState.h"

namespace
{
	TAutoConsoleVariable<float> CVarNameplateRange(TEXT("dino.Nameplate.Range"), 2500.0f,
		TEXT("How far (cm) away a teammate's nameplate can be seen. Default 2500. This machine."));

	TAutoConsoleVariable<float> CVarNameplateFade(TEXT("dino.Nameplate.FadeDistance"), 500.0f,
		TEXT("Over how much of the range (cm) a nameplate fades out as a teammate walks away. Default 500. This machine."));

	/** How often each teammate's line of sight is re-traced. Positions still follow every frame. */
	constexpr double SightCheckInterval = 0.1;

	/** Voice loudness (the talker's envelope, 0-1) that counts as talking, and how long it holds. */
	constexpr float SpeakingLevel = 0.02f;
	constexpr double SpeakingHoldSeconds = 0.4;

	const FLinearColor NameColour(0.95f, 0.95f, 0.95f);
	const FLinearColor DownedColour(1.0f, 0.25f, 0.2f);

	// Distinct names: a unity build compiles the overlays' .cpp files as one.
	UTextBlock* MakeNameplateText(UWidgetTree& Tree, int32 FontSize, const FLinearColor& Colour)
	{
		UTextBlock* Text = Tree.ConstructWidget<UTextBlock>(UTextBlock::StaticClass());
		FSlateFontInfo Font = Text->GetFont();
		Font.Size = FontSize;
		Text->SetFont(Font);
		Text->SetColorAndOpacity(FSlateColor(Colour));
		Text->SetJustification(ETextJustify::Center);
		Text->SetShadowOffset(FVector2D(1.0f, 1.0f));
		return Text;
	}

	FString NameplateNameOf(const ADinoCharacter& Character)
	{
		const APlayerState* State = Character.GetPlayerState();
		return State ? State->GetPlayerName() : Character.GetName();
	}

	/** Where the plate sits: above the head standing, just above the body lying down. */
	FVector NameplateAnchor(const ADinoCharacter& Character)
	{
		if (Character.ShouldLieDown())
		{
			return Character.GetActorLocation() + FVector(0.0f, 0.0f, 30.0f);
		}
		const UCapsuleComponent* Capsule = Character.GetCapsuleComponent();
		return Character.GetActorLocation() + FVector(0.0f, 0.0f, (Capsule ? Capsule->GetScaledCapsuleHalfHeight() : 90.0f) + 30.0f);
	}
}

void UDinoNameplates::NativeOnInitialized()
{
	Super::NativeOnInitialized();

	Canvas = WidgetTree->ConstructWidget<UCanvasPanel>(UCanvasPanel::StaticClass());
	WidgetTree->RootWidget = Canvas;
	SetVisibility(ESlateVisibility::HitTestInvisible);
}

UDinoNameplates::FPlate& UDinoNameplates::FindOrAddPlate(ADinoCharacter& Character)
{
	if (FPlate* Existing = Plates.FindByPredicate([&](const FPlate& Plate) { return Plate.Character.Get() == &Character; }))
	{
		return *Existing;
	}

	FPlate& Plate = Plates.AddDefaulted_GetRef();
	Plate.Character = &Character;

	UVerticalBox* Column = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass());
	UHorizontalBox* Row = WidgetTree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass());

	// The speaking mark: a microphone left of the name, dim until they are heard talking. Drawn
	// (UDinoMicIcon), so it needs no texture and no font glyph.
	USizeBox* MicSize = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
	MicSize->SetWidthOverride(11.0f);
	MicSize->SetHeightOverride(16.0f);
	Plate.Mic = WidgetTree->ConstructWidget<UDinoMicIcon>(UDinoMicIcon::StaticClass());
	MicSize->SetContent(Plate.Mic);
	if (UHorizontalBoxSlot* PanelSlot = Row->AddChildToHorizontalBox(MicSize))
	{
		PanelSlot->SetVerticalAlignment(VAlign_Center);
		PanelSlot->SetPadding(FMargin(0.0f, 0.0f, 5.0f, 0.0f));
	}

	Plate.Name = MakeNameplateText(*WidgetTree, 14, NameColour);
	Row->AddChildToHorizontalBox(Plate.Name);

	if (UVerticalBoxSlot* PanelSlot = Column->AddChildToVerticalBox(Row))
	{
		PanelSlot->SetHorizontalAlignment(HAlign_Center);
	}

	Plate.Downed = MakeNameplateText(*WidgetTree, 11, DownedColour);
	if (UVerticalBoxSlot* PanelSlot = Column->AddChildToVerticalBox(Plate.Downed))
	{
		PanelSlot->SetHorizontalAlignment(HAlign_Center);
	}

	Plate.Root = Column;
	if (UCanvasPanelSlot* PanelSlot = Canvas->AddChildToCanvas(Column))
	{
		PanelSlot->SetAutoSize(true);
		PanelSlot->SetAlignment(FVector2D(0.5f, 1.0f));	// bottom centre on the anchor
	}
	Column->SetVisibility(ESlateVisibility::Collapsed);
	return Plate;
}

void UDinoNameplates::NativeTick(const FGeometry& MyGeometry, float InDeltaTime)
{
	Super::NativeTick(MyGeometry, InDeltaTime);

	APlayerController* Owner = GetOwningPlayer();
	UWorld* World = GetWorld();
	if (!Owner || !World || !Owner->PlayerCameraManager)
	{
		return;
	}

	// Whoever the camera is looking out of: your body, or the teammate a spectator follows.
	const FVector ViewLocation = Owner->PlayerCameraManager->GetCameraLocation();
	const AActor* Viewer = Owner->GetViewTarget();
	const double Now = World->GetRealTimeSeconds();

	for (TActorIterator<ADinoCharacter> It(World); It; ++It)
	{
		UpdatePlate(FindOrAddPlate(**It), ViewLocation, Viewer, Now);
	}

	// Bodies gone with a restart or a leaver: drop their plates.
	for (int32 Index = Plates.Num() - 1; Index >= 0; --Index)
	{
		if (!Plates[Index].Character.IsValid())
		{
			if (Plates[Index].Root)
			{
				Plates[Index].Root->RemoveFromParent();
			}
			Plates.RemoveAt(Index);
		}
	}
}

void UDinoNameplates::UpdatePlate(FPlate& Plate, const FVector& ViewLocation, const AActor* Viewer, double Now)
{
	using namespace DinoNameplateRules;

	ADinoCharacter* Character = Plate.Character.Get();
	APlayerController* Owner = GetOwningPlayer();
	if (!Character || !Owner)
	{
		return;
	}

	const FVector Anchor = NameplateAnchor(*Character);
	const bool bIsViewer = Character == Viewer || Character == Owner->GetPawn();
	const float Range = CVarNameplateRange.GetValueOnGameThread();
	Plate.Distance = FVector::Dist(ViewLocation, Character->GetActorLocation());

	// Traced at a few times a second per teammate rather than every frame; only when it could matter.
	const bool bCouldShow = Character->IsAlive() && !bIsViewer && Plate.Distance <= Range;
	if (bCouldShow && Now >= Plate.NextSightCheck)
	{
		Plate.bInSight = CanSee(ViewLocation, *Character, Viewer);
		Plate.NextSightCheck = Now + SightCheckInterval;
	}
	else if (!bCouldShow)
	{
		Plate.bInSight = false;
		Plate.NextSightCheck = 0.0;
	}

	FVector2D ScreenPosition;
	const bool bOnScreen = UWidgetLayoutLibrary::ProjectWorldLocationToWidgetPosition(Owner, Anchor, ScreenPosition, true);

	Plate.Visibility = Decide(Character->IsAlive(), bIsViewer, Plate.Distance, Range, Plate.bInSight, bOnScreen);
	const bool bShown = Plate.Visibility == EPlateVisibility::Shown;
	Plate.Root->SetVisibility(bShown ? ESlateVisibility::HitTestInvisible : ESlateVisibility::Collapsed);
	if (!bShown)
	{
		return;
	}

	if (UCanvasPanelSlot* PanelSlot = Cast<UCanvasPanelSlot>(Plate.Root->Slot))
	{
		PanelSlot->SetPosition(ScreenPosition);
	}
	Plate.Root->SetRenderOpacity(Opacity(Plate.Distance, Range, CVarNameplateFade.GetValueOnGameThread()));

	const FString Name = NameplateNameOf(*Character);
	const bool bDowned = Character->IsDowned();
	Plate.Name->SetText(FText::FromString(Name));
	Plate.Name->SetColorAndOpacity(FSlateColor(bDowned ? DownedColour : NameColour));
	Plate.Downed->SetVisibility(bDowned ? ESlateVisibility::HitTestInvisible : ESlateVisibility::Collapsed);
	if (bDowned)
	{
		Plate.Downed->SetText(FText::FromString(DownedLine(Character->GetBleedOut(), DinoHealthRules::BleedOutFull, DinoDowned::BleedOutSeconds())));
	}

	// Speaking: their voice is playing here, and loud recently. Read from the talker on their
	// PlayerState, so it is what this machine actually hears - a muted player shows no mark.
	const ADinoPlayerState* State = Character->GetPlayerState<ADinoPlayerState>();
	UDinoVoiceTalker* Talker = State ? State->GetVoiceTalker() : nullptr;
	const bool bVoicePlaying = Talker && Talker->GetCurrentAudio() != nullptr;
	const float Level = bVoicePlaying ? Talker->GetVoiceLevel() : 0.0f;
	if (Level >= SpeakingLevel)
	{
		Plate.LastLoud = Now;
	}
	Plate.bSpeaking = IsSpeaking(bVoicePlaying, Plate.LastLoud < 0.0 ? -1.0 : Now - Plate.LastLoud, SpeakingHoldSeconds);
	Plate.Mic->SetLit(Plate.bSpeaking);

	// Each first, once per teammate per round, to prove in the log that the plate works.
	if (!Plate.bLoggedShown)
	{
		Plate.bLoggedShown = true;
		UE_LOG(LogDinoGame, Log, TEXT("Nameplate: %s shown, %.0f m away."), *Name, Plate.Distance / 100.0f);
	}
	if (bDowned && !Plate.bLoggedDowned)
	{
		Plate.bLoggedDowned = true;
		UE_LOG(LogDinoGame, Log, TEXT("Nameplate: %s shown as downed (%s)."), *Name, *Plate.Downed->GetText().ToString());
	}
	if (Plate.bSpeaking && !Plate.bLoggedSpeaking)
	{
		Plate.bLoggedSpeaking = true;
		UE_LOG(LogDinoGame, Log, TEXT("Nameplate: %s shown as speaking (voice level %.3f)."), *Name, Level);
	}
}

bool UDinoNameplates::CanSee(const FVector& From, const ADinoCharacter& Target, const AActor* Viewer) const
{
	const UWorld* World = GetWorld();
	if (!World)
	{
		return false;
	}

	// The Visibility channel, as creature sight uses: walls, trees and bushes hide a teammate.
	FCollisionQueryParams Params(SCENE_QUERY_STAT(DinoNameplateSight), false, &Target);
	Params.AddIgnoredActor(Viewer);
	if (const APlayerController* Owner = GetOwningPlayer())
	{
		Params.AddIgnoredActor(Owner->GetPawn());
	}

	// Head or middle: a teammate half behind a rock is still seen.
	const FVector Points[] = { Target.GetPawnViewLocation(), Target.GetActorLocation() };
	for (const FVector& Point : Points)
	{
		if (!World->LineTraceTestByChannel(From, Point, ECC_Visibility, Params))
		{
			return true;
		}
	}
	return false;
}

FString UDinoNameplates::DescribePlates() const
{
	TArray<FString> Lines;
	for (const FPlate& Plate : Plates)
	{
		const ADinoCharacter* Character = Plate.Character.Get();
		if (!Character || Plate.Visibility == DinoNameplateRules::EPlateVisibility::IsViewer)
		{
			continue;
		}
		Lines.Add(FString::Printf(TEXT("%s: %s, %.0f m%s%s"), *NameplateNameOf(*Character), DinoNameplateRules::Describe(Plate.Visibility),
			Plate.Distance / 100.0f, Character->IsDowned() ? TEXT(", downed") : TEXT(""), Plate.bSpeaking ? TEXT(", speaking") : TEXT("")));
	}
	return Lines.IsEmpty() ? FString(TEXT("no teammates")) : FString::Join(Lines, TEXT("; "));
}
