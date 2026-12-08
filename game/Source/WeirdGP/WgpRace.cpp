#include "WgpRace.h"

#include "WeirdGP.h"
#include "WgpMachineActor.h"
#include "WgpMaterials.h"
#include "WgpSimSubsystem.h"
#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "DrawDebugHelpers.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/GameplayStatics.h"
#include "ProceduralMeshComponent.h"

namespace
{
	constexpr double CamTurnRate = 120.0;    // deg/s at full right stick (play.py CAM_TURN_RATE)
	constexpr double CamDistanceBl = 9.0;    // play.py: viewer.cam.distance = 9 * bl
	constexpr double CamElevation = -30.0;   // play.py: viewer.cam.elevation = -30
	constexpr double FloorMarginBl = 40.0;   // floor reaches this far past the course (course units)
	constexpr double LookaheadBl = 3.0;      // course.py NPC driver
	constexpr double OffCourseRespawnS = 3.0;
	constexpr double FallenRespawnS = 3.0;
	constexpr double StuckRespawnS = 6.0;
	constexpr double TargetRaceS = 80.0;     // pick the lap count so a race takes about this long
	constexpr double TargetLapS = 30.0;      // size the course so a lap takes about this long

	/** Append a triangle that faces +Z under Unreal's winding (face normal = (B - C) x (A - C)). */
	void AddTriUp(TArray<FVector>& V, TArray<int32>& T, const FVector& A, const FVector& B, const FVector& C)
	{
		const int32 I = V.Num();
		V.Append({A, B, C});
		if ((((B - C) ^ (A - C)).Z) >= 0.0)
		{
			T.Append({I, I + 1, I + 2});
		}
		else
		{
			T.Append({I, I + 2, I + 1});
		}
	}

	void AddQuadUp(TArray<FVector>& V, TArray<int32>& T, const FVector& A, const FVector& B, const FVector& C, const FVector& D)
	{
		AddTriUp(V, T, A, B, C);
		AddTriUp(V, T, A, C, D);
	}

	void AddSection(UProceduralMeshComponent* PM, int32 Index, const TArray<FVector>& V, const TArray<int32>& T, UMaterialInterface* Mat, double UvScaleCm = 0.0)
	{
		TArray<FVector> N;
		N.Init(FVector::UpVector, V.Num());
		TArray<FVector2D> UV;
		UV.SetNum(V.Num());
		for (int32 I = 0; I < V.Num(); ++I)
		{
			UV[I] = UvScaleCm > 0.0 ? FVector2D(V[I].X / UvScaleCm, V[I].Y / UvScaleCm) : FVector2D::ZeroVector;
		}
		PM->CreateMeshSection_LinearColor(Index, V, T, N, UV, TArray<FLinearColor>(), TArray<FProcMeshTangent>(), false);
		PM->SetMaterial(Index, Mat);
	}

	FVector2D ReadVec2(const TArray<TSharedPtr<FJsonValue>>& A)
	{
		return A.Num() >= 2 ? FVector2D(A[0]->AsNumber(), A[1]->AsNumber()) : FVector2D::ZeroVector;
	}
}

AWgpRace::AWgpRace()
{
	PrimaryActorTick.bCanEverTick = true;
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	CourseMesh = CreateDefaultSubobject<UProceduralMeshComponent>(TEXT("Course"));
	CourseMesh->SetupAttachment(RootComponent);
	CourseMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
}

