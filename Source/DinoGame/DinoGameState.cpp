#include "DinoGameState.h"

#include "DinoPlayerState.h"
#include "Camera/PlayerCameraManager.h"
#include "DinoGame.h"
#include "DinoPlayerController.h"
#include "Objectives/DinoBoatPart.h"
#include "Objectives/DinoObjectiveSite.h"
#include "UI/DinoEndScreen.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/GameplayStatics.h"
#include "Sound/SoundBase.h"
#include "GameFramework/GameMode.h"
#include "Net/UnrealNetwork.h"

void ADinoGameState::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);

	DOREPLIFETIME(ADinoGameState, JoinCode);
	DOREPLIFETIME(ADinoGameState, RunClock);
	DOREPLIFETIME(ADinoGameState, ObjectiveStage);
	DOREPLIFETIME(ADinoGameState, RunResult);
	DOREPLIFETIME(ADinoGameState, ObjectiveSite);
	DOREPLIFETIME(ADinoGameState, ObjectivePart);
}

void ADinoGameState::MulticastNightfall_Implementation(USoundBase* Roar, float Seconds)
{
	UE_LOG(LogDinoGame, Log, TEXT("Nightfall: %s, fading to black over %.1f s."), Roar ? *Roar->GetName() : TEXT("no roar set"), Seconds);
	PlayEnding(Roar, Seconds, UDinoEndScreen::NightfallMessage, UDinoEndScreen::NightfallColour);
}

void ADinoGameState::MulticastRunWon_Implementation(USoundBase* Sound, float Seconds)
{
	UE_LOG(LogDinoGame, Log, TEXT("Run won: %s, fading to black over %.1f s."), Sound ? *Sound->GetName() : TEXT("no victory sound set"), Seconds);
	PlayEnding(Sound, Seconds, UDinoEndScreen::WonMessage, UDinoEndScreen::WonColour);
}

void ADinoGameState::PlayEnding(USoundBase* Sound, float Seconds, const FString& Message, const FLinearColor& Colour)
{
	if (Sound)
	{
		UGameplayStatics::PlaySound2D(this, Sound);
	}

	// Held at black when done: whatever follows - deaths, spectating, the round-over menu - happens
	// behind it. A seamless restart keeps the camera manager, so the next round's start clears it
	// (ADinoPlayerController), or the new round would begin in the dark.
	APlayerController* Local = UGameplayStatics::GetPlayerController(this, 0);
	if (Local && Local->IsLocalController() && Local->PlayerCameraManager)
	{
		Local->PlayerCameraManager->StartCameraFade(0.0f, 1.0f, Seconds, FLinearColor::Black, false, true);
	}
	else
	{
		UE_LOG(LogDinoGame, Warning, TEXT("Ending: no local camera to fade."));
	}

	// Then the end screen, as the fade reaches black.
	if (ADinoPlayerController* Dino = Cast<ADinoPlayerController>(Local))
	{
		Dino->ShowEndScreen(Seconds, Message, Colour);
	}
}

void ADinoGameState::SetObjective(ADinoObjectiveSite* Site, ADinoBoatPart* Part)
{
	if (HasAuthority())
	{
		ObjectiveSite = Site;
		ObjectivePart = Part;
		ForceNetUpdate();
	}
}

void ADinoGameState::SetObjectiveStage(EDinoObjectiveStage Stage)
{
	if (HasAuthority())
	{
		ObjectiveStage = Stage;
		ForceNetUpdate();
	}
}

void ADinoGameState::SetRunResult(EDinoRunResult Result)
{
	if (HasAuthority())
	{
		RunResult = Result;
		ForceNetUpdate();
	}
}

void ADinoGameState::SetRunClock(const FDinoRunClock& NewClock)
{
	if (!HasAuthority())
	{
		return;
	}
	RunClock = NewClock;

	// A game state otherwise sends updates on its own schedule; the clock should arrive with the
	// round start, not a beat after it.
	ForceNetUpdate();
}

int32 ADinoGameState::GetAlivePlayerCount() const
{
	int32 Count = 0;
	for (const APlayerState* State : PlayerArray)
	{
		if (const ADinoPlayerState* DinoState = Cast<ADinoPlayerState>(State))
		{
			Count += DinoState->IsAlive() ? 1 : 0;
		}
	}
	return Count;
}

void ADinoGameState::NotifyPlayerStatusChanged(ADinoPlayerState* Player, EDinoPlayerStatus OldStatus, EDinoPlayerStatus NewStatus)
{
	OnPlayerStatusChanged.Broadcast(Player, OldStatus, NewStatus);
}

void ADinoGameState::AddPlayerState(APlayerState* PlayerState)
{
	const int32 Before = PlayerArray.Num();
	Super::AddPlayerState(PlayerState);

	// Super ignores inactive (disconnected, kept for reconnect) PlayerStates and duplicates.
	if (PlayerArray.Num() != Before)
	{
		OnPlayerListChanged.Broadcast();
	}
}

void ADinoGameState::RemovePlayerState(APlayerState* PlayerState)
{
	const int32 Before = PlayerArray.Num();
	Super::RemovePlayerState(PlayerState);

	if (PlayerArray.Num() != Before)
	{
		OnPlayerListChanged.Broadcast();
	}
}

bool ADinoGameState::IsInLobby() const
{
	return GetMatchState() == MatchState::WaitingToStart;
}

bool ADinoGameState::IsRoundInProgress() const
{
	return GetMatchState() == MatchState::InProgress;
}

bool ADinoGameState::IsRoundOver() const
{
	return GetMatchState() == MatchState::WaitingPostMatch;
}

void ADinoGameState::SetJoinCode(const FString& NewJoinCode)
{
	if (HasAuthority())
	{
		JoinCode = NewJoinCode;
	}
}
