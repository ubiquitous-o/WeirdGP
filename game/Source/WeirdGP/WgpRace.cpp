#include "WgpRace.h"

#include "WeirdGP.h"
#include "WgpAudio.h"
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
#include "Components/AudioComponent.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "ProceduralMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/PostProcessComponent.h"
#include "Components/ExponentialHeightFogComponent.h"
#include "Components/SpotLightComponent.h"
#include "Components/PointLightComponent.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Engine/StaticMesh.h"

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
	constexpr int32 StraightLaps = 5;        // the straight course is this many laps' length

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
	// Wide enough for the whole field abreast on the start line.
	const double HalfWidth = FMath::Max(2.0 * MaxBl, 0.75 * Setup.Racers.Num() * MaxBl);
	const double TargetLength = TargetLapS * FMath::Max(MinRef, 0.05);
	if (Setup.bStraight)
	{
		// Straight: one long run, start to goal, StraightLaps times an oval lap. The course
		// unit (grid spacing, floor checker, run-off) stays what one lap's length would give.
		const double Lap = FMath::Max(TargetLength, 10.0 * MaxBl);
		Oval.InitStraight(StraightLaps * Lap, HalfWidth);
		CourseBl = FMath::Max(Lap / 80.0, MaxBl);
	}
	else
	{
		const double Radius = FMath::Max(TargetLength / (4.0 + 2.0 * UE_DOUBLE_PI), 1.5 * HalfWidth);
		Oval.Init(Radius, 2.0 * Radius, HalfWidth);
		CourseBl = FMath::Max(Radius / 8.0, MaxBl);  // course.py's unit: grid spacing, floor checker
	}

	// Start: everyone abreast on one line just behind s = 0.
	const FVector2D Start = Oval.Point(0.0);
	const FVector2D Fwd = Oval.Tangent(0.0);
	const FVector2D Left(-Fwd.Y, Fwd.X);
	const double Yaw = FMath::Atan2(Fwd.Y, Fwd.X);
	FollowAzimuth = FMath::RadiansToDegrees(Yaw) + 180.0;  // the watching camera looks back at the field
	TSharedRef<FJsonObject> Msg = MakeShared<FJsonObject>();
	Msg->SetStringField(TEXT("op"), TEXT("start"));
	TArray<TSharedPtr<FJsonValue>> Entries;
	TArray<FVector2D> Spawns;
	const int32 N = Setup.Racers.Num();
	for (int32 I = 0; I < N; ++I)
	{
		const double Spacing = 1.6 * Oval.HalfWidth / FMath::Max(N, 1);
		const double Lateral = (I - (N - 1) / 2.0) * Spacing;
		const FVector2D P = Start - Fwd * 0.7 * MaxBl + Left * Lateral;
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
	TotalLaps = Setup.bStraight ? 1 : 3;  // the oval: always 3 laps
	(void)LapS;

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

	GridSpots = Spawns;
	GridDepth = 0.7 * MaxBl;
	BuildCourse();
	BuildLighting();
	// One step with the joints held so every machine has a pose before the first frame.
	// They stand still (no policy) through the countdown: "READY?" for a second, then 3-2-1.
	Phase = EWgpRacePhase::Countdown;
	Countdown = 4.0;
	// Before it, the entry intro: back of the grid first, the pole sitter last.
	IntroOrder.Reset();
	for (int32 I = 0; I < Racers.Num(); ++I)
	{
		IntroOrder.Add(I);
	}
	bIntro = !FParse::Param(FCommandLine::Get(), TEXT("WgpNoIntro")) && Racers.Num() > 0;
	IntroTime = 0.0;
	if (bIntro)
	{
		// The two intro sounds layered: A from the first shot, B (it swells after ~4.5 s)
		// joined 2.5 s in so its build-up lands on the second machine.
		IntroSeA = WgpAudio::PlaySe(this, TEXT("S_SeIntroA"), 0.9f);
		IntroSeB = WgpAudio::PlaySe(this, TEXT("S_SeIntroB"), 0.8f, 2.5f);
		UE_LOG(LogWgp, Display, TEXT("race: intro %d machines, %.1f s"), Racers.Num(), Racers.Num() * IntroShot + IntroFly);
	}
	if (!StepOnce())
	{
		OutError = Error;
		return false;
	}
	for (FWgpRacer& R : Racers)
	{
		R.Prev = R.Cur;
	}
	{
		// Positions are known after the first step.
		const FVector2D P0 = Oval.Point(0.0), Tg0 = Oval.Tangent(0.0);
		IntroOrder.Sort([this, P0, Tg0](int32 A, int32 B) {
			return FVector2D::DotProduct(Racers[A].Pos - P0, Tg0) < FVector2D::DotProduct(Racers[B].Pos - P0, Tg0);
		});
	}
	UpdateCameras(0.f, 1.0);
	return true;
}

UStaticMeshComponent* AWgpRace::AddProp(UStaticMesh* Mesh, const FTransform& T, UMaterialInterface* Mat, bool bShadow)
{
	UStaticMeshComponent* C = NewObject<UStaticMeshComponent>(this);
	C->SetStaticMesh(Mesh);
	C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	C->SetupAttachment(RootComponent);
	C->SetRelativeTransform(T);
	C->SetMaterial(0, Mat);
	C->SetCastShadow(bShadow);
	C->RegisterComponent();
	return C;
}