bool AWgpRace::Begin(const FWgpRaceSetup& InSetup, FString& OutError)
{
	Setup = InSetup;
	Sim = GetGameInstance()->GetSubsystem<UWgpSimSubsystem>();
	if (!Sim || !Sim->EnsureConnected())
	{
		OutError = Sim ? Sim->GetStatus() : TEXT("no sim subsystem");
		return false;
	}
	if (Setup.Racers.Num() == 0)
	{
		OutError = TEXT("no machines");
		return false;
	}

	// Course size (docs/unreal.md): the length comes from speed, so a lap takes about
	// TargetLapS for the slowest entrant whatever the machines' size; the width from the
	// biggest machine (3 body lengths each side, as in course.py). Same stadium shape as
	// course.py (straight = 2 x corner radius). The policies only follow velocity commands,
	// so the course does not have to match the one each machine was trained on.
	// Width: 2 body lengths each side (course.py allows 3; mixed fields made that too wide).
	double MaxBl = 0.0, MinRef = TNumericLimits<double>::Max();
	for (const FWgpRacerSetup& RS : Setup.Racers)
	{
		MaxBl = FMath::Max(MaxBl, RS.Entry.BodyLength);
		MinRef = FMath::Min(MinRef, RS.Entry.SpeedMax * (RS.Entry.IsArcade() ? 0.75 : 0.6));
	}
	const double HalfWidth = 2.0 * MaxBl;
	const double TargetLength = TargetLapS * FMath::Max(MinRef, 0.05);
	if (Setup.bStraight)
	{
		// Straight: one run of the same length as an oval lap, start to goal.
		Oval.InitStraight(FMath::Max(TargetLength, 10.0 * MaxBl), HalfWidth);
		CourseBl = FMath::Max(Oval.Length / 80.0, MaxBl);
	}
	else
	{
		const double Radius = FMath::Max(TargetLength / (4.0 + 2.0 * UE_DOUBLE_PI), 1.5 * HalfWidth);
		Oval.Init(Radius, 2.0 * Radius, HalfWidth);
		CourseBl = FMath::Max(Radius / 8.0, MaxBl);  // course.py's unit: grid spacing, floor checker
	}

	// Start grid: behind the line at s = 0, two abreast.
	const FVector2D Start = Oval.Point(0.0);
	const FVector2D Fwd = Oval.Tangent(0.0);
	const FVector2D Left(-Fwd.Y, Fwd.X);
	const double Yaw = FMath::Atan2(Fwd.Y, Fwd.X);
	FollowAzimuth = FMath::RadiansToDegrees(Yaw);
	TSharedRef<FJsonObject> Msg = MakeShared<FJsonObject>();
	Msg->SetStringField(TEXT("op"), TEXT("start"));
	TArray<TSharedPtr<FJsonValue>> Entries;
	TArray<FVector2D> Spawns;
	const int32 N = Setup.Racers.Num();
	for (int32 I = 0; I < N; ++I)
	{
		const int32 Row = I / 2;
		const double Lateral = N == 1 ? 0.0 : ((I % 2 == 0) ? -0.4 : 0.4) * Oval.HalfWidth;
		const FVector2D P = Start - Fwd * (0.5 + 2.5 * Row) * CourseBl + Left * Lateral;
		Spawns.Add(P);
		TSharedRef<FJsonObject> E = MakeShared<FJsonObject>();
		E->SetStringField(TEXT("run"), Setup.Racers[I].Entry.Run);
		E->SetNumberField(TEXT("x"), P.X);
		E->SetNumberField(TEXT("y"), P.Y);
		E->SetNumberField(TEXT("yaw"), Yaw);
		Entries.Add(MakeShared<FJsonValueObject>(E));
	}
	Msg->SetArrayField(TEXT("entries"), Entries);
	TSharedPtr<FJsonObject> Reply = Sim->Request(Msg, OutError, 60.0);
	if (!Reply)
	{
		return false;
	}
	bSimStarted = true;
	Reply->TryGetNumberField(TEXT("dt"), Dt);

	// Input: pad N is player N when there are enough pads; otherwise the keyboard is P1
	// and the pads take P2, P3, ... The keyboard always also drives P1.
	const int32 NumPads = Input.CountPads();
	TArray<int32> PadIds;
	for (int32 I = 0; I < 4; ++I)
	{
		FWgpPad Unused;
		if (Input.ReadPad(I, Unused))
		{
			PadIds.Add(I);
		}
	}
	const bool bShift = Setup.NumHumans > 1 && NumPads < Setup.NumHumans;

	const TArray<TSharedPtr<FJsonValue>>& Machines = Reply->GetArrayField(TEXT("machines"));
	double MinRefSpeed = TNumericLimits<double>::Max();
	for (int32 I = 0; I < N; ++I)
	{
		const TSharedPtr<FJsonObject> M = Machines[I]->AsObject();
		FWgpRacer& R = Racers.AddDefaulted_GetRef();
		R.Setup = Setup.Racers[I];
		R.SpeedMax = M->GetNumberField(TEXT("speed_max"));
		R.BodyLength = M->GetNumberField(TEXT("body_length"));
		R.bArcade = M->GetStringField(TEXT("mode")) == TEXT("arcade");
		R.Name = R.Setup.bHuman ? FString::Printf(TEXT("P%d %s"), R.Setup.PlayerIndex + 1, *R.Setup.Entry.Machine)
		                        : FString::Printf(TEXT("NPC %s"), *R.Setup.Entry.Machine);
		R.Pos = Spawns[I];
		R.CamAzimuth = FMath::RadiansToDegrees(Yaw);
		MinRefSpeed = FMath::Min(MinRefSpeed, R.SpeedMax * (R.bArcade ? 0.75 : 0.6));

		if (R.Setup.bHuman)
		{
			const int32 P = R.Setup.PlayerIndex;
			R.bKeyboard = P == 0;
			const int32 PadSlot = bShift ? P - 1 : P;
			if (PadIds.IsValidIndex(PadSlot))
			{
				R.Pads.Add(PadIds[PadSlot]);
			}
		}

		TArray<FString> BodyNames;
		TArray<TArray<TSharedPtr<FJsonValue>>> Geoms;
		for (const TSharedPtr<FJsonValue>& BV : M->GetArrayField(TEXT("bodies")))
		{
			BodyNames.Add(BV->AsObject()->GetStringField(TEXT("name")));
			Geoms.Add(BV->AsObject()->GetArrayField(TEXT("geoms")));
		}
		FString Glb;
		M->TryGetStringField(TEXT("glb"), Glb);
		FActorSpawnParameters SP;
		SP.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		R.Visual = GetWorld()->SpawnActor<AWgpMachineActor>(AWgpMachineActor::StaticClass(), FTransform::Identity, SP);
		Spawned.Add(R.Visual);
		FString Warn;
		R.Visual->Build(BodyNames, Geoms, Glb, Warn);
		R.Cur.Init(FTransform::Identity, BodyNames.Num());
		R.Prev = R.Cur;

		double S, D;
		Oval.Nearest(R.Pos, S, D);
		R.LastS = S;
		R.Progress = Oval.WrapDelta(S);
		R.StuckRef = R.Progress;
	}

	const double LapS = Oval.Length / FMath::Max(MinRefSpeed, 1e-3);
	TotalLaps = Setup.bStraight ? 1 : FMath::Clamp(FMath::RoundToInt(TargetRaceS / LapS), 1, 3);

	// Cameras: one per human (split screen), or one for watching (stoic).
	const int32 NumViews = FMath::Max(1, Setup.NumHumans);
	for (int32 V = 0; V < NumViews; ++V)
	{
		ACameraActor* Cam = GetWorld()->SpawnActor<ACameraActor>(ACameraActor::StaticClass(), FTransform::Identity);
		Cam->GetCameraComponent()->SetFieldOfView(70.f);
		Cam->GetCameraComponent()->bConstrainAspectRatio = false;
		Spawned.Add(Cam);
		int32 RacerIndex = Setup.NumHumans > 0 ? RacerForPlayer(V) : 0;
		if (Racers.IsValidIndex(RacerIndex))
		{
			Racers[RacerIndex].Camera = Cam;
		}
		if (APlayerController* PC = UGameplayStatics::GetPlayerController(this, V))
		{
			PC->SetViewTarget(Cam);
		}
		if (Setup.NumHumans == 0)
		{
			FollowCamera = Cam;
		}
	}

	BuildCourse();
	// One step with zero commands so every machine has a pose before the first frame.
	Phase = EWgpRacePhase::Countdown;
	Countdown = 3.0;
	if (!StepOnce())
	{
		OutError = Error;
		return false;
	}
	for (FWgpRacer& R : Racers)
	{
		R.Prev = R.Cur;
	}
	UpdateCameras(0.f, 1.0);
	return true;
}

