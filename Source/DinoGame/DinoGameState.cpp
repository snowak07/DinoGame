#include "DinoGameState.h"

#include "DinoPlayerState.h"
#include "Camera/PlayerCameraManager.h"
#include "DinoGame.h"
#include "DinoPlayerController.h"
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
}

void ADinoGameState::MulticastNightfall_Implementation(USoundBase* Roar, float Seconds)
{
	if (Roar)
	{
		UGameplayStatics::PlaySound2D(this, Roar);
	}

	// Held at black when done: the deaths, spectating and the round-over menu follow behind it.
	// A seamless restart keeps the camera manager, so the next round's start clears it
	// (ADinoPlayerController), or the new round would begin in the dark.
	APlayerController* Local = UGameplayStatics::GetPlayerController(this, 0);
	if (Local && Local->IsLocalController() && Local->PlayerCameraManager)
	{
		Local->PlayerCameraManager->StartCameraFade(0.0f, 1.0f, Seconds, FLinearColor::Black, false, true);
	}

	// Then the end screen, as the fade reaches black.
	if (ADinoPlayerController* Dino = Cast<ADinoPlayerController>(Local))
	{
		Dino->ShowNightfallScreen(Seconds);
	}

	UE_LOG(LogDinoGame, Log, TEXT("Nightfall: %s, fading to black over %.1f s%s."), Roar ? *Roar->GetName() : TEXT("no roar set"),
		Seconds, Local && Local->PlayerCameraManager ? TEXT("") : TEXT(" - but no local camera to fade"));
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
