#include "UI/DinoMicIcon.h"

#include "Rendering/DrawElements.h"

const FLinearColor UDinoMicIcon::LitColour(0.3f, 1.0f, 0.4f, 1.0f);
const FLinearColor UDinoMicIcon::QuietColour(0.75f, 0.75f, 0.75f, 0.45f);

UDinoMicIcon::UDinoMicIcon(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer)
{
	CapsuleBrush.DrawAs = ESlateBrushDrawType::RoundedBox;
	CapsuleBrush.TintColor = FSlateColor(FLinearColor::White);
	CapsuleBrush.OutlineSettings.RoundingType = ESlateBrushRoundingType::FixedRadius;
	CapsuleBrush.OutlineSettings.Width = 0.0f;
}

int32 UDinoMicIcon::NativePaint(const FPaintArgs& Args, const FGeometry& AllottedGeometry, const FSlateRect& MyCullingRect,
	FSlateWindowElementList& OutDrawElements, int32 LayerId, const FWidgetStyle& InWidgetStyle, bool bParentEnabled) const
{
	LayerId = Super::NativePaint(Args, AllottedGeometry, MyCullingRect, OutDrawElements, LayerId, InWidgetStyle, bParentEnabled);

	const FVector2f Size = AllottedGeometry.GetLocalSize();
	if (Size.X <= 0.0f || Size.Y <= 0.0f)
	{
		return LayerId;
	}

	const FLinearColor Colour = (bLit ? LitColour : QuietColour) * InWidgetStyle.GetColorAndOpacityTint();
	const float Line = FMath::Max(1.0f, Size.X * 0.12f);
	const float CentreX = Size.X * 0.5f;

	// Capsule: the head of the mic, upper part, rounded all round.
	const FVector2f CapsuleSize(Size.X * 0.42f, Size.Y * 0.56f);
	CapsuleBrush.OutlineSettings.CornerRadii = FVector4(CapsuleSize.X * 0.5f);	// fully round ends
	FSlateDrawElement::MakeBox(OutDrawElements, LayerId + 1,
		AllottedGeometry.ToPaintGeometry(CapsuleSize, FSlateLayoutTransform(FVector2f(CentreX - CapsuleSize.X * 0.5f, 0.0f))),
		&CapsuleBrush, ESlateDrawEffect::None, Colour);

	// Cradle: a U around the capsule's lower half, then the stand and the base.
	const float CradleRadius = Size.X * 0.38f;
	const float CradleCentreY = Size.Y * 0.36f;
	TArray<FVector2f> Cradle;
	constexpr int32 Segments = 12;
	for (int32 Step = 0; Step <= Segments; ++Step)
	{
		const float Angle = PI * Step / Segments;	// right, round the bottom, to left (y points down)
		Cradle.Add(FVector2f(CentreX + CradleRadius * FMath::Cos(Angle), CradleCentreY + CradleRadius * FMath::Sin(Angle)));
	}
	FSlateDrawElement::MakeLines(OutDrawElements, LayerId + 1, AllottedGeometry.ToPaintGeometry(), Cradle,
		ESlateDrawEffect::None, Colour, true, Line);

	const float StandTop = CradleCentreY + CradleRadius;
	const float BaseY = Size.Y - Line * 0.5f;
	FSlateDrawElement::MakeLines(OutDrawElements, LayerId + 1, AllottedGeometry.ToPaintGeometry(),
		TArray<FVector2f>{ FVector2f(CentreX, StandTop), FVector2f(CentreX, BaseY) }, ESlateDrawEffect::None, Colour, true, Line);
	FSlateDrawElement::MakeLines(OutDrawElements, LayerId + 1, AllottedGeometry.ToPaintGeometry(),
		TArray<FVector2f>{ FVector2f(Size.X * 0.25f, BaseY), FVector2f(Size.X * 0.75f, BaseY) }, ESlateDrawEffect::None, Colour, true, Line);

	return LayerId + 1;
}