void AWgpRace::BuildCourse()
{
	const double L = Oval.Length;
	const int32 Segs = 240;
	const double W = Oval.HalfWidth;
	const double LineW = W * 0.08;  // course.py markers: radius half_width * 0.04

	// The oval's ribbon is one lap; the straight's runs from behind the grid to past the goal.
	const double RibbonFrom = Oval.bStraight ? -(1.0 + 2.5 * FMath::DivideAndRoundUp(Racers.Num(), 2)) * CourseBl : 0.0;
	const double RibbonTo = Oval.bStraight ? L + 4.0 * CourseBl : L;
	auto Ribbon = [&](double A, double B, double Z, TArray<FVector>& V, TArray<int32>& T) {
		const int32 N = Oval.bStraight ? 1 : Segs;
		for (int32 I = 0; I < N; ++I)
		{
			const double S0 = RibbonFrom + I * (RibbonTo - RibbonFrom) / N, S1 = RibbonFrom + (I + 1) * (RibbonTo - RibbonFrom) / N;
			const FVector2D C0 = Oval.Point(S0), C1 = Oval.Point(S1);
			const FVector2D T0 = Oval.Tangent(S0), T1 = Oval.Tangent(S1);
			const FVector2D N0(-T0.Y, T0.X), N1(-T1.Y, T1.X);
			AddQuadUp(V, T, WgpCoords::Pos(C0 + N0 * A, Z), WgpCoords::Pos(C1 + N1 * A, Z), WgpCoords::Pos(C1 + N1 * B, Z), WgpCoords::Pos(C0 + N0 * B, Z));
		}
	};
	auto Across = [&](double S, double Width, double Z, TArray<FVector>& V, TArray<int32>& T) {
		const FVector2D C = Oval.Point(S), Tg = Oval.Tangent(S), Nn(-Tg.Y, Tg.X);
		const FVector2D A = C - Tg * Width / 2, B = C + Tg * Width / 2;
		AddQuadUp(V, T, WgpCoords::Pos(A - Nn * W, Z), WgpCoords::Pos(B - Nn * W, Z), WgpCoords::Pos(B + Nn * W, Z), WgpCoords::Pos(A + Nn * W, Z));
	};

	// Floor: a checker of one body length, big enough to hide the edge.
	{
		TArray<FVector> V;
		TArray<int32> T;
		const double Ex = Oval.Extent().X + FloorMarginBl * CourseBl, Ey = Oval.Extent().Y + FloorMarginBl * CourseBl;
		AddQuadUp(V, T, WgpCoords::Pos(-Ex, -Ey, 0), WgpCoords::Pos(Ex, -Ey, 0), WgpCoords::Pos(Ex, Ey, 0), WgpCoords::Pos(-Ex, Ey, 0));
		UTexture2D* Checker = WgpMat::Checker(FColor(219, 214, 204), FColor(199, 194, 184));
		AddSection(CourseMesh, 0, V, T, WgpMat::Make(this, FLinearColor::White, Checker, 0.8), 2 * CourseBl * WgpCoords::CmPerM);
	}
	const double Z0 = 0.0005 * FMath::Max(1.0, CourseBl / 0.2);  // a little above the floor
	{
		TArray<FVector> V;
		TArray<int32> T;
		Ribbon(-W, W, Z0, V, T);
		AddSection(CourseMesh, 1, V, T, WgpMat::Make(this, FLinearColor(0.32f, 0.32f, 0.34f), nullptr, 0.9));
	}
	{
		TArray<FVector> V;
		TArray<int32> T;
		Ribbon(W - LineW, W, Z0 * 2, V, T);  // inside (left of travel): red, like course.py
		AddSection(CourseMesh, 2, V, T, WgpMat::Make(this, FLinearColor(0.9f, 0.3f, 0.2f)));
	}
	{
		TArray<FVector> V;
		TArray<int32> T;
		Ribbon(-W, -W + LineW, Z0 * 2, V, T);  // outside: blue
		AddSection(CourseMesh, 3, V, T, WgpMat::Make(this, FLinearColor(0.2f, 0.4f, 0.9f)));
	}
	{
		TArray<FVector> V;
		TArray<int32> T;
		Across(0.0, LineW * 2, Z0 * 2, V, T);
		if (Oval.bStraight)
		{
			Across(L, LineW * 4, Z0 * 2, V, T);  // goal
		}
		AddSection(CourseMesh, 4, V, T, WgpMat::Make(this, FLinearColor(0.95f, 0.95f, 0.95f)));
	}
	{
		TArray<FVector> V;
		TArray<int32> T;
		for (int32 K = 1; K < NumCheckpoints; ++K)
		{
			Across(K * L / NumCheckpoints, LineW * 0.6, Z0 * 2, V, T);
		}
		AddSection(CourseMesh, 5, V, T, WgpMat::Make(this, FLinearColor(0.95f, 0.8f, 0.2f)));
	}
}

