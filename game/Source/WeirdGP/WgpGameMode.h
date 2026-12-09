#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "WgpTypes.h"
#include "WgpGameMode.generated.h"

class ACameraActor;
class AWgpRace;
class SWgpMenu;
class SWidget;

/**
 * The whole game runs in one map: this mode spawns the sky and lights, shows the Slate
 * menu, and swaps between the menu and a race (AWgpRace) without loading levels.
 */
UCLASS()
class WEIRDGP_API AWgpGameMode : public AGameModeBase
{
	GENERATED_BODY()

public:
	AWgpGameMode();

	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;

	void StartRace(const FWgpRaceSetup& Setup);
	void RetryRace() { StartRace(LastSetup); }
	/** Back to the title screen (destroys a finished or running race). */
	void ReturnToTitle();
	AWgpRace* GetRace() const { return Race; }

private:
	void SpawnEnvironment();
	void ShowMenu();
	void HideMenu();
	void EndRace();
	void SetLocalPlayers(int32 Count);
	void OnRaceDone();
	/** -WgpAutoTest=<run|first> [-WgpAutoNpc=<n>]: menu -> race with a scripted driver ->
	 *  results, screenshots in Saved/Screenshots/WgpAuto_*.png, results in the log, then quit. */
	void AutoStep();
	void AutoShot(const FString& Name);

	UPROPERTY()
	TObjectPtr<AWgpRace> Race;

	UPROPERTY()
	TObjectPtr<ACameraActor> MenuCamera;

	TSharedPtr<SWgpMenu> Menu;
	TSharedPtr<SWidget> MenuHost;
	bool bMenuShown = false;
	FWgpRaceSetup LastSetup;

	FString AutoRun;
	int32 AutoNpcs = 0;
	int32 AutoStage = 0;
	double AutoStageTime = 0.0;
	FTimerHandle AutoTimer;
};