void AWgpRace::BuildCourse()
{
	// A small race circuit, everything scaled to the track: grass, asphalt with white edge
	// lines, red / white kerbs through the corners, a chequered start line and grid marks,
	// striped barriers, cones and a start gate. Visual only: the machines run on MuJoCo's
	// flat floor and the barriers stand back from the track.
	const double L = Oval.Length;
	const int32 Segs = 240;
	const double W = Oval.HalfWidth;
	const double LineW = W * 0.05;
	const double KerbW = W * 0.16;
	const double WallGap = W * 0.75;        // track edge to barrier
	const double WallH = FMath::Max(W * 0.22, 0.02);
	const double Cm = WgpCoords::CmPerM;
	const double Z0 = 0.0005 * FMath::Max(1.0, CourseBl / 0.2);  // a little above the floor
	// Left of travel is the infield on the oval: the barrier there must not cross the middle.
	const double InnerEdge = Oval.bStraight ? W + WallGap : FMath::Min(W + WallGap, 0.92 * Oval.R);

	const double RibbonFrom = Oval.bStraight ? -3.0 * CourseBl - GridDepth : 0.0;
	const double RibbonTo = Oval.bStraight ? L + 4.0 * CourseBl : L;
	auto Ribbon = [&](double A, double B, double Z, TArray<FVector>& V, TArray<int32>& T, double From, double To, int32 N) {
		for (int32 I = 0; I < N; ++I)
		{
			const double S0 = From + I * (To - From) / N, S1 = From + (I + 1) * (To - From) / N;
			const FVector2D C0 = Oval.Point(S0), C1 = Oval.Point(S1);
			const FVector2D T0 = Oval.Tangent(S0), T1 = Oval.Tangent(S1);
			const FVector2D N0(-T0.Y, T0.X), N1(-T1.Y, T1.X);
			AddQuadUp(V, T, WgpCoords::Pos(C0 + N0 * A, Z), WgpCoords::Pos(C1 + N1 * A, Z), WgpCoords::Pos(C1 + N1 * B, Z), WgpCoords::Pos(C0 + N0 * B, Z));
		}
	};
	auto Full = [&](double A, double B, double Z, TArray<FVector>& V, TArray<int32>& T) {
		Ribbon(A, B, Z, V, T, RibbonFrom, RibbonTo, Oval.bStraight ? 1 : Segs);
	};
	int32 Section = 0;

	// Grass: two greens of soft noise with mowing stripes.
	{
		UTexture2D* Grass = WgpMat::Generate(256, [](int32 X, int32 Y) {
			const float N = WgpMat::Noise(X, Y, 256, 6, 4, 11);
			const float Stripe = ((Y / 64) % 2) ? 1.0f : 0.86f;
			const float G = (0.55f + 0.45f * N) * Stripe;
			return FColor(uint8(60 * G), uint8(122 * G), uint8(48 * G));
		});
		TArray<FVector> V;
		TArray<int32> T;
		const double Ex = Oval.Extent().X + FloorMarginBl * CourseBl, Ey = Oval.Extent().Y + FloorMarginBl * CourseBl;
		AddQuadUp(V, T, WgpCoords::Pos(-Ex, -Ey, 0), WgpCoords::Pos(Ex, -Ey, 0), WgpCoords::Pos(Ex, Ey, 0), WgpCoords::Pos(-Ex, Ey, 0));
		AddSection(CourseMesh, Section++, V, T, WgpMat::Make(this, FLinearColor::White, Grass, 0.95), 6 * CourseBl * Cm);
	}
	// Asphalt: dark grey with fine speckle, plus a pale run-off strip either side.
	{
		UTexture2D* Asphalt = WgpMat::Generate(256, [](int32 X, int32 Y) {
			const float N = WgpMat::Noise(X, Y, 256, 32, 2, 5);
			const float Fine = WgpMat::Noise(X, Y, 256, 128, 1, 9);
			const float G = 0.75f + 0.18f * N + 0.22f * (Fine - 0.5f);
			return FColor(uint8(58 * G), uint8(58 * G), uint8(62 * G));
		});
		TArray<FVector> V;
		TArray<int32> T;
		Full(-W, W, Z0, V, T);
		AddSection(CourseMesh, Section++, V, T, WgpMat::Make(this, FLinearColor::White, Asphalt, 0.85), 2 * W * Cm);
		TArray<FVector> V2;
		TArray<int32> T2;
		Full(W + KerbW, InnerEdge, Z0, V2, T2);
		Full(-W - WallGap, -W - KerbW, Z0, V2, T2);
		AddSection(CourseMesh, Section++, V2, T2, WgpMat::Make(this, FLinearColor(0.55f, 0.52f, 0.47f), nullptr, 0.95));
	}
	// White edge lines.
	{
		TArray<FVector> V;
		TArray<int32> T;
		Full(W - LineW, W, Z0 * 2, V, T);
		Full(-W, -W + LineW, Z0 * 2, V, T);
		AddSection(CourseMesh, Section++, V, T, WgpMat::Make(this, FLinearColor(0.9f, 0.9f, 0.9f), nullptr, 0.7));
	}
	// Kerbs: red and white blocks just outside the lines, through every corner (the straight
	// course: along the first and last stretch).
	{
		TArray<FVector> VR, VW;
		TArray<int32> TR, TW;
		const double BlockL = FMath::Max(KerbW * 2.5, 1e-3);
		auto Kerb = [&](double From, double To) {
			const int32 N = FMath::Max(1, FMath::RoundToInt((To - From) / BlockL));
			for (int32 I = 0; I < N; ++I)
			{
				const double A = From + I * (To - From) / N, B = From + (I + 1) * (To - From) / N;
				TArray<FVector>& V = (I % 2) ? VW : VR;
				TArray<int32>& T = (I % 2) ? TW : TR;
				Ribbon(W, W + KerbW, Z0 * 2, V, T, A, B, 2);
				Ribbon(-W - KerbW, -W, Z0 * 2, V, T, A, B, 2);
			}
		};
		if (Oval.bStraight)
		{
			const double KerbLen = 0.15 * L / StraightLaps;  // as on one lap's length
			Kerb(RibbonFrom, FMath::Min(RibbonFrom + KerbLen, L));
			Kerb(FMath::Max(L - KerbLen, 0.0), RibbonTo);
		}
		else
		{
			const double PiR = UE_DOUBLE_PI * Oval.R;
			Kerb(Oval.S, Oval.S + PiR);
			Kerb(2 * Oval.S + PiR, 2 * Oval.S + 2 * PiR);
		}
		AddSection(CourseMesh, Section++, VR, TR, WgpMat::Make(this, FLinearColor(0.75f, 0.05f, 0.04f), nullptr, 0.6));
		AddSection(CourseMesh, Section++, VW, TW, WgpMat::Make(this, FLinearColor(0.92f, 0.92f, 0.92f), nullptr, 0.6));
	}
	// Chequered start line (and goal on the straight), and a white bar in front of each
	// grid slot.
	{
		const double Cell = 2.0 * W / 12.0;
		UTexture2D* Chk = WgpMat::Checker(FColor(240, 240, 240), FColor(15, 15, 15));
		TArray<FVector> V;
		TArray<int32> T;
		auto Across = [&](double S0, double S1) {
			const FVector2D A = Oval.Point(S0), B = Oval.Point(S1), Tg = Oval.Tangent(S0), Nn(-Tg.Y, Tg.X);
			AddQuadUp(V, T, WgpCoords::Pos(A - Nn * W, Z0 * 3), WgpCoords::Pos(B - Nn * W, Z0 * 3), WgpCoords::Pos(B + Nn * W, Z0 * 3), WgpCoords::Pos(A + Nn * W, Z0 * 3));
		};
		Across(0.0, 2 * Cell);
		if (Oval.bStraight)
		{
			Across(L, L + 2 * Cell);
		}
		AddSection(CourseMesh, Section++, V, T, WgpMat::Make(this, FLinearColor::White, Chk, 0.7), 2 * Cell * Cm);

		TArray<FVector> VG;
		TArray<int32> TG;
		const FVector2D Tg = Oval.Tangent(0.0), Nn(-Tg.Y, Tg.X);
		const double Half = FMath::Min(0.8 * W / FMath::Max(GridSpots.Num(), 1), 0.45 * W);
		for (const FVector2D& P : GridSpots)
		{
			const FVector2D F = P + Tg * GridDepth * 0.9;  // just in front of the machine
			AddQuadUp(VG, TG, WgpCoords::Pos(F - Nn * Half, Z0 * 3), WgpCoords::Pos(F + Tg * LineW * 1.5 - Nn * Half, Z0 * 3),
				WgpCoords::Pos(F + Tg * LineW * 1.5 + Nn * Half, Z0 * 3), WgpCoords::Pos(F + Nn * Half, Z0 * 3));
		}
		AddSection(CourseMesh, Section++, VG, TG, WgpMat::Make(this, FLinearColor(0.9f, 0.9f, 0.9f), nullptr, 0.7));
	}
	// Barriers: low walls with red / white stripes, both sides, standing back from the track.
	{
		UTexture2D* Stripes = WgpMat::Generate(64, [](int32 X, int32 Y) {
			return (X / 32) % 2 ? FColor(235, 235, 235) : FColor(200, 18, 14);
		});
		TArray<FVector> V, N;
		TArray<int32> T;
		TArray<FVector2D> UV;
		const double StripeL = FMath::Max(WallH * 3.0, 1e-3);
		auto Wall = [&](double Off, double Facing) {
			const int32 Count = Oval.bStraight ? 64 * StraightLaps : Segs;
			for (int32 I = 0; I < Count; ++I)
			{
				const double S0 = RibbonFrom + I * (RibbonTo - RibbonFrom) / Count, S1 = RibbonFrom + (I + 1) * (RibbonTo - RibbonFrom) / Count;
				const FVector2D T0 = Oval.Tangent(S0), T1 = Oval.Tangent(S1);
				const FVector2D N0(-T0.Y, T0.X), N1(-T1.Y, T1.X);
				const FVector2D A = Oval.Point(S0) + N0 * Off, B = Oval.Point(S1) + N1 * Off;
				const FVector Nrm = WgpCoords::Dir(-N0.X * Facing, -N0.Y * Facing, 0.0);  // towards the track
				const int32 Base = V.Num();
				V.Append({WgpCoords::Pos(A, 0.0), WgpCoords::Pos(B, 0.0), WgpCoords::Pos(B, WallH), WgpCoords::Pos(A, WallH)});
				N.Append({Nrm, Nrm, Nrm, Nrm});
				UV.Append({FVector2D(S0 / StripeL, 1.0), FVector2D(S1 / StripeL, 1.0), FVector2D(S1 / StripeL, 0.0), FVector2D(S0 / StripeL, 0.0)});
				T.Append({Base, Base + 1, Base + 2, Base, Base + 2, Base + 3});
			}
		};
		Wall(InnerEdge, 1.0);
		Wall(-W - WallGap, -1.0);
		CourseMesh->CreateMeshSection_LinearColor(Section, V, T, N, UV, TArray<FLinearColor>(), TArray<FProcMeshTangent>(), false);
		CourseMesh->SetMaterial(Section++, WgpMat::Make(this, FLinearColor::White, Stripes, 0.6));
	}

	// Props: a start gate over the line, cones on the corner apexes.
	static UStaticMesh* Cube = WgpMat::Shape(TEXT("/Engine/BasicShapes/Cube.Cube"));
	static UStaticMesh* Cone = WgpMat::Shape(TEXT("/Engine/BasicShapes/Cone.Cone"));
	{
		const FVector2D P = Oval.Point(-0.05 * W), Tg = Oval.Tangent(0.0), Nn(-Tg.Y, Tg.X);
		const double Yaw = WgpCoords::Yaw(FMath::RadiansToDegrees(FMath::Atan2(Tg.Y, Tg.X)));
		const FRotator Rot(0.0, Yaw, 0.0);
		const double Span = W + WallGap * 0.6;
		const double H = 1.25 * W;
		const double Post = 0.12 * W;
		UMaterialInterface* Dark = WgpMat::Make(this, FLinearColor(0.02f, 0.02f, 0.025f), nullptr, 0.35);
		UMaterialInterface* Beam = WgpMat::MakeGlow(this, FLinearColor(0.9f, 0.02f, 0.03f), 1.5);
		for (double Side : {-1.0, 1.0})
		{
			const FVector2D Q = P + Nn * Side * Span;
			AddProp(Cube, FTransform(Rot, WgpCoords::Pos(Q, H / 2), FVector(Post, Post, H) * Cm / 100.0), Dark);
		}
		const double BeamH = 0.28 * W;
		AddProp(Cube, FTransform(Rot, WgpCoords::Pos(P, H - BeamH / 2), FVector(Post * 0.8, 2 * Span + Post, BeamH) * Cm / 100.0), Beam);
		// The sign on both faces of the beam: Content/Textures/gate_weirdgp.png ("WEIRD GP" in
		// the game's Dela Gothic One; Scripts/make_gate_texture.py), on a quad just off the beam.
		static UTexture2D* SignTex = nullptr;
		if (!SignTex)
		{
			TArray<uint8> Bytes;
			const FString Png = FPaths::ProjectContentDir() / TEXT("Textures/gate_weirdgp.png");
			TArray<TArray<FColor>> Mips;
			FIntPoint Size;
			WgpMat::PrepareDecode();
			if (FFileHelper::LoadFileToArray(Bytes, *Png) && WgpMat::DecodePixels(Bytes, 2048, Mips, Size))
			{
				SignTex = WgpMat::MakeTextureMips(Mips, Size);
				if (SignTex)
				{
					SignTex->AddToRoot();
				}
			}
			else
			{
				UE_LOG(LogWgp, Warning, TEXT("race: gate sign %s is missing"), *Png);
			}
		}
		if (SignTex)
		{
			UProceduralMeshComponent* Sign = NewObject<UProceduralMeshComponent>(this);
			Sign->SetupAttachment(RootComponent);
			Sign->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			Sign->SetCastShadow(false);
			Sign->RegisterComponent();
			const double HalfW = Span + Post / 2, HalfH = BeamH / 2;
			const FVector Up(0.0, 0.0, HalfH * Cm);
			int32 SignSection = 0;
			for (double Face : {-1.0, 1.0})
			{
				const FVector Normal = WgpCoords::Dir(-Tg.X * Face, -Tg.Y * Face, 0.0);  // towards whoever looks at this face
				const FVector Right = FVector::CrossProduct(FVector::UpVector, -Normal).GetSafeNormal() * HalfW * Cm;
				const FVector C = WgpCoords::Pos(P - Tg * Face * (Post * 0.4 + 0.004), H - BeamH / 2);
				const TArray<FVector> V = {C - Right + Up, C + Right + Up, C - Right - Up, C + Right - Up};
				const TArray<int32> T = {0, 1, 2, 2, 1, 3};
				const TArray<FVector> N = {Normal, Normal, Normal, Normal};
				const TArray<FVector2D> UV = {FVector2D(0, 0), FVector2D(1, 0), FVector2D(0, 1), FVector2D(1, 1)};
				Sign->CreateMeshSection_LinearColor(SignSection, V, T, N, UV, TArray<FLinearColor>(), TArray<FProcMeshTangent>(), false);
				Sign->SetMaterial(SignSection++, WgpMat::Make(this, FLinearColor(1.6f, 1.6f, 1.6f), SignTex, 0.5));
			}
		}
	}
	if (!Oval.bStraight)
	{
		UMaterialInterface* Orange = WgpMat::Make(this, FLinearColor(1.0f, 0.3f, 0.02f), nullptr, 0.5);
		const double PiR = UE_DOUBLE_PI * Oval.R;
		for (double Apex : {Oval.S + PiR / 2, 2 * Oval.S + 1.5 * PiR})
		{
			for (int32 K = -1; K <= 1; ++K)
			{
				const double S = Apex + K * 0.6 * W;
				const FVector2D T = Oval.Tangent(S), Nn(-T.Y, T.X);
				const FVector2D Q = Oval.Point(S) + Nn * FMath::Min(W + KerbW + 0.35 * WallGap, 0.8 * Oval.R);  // inside of the corner (left of travel)
				const double Sz = 0.18 * W;
				AddProp(Cone, FTransform(FRotator::ZeroRotator, WgpCoords::Pos(Q, Sz / 2), FVector(Sz * 0.6, Sz * 0.6, Sz) * Cm / 100.0), Orange);
			}
		}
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
	if (Phase != EWgpRacePhase::Running)
	{
		TArray<TSharedPtr<FJsonValue>> Hold;
		for (int32 I = 0; I < Racers.Num(); ++I)
		{
			Hold.Add(MakeShared<FJsonValueBoolean>(true));
		}
		Msg->SetArrayField(TEXT("hold"), Hold);
	}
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
	const bool bFirst = !Racers.ContainsByPredicate([](const FWgpRacer& X) { return X.bFinished; });
	FWgpRacer& R = Racers[Index];
	R.bFinished = true;
	R.FinishTime = RaceTime;
	if (bFirst)
	{
		// The winner: two crowd cheers layered (a short burst over a sustained roar).
		WgpAudio::PlaySe(this, TEXT("S_SeCheerB"), 0.75f);
		WgpAudio::PlaySe(this, TEXT("S_SeCheerA"), 0.7f);
		UE_LOG(LogWgp, Display, TEXT("race: %s wins, cheer"), *R.Name);
	}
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

	FVector IntroEye;
	FRotator IntroRot;
	if (IntroPose(Alpha, IntroEye, IntroRot))
	{
		// Intro and countdown: one shot for everyone (the watching camera, every player's).
		if (FollowCamera)
		{
			FollowCamera->SetActorLocationAndRotation(IntroEye, IntroRot);
		}
		for (const FWgpRacer& R : Racers)
		{
			if (R.Setup.bHuman && R.Camera)
			{
				R.Camera->SetActorLocationAndRotation(IntroEye, IntroRot);
			}
		}
		bWatchInit = false;
	}
	else if (Setup.NumHumans > 0)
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
		// Watching: a camera in front of the machine, plus the viewer's orbit / tilt / zoom.
		// Switching machine glides over instead of cutting.
		const FWgpRacer& R = Racers[FollowIndex];
		if (FollowCamera && R.Cur.Num() > 0)
		{
			double Arc, Dev;
			Oval.Nearest(R.Pos, Arc, Dev);
			const FVector2D T = Oval.Tangent(Arc);
			// Ahead of the machine looking back at it, along the way it is actually going: its
			// velocity, smoothed so its wobble does not shake the view, and the course direction
			// when it is slow (velocity counts fully from 30 % of its top speed, not below 8 %).
			const double KV = DeltaSeconds > 0.f ? 1.0 - FMath::Exp(-1.5 * DeltaSeconds) : 1.0;
			FollowVel += (R.Vel - FollowVel) * KV;
			const double Wv = FMath::Clamp((FollowVel.Size() / FMath::Max(R.SpeedMax, 1e-3) - 0.08) / 0.22, 0.0, 1.0);
			const FVector2D Dir = T * (1.0 - Wv) + FollowVel.GetSafeNormal() * Wv;
			const FVector2D Heading = Dir.IsNearlyZero() ? T : Dir.GetSafeNormal();
			const double Want = FMath::RadiansToDegrees(FMath::Atan2(Heading.Y, Heading.X)) + 180.0;
			const double K = DeltaSeconds > 0.f ? 1.0 - FMath::Exp(-2.5 * DeltaSeconds) : 1.0;
			FollowAzimuth += FMath::UnwindDegrees(Want - FollowAzimuth) * K;
			const FVector Root = FMath::Lerp(R.Prev[0].GetLocation(), R.Cur[0].GetLocation(), Alpha);
			const FVector Look(Root.X, Root.Y, 0.4 * R.BodyLength * WgpCoords::CmPerM);
			const double KG = DeltaSeconds > 0.f && bWatchInit ? 1.0 - FMath::Exp(-5.0 * DeltaSeconds) : 1.0;
			WatchLook += (Look - WatchLook) * KG;
			WatchBl += (R.BodyLength - WatchBl) * KG;
			bWatchInit = true;
			const double Az = FMath::DegreesToRadians(FollowAzimuth + OrbitDeg), El = FMath::DegreesToRadians(TiltDeg);
			const FVector Fwd = WgpCoords::Dir(FMath::Cos(El) * FMath::Cos(Az), FMath::Cos(El) * FMath::Sin(Az), FMath::Sin(El));
			const double Dist = ZoomMul * CamDistanceBl * WatchBl * WgpCoords::CmPerM;
			FollowCamera->SetActorLocationAndRotation(WatchLook - Fwd * Dist, FRotator(TiltDeg, WgpCoords::Yaw(FollowAzimuth + OrbitDeg), 0.0));
		}
	}

	// After GO: the grid shot stays while the field pulls away, then glides into each camera's
	// own view (the watching one, every player's) instead of cutting there at once.
	if (bStartShot && Phase == EWgpRacePhase::Running && RaceTime < StartHold + StartBlend && !bFreeCam)
	{
		const double U = FMath::Clamp((RaceTime - StartHold) / StartBlend, 0.0, 1.0);
		const double E = U * U * U * (U * (U * 6.0 - 15.0) + 10.0);
		auto Blend = [&](ACameraActor* Cam) {
			if (!Cam)
			{
				return;
			}
			const FVector Eye = FMath::Lerp(StartEye, Cam->GetActorLocation(), E);
			const FQuat Rot = FQuat::Slerp(StartRot.Quaternion(), Cam->GetActorQuat(), E);
			Cam->SetActorLocationAndRotation(Eye, Rot);
		};
		Blend(FollowCamera);
		for (const FWgpRacer& R : Racers)
		{
			if (R.Setup.bHuman)
			{
				Blend(R.Camera);
			}
		}
	}

#if ENABLE_DRAW_DEBUG
	// play.py arrows: command (yellow) and actual velocity (cyan) above each machine.
	for (const FWgpRacer& R : Racers)
	{
		if (R.Cur.Num() == 0 || R.SpeedMax <= 0.0 || bIntro || !WgpDebug::IsOn())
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
		const double Speed = FMath::Max(Oval.Length / (Oval.bStraight ? 12.0 * StraightLaps : 12.0), 0.5) * WgpCoords::CmPerM * (bFast ? 3.0 : 1.0);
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
		// The triggers also switch machine while following (some pads send L / R as the
		// triggers); in the free camera they fly up / down instead.
		const bool bRT = Pads.Speed > 0.6, bLT = Pads.LeftTrigger > 0.6;
		const bool bTrigNext = !bFreeCam && bRT && !bPrevRT, bTrigPrev = !bFreeCam && bLT && !bPrevLT;
		bPrevRT = bRT;
		bPrevLT = bLT;
		if ((Global.bNext && !PrevGlobal.bNext) || bTrigNext)
		{
			FollowIndex = (FollowIndex + 1) % Racers.Num();
			bFreeCam = false;
		}
		if ((Global.bPrev && !PrevGlobal.bPrev) || bTrigPrev)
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

	// Debug drawing on / off: F3 or a left-stick click.
	if (APlayerController* DbgPC = UGameplayStatics::GetPlayerController(this, 0))
	{
		if (DbgPC->WasInputKeyJustPressed(EKeys::F3) || DbgPC->WasInputKeyJustPressed(EKeys::Gamepad_LeftThumbstick))
		{
			WgpDebug::Toggle();
		}
	}
	for (const FWgpRacer& R : Racers)
	{
		if (R.Visual)
		{
			R.Visual->SetMarkersVisible(WgpDebug::IsOn());
		}
	}
	if (Phase == EWgpRacePhase::Countdown && bIntro)
	{
		const double Shots = Racers.Num() * IntroShot;
		const bool bWasShots = IntroTime < Shots;
		IntroTime += DeltaSeconds;
		// A / Enter / Space skips to the flight over the grid (not the press that started the race).
		APlayerController* PC = UGameplayStatics::GetPlayerController(this, 0);
		if (bWasShots && IntroTime > 0.4 && PC && (PC->WasInputKeyJustPressed(EKeys::Enter) || PC->WasInputKeyJustPressed(EKeys::SpaceBar) || PC->WasInputKeyJustPressed(WgpButtons::A())))
		{
			IntroTime = Shots;
			UE_LOG(LogWgp, Display, TEXT("race: intro skipped"));
		}
		if (bWasShots && IntroTime >= Shots)
		{
			EndIntro(1.8f);  // the intro sounds fade under the flight to the grid...
			StartMusic();    // ...as the race music comes in
		}
		if (IntroTime >= Shots + IntroFly)
		{
			bIntro = false;
		}
	}
	else if (Phase == EWgpRacePhase::Countdown)
	{
		const double Prev = Countdown;
		Countdown -= DeltaSeconds;
		UpdateStartSounds(Prev);
		if (Countdown <= 0.0)
		{
			Countdown = 0.0;
			bStartShot = IntroPose(1.0, StartEye, StartRot);  // the grid shot as GO shows it
			Phase = EWgpRacePhase::Running;
			RaceTime = 0.0;
			WgpAudio::PlaySe(this, TEXT("S_SeGo"));
			StartMusic();  // no intro (-WgpNoIntro): from GO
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

int32 AWgpRace::GetGridPos(int32 Index) const
{
	const int32 K = IntroOrder.IndexOfByKey(Index);
	return K == INDEX_NONE ? 0 : IntroOrder.Num() - K;
}

int32 AWgpRace::GetIntroIndex() const
{
	if (!bIntro)
	{
		return INDEX_NONE;
	}
	const int32 K = FMath::FloorToInt(IntroTime / IntroShot);
	return IntroOrder.IsValidIndex(K) ? IntroOrder[K] : INDEX_NONE;
}

int32 AWgpRace::GetIntroShotNumber() const
{
	return GetIntroIndex() == INDEX_NONE ? 0 : FMath::FloorToInt(IntroTime / IntroShot) + 1;
}

void AWgpRace::StartMusic()
{
	if (!bMusicStarted && OnMusic)
	{
		bMusicStarted = true;
		OnMusic();
	}
}

void AWgpRace::EndIntro(float FadeSeconds)
{
	for (const TWeakObjectPtr<UAudioComponent>& W : {IntroSeA, IntroSeB})
	{
		if (UAudioComponent* C = W.Get())
		{
			C->FadeOut(FadeSeconds, 0.0f);
		}
	}
}

void AWgpRace::UpdateStartSounds(double PrevCountdown)
{
	// "3", "2", "1": one beep as each number appears; GO has its own (Tick).
	const int32 Before = FMath::CeilToInt(PrevCountdown), Now = FMath::CeilToInt(Countdown);
	if (Now != Before && Now >= 1 && Now <= 3)
	{
		WgpAudio::PlaySe(this, TEXT("S_SeCount"));
	}
}

void AWgpRace::GridPose(FVector& OutEye, FVector& OutLook) const
{
	// Behind the whole grid, a little above, looking down the course past the line.
	const FVector2D P0 = Oval.Point(0.0), Tg = Oval.Tangent(0.0), Nn(-Tg.Y, Tg.X);
	const double W = Oval.HalfWidth;
	double AMin = 0.0, AMax = 0.0, BSum = 0.0, MaxBl = 0.0;
	for (int32 I = 0; I < Racers.Num(); ++I)
	{
		const FVector2D D = Racers[I].Pos - P0;
		const double A = FVector2D::DotProduct(D, Tg);
		AMin = I == 0 ? A : FMath::Min(AMin, A);
		AMax = I == 0 ? A : FMath::Max(AMax, A);
		BSum += FVector2D::DotProduct(D, Nn);
		MaxBl = FMath::Max(MaxBl, Racers[I].BodyLength);
	}
	const double B = Racers.Num() > 0 ? BSum / Racers.Num() : 0.0;
	const double Back = FMath::Max(1.1 * W, 4.0 * MaxBl);
	OutEye = WgpCoords::Pos(P0 + Tg * (AMin - Back) + Nn * B, 0.42 * W + 0.8 * MaxBl);
	OutLook = WgpCoords::Pos(P0 + Tg * (AMax + 0.6 * W) + Nn * B, 0.42 * W);  // up enough to frame the gate's WEIRD GP sign
}

bool AWgpRace::IntroPose(double Alpha, FVector& OutEye, FRotator& OutRot) const
{
	if (Phase != EWgpRacePhase::Countdown || Racers.Num() == 0)
	{
		return false;
	}
	FVector GEye, GLook;
	GridPose(GEye, GLook);
	if (!bIntro)
	{
		// Countdown: the grid shot, pushing in a little towards GO.
		const double U = FMath::Clamp(1.0 - Countdown / 4.0, 0.0, 1.0);
		OutEye = FMath::Lerp(GEye, GLook, 0.12 * U * U * (3.0 - 2.0 * U));
		OutRot = (GLook - OutEye).Rotation();
		return true;
	}
	const FVector2D Tg = Oval.Tangent(0.0);
	const double Head = FMath::RadiansToDegrees(FMath::Atan2(Tg.Y, Tg.X));
	// Shot K at U (0..1): in front of the machine, panning from one front quarter across to
	// the other (alternating sides) while easing in and rising a little.
	auto Shot = [&](int32 K, double U, FVector& Eye, FVector& Look) {
		const FWgpRacer& R = Racers[IntroOrder[K]];
		const FVector Root = R.Cur.Num() > 0 ? FMath::Lerp(R.Prev[0].GetLocation(), R.Cur[0].GetLocation(), Alpha) : FVector::ZeroVector;
		const double E = U * U * (3.0 - 2.0 * U);
		const double Side = (K % 2 == 0) ? 1.0 : -1.0;
		const double Az = FMath::DegreesToRadians(Head + Side * (-55.0 + 100.0 * E));  // from the machine towards the camera
		const double El = FMath::DegreesToRadians(FMath::Lerp(6.0, 16.0, E));
		const double Dist = FMath::Max(FMath::Lerp(3.4, 2.4, E) * R.BodyLength, 0.15);
		Look = FVector(Root.X, Root.Y, 0.45 * R.BodyLength * WgpCoords::CmPerM);
		Eye = Look + WgpCoords::Dir(FMath::Cos(El) * FMath::Cos(Az), FMath::Cos(El) * FMath::Sin(Az), FMath::Sin(El)) * Dist * WgpCoords::CmPerM;
	};
	const int32 N = Racers.Num();
	FVector Eye, Look;
	if (IntroTime < N * IntroShot)
	{
		const int32 K = FMath::Clamp(FMath::FloorToInt(IntroTime / IntroShot), 0, N - 1);
		Shot(K, (IntroTime - K * IntroShot) / IntroShot, Eye, Look);
		OutEye = Eye;
		OutRot = (Look - Eye).Rotation();
		return true;
	}
	// Flight: from the last machine's shot up and over to behind the grid.
	Shot(N - 1, 1.0, Eye, Look);
	const double F = FMath::Clamp((IntroTime - N * IntroShot) / IntroFly, 0.0, 1.0);
	const double E = F * F * F * (F * (F * 6.0 - 15.0) + 10.0);
	OutEye = FMath::Lerp(Eye, GEye, E) + FVector(0.0, 0.0, FMath::Sin(PI * E) * 0.35 * Oval.HalfWidth * WgpCoords::CmPerM);
	const FQuat From = (Look - Eye).Rotation().Quaternion(), To = (GLook - GEye).Rotation().Quaternion();
	OutRot = FQuat::Slerp(From, To, E).Rotator();
	return true;
}

void AWgpRace::EndPlay(const EEndPlayReason::Type Reason)
{
	EndIntro(0.3f);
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

void AWgpRace::BuildLighting()
{
	// Dusk race: the sun is low and orange (the game mode sets it), floodlight towers light
	// the track with soft beams in a light haze, LED strips glow on the barriers, cat's-eye
	// lights run along the edges, and a graded, slightly filmic post process ties it together.
	const double W = Oval.HalfWidth;
	const double Cm = WgpCoords::CmPerM;
	const double WallGap = W * 0.75;
	const double KerbW = W * 0.16;
	const double InnerEdge = Oval.bStraight ? W + WallGap : FMath::Min(W + WallGap, 0.92 * Oval.R);
	const double WallH = FMath::Max(W * 0.22, 0.02);
	const double L = Oval.Length;
	const double From = Oval.bStraight ? -3.0 * CourseBl - GridDepth : 0.0;
	const double To = Oval.bStraight ? L + 4.0 * CourseBl : L;
	static UStaticMesh* Cube = WgpMat::Shape(TEXT("/Engine/BasicShapes/Cube.Cube"));

	// Post process: warm highlights, cool shadows, bloom, a little lens flare, grain, vignette.
	{
		UPostProcessComponent* PP = NewObject<UPostProcessComponent>(this);
		PP->SetupAttachment(RootComponent);
		PP->bUnbound = true;
		FPostProcessSettings& S = PP->Settings;
		S.bOverride_BloomIntensity = true;
		S.BloomIntensity = 1.1f;
		S.bOverride_AutoExposureBias = true;
		S.AutoExposureBias = Oval.bStraight ? -0.6f : -0.2f;
		S.bOverride_ColorSaturation = true;
		S.ColorSaturation = FVector4(1.12, 1.08, 1.0, 1.0);
		S.bOverride_ColorContrast = true;
		S.ColorContrast = FVector4(1.08, 1.08, 1.1, 1.0);
		S.bOverride_ColorGainHighlights = true;
		S.ColorGainHighlights = FVector4(1.06, 1.0, 0.9, 1.0);
		S.bOverride_ColorGammaShadows = true;
		S.ColorGammaShadows = FVector4(0.94, 0.98, 1.08, 1.0);
		S.bOverride_VignetteIntensity = true;
		S.VignetteIntensity = 0.6f;
		S.bOverride_LensFlareIntensity = true;
		S.LensFlareIntensity = 0.5f;
		S.bOverride_FilmGrainIntensity = true;
		S.FilmGrainIntensity = 0.12f;
		S.bOverride_SceneFringeIntensity = true;
		S.SceneFringeIntensity = 0.6f;
		S.bOverride_MotionBlurAmount = true;
		S.MotionBlurAmount = 0.25f;
		PP->RegisterComponent();
	}
	// Haze: volumetric fog, so the floodlights draw beams.
	{
		UExponentialHeightFogComponent* Fog = NewObject<UExponentialHeightFogComponent>(this);
		Fog->SetupAttachment(RootComponent);
		Fog->SetRelativeLocation(FVector(0, 0, -50));
		Fog->SetFogDensity(0.004f);
		Fog->SetFogHeightFalloff(0.6f);
		Fog->SetFogMaxOpacity(0.55f);
		Fog->SetFogInscatteringColor(FLinearColor(0.03f, 0.03f, 0.06f));
		Fog->SetDirectionalInscatteringColor(FLinearColor(0.25f, 0.12f, 0.05f));
		Fog->SetVolumetricFog(true);
		Fog->SetVolumetricFogScatteringDistribution(0.6f);
		Fog->SetVolumetricFogExtinctionScale(3.f);
		Fog->SetVolumetricFogDistance(float(FMath::Max(40.0 * W, 6.0) * Cm));
		Fog->RegisterComponent();
	}

	// Floodlight towers outside the barriers (the oval: on the outside of the loop).
	{
		UMaterialInterface* Pole = WgpMat::Make(this, FLinearColor(0.05f, 0.05f, 0.06f), nullptr, 0.4);
		UMaterialInterface* Lamp = WgpMat::MakeGlow(this, FLinearColor(1.f, 0.9f, 0.75f), 30.f);
		// The straight keeps the towers as far apart as on one lap's length (6 per lap); only
		// every fourth one casts shadows there, to keep the cost down.
		const int32 Towers = Oval.bStraight ? 6 * StraightLaps : 6;
		const double Ht = 3.2 * W;
		for (int32 K = 0; K < Towers; ++K)
		{
			const double S = From + (To - From) * (K + 0.5) / Towers;
			const FVector2D C = Oval.Point(S), Tg = Oval.Tangent(S), Nn(-Tg.Y, Tg.X);
			const double Side = Oval.bStraight ? (K % 2 ? 1.0 : -1.0) : -1.0;  // oval: outside (right of travel)
			const double Off = (Side > 0 ? InnerEdge : W + WallGap) + 0.5 * W;
			const FVector2D Base = C + Nn * Side * Off;
			const FVector2D Aim2 = C - Nn * Side * 0.2 * W;
			const FVector Head = WgpCoords::Pos(Base, Ht);
			const FVector Aim = WgpCoords::Pos(Aim2, 0.0);
			const FRotator Look = (Aim - Head).Rotation();
			const double Post = 0.07 * W;
			AddProp(Cube, FTransform(FRotator::ZeroRotator, WgpCoords::Pos(Base, Ht / 2), FVector(Post, Post, Ht) * Cm / 100.0), Pole);
			// Lamp bank: a bright panel facing the track.
			AddProp(Cube, FTransform(FRotator(Look.Pitch + 90.0, Look.Yaw, 0.0), Head, FVector(0.5 * W, 0.04 * W, 0.28 * W) * Cm / 100.0), Lamp, false);

			USpotLightComponent* Spot = NewObject<USpotLightComponent>(this);
			Spot->SetupAttachment(RootComponent);
			Spot->SetMobility(EComponentMobility::Movable);
			Spot->SetWorldLocationAndRotation(Head - Look.Vector() * 0.05 * W * Cm, Look);
			const double D = (Aim - Head).Size() / Cm;  // metres
			Spot->SetIntensityUnits(ELightUnits::Candelas);
			// The straight is lit from both sides, so its pools overlap: dimmer there.
			Spot->SetIntensity(float((Oval.bStraight ? 12.0 : 30.0) * D * D));
			Spot->SetLightColor(FLinearColor(1.f, 0.9f, 0.78f));
			Spot->SetAttenuationRadius(float(3.5 * D * Cm));
			Spot->SetInnerConeAngle(22.f);
			Spot->SetOuterConeAngle(42.f);
			Spot->SetSourceRadius(float(0.2 * W * Cm));
			Spot->SetVolumetricScatteringIntensity(2.5f);
			Spot->SetCastShadows(Oval.bStraight ? K % 4 == 0 : K % 2 == 0);
			Spot->RegisterComponent();
		}
	}
	// Red glow under the start gate.
	{
		const FVector2D P = Oval.Point(0.0);
		UPointLightComponent* Pt = NewObject<UPointLightComponent>(this);
		Pt->SetupAttachment(RootComponent);
		Pt->SetMobility(EComponentMobility::Movable);
		Pt->SetWorldLocation(WgpCoords::Pos(P, 1.0 * W));
		Pt->SetIntensityUnits(ELightUnits::Candelas);
		Pt->SetIntensity(float(6.0 * W * W));
		Pt->SetLightColor(FLinearColor(1.f, 0.08f, 0.06f));
		Pt->SetAttenuationRadius(float(4.0 * W * Cm));
		Pt->SetCastShadows(false);
		Pt->RegisterComponent();
	}

	// LED strips on top of the barriers, and cat's-eyes along both edges of the track.
	{
		TArray<FVector> V;
		TArray<int32> T;
		TArray<FVector> VE;
		TArray<int32> TE;
		const int32 Segs = Oval.bStraight ? 64 * StraightLaps : 240;
		auto Strip = [&](double Off) {
			for (int32 I = 0; I < Segs; ++I)
			{
				const double S0 = From + I * (To - From) / Segs, S1 = From + (I + 1) * (To - From) / Segs;
				const FVector2D T0 = Oval.Tangent(S0), T1 = Oval.Tangent(S1);
				const FVector2D N0(-T0.Y, T0.X), N1(-T1.Y, T1.X);
				const double H = 0.03 * W, Z = WallH * 1.002;
				AddQuadUp(V, T, WgpCoords::Pos(Oval.Point(S0) + N0 * (Off - H), Z), WgpCoords::Pos(Oval.Point(S1) + N1 * (Off - H), Z),
					WgpCoords::Pos(Oval.Point(S1) + N1 * (Off + H), Z), WgpCoords::Pos(Oval.Point(S0) + N0 * (Off + H), Z));
			}
		};
		Strip(InnerEdge);
		Strip(-W - WallGap);
		const double Step = 0.5 * W, Sz = 0.035 * W, Z = 0.004 * FMath::Max(1.0, CourseBl / 0.2);
		for (double S = From; S < To; S += Step)
		{
			const FVector2D C = Oval.Point(S), Tg = Oval.Tangent(S), Nn(-Tg.Y, Tg.X);
			for (double Side : {-1.0, 1.0})
			{
				const FVector2D Q = C + Nn * Side * (W + KerbW + 0.08 * W);
				AddQuadUp(VE, TE, WgpCoords::Pos(Q - Tg * Sz - Nn * Sz, Z), WgpCoords::Pos(Q + Tg * Sz - Nn * Sz, Z),
					WgpCoords::Pos(Q + Tg * Sz + Nn * Sz, Z), WgpCoords::Pos(Q - Tg * Sz + Nn * Sz, Z));
			}
		}
		int32 Section = CourseMesh->GetNumSections();
		AddSection(CourseMesh, Section++, V, T, WgpMat::MakeGlow(this, FLinearColor(1.f, 0.05f, 0.08f), 8.f));
		AddSection(CourseMesh, Section++, VE, TE, WgpMat::MakeGlow(this, FLinearColor(0.55f, 0.8f, 1.f), 12.f));
	}
}