int32 AWgpRace::RacerForPlayer(int32 PlayerIndex) const
{
	for (int32 I = 0; I < Racers.Num(); ++I)
	{
		if (Racers[I].Setup.bHuman && Racers[I].Setup.PlayerIndex == PlayerIndex)
		{
			return I;
		}
	}
	return INDEX_NONE;
}

FWgpPad AWgpRace::ReadPlayer(const FWgpRacer& R) const
{
	FWgpPad P;
	for (int32 Pad : R.Pads)
	{
		FWgpPad Q;
		if (Input.ReadPad(Pad, Q))
		{
			P.Merge(Q);
		}
	}
	if (R.bKeyboard)
	{
		P.Merge(FWgpInput::ReadKeyboard(UGameplayStatics::GetPlayerController(this, 0)));
	}
	return P;
}

FVector2D AWgpRace::HumanCommand(FWgpRacer& R, const FWgpPad& Pad)
{
	// play.py Session.command, arcade: the stick is relative to the camera, the trigger
	// (or A = flat out) scales the game's top speed.
	R.CamAzimuth -= Pad.CamX * CamTurnRate * Dt;
	const double A = FMath::DegreesToRadians(R.CamAzimuth);
	const FVector2D Fwd(FMath::Cos(A), FMath::Sin(A)), Right(FMath::Sin(A), -FMath::Cos(A));
	const FVector2D Dir = Pad.Stick.Y * Fwd + Pad.Stick.X * Right;
	if (R.bArcade)
	{
		return (Pad.bBoost ? 1.0 : Pad.Speed) * R.SpeedMax * Dir;
	}
	// A stoic policy driven by hand: flat out only when asked (env.CRUISE_RANGE).
	const double Frac = (Pad.bBoost || Pad.Speed > 0.98) ? 1.0 : 0.9 * Pad.Speed;
	return Frac * R.SpeedMax * Dir;
}

FVector2D AWgpRace::NpcCommand(const FWgpRacer& R) const
{
	// course.py: aim at a point a few body lengths ahead on the centre line.
	double S, D;
	Oval.Nearest(R.Pos, S, D);
	const FVector2D Target = Oval.Point(S + LookaheadBl * R.BodyLength);
	const FVector2D Dir = (Target - R.Pos).GetSafeNormal();
	double Speed;
	if (R.bArcade)
	{
		Speed = (Oval.InCorner(S) ? 0.65 : 0.8) * R.SpeedMax;
	}
	else
	{
		// design.md 6: stoic NPCs go flat out on straights and cruise through corners.
		const bool bCorner = Oval.InCorner(S) || Oval.InCorner(S + 2 * LookaheadBl * R.BodyLength);
		Speed = bCorner ? 0.7 * R.SpeedMax : R.SpeedMax;
	}
	return Speed * Dir;
}

bool AWgpRace::StepOnce()
{
	TArray<TSharedPtr<FJsonValue>> Cmds;
	for (int32 I = 0; I < Racers.Num(); ++I)
	{
		FWgpRacer& R = Racers[I];
		FVector2D Cmd = FVector2D::ZeroVector;
		if (R.Setup.bHuman)
		{
			FWgpPad Pad = ReadPlayer(R);
			if (bAutoPilot && R.Setup.PlayerIndex == 0)
			{
				// play.py dry_run: push the stick toward the course ahead through the same
				// camera-relative mapping a person uses, trigger at 0.7, camera turning.
				double S, D;
				Oval.Nearest(R.Pos, S, D);
				const FVector2D W = Oval.Point(S + LookaheadBl * R.BodyLength) - R.Pos;
				const double A = FMath::DegreesToRadians(R.CamAzimuth);
				const FVector2D Fwd(FMath::Cos(A), FMath::Sin(A)), Right(FMath::Sin(A), -FMath::Cos(A));
				Pad = FWgpPad();
				Pad.Stick = FVector2D(W | Right, W | Fwd).GetSafeNormal();
				Pad.Speed = 0.7;
				Pad.CamX = 0.3;
			}
			if (Phase == EWgpRacePhase::Running && !R.bFinished)
			{
				Cmd = HumanCommand(R, Pad);
			}
			else
			{
				R.CamAzimuth -= Pad.CamX * CamTurnRate * Dt;
			}
			if (Phase == EWgpRacePhase::Running && Pad.bRespawn && !R.PrevPad.bRespawn && !R.bFinished)
			{
				Respawn(I);
			}
			R.PrevPad = Pad;
		}
		else if (Phase == EWgpRacePhase::Running && !R.bFinished)
		{
			Cmd = NpcCommand(R);
		}
		R.Cmd = Cmd;
		TArray<TSharedPtr<FJsonValue>> C = {MakeShared<FJsonValueNumber>(Cmd.X), MakeShared<FJsonValueNumber>(Cmd.Y)};
		Cmds.Add(MakeShared<FJsonValueArray>(C));
	}

	TSharedRef<FJsonObject> Msg = MakeShared<FJsonObject>();
	Msg->SetStringField(TEXT("op"), TEXT("step"));
	Msg->SetArrayField(TEXT("cmds"), Cmds);
	FString Err;
	TSharedPtr<FJsonObject> Reply = Sim->Request(Msg, Err, 10.0);
	if (!Reply)
	{
		Error = Err;
		return false;
	}
	const TArray<TSharedPtr<FJsonValue>>& M = Reply->GetArrayField(TEXT("m"));
	for (int32 I = 0; I < Racers.Num() && I < M.Num(); ++I)
	{
		FWgpRacer& R = Racers[I];
		const TSharedPtr<FJsonObject> O = M[I]->AsObject();
		R.Prev = R.Cur;
		const TArray<TSharedPtr<FJsonValue>>& Bodies = O->GetArrayField(TEXT("b"));
		for (int32 B = 0; B < Bodies.Num() && B < R.Cur.Num(); ++B)
		{
			const TArray<TSharedPtr<FJsonValue>>& X = Bodies[B]->AsArray();
			R.Cur[B] = FTransform(WgpCoords::Rot(X[3]->AsNumber(), X[4]->AsNumber(), X[5]->AsNumber(), X[6]->AsNumber()),
			                      WgpCoords::Pos(X[0]->AsNumber(), X[1]->AsNumber(), X[2]->AsNumber()));
			if (B == 0)
			{
				R.Pos = FVector2D(X[0]->AsNumber(), X[1]->AsNumber());
			}
		}
		R.Vel = ReadVec2(O->GetArrayField(TEXT("v")));
		O->TryGetNumberField(TEXT("up"), R.Up);
		O->TryGetNumberField(TEXT("rb"), R.Rollbacks);
		if (Phase == EWgpRacePhase::Running)
		{
			UpdateRace(I);
		}
	}
	if (Phase == EWgpRacePhase::Running)
	{
		RaceTime += Dt;
		CheckDone();
	}
	return true;
}

