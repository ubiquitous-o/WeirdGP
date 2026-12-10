#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "WgpInput.h"
#include "WgpOval.h"
#include "WgpTypes.h"
#include "WgpRace.generated.h"

class ACameraActor;
class AWgpMachineActor;
class APlayerController;
class UProceduralMeshComponent;
class UMaterialInterface;
class UAudioComponent;
class UStaticMesh;
class UStaticMeshComponent;
class UWgpSimSubsystem;

enum class EWgpRacePhase : uint8
{
	Countdown,
	Running,
	Done,
};

struct FWgpRacer
{
	FWgpRacerSetup Setup;
	FString Name;
	double SpeedMax = 0.0;  // arcade: the game's top speed; stoic: train.speed_max
	double BodyLength = 0.0;
	bool bArcade = false;

	AWgpMachineActor* Visual = nullptr;
	ACameraActor* Camera = nullptr;
	TArray<int32> Pads;  // XInput pads driving this player
	bool bKeyboard = false;
	FWgpPad PrevPad;

	TArray<FTransform> Prev, Cur;  // body poses, Unreal units
	FVector2D Pos = FVector2D::ZeroVector;  // root, MuJoCo metres
	FVector2D Vel = FVector2D::ZeroVector;  // v_ema
	FVector2D Cmd = FVector2D::ZeroVector;
	double Up = 1.0;
	int32 Rollbacks = 0;
	double CamAzimuth = 0.0;  // degrees, MuJoCo frame (play.py cam_azimuth)

	double Progress = 0.0;  // along the centre line in the current lap (m)
	double Total = 0.0;     // over the whole race, for ranking
	double LastS = 0.0;
	double Dev = 0.0;
	int32 NextCheckpoint = 1;
	int32 Laps = 0;
	TArray<double> LapTimes;
	double LapStart = 0.0;
	bool bFinished = false;
	double FinishTime = 0.0;
	int32 Respawns = 0;

	double OffTimer = 0.0;
	double FallTimer = 0.0;
	double StuckTimer = 0.0;
	double StuckRef = 0.0;
};

/**
 * One race on the oval: asks the sidecar to step all machines at 50 Hz, turns pads into
 * target velocity vectors (play.py), drives NPCs (course.py pure pursuit), counts laps and
 * checkpoints, respawns, and moves the cameras.
 */
UCLASS()
class WEIRDGP_API AWgpRace : public AActor
{
	GENERATED_BODY()

public:
	AWgpRace();

	bool Begin(const FWgpRaceSetup& InSetup, FString& OutError);
	virtual void Tick(float DeltaSeconds) override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;

	TFunction<void()> OnDone;      // results are ready (or an error stopped the race)
	TFunction<void()> OnAbort;     // a player pressed Esc / Start
	TFunction<void()> OnMusic;     // time for the race music: the intro's flight to the grid (or GO)
	bool bAutoPilot = false;       // P1 driven by a script (play.py dry_run), for -WgpAutoTest
	FWgpPad DebugPad;              // extra watching-camera input, for -WgpAutoTest=watch
	FTransform GetWatchCameraTransform() const;

	const FWgpRaceSetup& GetSetup() const { return Setup; }
	const TArray<FWgpRacer>& GetRacers() const { return Racers; }
	EWgpRacePhase GetPhase() const { return Phase; }
	double GetCountdown() const { return Countdown; }
	/** Entry intro before the countdown: the camera pans over each machine in turn
	 *  (IntroIndex, -1 while it flies to the grid shot). A / Enter skips it. */
	bool IsIntro() const { return bIntro; }
	int32 GetIntroIndex() const;
	/** Which intro shot is on, from 1 (0: none). */
	int32 GetIntroShotNumber() const;
	int32 GetIntroCount() const { return Racers.Num(); }
	int32 GetGridPos(int32 Index) const;  // 1 = pole
	/** Just after GO, while the start shot holds (no follow plate yet): the grid shot for players,
	 *  the whole field from in front for watching (WatchStartHold s, then the leader). */
	bool IsStartShot() const { return bStartShot && Phase == EWgpRacePhase::Running && RaceTime < (Setup.NumHumans == 0 ? WatchStartHold : StartHold); }
	double GetRaceTime() const { return RaceTime; }
	int32 GetTotalLaps() const { return TotalLaps; }
	int32 GetFollowIndex() const { return FollowIndex; }
	int32 RacerForPlayer(int32 PlayerIndex) const;
	int32 RankOf(int32 Index) const;
	int32 RacerAtRank(int32 Rank) const;  // the racer in that place (1 = leader)
	const FString& GetError() const { return Error; }
	const FWgpOval& GetOval() const { return Oval; }
	TArray<FWgpResult> MakeResults() const;

private:
	void BuildCourse();
	void BuildLighting();
	/** The title's attract run: the showroom's black and red stage instead of the course. */
	void BuildDemoStage();
	bool StepOnce();
	FVector2D HumanCommand(FWgpRacer& R, const FWgpPad& Pad);
	FVector2D NpcCommand(const FWgpRacer& R) const;
	void UpdateRace(int32 Index);
	void Respawn(int32 Index);
	void Finish(int32 Index);
	void UpdateCameras(float DeltaSeconds, double Alpha);
	/** Intro / grid shot pose for this moment (false once the race runs). */
	bool IntroPose(double Alpha, FVector& OutEye, FRotator& OutRot) const;
	void GridPose(FVector& OutEye, FVector& OutLook) const;
	void FieldFrontPose(FVector& OutEye, FVector& OutLook) const;
	void ReturnToGrid();
	double NightLightScale() const;  // NightLights, a little lower for a field of big machines
	void EndIntro(float FadeSeconds);
	void StartMusic();
	bool bMusicStarted = false;
	void UpdateStartSounds(double PrevCountdown);
	FWgpPad ReadPlayer(const FWgpRacer& R) const;
	void CheckDone();

