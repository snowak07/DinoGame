#pragma once

#include "CoreMinimal.h"
#include "DinoObjectiveTypes.generated.h"

/**
 * Where the party is with the run's objective, decided by the host (ADinoGameMode, from
 * DinoObjectiveRules::StageFor) and replicated on ADinoGameState so every screen says the same.
 * Replicates as a uint8: new values go at the END.
 */
UENUM(BlueprintType)
enum class EDinoObjectiveStage : uint8
{
	/** The lobby, or a map with no objective site. */
	None			UMETA(DisplayName = "None"),

	/** Find the generator and start it. */
	StartGenerator	UMETA(DisplayName = "Start Generator"),

	/** The generator runs and the part is free: take it (again, if it was dropped). */
	TakePart		UMETA(DisplayName = "Take Part"),

	/** Someone is carrying it: get it to camp. */
	DeliverPart		UMETA(DisplayName = "Deliver Part"),

	/** Delivered: the run is won. */
	Secured			UMETA(DisplayName = "Secured"),

	/** The generator runs and its alarm sounds; the part is released when the alarm stops. */
	HoldOut			UMETA(DisplayName = "Hold Out")
};

/** How the run ended. Replicated on ADinoGameState. New values at the END. */
UENUM(BlueprintType)
enum class EDinoRunResult : uint8
{
	None	UMETA(DisplayName = "None"),
	Won		UMETA(DisplayName = "Won"),
	Lost	UMETA(DisplayName = "Lost")
};