void AWgpRace::UpdateRace(int32 Index)
{
	FWgpRacer& R = Racers[Index];
	if (R.bFinished)
	{
		return;
	}
	double S;
	Oval.Nearest(R.Pos, S, R.Dev);
	// Same progress rule as play.py, with the step clamped so cutting across the infield
	// cannot jump the centre line.
	const double MaxStep = FMath::Max(10.0 * R.SpeedMax * Dt, 0.5 * R.BodyLength);
	const double Delta = FMath::Clamp(Oval.WrapDelta(S - R.LastS), -MaxStep, MaxStep);
	R.LastS = S;
	R.Progress += Delta;
	R.Total += Delta;

	const double CpLen = Oval.Length / NumCheckpoints;
	while (R.NextCheckpoint < NumCheckpoints && R.Progress >= R.NextCheckpoint * CpLen)
	{
		++R.NextCheckpoint;
	}
	if (R.NextCheckpoint >= NumCheckpoints && R.Progress >= Oval.Length)
	{
		R.LapTimes.Add(RaceTime - R.LapStart);
		R.LapStart = RaceTime;
		R.Progress -= Oval.Length;
		R.NextCheckpoint = 1;
		++R.Laps;
		if (R.Laps >= TotalLaps)
		{
			Finish(Index);
			return;
		}
	}

	// Guards: off the course, fallen over, or (NPCs) not getting anywhere -> back to the
	// last checkpoint (design.md 6).
	R.OffTimer = R.Dev > Oval.HalfWidth ? R.OffTimer + Dt : 0.0;
	R.FallTimer = R.Up < 0.2 ? R.FallTimer + Dt : 0.0;
	if (R.Total > R.StuckRef + 0.5 * R.BodyLength)
	{
		R.StuckRef = R.Total;
		R.StuckTimer = 0.0;
	}
	else
	{
		R.StuckTimer += Dt;
	}
	if (R.OffTimer > OffCourseRespawnS || R.FallTimer > FallenRespawnS || (!R.Setup.bHuman && R.StuckTimer > StuckRespawnS))
	{
		UE_LOG(LogWgp, Display, TEXT("respawn %d %s: reason=%s pos=(%.2f,%.2f) s=%.2f dev=%.2f progress=%.2f next_cp=%d len=%.2f hw=%.2f"),
			Index, *R.Setup.Entry.Run,
			R.OffTimer > OffCourseRespawnS ? TEXT("off") : R.FallTimer > FallenRespawnS ? TEXT("fallen") : TEXT("stuck"),
			R.Pos.X, R.Pos.Y, S, R.Dev, R.Progress, R.NextCheckpoint, Oval.Length, Oval.HalfWidth);
		const FVector2D From = R.Pos;
		Respawn(Index);
		UE_LOG(LogWgp, Display, TEXT("respawn %d: moved %.2f m (body %.2f m)"), Index, FVector2D::Distance(From, R.Pos), R.BodyLength);
	}
}

