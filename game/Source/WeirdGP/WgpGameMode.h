#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "WgpTypes.h"
#include "WgpGameMode.generated.h"

class ACameraActor;
class UAudioComponent;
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
	/** The title's attract run: one machine lapping the circuit behind the menu, the race
	 *  camera following it. False if it could not start. */
	bool StartDemo(const FWgpEntry& Machine);
	void EndDemo();
	/** The attract run is up and has been running a moment (its first frames are settled). */
	bool IsDemoShowing() const;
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

	/** Background music: S_BgmMenu outside a race, S_BgmRace from GO; both loop, crossfaded.
	 *  None: the entry intro and countdown (their own sounds). */
	enum class EBgm : uint8 { Menu, Race, None };
	void PlayBgm(EBgm Want);
	UAudioComponent* MakeBgm(const TCHAR* Path);
	UPROPERTY()
	TObjectPtr<UAudioComponent> BgmMenu;
	UPROPERTY()
	TObjectPtr<UAudioComponent> BgmRace;
	int32 BgmState = -1;  // EBgm, -1 before the first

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
	int32 AutoTourDone = -1;  // -WgpAutoTrackTour: last road close-up taken
	double AutoMark = 0.0;  // stage time of a sub-step
	double AutoFsEvery = 0.0;  // -WgpAutoFullscreen=<s>: toggle fullscreen every <s> seconds
	int32 AutoFsCount = 0;
	double AutoFsShotAt = 0.0;
	FTimerHandle AutoTimer;
};