	UPROPERTY()
	TObjectPtr<UProceduralMeshComponent> CourseMesh;

	UPROPERTY()
	TArray<TObjectPtr<AActor>> Spawned;

	UWgpSimSubsystem* Sim = nullptr;
	FWgpRaceSetup Setup;
	TArray<FWgpRacer> Racers;
	FWgpOval Oval;
	FWgpInput Input;
	double CourseBl = 0.2;
	double Dt = 0.02;
	double Accum = 0.0;
	double Countdown = 3.0;
	bool bIntro = false;
	double IntroTime = 0.0;
	static constexpr double IntroShot = 2.6;  // seconds on each machine
	static constexpr double IntroFly = 2.2;   // last machine -> behind the grid
	// After GO: hold the grid shot, then glide into the normal cameras.
	static constexpr double StartHold = 1.8;
	static constexpr double StartBlend = 1.6;
	static constexpr double WatchStartHold = 3.0;  // watching: the field from in front, then the leader
	bool bStartShot = false;
	FVector StartEye = FVector::ZeroVector;
	FRotator StartRot = FRotator::ZeroRotator;
	TArray<int32> IntroOrder;  // racer indices, back of the grid first
	mutable TArray<FVector4> IntroFrames;  // per racer: where the intro shot looks (xyz, cm) and its radius (w, m), followed slowly
	bool bIntroFramed = false;
	// The two intro sounds, each started again (overlapping its tail) until every machine is shown.
	TArray<TWeakObjectPtr<UAudioComponent>> IntroSes;
	double IntroNextA = 0.0, IntroNextB = 0.0;
	void PlayIntroSe(bool bB, bool bFade);
	double RaceTime = 0.0;
	double DoneDelay = -1.0;
	int32 TotalLaps = 3;
	int32 FollowIndex = 0;
	bool bLeaderPicked = false;  // watching: the focus has gone to the leader (or the viewer chose)
	ACameraActor* FollowCamera = nullptr;  // watching (stoic); owned via Spawned
	double DemoTime = 0.0;                 // the title's attract run: camera clock
	FVector2D DemoDir = FVector2D::ZeroVector;  // its machine's smoothed heading (MuJoCo)
	FVector DemoPos = FVector::ZeroVector;      // and position (Unreal), the camera's target
	FVector DemoVel = FVector::ZeroVector;      // its smoothed velocity (Unreal cm/s)
	FVector DemoRawPrev = FVector::ZeroVector;  // last raw position
	int32 CutFrames = 3;  // first frames: tell the camera a cut happened (exposure starts afresh)
	class USpotLightComponent* DemoSpot = nullptr;   // over the machine
	class UPointLightComponent* DemoBack = nullptr;  // red, behind it
	double FollowAzimuth = 0.0;
	FVector2D FollowVel = FVector2D::ZeroVector;  // followed machine's velocity, smoothed (m/s)
	FWgpPad PrevGlobal;

	// Watching camera (stoic), moved by the viewer. Follow: orbit / tilt / zoom around the
	// followed machine, relative to its direction of travel. Free: fly anywhere.
	void UpdateWatchInput(float DeltaSeconds, const FWgpPad& Pad);
	void ResetWatchView();
	bool bFreeCam = false;
	double OrbitDeg = 0.0;    // added to the auto-swung azimuth
	double TiltDeg = -30.0;   // camera elevation
	double ZoomMul = 1.0;     // x the default distance
	FVector FreePos = FVector::ZeroVector;  // Unreal units
	double FreeYaw = 0.0, FreePitch = 0.0;  // Unreal degrees
	bool bPrevCamMode = false, bPrevCamReset = false;
	bool bPrevLT = false, bPrevRT = false;  // trigger edges (watching: switch machine)
	FVector WatchLook = FVector::ZeroVector;  // smoothed point the watching camera looks at
	double WatchBl = 0.2;                     // smoothed body length (camera distance)
	bool bWatchInit = false;

	TArray<FVector2D> GridSpots;  // start positions (MuJoCo metres), for the grid marks
	double GridDepth = 0.1;       // how far behind the line they stand
	double GridBack = 0.0;        // how far the last grid row is behind the first
	static constexpr int32 GridPerRow = 4;  // machines abreast on one grid row
	UStaticMeshComponent* AddProp(UStaticMesh* Mesh, const FTransform& T, UMaterialInterface* Mat, bool bShadow = true);

public:
	bool IsFreeCam() const { return bFreeCam; }

private:
	EWgpRacePhase Phase = EWgpRacePhase::Countdown;
	FString Error;
	bool bSimStarted = false;

	static constexpr int32 NumCheckpoints = 8;
};
