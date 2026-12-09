#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "WgpTypes.h"
#include "WgpGameMode.generated.h"

class ACameraActor;
class ADirectionalLight;
class ASkyLight;
class AWgpRace;
class AWgpShowroom;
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

	/** The machine select stage (null while not shown). Machines: one entry per machine. */
	AWgpShowroom* OpenShowroom(const TArray<FWgpEntry>& Machines, FString& OutError);
	void CloseShowroom();
	AWgpShowroom* GetShowroom() const { return Showroom; }
	/** For -WgpAutoTest: the menu widget. */
	TSharedPtr<SWgpMenu> GetMenu() const { return Menu; }

private:
	void SpawnEnvironment();
	/** Dark stage lighting for the showroom, daylight for races and the title. */
	void SetShowroomMood(bool bOn);
	void SetRaceMood();
	void ShowRaceOverlay(bool bShow);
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

	UPROPERTY()
	TObjectPtr<AWgpShowroom> Showroom;

	UPROPERTY()
	TObjectPtr<ADirectionalLight> Sun;

	UPROPERTY()
	TObjectPtr<ASkyLight> SkyLight;

	TSharedPtr<SWidget> RaceOverlay;

	TSharedPtr<SWgpMenu> Menu;
	TSharedPtr<SWidget> MenuHost;
	bool bMenuShown = false;
	FWgpRaceSetup LastSetup;

	FString AutoRun;
	int32 AutoNpcs = 0;
	int32 AutoStage = 0;
	double AutoStageTime = 0.0;
	int32 AutoSub = 0;  // step within an autotest stage
	FTimerHandle AutoTimer;
};
