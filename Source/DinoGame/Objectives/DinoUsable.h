#pragma once

#include "CoreMinimal.h"
#include "UObject/Interface.h"
#include "DinoUsable.generated.h"

class ADinoCharacter;

UINTERFACE(MinimalAPI, meta = (CannotImplementInterfaceInBlueprint))
class UDinoUsable : public UInterface
{
	GENERATED_BODY()
};

/**
 * Something a player uses with the use key (E): looked at within reach, then pressed - or held,
 * for something that takes time. UDinoUseComponent finds it, shows its prompt, runs the hold on
 * the host and calls CompleteUse there. The generator and the boat part are the first two.
 *
 * Everything here is asked on whichever machine needs it - the prompt on the player's own, the
 * checks and the completion on the host - so answers must come from replicated state.
 */
class DINOGAME_API IDinoUsable
{
	GENERATED_BODY()

public:
	/** What the prompt says when User looks at it: "Hold E to start the generator". Empty hides it. */
	virtual FString GetUsePrompt(const ADinoCharacter& User) const = 0;

	/** Whether User may use it now; when not, why, for the log. Asked again every tick of a hold. */
	virtual bool CanBeUsedBy(const ADinoCharacter& User, FString& OutWhyNot) const = 0;

	/** Seconds the key must be held; 0 for a press. */
	virtual float GetUseSeconds(const ADinoCharacter& User) const { return 0.0f; }

	/** Host only: the press or hold is done. */
	virtual void CompleteUse(ADinoCharacter& User) = 0;

	/** Host only: User started holding the key on it (not called for a press). For sounds and the like. */
	virtual void OnUseBegan(ADinoCharacter& User) {}

	/** Host only: a hold on it ended - finished (just before CompleteUse) or let go. User may be gone. */
	virtual void OnUseEnded(ADinoCharacter* User, bool bFinished) {}
};
