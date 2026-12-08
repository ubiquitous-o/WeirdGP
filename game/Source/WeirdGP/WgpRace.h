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
	bool bAutoPilot = false;       // P1 driven by a script (play.py dry_run), for -WgpAutoTest

	const FWgpRaceSetup& GetSetup() const { return Setup; }
	const TArray<FWgpRacer>& GetRacers() const { return Racers; }
	EWgpRacePhase GetPhase() const { return Phase; }
	double GetCountdown() const { return Countdown; }
	double GetRaceTime() const { return RaceTime; }
	int32 GetTotalLaps() const { return TotalLaps; }
	int32 GetFollowIndex() const { return FollowIndex; }
	int32 RacerForPlayer(int32 PlayerIndex) const;
	int32 RankOf(int32 Index) const;
	const FString& GetError() const { return Error; }
	const FWgpOval& GetOval() const { return Oval; }
	TArray<FWgpResult> MakeResults() const;

private:
	void BuildCourse();
	bool StepOnce();
	FVector2D HumanCommand(FWgpRacer& R, const FWgpPad& Pad);
	FVector2D NpcCommand(const FWgpRacer& R) const;
	void UpdateRace(int32 Index);
	void Respawn(int32 Index);
	void Finish(int32 Index);
	void UpdateCameras(float DeltaSeconds, double Alpha);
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
	double RaceTime = 0.0;
	double DoneDelay = -1.0;
	int32 TotalLaps = 3;
	int32 FollowIndex = 0;
	ACameraActor* FollowCamera = nullptr;  // watching (stoic); owned via Spawned
	double FollowAzimuth = 0.0;
	FWgpPad PrevGlobal;
	EWgpRacePhase Phase = EWgpRacePhase::Countdown;
	FString Error;
	bool bSimStarted = false;

	static constexpr int32 NumCheckpoints = 8;
};