void AWgpRace::Respawn(int32 Index)
{
	FWgpRacer& R = Racers[Index];
	// Put it back on the centre line next to where it is, not at the last checkpoint (that
	// could be 1/8 lap back and looked like a warp). Never ahead of the progress it has
	// earned, so leaving the course to cut a corner gains nothing.
	double Here, Dev;
	Oval.Nearest(R.Pos, Here, Dev);
	const double CpProgress = R.Progress + FMath::Min(Oval.WrapDelta(Here - R.Progress), 0.0);
	const double S = CpProgress;
	const double CpLen = Oval.Length / NumCheckpoints;
	R.NextCheckpoint = FMath::Clamp(FMath::Min(R.NextCheckpoint, FMath::FloorToInt(CpProgress / CpLen) + 1), 1, NumCheckpoints);
	const FVector2D P = Oval.Point(S);
	const FVector2D T = Oval.Tangent(S);
	const double Yaw = FMath::Atan2(T.Y, T.X);

	TSharedRef<FJsonObject> Msg = MakeShared<FJsonObject>();
	Msg->SetStringField(TEXT("op"), TEXT("place"));
	Msg->SetNumberField(TEXT("i"), Index);
	Msg->SetNumberField(TEXT("x"), P.X);
	Msg->SetNumberField(TEXT("y"), P.Y);
	Msg->SetNumberField(TEXT("yaw"), Yaw);
	FString Err;
	if (!Sim->Request(Msg, Err))
	{
		Error = Err;
		return;
	}
	R.Total += CpProgress - R.Progress;
	R.Progress = CpProgress;
	R.LastS = S;
	R.Pos = P;
	R.OffTimer = R.FallTimer = R.StuckTimer = 0.0;
	R.StuckRef = R.Total;
	R.CamAzimuth = FMath::RadiansToDegrees(Yaw);
	++R.Respawns;
}

void AWgpRace::Finish(int32 Index)
{
	FWgpRacer& R = Racers[Index];
	R.bFinished = true;
	R.FinishTime = RaceTime;
}

void AWgpRace::CheckDone()
{
	if (DoneDelay >= 0.0)
	{
		return;
	}
	bool bAllHumans = Setup.NumHumans > 0;
	bool bAll = true;
	double Leader = -1.0;
	for (const FWgpRacer& R : Racers)
	{
		bAll &= R.bFinished;
		if (R.Setup.bHuman)
		{
			bAllHumans &= R.bFinished;
		}
		if (R.bFinished && (Leader < 0.0 || R.FinishTime < Leader))
		{
			Leader = R.FinishTime;
		}
	}
	const bool bTimeout = Leader >= 0.0 && RaceTime - Leader > 45.0;
	if (bAll || (Setup.NumHumans > 0 && bAllHumans) || bTimeout)
	{
		DoneDelay = 2.5;  // let the finish sink in before the results screen
	}
}

int32 AWgpRace::RankOf(int32 Index) const
{
	auto Better = [](const FWgpRacer& A, const FWgpRacer& B) {
		if (A.bFinished != B.bFinished)
		{
			return A.bFinished;
		}
		if (A.bFinished)
		{
			return A.FinishTime < B.FinishTime;
		}
		return A.Laps * 1e6 + A.Progress > B.Laps * 1e6 + B.Progress;
	};
	int32 Rank = 1;
	for (int32 I = 0; I < Racers.Num(); ++I)
	{
		if (I != Index && Better(Racers[I], Racers[Index]))
		{
			++Rank;
		}
	}
	return Rank;
}

TArray<FWgpResult> AWgpRace::MakeResults() const
{
	TArray<FWgpResult> Out;
	TArray<int32> Order;
	for (int32 I = 0; I < Racers.Num(); ++I)
	{
		Order.Add(I);
	}
	Order.Sort([this](int32 A, int32 B) { return RankOf(A) < RankOf(B); });
	for (int32 I : Order)
	{
		const FWgpRacer& R = Racers[I];
		FWgpResult Res;
		Res.Name = R.Name;
		Res.bHuman = R.Setup.bHuman;
		Res.PlayerIndex = R.Setup.PlayerIndex;
		Res.bFinished = R.bFinished;
		Res.Time = R.bFinished ? R.FinishTime : RaceTime;
		Res.Laps = R.Laps;
		Res.BestLap = 0.0;
		for (double T : R.LapTimes)
		{
			Res.BestLap = Res.BestLap == 0.0 ? T : FMath::Min(Res.BestLap, T);
		}
		Out.Add(Res);
	}
	return Out;
}

void AWgpRace::UpdateCameras(float DeltaSeconds, double Alpha)
{
	for (int32 I = 0; I < Racers.Num(); ++I)
	{
		FWgpRacer& R = Racers[I];
		TArray<FTransform> Poses;
		Poses.SetNum(R.Cur.Num());
		for (int32 B = 0; B < R.Cur.Num(); ++B)
		{
			Poses[B].SetLocation(FMath::Lerp(R.Prev[B].GetLocation(), R.Cur[B].GetLocation(), Alpha));
			Poses[B].SetRotation(FQuat::Slerp(R.Prev[B].GetRotation(), R.Cur[B].GetRotation(), Alpha));
		}
		if (R.Visual)
		{
			R.Visual->SetPoses(Poses);
		}
	}

	auto Place = [&](ACameraActor* Cam, const FWgpRacer& R, double Azimuth, double Elevation = CamElevation, double Zoom = 1.0) {
		if (!Cam || R.Cur.Num() == 0)
		{
			return;
		}
		const FVector Root = FMath::Lerp(R.Prev[0].GetLocation(), R.Cur[0].GetLocation(), Alpha);
		const FVector LookAt(Root.X, Root.Y, 0.4 * R.BodyLength * WgpCoords::CmPerM);
		const double Az = FMath::DegreesToRadians(Azimuth), El = FMath::DegreesToRadians(Elevation);
		const FVector FwdM(FMath::Cos(El) * FMath::Cos(Az), FMath::Cos(El) * FMath::Sin(Az), FMath::Sin(El));
		const FVector Fwd = WgpCoords::Dir(FwdM.X, FwdM.Y, FwdM.Z);
		const double Dist = Zoom * CamDistanceBl * R.BodyLength * WgpCoords::CmPerM;
		Cam->SetActorLocationAndRotation(LookAt - Fwd * Dist, FRotator(Elevation, WgpCoords::Yaw(Azimuth), 0.0));
	};

	if (Setup.NumHumans > 0)
	{
		for (const FWgpRacer& R : Racers)
		{
			if (R.Setup.bHuman)
			{
				Place(R.Camera, R, R.CamAzimuth);
			}
		}
	}
	else if (bFreeCam)
	{
		if (FollowCamera)
		{
			FollowCamera->SetActorLocationAndRotation(FreePos, FRotator(FreePitch, FreeYaw, 0.0));
		}
	}
	else if (Racers.IsValidIndex(FollowIndex))
	{
		// Watching: the camera keeps its direction (the course's start direction plus the
		// viewer's orbit) and only follows the machine's position; it does not swing with
		// the machine's motion. Tilt / zoom from the viewer.
		const FWgpRacer& R = Racers[FollowIndex];
		Place(FollowCamera, R, FollowAzimuth + OrbitDeg, TiltDeg, ZoomMul);
	}

#if ENABLE_DRAW_DEBUG
	// play.py arrows: command (yellow) and actual velocity (cyan) above each machine.
	for (const FWgpRacer& R : Racers)
	{
		if (R.Cur.Num() == 0 || R.SpeedMax <= 0.0)
		{
			continue;
		}
		const FVector Root = FMath::Lerp(R.Prev[0].GetLocation(), R.Cur[0].GetLocation(), Alpha);
		const FVector P(Root.X, Root.Y, 0.9 * R.BodyLength * WgpCoords::CmPerM);
		const double Scale = 2.5 * R.BodyLength * WgpCoords::CmPerM / R.SpeedMax;
		const float Thick = float(0.03 * R.BodyLength * WgpCoords::CmPerM);
		if (!R.Cmd.IsNearlyZero())
		{
			DrawDebugDirectionalArrow(GetWorld(), P, P + WgpCoords::Dir(R.Cmd.X, R.Cmd.Y, 0) * Scale, Thick * 4, FColor(255, 217, 25), false, -1.f, 0, Thick);
		}
		if (!R.Vel.IsNearlyZero())
		{
			DrawDebugDirectionalArrow(GetWorld(), P, P + WgpCoords::Dir(R.Vel.X, R.Vel.Y, 0) * Scale, Thick * 4, FColor(25, 204, 255), false, -1.f, 0, Thick);
		}
	}
#endif
}

FTransform AWgpRace::GetWatchCameraTransform() const
{
	return FollowCamera ? FollowCamera->GetActorTransform() : FTransform::Identity;
}

void AWgpRace::ResetWatchView()
{
	bFreeCam = false;
	OrbitDeg = 0.0;
	TiltDeg = CamElevation;
	ZoomMul = 1.0;
}

void AWgpRace::UpdateWatchInput(float DeltaSeconds, const FWgpPad& Pad)
{
	const double Dt2 = FMath::Min(double(DeltaSeconds), 0.1);
	APlayerController* PC = UGameplayStatics::GetPlayerController(this, 0);
	auto Key = [PC](const FKey& K) { return PC && PC->IsInputKeyDown(K) ? 1.0 : 0.0; };

	// Keyboard. Follow: A/D or Left/Right orbit, W/S or Up/Down zoom, R/F tilt.
	// Free: WASD move, arrows look, E/Q up/down, Shift fast. C: switch, V: reset.
	const bool bMode = Pad.bCamMode || Key(EKeys::C) > 0.0;
	const bool bReset = Pad.bCamReset || Key(EKeys::V) > 0.0;
	if (bReset && !bPrevCamReset)
	{
		ResetWatchView();
	}
	else if (bMode && !bPrevCamMode)
	{
		bFreeCam = !bFreeCam;
		if (bFreeCam && FollowCamera)
		{
			// Start flying from where the follow camera is.
			FreePos = FollowCamera->GetActorLocation();
			const FRotator Rot = FollowCamera->GetActorRotation();
			FreeYaw = Rot.Yaw;
			FreePitch = Rot.Pitch;
		}
	}
	bPrevCamMode = bMode;
	bPrevCamReset = bReset;

	if (bFreeCam)
	{
		const FVector2D KeyMove(Key(EKeys::D) - Key(EKeys::A), Key(EKeys::W) - Key(EKeys::S));
		const FVector2D Move = Pad.Move + KeyMove;
		const double LookX = Pad.CamX + Key(EKeys::Right) - Key(EKeys::Left);
		const double LookY = Pad.CamY + Key(EKeys::Up) - Key(EKeys::Down);
		const double Lift = Pad.Speed - Pad.LeftTrigger + Key(EKeys::E) - Key(EKeys::Q);
		const bool bFast = Pad.bBoost || Key(EKeys::LeftShift) > 0.0 || Key(EKeys::RightShift) > 0.0;

		FreeYaw += LookX * 90.0 * Dt2;
		FreePitch = FMath::Clamp(FreePitch + LookY * 70.0 * Dt2, -89.0, 89.0);
		if (PC && PC->IsInputKeyDown(EKeys::RightMouseButton))  // right-drag: mouse look
		{
			float MX = 0.f, MY = 0.f;
			PC->GetInputMouseDelta(MX, MY);
			FreeYaw += MX * 1.0;
			FreePitch = FMath::Clamp(FreePitch + MY * 1.0, -89.0, 89.0);
		}
		// Speed scales with the course: about 1/12 lap per second, x3 when fast.
		const double Speed = FMath::Max(Oval.Length / 12.0, 0.5) * WgpCoords::CmPerM * (bFast ? 3.0 : 1.0);
		const double YawR = FMath::DegreesToRadians(FreeYaw);
		const FVector Fwd(FMath::Cos(YawR), FMath::Sin(YawR), 0.0), Right(-FMath::Sin(YawR), FMath::Cos(YawR), 0.0);
		const FVector2D M = Move.GetSafeNormal() * FMath::Min(1.0, Move.Size());
		FreePos += (Fwd * M.Y + Right * M.X + FVector::UpVector * FMath::Clamp(Lift, -1.0, 1.0)) * Speed * Dt2;
		// Stay above the floor and well inside it, so its edge never comes into view.
		const double Cm = WgpCoords::CmPerM;
		const double Ex = (Oval.Extent().X + 0.4 * FloorMarginBl * CourseBl) * Cm, Ey = (Oval.Extent().Y + 0.4 * FloorMarginBl * CourseBl) * Cm;
		FreePos.X = FMath::Clamp(FreePos.X, -Ex, Ex);
		FreePos.Y = FMath::Clamp(FreePos.Y, -Ey, Ey);
		FreePos.Z = FMath::Clamp(FreePos.Z, 2.0, 0.5 * FloorMarginBl * CourseBl * Cm);
	}
	else
	{
		const double Orbit = Pad.CamX + Key(EKeys::D) - Key(EKeys::A) + Key(EKeys::Right) - Key(EKeys::Left);
		const double Tilt = Pad.CamY + Key(EKeys::R) - Key(EKeys::F);
		const double Zoom = Pad.Move.Y + Key(EKeys::W) - Key(EKeys::S) + Key(EKeys::Up) - Key(EKeys::Down);
		OrbitDeg = FMath::UnwindDegrees(OrbitDeg + FMath::Clamp(Orbit, -1.0, 1.0) * 120.0 * Dt2);
		TiltDeg = FMath::Clamp(TiltDeg - FMath::Clamp(Tilt, -1.0, 1.0) * 60.0 * Dt2, -85.0, -2.0);
		ZoomMul = FMath::Clamp(ZoomMul * FMath::Exp(-FMath::Clamp(Zoom, -1.0, 1.0) * 0.8 * Dt2), 0.25, 4.0);
	}
}

void AWgpRace::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (Phase == EWgpRacePhase::Done || !Sim)
	{
		return;
	}

	// Menu (Esc / Start) from any human, camera target switch (LB / RB, Z / X) when watching.
	FWgpPad Global;
	for (const FWgpRacer& R : Racers)
	{
		if (R.Setup.bHuman)
		{
			Global.Merge(ReadPlayer(R));
		}
	}
	if (Setup.NumHumans == 0)
	{
		FWgpPad Pads;  // any pad can move the watching camera; keys are read in UpdateWatchInput
		for (int32 I = 0; I < 4; ++I)
		{
			FWgpPad One;
			if (Input.ReadPad(I, One))
			{
				Pads.Merge(One);
			}
		}
		Pads.Merge(DebugPad);
		Global.Merge(Pads);
		Global.Merge(FWgpInput::ReadKeyboard(UGameplayStatics::GetPlayerController(this, 0)));
		if (Global.bNext && !PrevGlobal.bNext)
		{
			FollowIndex = (FollowIndex + 1) % Racers.Num();
			bFreeCam = false;
		}
		if (Global.bPrev && !PrevGlobal.bPrev)
		{
			FollowIndex = (FollowIndex + Racers.Num() - 1) % Racers.Num();
			bFreeCam = false;
		}
		UpdateWatchInput(DeltaSeconds, Pads);
	}
	const bool bMenu = Global.bMenu && !PrevGlobal.bMenu;
	PrevGlobal = Global;
	if (bMenu)
	{
		if (OnAbort)
		{
			OnAbort();
		}
		return;
	}

	if (Phase == EWgpRacePhase::Countdown)
	{
		Countdown -= DeltaSeconds;
		if (Countdown <= 0.0)
		{
			Phase = EWgpRacePhase::Running;
			RaceTime = 0.0;
		}
	}

	Accum += FMath::Min(double(DeltaSeconds), 0.1);  // after a hitch, slow down rather than spiral
	while (Accum >= Dt)
	{
		Accum -= Dt;
		if (!StepOnce() || !Error.IsEmpty())
		{
			UE_LOG(LogWgp, Error, TEXT("race stopped: %s"), *Error);
			Phase = EWgpRacePhase::Done;
			if (OnDone)
			{
				OnDone();
			}
			return;
		}
	}
	UpdateCameras(DeltaSeconds, Accum / Dt);

	if (DoneDelay >= 0.0)
	{
		DoneDelay -= DeltaSeconds;
		if (DoneDelay < 0.0)
		{
			Phase = EWgpRacePhase::Done;
			if (OnDone)
			{
				OnDone();
			}
		}
	}
}

void AWgpRace::EndPlay(const EEndPlayReason::Type Reason)
{
	for (AActor* A : Spawned)
	{
		if (IsValid(A))
		{
			A->Destroy();
		}
	}
	Spawned.Reset();
	if (bSimStarted && Sim && Sim->IsConnected())
	{
		TSharedRef<FJsonObject> Msg = MakeShared<FJsonObject>();
		Msg->SetStringField(TEXT("op"), TEXT("stop"));
		FString Err;
		Sim->Request(Msg, Err, 5.0);
	}
	Super::EndPlay(Reason);
}
