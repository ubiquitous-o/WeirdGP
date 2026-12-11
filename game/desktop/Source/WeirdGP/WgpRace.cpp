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
#include "Camera/PlayerCameraManager.h"
#include "Kismet/GameplayStatics.h"
#include "Components/AudioComponent.h"
#include "Sound/SoundBase.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "ProceduralMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/PostProcessComponent.h"
#include "Components/ExponentialHeightFogComponent.h"
#include "Components/SpotLightComponent.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/PointLightComponent.h"
#include "Misc/FileHelper.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/Paths.h"
#include "Engine/StaticMesh.h"

// One knob for every night light at the circuit (stand lights, floodlight towers, the start
// gate's glow and spots): 1 was the first tuning, too bright for the mist.
static constexpr double NightLights = 0.8;

// The scenery round the track (grandstands, sponsor boards, tyre stacks, floodlight towers) is
// built at real size, whatever the machines: only the track itself (width, length, its lines,
// kerbs, barriers and gate) scales with them. Sizes are in units of SceneU metres, so a tier of
// the stand rises 0.45 m and a floodlight tower stands 7 m.
static constexpr double SceneU = 2.25;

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

	/** A PNG under Content/ (e.g. Textures/billboards.png), decoded once and kept, or null. */
	UTexture2D* LoadContentTexture(const TCHAR* Rel)
	{
		static TMap<FString, UTexture2D*> Cache;
		if (UTexture2D** Found = Cache.Find(Rel))
		{
			return *Found;
		}
		UTexture2D* Tex = nullptr;
		TArray<uint8> Bytes;
		const FString Png = FPaths::ProjectContentDir() / Rel;
		TArray<TArray<FColor>> Mips;
		FIntPoint Size;
		WgpMat::PrepareDecode();
		if (FFileHelper::LoadFileToArray(Bytes, *Png) && WgpMat::DecodePixels(Bytes, 2048, Mips, Size))
		{
			Tex = WgpMat::MakeTextureMips(Mips, Size);
			if (Tex)
			{
				Tex->AddToRoot();
			}
		}
		else
		{
			UE_LOG(LogWgp, Warning, TEXT("race: %s is missing"), *Png);
		}
		Cache.Add(Rel, Tex);
		return Tex;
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
	// The barrier walls (part of this mesh) under the floodlights threw long straight shadow edges
	// along the road that read as seams in the asphalt: the course casts none.
	CourseMesh->SetCastShadow(false);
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
	// Everything is real size: the track is a fixed 2.4 m wide road whatever the machines, so a
	// lighter looks as small on it as it is. Only a field too big to line up abreast on it (desks,
	// cabinets) gets a wider road.
	const double HalfWidth = FMath::Max(1.2, 0.75 * FMath::Min(Setup.Racers.Num(), GridPerRow) * MaxBl);
	const double TargetLength = TargetLapS * FMath::Max(MinRef, 0.05);
	if (Setup.bStraight)
	{
		// Straight: one long run, start to goal, StraightLaps times an oval lap. The course
		// unit (grid spacing, floor checker, run-off) stays what one lap's length would give.
		const double Lap = FMath::Max(TargetLength, 10.0 * MaxBl);
		Oval.InitStraight(StraightLaps * Lap, HalfWidth);
		CourseBl = FMath::Max(Lap / 80.0, MaxBl);
	}
	else if (Setup.bCircuit)
	{
		// The circuit is about 150 units a lap and runs 2 laps: as long a race as 3 oval laps.
		// Its corners and spacing are laid out for a half width of up to 3 units.
		const double Unit = FMath::Max(TargetLength / 100.0, HalfWidth / 3.0);
		Oval.InitCircuit(Unit, HalfWidth);
		CourseBl = FMath::Max(Unit, MaxBl);
	}
	else
	{
		const double Radius = FMath::Max(TargetLength / (4.0 + 2.0 * UE_DOUBLE_PI), 1.5 * HalfWidth);
		Oval.Init(Radius, 2.0 * Radius, HalfWidth);
		CourseBl = FMath::Max(Radius / 8.0, MaxBl);  // course.py's unit: grid spacing, floor checker
	}

	// Start: up to GridPerRow abreast just behind s = 0, further rows behind (the last one may
	// be short; it is centred like the others).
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
	const int32 PerRow = FMath::Clamp(N, 1, GridPerRow);
	const double RowGap = 1.8 * MaxBl;
	GridBack = RowGap * ((N - 1) / PerRow);
	for (int32 I = 0; I < N; ++I)
	{
		const int32 Row = I / PerRow, InRow = FMath::Min(PerRow, N - Row * PerRow);
		const double Spacing = 1.6 * Oval.HalfWidth / PerRow;
		const double Lateral = (I % PerRow - (InRow - 1) / 2.0) * Spacing;
		const FVector2D P = Start - Fwd * (0.7 * MaxBl + Row * RowGap) + Left * Lateral;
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
	TotalLaps = Setup.bDemo ? 1000000 : Setup.bStraight ? 1 : Setup.bCircuit ? 2 : 3;  // the oval: 3 laps, the circuit 2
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
	if (Setup.bDemo)
	{
		BuildDemoStage();
	}
	else
	{
		BuildCourse();
		BuildLighting();
	}
	// One step with the joints held so every machine has a pose before the first frame.
	// They stand still (no policy) through the countdown: "READY?" for a second, then 3-2-1.
	Phase = EWgpRacePhase::Countdown;
	Countdown = 4.0;
	// Before it, the entry intro: back of the grid first, the pole sitter last.
	IntroOrder.Reset();
	IntroFrames.Reset();
	bIntroFramed = false;
	for (int32 I = 0; I < Racers.Num(); ++I)
	{
		IntroOrder.Add(I);
	}
	bIntro = !Setup.bDemo && !FParse::Param(FCommandLine::Get(), TEXT("WgpNoIntro")) && Racers.Num() > 0;
	IntroTime = 0.0;
	if (bIntro)
	{
		// The two intro sounds layered: A from the first shot, B (it swells after ~4.5 s)
		// joined 2.5 s in so its build-up lands on the second machine. Tick starts each again
		// before it runs out, as long as there are machines left to show.
		IntroSes.Reset();
		PlayIntroSe(false, false);
		PlayIntroSe(true, false);
		UE_LOG(LogWgp, Display, TEXT("race: intro %d machines, %.1f s"), Racers.Num(), Racers.Num() * IntroShot + IntroFly);
	}
	if (!StepOnce())
	{
		OutError = Error;
		return false;
	}
	if (Setup.bDemo)
	{
		// The title's attract run: off at once, no countdown, no sounds.
		Phase = EWgpRacePhase::Running;
		Countdown = 0.0;
		RaceTime = 0.0;
	}
	for (FWgpRacer& R : Racers)
	{
		R.Prev = R.Cur;
	}
	{
		// Positions are known after the first step.
		const FVector2D P0 = Oval.Point(0.0), Tg0 = Oval.Tangent(0.0);
		IntroOrder.Sort([this, P0, Tg0](int32 A, int32 B) {
			// Back row first; within a row, as they were placed.
			const double DA = FVector2D::DotProduct(Racers[A].Pos - P0, Tg0), DB = FVector2D::DotProduct(Racers[B].Pos - P0, Tg0);
			return FMath::Abs(DA - DB) > 1e-3 ? DA < DB : A > B;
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
	const int32 Segs = Oval.bCircuit ? 720 : 240;
	const double W = Oval.HalfWidth;
	const double LineW = W * 0.05;
	const double KerbW = W * 0.16;
	const double WallGap = W * 0.75;        // track edge to barrier
	const double WallH = FMath::Max(W * 0.22, 0.02);
	const double Cm = WgpCoords::CmPerM;
	const double Z0 = 0.001 * FMath::Max(1.0, CourseBl / 0.2);  // a little above the floor
	// Left of travel is the infield on the oval: the barrier there must not cross the middle.
	const double InnerEdge = Oval.bStraight ? W + WallGap : FMath::Min(W + WallGap, 0.92 * Oval.R);

	const double RibbonFrom = Oval.bStraight ? -3.0 * CourseBl - GridDepth - GridBack : 0.0;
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
	// Asphalt at real size: a 1.2 m tile of stone chips (aggregate) set in dark binder, the chips
	// standing proud with a little shine, pits between them, faint stains. Bumps and shine come from
	// a detail texture (normal + roughness) on M_WgpSurface.
	{
		static UTexture2D* AsphaltBase = nullptr;
		static UTexture2D* AsphaltDetail = nullptr;
		if (!AsphaltBase)
		{
			// Crushed stone packed tight: angular chips of mixed size (Voronoi cells, so they are
			// polygons), each a flat facet with its own tilt and colour (mostly dark grey, some
			// pink-beige and pale), a little black binder showing in the gaps, finer grit between.
			constexpr int32 N = 2048;  // 1.2 m tile: 0.6 mm a pixel
			auto Hash = [](int32 A, int32 B, int32 Seed) {
				uint32 H = uint32(A) * 374761393u + uint32(B) * 668265263u + uint32(Seed) * 2246822519u;
				H = (H ^ (H >> 13)) * 1274126177u;
				return float((H ^ (H >> 16)) & 0xFFFFFF) / float(0xFFFFFF);
			};
			struct FCellHit
			{
				float D1 = 1e9f, D2 = 1e9f;
				int32 Gx = 0, Gy = 0;
				float Px = 0.f, Py = 0.f;
			};
			// Nearest and second-nearest seed on a wrapping grid of Cell px cells.
			// Cells across the tile is a whole number and the cell size follows from it, so the
			// pattern wraps exactly (no seam line where tiles meet).
			auto Voronoi = [&](int32 X, int32 Y, int32 CellPx, int32 Seed) {
				const int32 Cells = FMath::Max(1, FMath::RoundToInt(float(N) / CellPx));
				const float Cell = float(N) / Cells;
				const int32 Cx = FMath::FloorToInt(X / Cell), Cy = FMath::FloorToInt(Y / Cell);
				FCellHit Hit;
				for (int32 Dy = -2; Dy <= 2; ++Dy)
				{
					for (int32 Dx = -2; Dx <= 2; ++Dx)
					{
						const int32 Gx = ((Cx + Dx) % Cells + Cells) % Cells, Gy = ((Cy + Dy) % Cells + Cells) % Cells;
						const float Px = (Cx + Dx + Hash(Gx, Gy, Seed)) * Cell, Py = (Cy + Dy + Hash(Gx, Gy, Seed + 1)) * Cell;
						const float D = FMath::Sqrt(FMath::Square(X - Px) + FMath::Square(Y - Py));
						if (D < Hit.D1)
						{
							Hit.D2 = Hit.D1;
							Hit.D1 = D;
							Hit.Gx = Gx;
							Hit.Gy = Gy;
							Hit.Px = Px;
							Hit.Py = Py;
						}
						else if (D < Hit.D2)
						{
							Hit.D2 = D;
						}
					}
				}
				return Hit;
			};
			// A chip's colour: granite greys, a few pink-beige and pale ones.
			auto ChipColor = [&](int32 Gx, int32 Gy, int32 Seed) {
				const float T = Hash(Gx, Gy, Seed), V = Hash(Gx, Gy, Seed + 1);
				if (T < 0.05f)
				{
					return FLinearColor(0.10f, 0.08f, 0.07f) * (0.8f + 0.4f * V);  // the odd pink-beige
				}
				if (T < 0.09f)
				{
					return FLinearColor(0.085f, 0.085f, 0.085f) * (0.8f + 0.4f * V);  // the odd pale grey
				}
				const float G = 0.022f + 0.035f * V;
				return FLinearColor(G, G, G * 1.06f);
			};
			TArray<float> Hgt, Rgh;
			TArray<FLinearColor> Alb;
			Hgt.SetNumUninitialized(N * N);
			Rgh.SetNumUninitialized(N * N);
			Alb.SetNumUninitialized(N * N);
			for (int32 Y = 0; Y < N; ++Y)
			{
				for (int32 X = 0; X < N; ++X)
				{
					const int32 I = Y * N + X;
					const float Grain = WgpMat::Noise(X, Y, N, 512, 1, 21);
					const float Speck = Hash(X, Y, 31);
					// Binder and grit: near black, sand-sized specks.
					FLinearColor Col = FLinearColor(0.014f, 0.014f, 0.015f) * (0.8f + 0.5f * Grain);
					if (Speck > 0.97f)
					{
						Col = FLinearColor(0.06f, 0.058f, 0.055f);
					}
					float H = 0.08f * Grain;
					float R = 1.0f;
					// Fine chips (about 4 mm), then big ones (about 12 mm) on top.
					const FCellHit Small = Voronoi(X, Y, 8, 40);
					const float SmallEdge = Small.D2 - Small.D1;
					if (SmallEdge > 1.8f + 1.6f * Hash(Small.Gx, Small.Gy, 42))
					{
						Col = ChipColor(Small.Gx, Small.Gy, 43) * 0.85f;
						H = 0.3f + 0.15f * Hash(Small.Gx, Small.Gy, 45) + 0.03f * FMath::Min(SmallEdge, 6.f);
						R = 0.92f;
					}
					const FCellHit Big = Voronoi(X, Y, 22, 50);
					const float Edge = Big.D2 - Big.D1;
					const float Gap = 2.4f + 4.4f * Hash(Big.Gx, Big.Gy, 52);  // how much binder shows round it
					if (Hash(Big.Gx, Big.Gy, 51) > 0.08f && Edge > Gap)
					{
						// Flat facet, tilted its own way, chipped (rounded) at the rim.
						const float Ax = 0.03f * (Hash(Big.Gx, Big.Gy, 53) - 0.5f), Ay = 0.03f * (Hash(Big.Gx, Big.Gy, 54) - 0.5f);
						const float Rim = FMath::SmoothStep(Gap, Gap + 5.f, Edge);
						H = 0.55f + 0.25f * Hash(Big.Gx, Big.Gy, 55) + Ax * (X - Big.Px) + Ay * (Y - Big.Py);
						H = FMath::Lerp(0.3f, H, Rim) + 0.04f * Grain;
						const float Mottle = 0.85f + 0.3f * WgpMat::Noise(X, Y, N, 1024, 1, 56);  // granite grain in the chip
						Col = ChipColor(Big.Gx, Big.Gy, 57) * Mottle;
						R = FMath::Lerp(0.95f, 0.85f, Rim);  // matt stone, worn tops barely smoother
					}
					Hgt[I] = H;
					Alb[I] = Col;
					Rgh[I] = R;
				}
			}
			AsphaltBase = WgpMat::Generate(N, [&](int32 X, int32 Y) { return Alb[Y * N + X].ToFColor(true); });
			AsphaltDetail = WgpMat::Generate(N, [&](int32 X, int32 Y) {
				auto H = [&](int32 Xi, int32 Yi) { return Hgt[((Yi + N) % N) * N + (Xi + N) % N]; };
				const float Dx = H(X + 1, Y) - H(X - 1, Y), Dy = H(X, Y + 1) - H(X, Y - 1);
				const FVector3f Nrm = FVector3f(-Dx * 3.f, -Dy * 3.f, 1.f).GetSafeNormal();
				return FLinearColor(0.5f + 0.5f * Nrm.X, 0.5f + 0.5f * Nrm.Y, Rgh[Y * N + X]).ToFColor(true);
			});
			if (AsphaltBase)
			{
				AsphaltBase->AddToRoot();
			}
			if (AsphaltDetail)
			{
				AsphaltDetail->AddToRoot();
			}
		}
		// The tile is 1.2 m for big machines (a wide road); for a field of small ones (the narrowest
		// road) the stones shrink to about 0.22x, so they still read as fine grit next to a pair of pliers.
		const double AsphaltTile = 1.2 * FMath::Clamp(W / 5.0, 0.22, 1.0);
		TArray<FVector> V;
		TArray<int32> T;
		Full(-W, W, Z0, V, T);
		AddSection(CourseMesh, Section++, V, T, WgpMat::MakeSurface(this, AsphaltBase, AsphaltDetail, 1.6, 0.72, 1.0), AsphaltTile * Cm);
		TArray<FVector> V2;
		TArray<int32> T2;
		Full(W + KerbW, InnerEdge, Z0, V2, T2);
		Full(-W - WallGap, -W - KerbW, Z0, V2, T2);
		// Between the kerb and the barrier: grass, the same as the ground round the course
		// (it was a pale run-off strip that read as a white band beside the track).
		UTexture2D* Verge = WgpMat::Generate(256, [](int32 X, int32 Y) {
			const float N = WgpMat::Noise(X, Y, 256, 6, 4, 11);
			const float Stripe = ((Y / 64) % 2) ? 1.0f : 0.86f;
			const float G = (0.55f + 0.45f * N) * Stripe;
			return FColor(uint8(60 * G), uint8(122 * G), uint8(48 * G));
		});
		AddSection(CourseMesh, Section++, V2, T2, WgpMat::Make(this, FLinearColor::White, Verge, 0.95), 6 * CourseBl * Cm);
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
			for (const FWgpOval::FCorner& C : Oval.Corners())
			{
				Kerb(C.From, C.To);
			}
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
			AddQuadUp(V, T, WgpCoords::Pos(A - Nn * W, Z0 * 4), WgpCoords::Pos(B - Nn * W, Z0 * 4), WgpCoords::Pos(B + Nn * W, Z0 * 4), WgpCoords::Pos(A + Nn * W, Z0 * 4));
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
		const double Half = FMath::Min(0.8 * W / FMath::Clamp(GridSpots.Num(), 1, GridPerRow), 0.45 * W);
		for (const FVector2D& P : GridSpots)
		{
			const FVector2D F = P + Tg * GridDepth * 0.9;  // just in front of the machine
			AddQuadUp(VG, TG, WgpCoords::Pos(F - Nn * Half, Z0 * 6), WgpCoords::Pos(F + Tg * LineW * 1.5 - Nn * Half, Z0 * 6),
				WgpCoords::Pos(F + Tg * LineW * 1.5 + Nn * Half, Z0 * 6), WgpCoords::Pos(F + Nn * Half, Z0 * 6));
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
		for (const FWgpOval::FCorner& C : Oval.Corners())
		{
			const double Apex = 0.5 * (C.From + C.To);
			for (int32 K = -1; K <= 1; ++K)
			{
				const double S = Apex + K * 0.6 * W;
				const FVector2D T = Oval.Tangent(S), Nn(-T.Y, T.X);
				const FVector2D Q = Oval.Point(S) + Nn * C.Turn * FMath::Min(W + KerbW + 0.35 * WallGap, 0.8 * Oval.R);  // inside of the corner
				const double Sz = 0.18 * W;
				AddProp(Cone, FTransform(FRotator::ZeroRotator, WgpCoords::Pos(Q, Sz / 2), FVector(Sz * 0.6, Sz * 0.6, Sz) * Cm / 100.0), Orange);
			}
		}
	}
	// Trackside scenery, all behind the barriers: grandstands full of spectators on both sides
	// wherever they fit, sponsor boards along their foot, and tyre stacks on the outside of
	// every corner. Nothing stands in the infield except stands facing the track. Anything that would come near another part
	// of the track (the circuit doubles back on itself) is left out.
	{
		UProceduralMeshComponent* Deco = NewObject<UProceduralMeshComponent>(this);
		Deco->SetupAttachment(RootComponent);
		Deco->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Deco->RegisterComponent();
		int32 DecoSection = 0;
		struct FBuf
		{
			TArray<FVector> V, N;
			TArray<int32> T;
			TArray<FVector2D> UV;
		};
		// A quad A B C D (world cm) facing Nrm, with UVs.
		auto Quad = [](FBuf& B, const FVector& P0, const FVector& P1, const FVector& P2, const FVector& P3, const FVector& Nrm,
						FVector2D U0, FVector2D U1, FVector2D U2, FVector2D U3) {
			const int32 I = B.V.Num();
			B.V.Append({P0, P1, P2, P3});
			B.N.Append({Nrm, Nrm, Nrm, Nrm});
			B.UV.Append({U0, U1, U2, U3});
			auto Tri = [&](int32 A, int32 Bi, int32 C) {
				if ((((B.V[Bi] - B.V[C]) ^ (B.V[A] - B.V[C])) | Nrm) >= 0.0)
				{
					B.T.Append({A, Bi, C});
				}
				else
				{
					B.T.Append({A, C, Bi});
				}
			};
			Tri(I, I + 1, I + 2);
			Tri(I, I + 2, I + 3);
		};
		auto Flush = [&](FBuf& B, UMaterialInterface* Mat) {
			if (B.V.Num() > 0)
			{
				Deco->CreateMeshSection_LinearColor(DecoSection, B.V, B.T, B.N, B.UV, TArray<FLinearColor>(), TArray<FProcMeshTangent>(), false);
				Deco->SetMaterial(DecoSection++, Mat);
			}
		};
		const double OuterEdge = W + WallGap;
		// Far enough from every part of the track (the barriers stand at 1.75 W).
		auto Clear = [&](const FVector2D& Q) {
			double A = 0.0, D = 0.0;
			Oval.Nearest(Q, A, D);
			return D >= W + 0.6 * WallGap;
		};

		// Grandstands all the way round, outside the barriers, on both sides of the track:
		// a wall of sponsor boards at the foot (Content/Textures/billboards.png, eight panels,
		// Scripts/make_billboard_texture.py), stepped tiers above with a row of spectators on
		// each riser, a red light along the top. Left out where the stand would not fit: on
		// the inside of a tight bend, or near another part of the track.
		{
			UTexture2D* Crowd = WgpMat::Generate(256, [](int32 X, int32 Y) {
				// Eight people a tile, each 32 px wide (stretched 4x across).
				static const FColor Shirts[] = {FColor(220, 30, 40), FColor(240, 240, 240), FColor(30, 80, 200), FColor(250, 200, 20),
					FColor(30, 160, 90), FColor(240, 120, 20), FColor(20, 20, 24), FColor(150, 40, 170)};
				static const FColor Skins[] = {FColor(235, 190, 150), FColor(200, 150, 110), FColor(150, 100, 70), FColor(60, 40, 30)};
				const FColor Seat(28, 28, 34);
				const int32 Col = X / 32, Lx = X % 32;
				uint32 Hs = uint32(Col + 1) * 2654435761u;
				Hs ^= Hs >> 13;
				Hs *= 1103515245u;
				if ((Hs >> 20) % 6 == 0)
				{
					return Seat;  // an empty seat
				}
				const int32 Jit = int32((Hs >> 8) % 40);
				const float Dx = (Lx - 16) / 6.5f, Dy = (Y - (70 + Jit)) / 26.f;
				if (Dx * Dx + Dy * Dy < 1.f)
				{
					return Skins[(Hs >> 4) % 4];
				}
				if (Lx >= 4 && Lx <= 28 && Y >= 100 + Jit)
				{
					return Shirts[(Hs >> 12) % 8];
				}
				return Seat;
			});
			UTexture2D* Ads = LoadContentTexture(TEXT("Textures/billboards.png"));
			FBuf People, Concrete, Boards, Glow;
			const int32 Tiers = 5;
			const double Off0 = OuterEdge + 0.5 * FMath::Min(W, SceneU) + 0.4 * SceneU;  // the board wall (floodlights stand in front of it)
			const double BoardH = 0.45 * SceneU, PanelL = 4.0 * BoardH;  // the panels are 4:1
			const double D = 0.34 * SceneU, H = 0.2 * SceneU, Depth = Tiers * D, Top = BoardH + Tiers * H;
			const double Ds = PanelL / 6.0;
			const double Tile = 4.0 * H;
			const double From0 = Oval.bStraight ? RibbonFrom : 0.0, To0 = Oval.bStraight ? RibbonTo : L;
			const FVector Up(0, 0, 1);
			const FVector2D Zero2 = FVector2D::ZeroVector;
			for (double Side : {-1.0, 1.0})
			{
				if (Side > 0.0 && !Oval.bStraight)
				{
					continue;  // laps: round the outside only (stands in the infield pile up into a block)
				}
				// Does a stand fit at arc S?
				auto Fits = [&](double S) {
					const FVector2D C = Oval.Point(S), Tg = Oval.Tangent(S), Nn(-Tg.Y, Tg.X);
					// Curvature towards this side: the stand is on the inside of the bend.
					const FVector2D T0 = Oval.Tangent(S - 0.5 * W), T1 = Oval.Tangent(S + 0.5 * W);
					const double K = (T0.X * T1.Y - T0.Y * T1.X) / W;  // + left
					if (K * Side > 0.0 && (Off0 + Depth) * FMath::Abs(K) > 0.85)
					{
						return false;
					}
					return Clear(C + Nn * Side * Off0) && Clear(C + Nn * Side * (Off0 + Depth));
				};
				auto P3 = [&](double S, double Off, double Z) {
					const FVector2D Tg = Oval.Tangent(S), Nn(-Tg.Y, Tg.X);
					return WgpCoords::Pos(Oval.Point(S) + Nn * Side * Off, Z);
				};
				auto ToTrack = [&](double S) {
					const FVector2D Tg = Oval.Tangent(S), Nn(-Tg.Y, Tg.X);
					return WgpCoords::Dir(-Nn.X * Side, -Nn.Y * Side, 0.0);
				};
				auto Cap = [&](double S, double Dir) {
					// The stand's end: a stepped side wall.
					const FVector2D Tg = Oval.Tangent(S);
					const FVector Out = WgpCoords::Dir(Tg.X * Dir, Tg.Y * Dir, 0.0);
					for (int32 K = 0; K < Tiers; ++K)
					{
						const double O0 = Off0 + K * D, O1 = O0 + D, Z1 = BoardH + (K + 1) * H;
						Quad(Concrete, P3(S, O0, 0.0), P3(S, O1, 0.0), P3(S, O1, Z1), P3(S, O0, Z1), Out, Zero2, Zero2, Zero2, Zero2);
					}
				};
				// Steps on a grid from arc 0, so no board quad straddles two panels.
				const double Start = FMath::FloorToDouble(From0 / Ds) * Ds;
				const int32 Steps = FMath::Max(1, FMath::CeilToInt((To0 - Start) / Ds));
				// Stand lights: a wide white flood from over the barrier onto the tiers and the
				// boards, one every LightGap metres measured along the stand itself (round a bend
				// the stand is longer than the track), the first half a gap into each stand, so
				// every stand on every course is lit the same. No shadows, to keep it cheap.
				const double LightGap = 1.5 * PanelL;
				double SinceLight = 0.0;
				auto StandLight = [&](double S) {
					const FVector Src = P3(S, Off0 - 1.2 * SceneU, Top + 1.2 * SceneU);
					const FVector Dst = P3(S, Off0 + 0.45 * Depth, 0.45 * Top);
					USpotLightComponent* L = NewObject<USpotLightComponent>(this);
					L->SetupAttachment(RootComponent);
					L->SetMobility(EComponentMobility::Movable);
					L->SetWorldLocationAndRotation(Src, (Dst - Src).Rotation());
					const double Dm = (Dst - Src).Size() / WgpCoords::CmPerM;
					L->SetIntensityUnits(ELightUnits::Candelas);
					L->SetIntensity(float(NightLightScale() * 40.0 * Dm * Dm));
					L->SetLightColor(FLinearColor(1.f, 0.93f, 0.85f));
					L->SetAttenuationRadius(float(3.0 * Dm * WgpCoords::CmPerM));
					L->SetInnerConeAngle(35.f);
					L->SetOuterConeAngle(60.f);
					L->SetCastShadows(false);
					L->SetVolumetricScatteringIntensity(0.f);
					L->RegisterComponent();
				};
				bool bOpen = false;
				for (int32 I = 0; I <= Steps; ++I)
				{
					const double S0 = Start + I * Ds, S1 = S0 + Ds;
					// Keep clear of the start gate (and the goal on the straight).
					const bool bGate = FMath::Abs(S0 + 0.5 * Ds) < 1.2 * W || (Oval.bStraight && FMath::Abs(S0 + 0.5 * Ds - L) < 1.2 * W);
					const bool bOk = I < Steps && !bGate && Fits(S0) && Fits(S1);
					if (bOk && !bOpen)
					{
						Cap(S0, -1.0);
						bOpen = true;
						SinceLight = 0.5 * LightGap;
					}
					else if (!bOk && bOpen)
					{
						Cap(S0, 1.0);
						bOpen = false;
					}
					if (!bOk)
					{
						continue;
					}
					SinceLight += (P3(S1, Off0 + 0.45 * Depth, 0.0) - P3(S0, Off0 + 0.45 * Depth, 0.0)).Size() / WgpCoords::CmPerM;
					if (SinceLight >= LightGap)
					{
						StandLight(S0 + 0.5 * Ds);
						SinceLight -= LightGap;
					}
					// Sponsor boards: panel K over arc [K, K+1) * PanelL.
					const int32 Panel = (FMath::FloorToInt(S0 / PanelL) + (Side > 0 ? 3 : 0)) & 7;
					// Read from the track, a board on the right of travel (Side < 0) runs the other way
					// along the arc, so its texture goes backwards there or every word is mirrored.
					const double F0 = (S0 - FMath::FloorToDouble(S0 / PanelL + 1e-6) * PanelL) / PanelL, F1 = F0 + Ds / PanelL;
					const double U0 = (Panel % 2) * 0.5 + 0.5 * (Side > 0 ? F0 : 1.0 - F0);
					const double U1 = (Panel % 2) * 0.5 + 0.5 * (Side > 0 ? F1 : 1.0 - F1);
					const double V0 = (Panel / 2) * 0.25;
					const FVector N0 = ToTrack(S0 + 0.5 * Ds);
					Quad(Boards, P3(S0, Off0, BoardH), P3(S1, Off0, BoardH), P3(S1, Off0, 0.0), P3(S0, Off0, 0.0), N0,
						FVector2D(U0, V0), FVector2D(U1, V0), FVector2D(U1, V0 + 0.25), FVector2D(U0, V0 + 0.25));
					// Tiers: a riser of spectators, then the step.
					for (int32 K = 0; K < Tiers; ++K)
					{
						const double O0 = Off0 + K * D, O1 = O0 + D, Za = BoardH + K * H, Zb = Za + H;
						const double Sh = 0.37 * K;
						Quad(People, P3(S0, O0, Zb), P3(S1, O0, Zb), P3(S1, O0, Za), P3(S0, O0, Za), N0,
							FVector2D(S0 / Tile + Sh, 0), FVector2D(S1 / Tile + Sh, 0), FVector2D(S1 / Tile + Sh, 1), FVector2D(S0 / Tile + Sh, 1));
						Quad(Concrete, P3(S0, O0, Zb), P3(S1, O0, Zb), P3(S1, O1, Zb), P3(S0, O1, Zb), Up, Zero2, Zero2, Zero2, Zero2);
					}
					// Back wall up to a parapet, and a red light strip along its top.
					const double Back = Off0 + Depth;
					Quad(Concrete, P3(S0, Back, 0.0), P3(S1, Back, 0.0), P3(S1, Back, Top + 0.5 * H), P3(S0, Back, Top + 0.5 * H), -N0, Zero2, Zero2, Zero2, Zero2);
					Quad(Concrete, P3(S0, Back, Top + 0.5 * H), P3(S1, Back, Top + 0.5 * H), P3(S1, Back, Top), P3(S0, Back, Top), N0, Zero2, Zero2, Zero2, Zero2);
					Quad(Glow, P3(S0, Back - 0.02 * SceneU, Top + 0.5 * H), P3(S1, Back - 0.02 * SceneU, Top + 0.5 * H), P3(S1, Back - 0.02 * SceneU, Top + 0.38 * H), P3(S0, Back - 0.02 * SceneU, Top + 0.38 * H), N0,
						Zero2, Zero2, Zero2, Zero2);
				}
			}
			Flush(People, WgpMat::Make(this, FLinearColor(1.3f, 1.3f, 1.3f), Crowd, 0.9));
			Flush(Concrete, WgpMat::Make(this, FLinearColor(0.32f, 0.33f, 0.36f), nullptr, 0.9));
			Flush(Boards, WgpMat::Make(this, FLinearColor(1.4f, 1.4f, 1.4f), Ads, 0.5));
			Flush(Glow, WgpMat::MakeGlow(this, FLinearColor(0.9f, 0.02f, 0.03f), 2.0));
		}

		// Tyre stacks on the outside of every corner, black with every third one white.
		{
			static UStaticMesh* Cylinder = WgpMat::Shape(TEXT("/Engine/BasicShapes/Cylinder.Cylinder"));
			UMaterialInterface* Rubber = WgpMat::Make(this, FLinearColor(0.025f, 0.025f, 0.03f), nullptr, 0.85);
			UMaterialInterface* WhiteT = WgpMat::Make(this, FLinearColor(0.85f, 0.85f, 0.85f), nullptr, 0.7);
			const double Dia = 0.34 * SceneU, Ht = 0.36 * SceneU;
			for (const FWgpOval::FCorner& Cn : Oval.Corners())
			{
				const double Side = -Cn.Turn;
				const double Off = (Side > 0 ? InnerEdge : OuterEdge) + 0.6 * Dia;
				const double Span = Cn.To - Cn.From;
				const int32 Count = FMath::Clamp(FMath::RoundToInt(Span / (0.5 * FMath::Max(W, SceneU))), 2, 40);
				for (int32 I = 0; I < Count; ++I)
				{
					const double S = Cn.From + Span * (I + 0.5) / Count;
					const FVector2D C = Oval.Point(S), Tg = Oval.Tangent(S), Nn(-Tg.Y, Tg.X);
					const FVector2D Q = C + Nn * Side * Off;
					if (!Clear(Q))
					{
						continue;
					}
					for (int32 Row = 0; Row < 2; ++Row)  // two deep
					{
						const FVector2D Q2 = Q + Nn * Side * Row * Dia;
						AddProp(Cylinder, FTransform(FRotator::ZeroRotator, WgpCoords::Pos(Q2, Ht / 2), FVector(Dia, Dia, Ht) * Cm / 100.0),
							(I + Row) % 3 == 0 ? WhiteT : Rubber, false);
					}
				}
			}
		}
	}

}

void AWgpRace::BuildDemoStage()
{
	// The showroom's look for the title's attract run: a glossy black floor, red dashes of
	// light either side of the line the machine runs, black and red slanted slabs standing
	// about, dark red haze, and lights that travel with the machine (UpdateCameras).
	const double W = Oval.HalfWidth;
	const double Cm = WgpCoords::CmPerM;
	const FLinearColor RedC(0.86f, 0.02f, 0.04f);
	static UStaticMesh* Cube = WgpMat::Shape(TEXT("/Engine/BasicShapes/Cube.Cube"));
	int32 Section = 0;
	{
		TArray<FVector> V;
		TArray<int32> T;
		const double Ex = Oval.Extent().X + 30.0 * W, Ey = Oval.Extent().Y + 30.0 * W;
		AddQuadUp(V, T, WgpCoords::Pos(-Ex, -Ey, 0), WgpCoords::Pos(Ex, -Ey, 0), WgpCoords::Pos(Ex, Ey, 0), WgpCoords::Pos(-Ex, Ey, 0));
		AddSection(CourseMesh, Section++, V, T, WgpMat::Make(this, FLinearColor(0.006f, 0.006f, 0.007f), nullptr, 0.12));
	}
	{
		TArray<FVector> V;
		TArray<int32> T;
		const double Dash = 0.6 * W, Gap = 0.4 * W, Half = 0.03 * W, Z = 0.002 * W;
		for (double S = 0.0; S < Oval.Length; S += Dash + Gap)
		{
			for (double Side : {-1.0, 1.0})
			{
				const int32 N = 3;
				for (int32 I = 0; I < N; ++I)
				{
					const double A = S + Dash * I / N, B = S + Dash * (I + 1) / N;
					const FVector2D Ta = Oval.Tangent(A), Tb = Oval.Tangent(B);
					const FVector2D Na(-Ta.Y, Ta.X), Nb(-Tb.Y, Tb.X);
					const FVector2D Ca = Oval.Point(A) + Na * Side * 1.3 * W, Cb = Oval.Point(B) + Nb * Side * 1.3 * W;
					AddQuadUp(V, T, WgpCoords::Pos(Ca - Na * Half, Z), WgpCoords::Pos(Cb - Nb * Half, Z), WgpCoords::Pos(Cb + Nb * Half, Z), WgpCoords::Pos(Ca + Na * Half, Z));
				}
			}
		}
		AddSection(CourseMesh, Section++, V, T, WgpMat::MakeGlow(this, RedC, 6.0));
	}
	{
		UMaterialInterface* DimRed = WgpMat::MakeGlow(this, RedC, 1.2);
		UMaterialInterface* Black = WgpMat::Make(this, FLinearColor(0.01f, 0.01f, 0.01f), nullptr, 0.4);
		FRandomStream Rng(7);
		const FVector2D Box = Oval.Extent() + FVector2D(14.0 * W);
		int32 Placed = 0;
		for (int32 Try = 0; Try < 2000 && Placed < 140; ++Try)
		{
			const FVector2D P(Rng.FRandRange(-Box.X, Box.X), Rng.FRandRange(-Box.Y, Box.Y));
			double A = 0.0, D = 0.0;
			Oval.Nearest(P, A, D);
			if (D < 3.0 * W)
			{
				continue;  // keep the machine's way clear
			}
			const double H = Rng.FRandRange(1.5, 7.0) * W, Wd = Rng.FRandRange(0.4, 1.3) * W;
			const bool bRed = Placed % 3 == 0;
			AddProp(Cube, FTransform(FRotator(0.0, Rng.FRandRange(0.0, 180.0), Rng.FRandRange(-14.0, 14.0)), WgpCoords::Pos(P, H / 2 - 0.2 * W),
				FVector(Wd, 0.15 * W, H) * Cm / 100.0), bRed ? DimRed : Black, false);
			++Placed;
		}
	}
	{
		UExponentialHeightFogComponent* Fog = NewObject<UExponentialHeightFogComponent>(this);
		Fog->SetupAttachment(RootComponent);
		Fog->SetRelativeLocation(FVector(0, 0, -50));
		Fog->SetFogDensity(0.03f);
		Fog->SetFogHeightFalloff(0.4f);
		Fog->SetFogInscatteringColor(FLinearColor(0.02f, 0.004f, 0.006f));
		Fog->SetVolumetricFog(true);
		Fog->SetVolumetricFogScatteringDistribution(0.6f);
		Fog->SetVolumetricFogExtinctionScale(1.5f);
		Fog->RegisterComponent();

		UPostProcessComponent* PP = NewObject<UPostProcessComponent>(this);
		PP->SetupAttachment(RootComponent);
		PP->bUnbound = true;
		PP->Settings.bOverride_VignetteIntensity = true;
		PP->Settings.VignetteIntensity = 0.75f;
		PP->Settings.bOverride_BloomIntensity = true;
		PP->Settings.BloomIntensity = 1.4f;
		PP->Settings.bOverride_SceneFringeIntensity = true;
		PP->Settings.SceneFringeIntensity = 0.6f;
		PP->Settings.bOverride_MotionBlurAmount = true;
		PP->Settings.MotionBlurAmount = 0.3f;
		PP->Settings.bOverride_AutoExposureLowPercent = true;  // meter on the lit machine, not the black stage
		PP->Settings.AutoExposureLowPercent = 80.f;
		PP->Settings.bOverride_AutoExposureHighPercent = true;
		PP->Settings.AutoExposureHighPercent = 98.f;
		PP->RegisterComponent();

		DemoSpot = NewObject<USpotLightComponent>(this);
		DemoSpot->SetupAttachment(RootComponent);
		DemoSpot->SetMobility(EComponentMobility::Movable);
		DemoSpot->SetIntensityUnits(ELightUnits::Candelas);
		DemoSpot->SetLightColor(FLinearColor(1.0f, 0.95f, 0.88f));
		DemoSpot->SetVolumetricScatteringIntensity(3.f);
		DemoSpot->SetCastShadows(true);
		DemoSpot->RegisterComponent();
		DemoBack = NewObject<UPointLightComponent>(this);
		DemoBack->SetupAttachment(RootComponent);
		DemoBack->SetMobility(EComponentMobility::Movable);
		DemoBack->SetIntensityUnits(ELightUnits::Candelas);
		DemoBack->SetLightColor(RedC);
		DemoBack->SetCastShadows(false);
		DemoBack->RegisterComponent();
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
		// Before GO the policies are off. While the entry intro shows the machines, every one
		// of them flexes its joints on the spot (the select screen's little dance, each a beat
		// apart); from the flight to the grid on they stand at rest.
		const bool bDance = bIntro && IntroTime < Racers.Num() * IntroShot;
		TArray<TSharedPtr<FJsonValue>> Hold, Emote;
		for (int32 I = 0; I < Racers.Num(); ++I)
		{
			Hold.Add(MakeShared<FJsonValueBoolean>(true));
			// Each starts a beat after the one before, from rest: the dance eases in over its first
			// quarter second (starting it part-way through jolted a tall 3D printer over).
			const double Since = IntroTime - 0.29 * I;
			Emote.Add(MakeShared<FJsonValueNumber>(bDance && Since >= 0.0 ? Since : -1.0));
		}
		Msg->SetArrayField(TEXT("hold"), Hold);
		Msg->SetArrayField(TEXT("emote"), Emote);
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
		// Watching: once the start has sorted itself out (3 s; right after GO the lead swaps
		// in the crush), follow the leader, unless the viewer already switched machine.
		if (Setup.NumHumans == 0 && !bLeaderPicked && RaceTime >= WatchStartHold)
		{
			bLeaderPicked = true;
			FollowIndex = RacerAtRank(1);
			UE_LOG(LogWgp, Display, TEXT("race: focus place %d (leader at 3 s)"), RankOf(FollowIndex));
		}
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

void AWgpRace::ReturnToGrid()
{
	// Every machine back on its grid spot, facing down the course (as at the start).
	const double Yaw = FMath::Atan2(Oval.Tangent(0.0).Y, Oval.Tangent(0.0).X);
	for (int32 I = 0; I < Racers.Num() && I < GridSpots.Num(); ++I)
	{
		TSharedRef<FJsonObject> Msg = MakeShared<FJsonObject>();
		Msg->SetStringField(TEXT("op"), TEXT("place"));
		Msg->SetNumberField(TEXT("i"), I);
		Msg->SetNumberField(TEXT("x"), GridSpots[I].X);
		Msg->SetNumberField(TEXT("y"), GridSpots[I].Y);
		Msg->SetNumberField(TEXT("yaw"), Yaw);
		FString Err;
		if (!Sim->Request(Msg, Err))
		{
			Error = Err;
			return;
		}
		FWgpRacer& R = Racers[I];
		R.Pos = GridSpots[I];
		double S, D;
		Oval.Nearest(R.Pos, S, D);
		R.LastS = S;
		R.Progress = Oval.WrapDelta(S);
		R.StuckRef = R.Progress;
	}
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

double AWgpRace::NightLightScale() const
{
	// A field of big machines has a wider road, more and taller towers and more of them in view,
	// so the same lights look brighter in the mist: down to 0.8 of that by twice the small road.
	const double K = FMath::Max(1.0, Oval.HalfWidth / 1.2);
	return NightLights * FMath::Lerp(1.0, 0.8, FMath::Clamp(K - 1.0, 0.0, 1.0));
}

int32 AWgpRace::RacerAtRank(int32 Rank) const
{
	for (int32 I = 0; I < Racers.Num(); ++I)
	{
		if (RankOf(I) == Rank)
		{
			return I;
		}
	}
	return FMath::Clamp(FollowIndex, 0, FMath::Max(Racers.Num() - 1, 0));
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
		// Ties (side by side on the grid) go by entry order, so every place is taken once.
		if (I != Index && (Better(Racers[I], Racers[Index]) || (!Better(Racers[Index], Racers[I]) && I < Index)))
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

	// The entry intro's framing of each machine: its mesh bounds, followed slowly (the dance
	// flexes them a few times a second; a lazy follow keeps a walking ladder in view without
	// the shake). The size grows quickly and shrinks slowly, so a flex never crops it.
	if (bIntro && Phase == EWgpRacePhase::Countdown)
	{
		const bool bFirst = IntroFrames.Num() != Racers.Num() || !bIntroFramed;
		IntroFrames.SetNum(Racers.Num());
		const double KPos = bFirst ? 1.0 : 1.0 - FMath::Exp(-1.5 * DeltaSeconds);
		for (int32 I = 0; I < Racers.Num(); ++I)
		{
			const FWgpRacer& R = Racers[I];
			if (!R.Visual || R.Cur.Num() == 0)
			{
				continue;
			}
			const FBox Bx = R.Visual->GetComponentsBoundingBox(true);
			if (!Bx.IsValid)
			{
				continue;
			}
			const FVector C = Bx.GetCenter();
			const double Rad = FMath::Max(0.5 * R.BodyLength, Bx.GetExtent().Size() / WgpCoords::CmPerM);
			FVector4& F = IntroFrames[I];
			const double KRad = bFirst ? 1.0 : 1.0 - FMath::Exp(-(Rad > F.W ? 3.0 : 0.5) * DeltaSeconds);
			F = FVector4(FMath::Lerp(F.X, C.X, KPos), FMath::Lerp(F.Y, C.Y, KPos), FMath::Lerp(F.Z, C.Z, KPos), FMath::Lerp(F.W, Rad, KRad));
		}
		bIntroFramed = true;
	}

	// What a camera frames for a machine: its root across the ground, the middle of its mesh
	// bounds in height, and a size from the bounds as well as its body length, so a machine that
	// stands up or splays (a wrench on end, open pliers) is shown whole, not its foot.
	auto Frame = [&](const FWgpRacer& R, FVector& Look, double& Bl) {
		const FVector Root = FMath::Lerp(R.Prev[0].GetLocation(), R.Cur[0].GetLocation(), Alpha);
		Look = FVector(Root.X, Root.Y, 0.4 * R.BodyLength * WgpCoords::CmPerM);
		Bl = R.BodyLength;
		if (R.Visual)
		{
			const FBox Bx = R.Visual->GetComponentsBoundingBox(true);
			if (Bx.IsValid)
			{
				Look.Z = FMath::Max(Look.Z, Bx.GetCenter().Z);
				Bl = FMath::Max(Bl, 1.3 * Bx.GetExtent().Size() / WgpCoords::CmPerM);
			}
		}
	};

	auto Place = [&](ACameraActor* Cam, const FWgpRacer& R, double Azimuth, double Elevation = CamElevation, double Zoom = 1.0) {
		if (!Cam || R.Cur.Num() == 0)
		{
			return;
		}
		FVector LookAt;
		double Bl;
		Frame(R, LookAt, Bl);
		const double Az = FMath::DegreesToRadians(Azimuth), El = FMath::DegreesToRadians(Elevation);
		const FVector FwdM(FMath::Cos(El) * FMath::Cos(Az), FMath::Cos(El) * FMath::Sin(Az), FMath::Sin(El));
		const FVector Fwd = WgpCoords::Dir(FwdM.X, FwdM.Y, FwdM.Z);
		const double Dist = Zoom * CamDistanceBl * Bl * WgpCoords::CmPerM;
		Cam->SetActorLocationAndRotation(LookAt - Fwd * Dist, FRotator(Elevation, WgpCoords::Yaw(Azimuth), 0.0));
	};

	FVector IntroEye;
	FRotator IntroRot;
	if (Setup.bDemo)
	{
		// The title's attract run: a low three-quarter view from in front, swinging slowly from
		// one side to the other, the machine kept right of centre (the menu is on the left).
		if (FollowCamera && Racers.Num() > 0 && Racers[0].Cur.Num() > 0)
		{
			const FWgpRacer& R = Racers[0];
			DemoTime += DeltaSeconds;
			// Follow a smoothed position and heading, so the machine's own lurches and wobbles
			// play out in the frame instead of shaking the camera.
			const FVector Root = FMath::Lerp(R.Prev[0].GetLocation(), R.Cur[0].GetLocation(), Alpha);
			const FVector Raw(Root.X, Root.Y, 0.3 * R.BodyLength * WgpCoords::CmPerM);
			// Two smoothing stages in a row (a critically damped follow): the machine's stroke-by-
			// stroke surges are filtered out, only its steady progress moves the camera.
			// The target coasts on a heavily smoothed velocity and is only gently pulled to the
			// machine, so it neither lags behind (the machine stays in frame) nor shakes.
			const double KPos = 1.0 - FMath::Exp(-1.0 * DeltaSeconds), KVel = 1.0 - FMath::Exp(-0.8 * DeltaSeconds), KDir = 1.0 - FMath::Exp(-1.2 * DeltaSeconds);
			if (DemoPos.IsZero() || DeltaSeconds <= 0.0)
			{
				DemoPos = Raw;
				DemoRawPrev = Raw;
			}
			else
			{
				const FVector V = (Raw - DemoRawPrev) / DeltaSeconds;
				DemoRawPrev = Raw;
				DemoVel += (V - DemoVel) * KVel;
				DemoPos += DemoVel * DeltaSeconds;
				DemoPos += (Raw - DemoPos) * KPos;
			}
			const FVector2D Want = Oval.Tangent(R.Progress);
			DemoDir = DemoDir.IsNearlyZero() ? Want : (DemoDir + (Want - DemoDir) * KDir).GetSafeNormal();
			const double Heading = FMath::RadiansToDegrees(FMath::Atan2(DemoDir.Y, DemoDir.X));
			const double Az = Heading + 180.0 + 38.0 * FMath::Sin(0.16 * DemoTime);  // the camera looks back at the machine
			const double El = -11.0;
			const double AzR = FMath::DegreesToRadians(Az), ElR = FMath::DegreesToRadians(El);
			const FVector Look = WgpCoords::Dir(FMath::Cos(ElR) * FMath::Cos(AzR), FMath::Cos(ElR) * FMath::Sin(AzR), FMath::Sin(ElR));
			const double Dist = 0.65 * CamDistanceBl * R.BodyLength * WgpCoords::CmPerM;  // the whole machine in frame
			const FRotator Rot(El, WgpCoords::Yaw(Az), 0.0);
			// Kept right of centre (the menu is on the left).
			FollowCamera->SetActorLocationAndRotation(DemoPos - Look * Dist - Rot.Quaternion().GetRightVector() * 0.32 * Dist, Rot);
			// The showroom's lights, carried along: a white spot from above, red behind.
			const FVector Target = DemoPos;
			const FVector Ahead = WgpCoords::Dir(DemoDir.X, DemoDir.Y, 0.0);
			if (DemoSpot)
			{
				const FVector SpotPos = Target + Ahead * 0.3 * Dist + FVector(0, 0, 1.1 * Dist);
				const double SpotD = (SpotPos - Target).Size();
				DemoSpot->SetWorldLocationAndRotation(SpotPos, (Target - SpotPos).Rotation());
				DemoSpot->SetIntensity(float(220.0 * FMath::Square(SpotD / 420.0)));
				DemoSpot->SetAttenuationRadius(float(2.5 * SpotD));
				DemoSpot->SetOuterConeAngle(30.f);
				DemoSpot->SetInnerConeAngle(16.f);
			}
			if (DemoBack)
			{
				const double BackD = 0.6 * Dist;
				DemoBack->SetWorldLocation(Target - Ahead * BackD + FVector(0, 0, 0.35 * Dist));
				DemoBack->SetIntensity(float(30.0 * FMath::Square(BackD / 260.0)));
				DemoBack->SetAttenuationRadius(float(3.5 * BackD));
			}
		}
	}
	else if (IntroPose(Alpha, IntroEye, IntroRot))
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
			const double K = DeltaSeconds > 0.f ? 1.0 - FMath::Exp(-1.5 * DeltaSeconds) : 1.0;
			FollowAzimuth += FMath::UnwindDegrees(Want - FollowAzimuth) * K;
			FVector Look;
			double Bl;
			Frame(R, Look, Bl);
			// A smooth track, not the machine's every lurch: the point looked at coasts along on
			// the machine's smoothed velocity and is only gently pulled onto the machine itself,
			// so a flailing, hopping or tumbling machine plays out in the frame instead of
			// shaking the camera (a switch to another machine glides over the same way).
			if (DeltaSeconds > 0.f && bWatchInit)
			{
				const double KPos = 1.0 - FMath::Exp(-2.0 * DeltaSeconds);
				WatchLook += WgpCoords::Dir(FollowVel.X, FollowVel.Y, 0.0) * WgpCoords::CmPerM * DeltaSeconds;
				WatchLook.X += (Look.X - WatchLook.X) * KPos;
				WatchLook.Y += (Look.Y - WatchLook.Y) * KPos;
				WatchLook.Z += (Look.Z - WatchLook.Z) * (1.0 - FMath::Exp(-1.2 * DeltaSeconds));  // hops: slower still
				WatchBl += (Bl - WatchBl) * (1.0 - FMath::Exp(-0.8 * DeltaSeconds));  // its average size, not every flail
			}
			else
			{
				WatchLook = Look;
				WatchBl = Bl;
			}
			bWatchInit = true;
			const double Az = FMath::DegreesToRadians(FollowAzimuth + OrbitDeg), El = FMath::DegreesToRadians(TiltDeg);
			const FVector Fwd = WgpCoords::Dir(FMath::Cos(El) * FMath::Cos(Az), FMath::Cos(El) * FMath::Sin(Az), FMath::Sin(El));
			const double Dist = ZoomMul * CamDistanceBl * WatchBl * WgpCoords::CmPerM;
			FollowCamera->SetActorLocationAndRotation(WatchLook - Fwd * Dist, FRotator(TiltDeg, WgpCoords::Yaw(FollowAzimuth + OrbitDeg), 0.0));
		}
	}

	// Watching, after GO: the whole field from in front as it comes off the line (no machine
	// in focus), then at WatchStartHold, as the standings come in, a glide onto the leader.
	if (Setup.NumHumans == 0 && bStartShot && Phase == EWgpRacePhase::Running && RaceTime < WatchStartHold + StartBlend && !bFreeCam && FollowCamera)
	{
		FVector FEye, FLook;
		FieldFrontPose(FEye, FLook);
		const double U = FMath::Clamp((RaceTime - WatchStartHold) / StartBlend, 0.0, 1.0);
		const double E = U * U * U * (U * (U * 6.0 - 15.0) + 10.0);
		const FVector Eye = FMath::Lerp(FEye, FollowCamera->GetActorLocation(), E);
		const FQuat Rot = FQuat::Slerp((FLook - FEye).Rotation().Quaternion(), FollowCamera->GetActorQuat(), E);
		FollowCamera->SetActorLocationAndRotation(Eye, Rot);
	}
	// After GO (playing): the grid shot stays while the field pulls away, then glides into each
	// player's own view instead of cutting there at once.
	else if (bStartShot && Phase == EWgpRacePhase::Running && RaceTime < StartHold + StartBlend && !bFreeCam)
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
	// Free: WASD move, arrows look, E/Q up/down, Shift fast. Space / C: switch, V: reset.
	// Space (or C) switches the view; not while the intro plays, where Space skips it (and is
	// still held as the countdown starts).
	const bool bMode = Pad.bCamMode || Key(EKeys::C) > 0.0 || (Phase == EWgpRacePhase::Running && Key(EKeys::SpaceBar) > 0.0);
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
	// The first frames are a camera cut: the exposure starts from this scene instead of
	// adapting over seconds from the previous one (the title's dark stage left the race
	// intro burnt out to white).
	if (CutFrames > 0)
	{
		--CutFrames;
		if (APlayerController* CutPC = UGameplayStatics::GetPlayerController(this, 0))
		{
			if (CutPC->PlayerCameraManager)
			{
				CutPC->PlayerCameraManager->SetGameCameraCutThisFrame();
			}
		}
	}

	if (Setup.bDemo)
	{
		// The title's attract run: the menu has the input; just run and film.
		Accum += FMath::Min(double(DeltaSeconds), 0.1);
		while (Accum >= Dt)
		{
			Accum -= Dt;
			if (!StepOnce() || !Error.IsEmpty())
			{
				UE_LOG(LogWgp, Warning, TEXT("title: demo run stopped: %s"), *Error);
				Phase = EWgpRacePhase::Done;
				return;
			}
		}
		UpdateCameras(DeltaSeconds, Accum / Dt);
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
			FollowIndex = RacerAtRank(RankOf(FollowIndex) % Racers.Num() + 1);  // next place down: 1st -> 2nd -> ...
			bLeaderPicked = true;
			UE_LOG(LogWgp, Display, TEXT("race: focus place %d"), RankOf(FollowIndex));
			bFreeCam = false;
		}
		if ((Global.bPrev && !PrevGlobal.bPrev) || bTrigPrev)
		{
			FollowIndex = RacerAtRank((RankOf(FollowIndex) + Racers.Num() - 2) % Racers.Num() + 1);  // next place up
			bLeaderPicked = true;
			UE_LOG(LogWgp, Display, TEXT("race: focus place %d"), RankOf(FollowIndex));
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
		if (IntroTime < Shots - 1.0)
		{
			if (IntroTime >= IntroNextA)
			{
				PlayIntroSe(false, true);
			}
			if (IntroTime >= IntroNextB)
			{
				PlayIntroSe(true, true);
			}
		}
		// A / Enter / Space skips to the flight over the grid (not the press that started the race).
		APlayerController* PC = UGameplayStatics::GetPlayerController(this, 0);
		if (bWasShots && IntroTime > 0.4 && PC && (PC->WasInputKeyJustPressed(EKeys::Enter) || PC->WasInputKeyJustPressed(EKeys::SpaceBar) || PC->WasInputKeyJustPressed(WgpButtons::A())))
		{
			IntroTime = Shots;
			UE_LOG(LogWgp, Display, TEXT("race: intro skipped"));
		}
		if (bWasShots && IntroTime >= Shots)
		{
			ReturnToGrid();  // the dance may have shuffled them: back on their spots, unseen from up high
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
			bLeaderPicked = false;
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

void AWgpRace::PlayIntroSe(bool bB, bool bFade)
{
	// A from its start; B from 2.5 s in. Each next one is due 1.5 s before this one ends and
	// fades in over that overlap, so the layer never drops out.
	const float Start = bB ? 2.5f : 0.0f;
	UAudioComponent* C = WgpAudio::PlaySe(this, bB ? TEXT("S_SeIntroB") : TEXT("S_SeIntroA"), bB ? 0.8f : 0.9f, Start);
	double& Next = bB ? IntroNextB : IntroNextA;
	Next = IntroTime + 1e9;
	if (!C)
	{
		return;
	}
	if (bFade)
	{
		C->FadeIn(1.5f, 1.0f, Start);
	}
	IntroSes.Add(C);
	UE_LOG(LogWgp, Display, TEXT("race: intro sound %s #%d at %.1f s"), bB ? TEXT("B") : TEXT("A"), IntroSes.Num(), IntroTime);
	const double Len = C->Sound ? C->Sound->GetDuration() - Start : 0.0;
	if (Len > 3.0)
	{
		Next = IntroTime + Len - 1.5;
	}
}

void AWgpRace::EndIntro(float FadeSeconds)
{
	for (const TWeakObjectPtr<UAudioComponent>& W : IntroSes)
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

void AWgpRace::FieldFrontPose(FVector& OutEye, FVector& OutLook) const
{
	// Ahead of the field's middle, a little up, looking back at it: far enough that every
	// machine fits the 70-degree view.
	FVector2D C = FVector2D::ZeroVector;
	double MaxBl = 0.0;
	for (const FWgpRacer& R : Racers)
	{
		C += R.Pos;
		MaxBl = FMath::Max(MaxBl, R.BodyLength);
	}
	C /= FMath::Max(Racers.Num(), 1);
	double Spread = 0.0;
	for (const FWgpRacer& R : Racers)
	{
		Spread = FMath::Max(Spread, (R.Pos - C).Size());
	}
	double S, D;
	Oval.Nearest(C, S, D);
	const FVector2D Tg = Oval.Tangent(S);
	const double Dist = FMath::Max(2.0 * Spread + 2.0 * MaxBl, 5.0 * MaxBl);
	OutEye = WgpCoords::Pos(C + Tg * Dist, 0.35 * Dist + 0.5 * MaxBl);
	OutLook = WgpCoords::Pos(C, 0.4 * MaxBl);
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
	(void)AMax;
	// Far enough back that the whole start gate (posts about 1.15 W either side, beam 1.25 W up,
	// at s = -0.05 W) fits a 70-degree 16:9 view with the grid in front of it, even after the
	// countdown's push-in; low and aimed at the middle of the gate so its WEIRD GP sign shows.
	const double GateA = -0.05 * W;
	const double Back = FMath::Max(2.5 * W, GateA - AMin + 4.0 * MaxBl);
	OutEye = WgpCoords::Pos(P0 + Tg * (GateA - Back) + Nn * B, 0.5 * W + 0.4 * MaxBl);
	OutLook = WgpCoords::Pos(P0 + Tg * GateA + Nn * B, 0.6 * W);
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
		const double E = U * U * (3.0 - 2.0 * U);
		const double Side = (K % 2 == 0) ? 1.0 : -1.0;
		const double Az = FMath::DegreesToRadians(Head + Side * (-55.0 + 100.0 * E));  // from the machine towards the camera
		const double El = FMath::DegreesToRadians(FMath::Lerp(10.0, 20.0, E));
		// Frame the whole machine (its mesh bounds: a wrench may be up on end, pliers splayed),
		// as tracked, slowly, in UpdateCameras: the machines dance through the intro and a
		// camera on their raw bounds would shake.
		if (!IntroFrames.IsValidIndex(IntroOrder[K]))
		{
			const FVector Root = R.Cur.Num() > 0 ? R.Cur[0].GetLocation() : FVector::ZeroVector;
			IntroFrames.SetNum(Racers.Num());
			IntroFrames[IntroOrder[K]] = FVector4(Root.X, Root.Y, 0.45 * R.BodyLength * WgpCoords::CmPerM, 0.5 * R.BodyLength);
		}
		const FVector4& F = IntroFrames[IntroOrder[K]];
		Look = FVector(F.X, F.Y, F.Z);
		const double Rad = F.W;
		const double Dist = FMath::Max(FMath::Max(FMath::Lerp(3.4, 2.4, E) * R.BodyLength, FMath::Lerp(3.6, 2.8, E) * Rad), 0.15);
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
	const double From = Oval.bStraight ? -3.0 * CourseBl - GridDepth - GridBack : 0.0;
	const double To = Oval.bStraight ? L + 4.0 * CourseBl : L;
	static UStaticMesh* Cube = WgpMat::Shape(TEXT("/Engine/BasicShapes/Cube.Cube"));
	// The circuit races on a blazing midsummer day (the game mode puts the sun high): no
	// floodlight beams, a hot bright grade with glare, and heat haze over the far track.
	const bool bSummer = false;  // every course races at night under floodlights (the summer-day look is kept, off)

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
		// Meter on the brighter part of the picture (the lit track and machines): the stands
		// round the course fill much of the frame with dark, which would otherwise push the
		// exposure up until the machines burn out to white.
		S.bOverride_AutoExposureSpeedUp = true;
		S.AutoExposureSpeedUp = 5.f;
		S.bOverride_AutoExposureSpeedDown = true;
		S.AutoExposureSpeedDown = 5.f;
		S.bOverride_AutoExposureLowPercent = true;
		S.AutoExposureLowPercent = 70.f;
		S.bOverride_AutoExposureHighPercent = true;
		S.AutoExposureHighPercent = 98.f;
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
		// Only the floodlight panels flare: with the mist lighting the white kerbs up, the
		// default threshold mirrored them into big grey ghost blobs over the middle of the road.
		S.bOverride_LensFlareThreshold = true;
		S.LensFlareThreshold = 48.f;
		S.bOverride_FilmGrainIntensity = true;
		S.FilmGrainIntensity = 0.12f;
		S.bOverride_SceneFringeIntensity = true;
		S.SceneFringeIntensity = 0.6f;
		S.bOverride_MotionBlurAmount = true;
		S.MotionBlurAmount = 0.25f;
		if (bSummer)
		{
			S.BloomIntensity = 1.4f;
			S.AutoExposureBias = 0.6f;  // a bright summer day
			S.ColorSaturation = FVector4(1.05, 1.1, 1.22, 1.0);
			S.ColorContrast = FVector4(1.1, 1.1, 1.1, 1.0);
			S.ColorGainHighlights = FVector4(1.1, 1.04, 0.9, 1.0);
			S.ColorGammaShadows = FVector4(0.96, 0.98, 1.06, 1.0);
			S.VignetteIntensity = 0.35f;
			S.LensFlareIntensity = 0.f;  // its ghosts flicker as glints come and go
			S.FilmGrainIntensity = 0.04f;
			S.SceneFringeIntensity = 0.25f;
			S.BloomIntensity = 0.8f;
			S.MotionBlurAmount = 0.1f;
			// Heat haze (/Game/WeirdGP/M_WgpHeatHaze, Scripts/make_heat_haze.py): shimmer from a
			// few half widths out, full by twenty.
			if (UMaterialInterface* Haze = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/WeirdGP/M_WgpHeatHaze.M_WgpHeatHaze"), nullptr, LOAD_NoWarn | LOAD_Quiet))
			{
				UMaterialInstanceDynamic* MI = UMaterialInstanceDynamic::Create(Haze, this);
				// The hot ground shimmers: from just past the machines, strong over the far track.
				MI->SetScalarParameterValue(TEXT("Near"), float(1.5 * W * Cm));
				MI->SetScalarParameterValue(TEXT("Far"), float(10.0 * W * Cm));
				MI->SetScalarParameterValue(TEXT("Strength"), 0.0045f);
				S.WeightedBlendables.Array.Add(FWeightedBlendable(1.f, MI));
			}
			else
			{
				UE_LOG(LogWgp, Warning, TEXT("/Game/WeirdGP/M_WgpHeatHaze not found (run Scripts/make_heat_haze.py): no heat haze"));
			}
		}
		PP->RegisterComponent();
	}
	// Night mist: volumetric fog lit by the floodlights, so the towers glow and draw soft beams
	// and the far stands fade into haze. Set in metres for the small-machine course and scaled
	// with the road's width for bigger fields (below); the first few metres stay clear, so the
	// road and the machines near the camera read sharply.
	{
		UExponentialHeightFogComponent* Fog = NewObject<UExponentialHeightFogComponent>(this);
		Fog->SetupAttachment(RootComponent);
		Fog->SetRelativeLocation(FVector(0, 0, -50));
		// Tuned on a small field (the 2.4 m road). A field of big machines has a wider road and
		// the cameras stand further back, so there would be more mist between the camera and the
		// machines: thin it and push its distances out by the road's width over 2.4 m, so it
		// looks the same as with small machines.
		const double FogK = FMath::Max(1.0, W / 1.2);
		Fog->SetFogDensity(float(1.5 / FogK));  // light over the road; the grass gets its own sheets below
		Fog->SetFogHeightFalloff(float(1.0 / FogK));  // a ground mist: thinner above the towers
		Fog->SetFogMaxOpacity(0.92f);
		Fog->SetStartDistance(float(5.0 * FogK * Cm));
		// A field of big machines sees much more lit mist (wider, more towers): its mist is darker,
		// down to half as bright by twice the small road, so it does not wash out white.
		const float FogDim = float(FMath::Lerp(1.0, 0.5, FMath::Clamp(FogK - 1.0, 0.0, 1.0)));
		Fog->SetFogInscatteringColor(FLinearColor(0.035f, 0.04f, 0.055f) * FogDim);  // grey-blue night mist
		Fog->SetDirectionalInscatteringColor(FLinearColor(0.08f, 0.05f, 0.03f) * FogDim);
		Fog->SetVolumetricFog(true);
		Fog->SetVolumetricFogScatteringDistribution(0.6f);
		// Lit by many floodlights, a white mist washes the night out to a milky day; a darker,
		// cooler albedo keeps it a night mist that glows only round the lamps.
		Fog->SetVolumetricFogAlbedo((FLinearColor(FColor(165, 172, 190)) * FogDim).ToFColor(true));
		Fog->SetVolumetricFogExtinctionScale(3.0f);
		Fog->SetVolumetricFogStartDistance(float(1.5 * FogK * Cm));
		Fog->SetVolumetricFogNearFadeInDistance(float(4.0 * FogK * Cm));  // clear round the machines
		Fog->SetVolumetricFogDistance(float(FMath::Min(80.0 * FogK, 300.0) * Cm));
		if (bSummer)
		{
			// A thin, pale summer haze towards the horizon.
			Fog->SetFogDensity(0.0015f);
			Fog->SetFogMaxOpacity(0.35f);
			Fog->SetFogInscatteringColor(FLinearColor(0.45f, 0.58f, 0.75f));
			Fog->SetDirectionalInscatteringColor(FLinearColor(0.6f, 0.5f, 0.35f));
			Fog->SetVolumetricFog(false);
		}
		Fog->RegisterComponent();
		if (bSummer)
		{
			// Bounce light off a bright summer ground and sky: a soft fill from the far side so
			// the shadows are not black.
			UDirectionalLightComponent* Fill = NewObject<UDirectionalLightComponent>(this);
			Fill->SetupAttachment(RootComponent);
			Fill->SetMobility(EComponentMobility::Movable);
			Fill->SetWorldRotation(FRotator(-25.f, -75.f, 0.f));
			Fill->SetIntensity(9.f);
			Fill->SetLightColor(FLinearColor(0.75f, 0.85f, 1.f));
			Fill->SetCastShadows(false);
			Fill->SetAtmosphereSunLight(false);
			Fill->ForwardShadingPriority = -1;  // the sun stays the main light
			Fill->SetSpecularScale(0.f);        // light only: no second glint on glossy machines
			Fill->RegisterComponent();
		}
	}
	// Ground mist over the grass (the infield and the ground outside the barriers): a few
	// stacked sheets of soft translucent mist (/Game/WeirdGP/M_WgpGroundMist,
	// Scripts/make_ground_mist.py), so the mist lies thicker over the grass than over the road
	// and its concrete surrounds. The mesh fades the sheets out towards the barriers (vertex
	// alpha); the material keeps them clear near the camera and soft where they meet anything.
	// All in metres on a fixed grid, so every course gets the same mist over its grass.
	if (!bSummer)
	{
		if (UMaterialInterface* MistMat = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/WeirdGP/M_WgpGroundMist.M_WgpGroundMist"), nullptr, LOAD_NoWarn | LOAD_Quiet))
		{
			const double Step = 1.5;                  // grid (m)
			const double Edge = W + WallGap;          // the barriers: grass beyond them
			const double Ramp = 1.5;                  // fades in over this past the barrier (m)
			const double Band = 22.0;                 // outside: this far past the barriers (m)
			const FVector2D Ex = Oval.Extent() + FVector2D(Edge + Band);
			const int32 Nx = FMath::CeilToInt(2.0 * Ex.X / Step), Ny = FMath::CeilToInt(2.0 * Ex.Y / Step);
			TArray<float> Alpha;
			Alpha.SetNumUninitialized((Nx + 1) * (Ny + 1));
			for (int32 J = 0; J <= Ny; ++J)
			{
				for (int32 I = 0; I <= Nx; ++I)
				{
					double A = 0.0, D = 0.0;
					Oval.Nearest(FVector2D(-Ex.X + I * Step, -Ex.Y + J * Step), A, D);
					const double In = FMath::SmoothStep(Edge, Edge + Ramp, D);
					const double Out = 1.0 - FMath::SmoothStep(Edge + Band - 2.0 * Ramp, Edge + Band, D);
					Alpha[J * (Nx + 1) + I] = float(In * Out);
				}
			}
			UProceduralMeshComponent* Mist = NewObject<UProceduralMeshComponent>(this);
			Mist->SetupAttachment(RootComponent);
			Mist->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			Mist->SetCastShadow(false);
			Mist->RegisterComponent();
			UMaterialInstanceDynamic* MI = UMaterialInstanceDynamic::Create(MistMat, this);
			// Only a veil: the grass shows green through it (all three layers together stay under
			// about 40 % opaque), and a dim glow, so the floodlit grass by the barriers does not turn
			// into a white band.
			MI->SetScalarParameterValue(TEXT("Density"), 1.0f);
			MI->SetVectorParameterValue(TEXT("Color"), FLinearColor(0.05f, 0.055f, 0.07f));
			// Low and thick at the ground, thinner higher up.
			const double Heights[] = {0.25, 0.7, 1.3};
			const float Weights[] = {1.f, 0.7f, 0.4f};
			int32 Quads = 0;
			for (int32 Ly = 0; Ly < 3; ++Ly)
			{
				TArray<FVector> V, N;
				TArray<FVector2D> UV;
				TArray<FLinearColor> C;
				TArray<int32> T;
				TMap<int32, int32> Index;  // grid vertex -> mesh vertex
				auto Vert = [&](int32 I, int32 J) {
					const int32 K = J * (Nx + 1) + I;
					if (const int32* Found = Index.Find(K))
					{
						return *Found;
					}
					const int32 Id = V.Add(WgpCoords::Pos(FVector2D(-Ex.X + I * Step, -Ex.Y + J * Step), Heights[Ly]));
					N.Add(FVector::UpVector);
					UV.Add(FVector2D(I, J));
					C.Add(FLinearColor(1.f, 1.f, 1.f, Alpha[K] * Weights[Ly]));
					Index.Add(K, Id);
					return Id;
				};
				for (int32 J = 0; J < Ny; ++J)
				{
					for (int32 I = 0; I < Nx; ++I)
					{
						const int32 K = J * (Nx + 1) + I;
						if (Alpha[K] + Alpha[K + 1] + Alpha[K + Nx + 1] + Alpha[K + Nx + 2] <= 0.f)
						{
							continue;  // over the road or past the outer edge
						}
						const int32 A0 = Vert(I, J), A1 = Vert(I + 1, J), A2 = Vert(I + 1, J + 1), A3 = Vert(I, J + 1);
						T.Append({A0, A2, A1, A0, A3, A2});
						++Quads;
					}
				}
				Mist->CreateMeshSection_LinearColor(Ly, V, T, N, UV, C, TArray<FProcMeshTangent>(), false);
				Mist->SetMaterial(Ly, MI);
			}
			UE_LOG(LogWgp, Log, TEXT("ground mist: %d quads over the grass"), Quads);
		}
		else
		{
			UE_LOG(LogWgp, Warning, TEXT("/Game/WeirdGP/M_WgpGroundMist not found (run Scripts/make_ground_mist.py): no ground mist"));
		}
	}

	// Floodlight towers outside the barriers (the oval: on the outside of the loop).
	{
		UMaterialInterface* Pole = WgpMat::Make(this, FLinearColor(0.05f, 0.05f, 0.06f), nullptr, 0.4);
		UMaterialInterface* Lamp = bSummer ? WgpMat::Make(this, FLinearColor(0.75f, 0.75f, 0.72f), nullptr, 0.2) : WgpMat::MakeGlow(this, FLinearColor(1.f, 0.9f, 0.75f), 30.f);
		// The straight keeps the towers as far apart as on one lap's length (6 per lap); only
		// every fourth one casts shadows there, to keep the cost down.
		// The circuit at night: a tower every few half widths, so no stretch of it is dark.
		// Every course is lit the same way: a real-size tower every 2.5 SceneU (5.6 m) along the
		// track, whatever its length, each pool as bright.
		// A wide road gets taller towers, so each pool still spans it.
		const int32 Towers = FMath::Clamp(int32((To - From) / (2.5 * SceneU)), 6, 128);
		const double Ht = FMath::Max(3.2 * SceneU, 2.0 * W);
		for (int32 K = 0; K < Towers; ++K)
		{
			const double S = From + (To - From) * (K + 0.5) / Towers;
			const FVector2D C = Oval.Point(S), Tg = Oval.Tangent(S), Nn(-Tg.Y, Tg.X);
			double Side = Oval.bStraight ? (K % 2 ? 1.0 : -1.0) : -1.0;  // oval: outside (right of travel)
			if (Oval.bCircuit)
			{
				// Straights: alternate sides, so the pools from both sides overlap and no stretch is
				// dark. Bends: the outside of the nearest one (a right-hander's outside is on the left).
				Side = K % 2 ? 1.0 : -1.0;
				for (const FWgpOval::FCorner& Cn : Oval.Corners())
				{
					if (S >= Cn.From - 2.0 * W && S < Cn.To + 2.0 * W)
					{
						Side = -Cn.Turn;
						break;
					}
				}
			}
			const double Off = (Side > 0 ? InnerEdge : W + WallGap) + 0.5 * FMath::Min(W, SceneU);
			const FVector2D Base = C + Nn * Side * Off;
			const FVector2D Aim2 = C - Nn * Side * 0.2 * W;
			const FVector Head = WgpCoords::Pos(Base, Ht);
			const FVector Aim = WgpCoords::Pos(Aim2, 0.0);
			const FRotator Look = (Aim - Head).Rotation();
			const double Post = 0.07 * SceneU;
			AddProp(Cube, FTransform(FRotator::ZeroRotator, WgpCoords::Pos(Base, Ht / 2), FVector(Post, Post, Ht) * Cm / 100.0), Pole, false);  // a pole's shadow is a long straight line across the road
			// Lamp bank: a bright panel facing the track.
			AddProp(Cube, FTransform(FRotator(Look.Pitch + 90.0, Look.Yaw, 0.0), Head, FVector(0.5 * SceneU, 0.04 * SceneU, 0.28 * SceneU) * Cm / 100.0), Lamp, false);

			if (bSummer)
			{
				continue;  // daytime: the towers stand, unlit
			}
			USpotLightComponent* Spot = NewObject<USpotLightComponent>(this);
			Spot->SetupAttachment(RootComponent);
			Spot->SetMobility(EComponentMobility::Movable);
			Spot->SetWorldLocationAndRotation(Head - Look.Vector() * 0.05 * SceneU * Cm, Look);
			const double D = (Aim - Head).Size() / Cm;  // metres
			Spot->SetIntensityUnits(ELightUnits::Candelas);
			// The straight is lit from both sides, so its pools overlap: dimmer there.
			Spot->SetIntensity(float(NightLightScale() * 22.0 * D * D));
			Spot->SetLightColor(FLinearColor(1.f, 0.9f, 0.78f));
			Spot->SetAttenuationRadius(float(3.5 * D * Cm));
			// Wide enough that neighbouring pools overlap along the track and across a wide road.
			Spot->SetInnerConeAngle(30.f);
			Spot->SetOuterConeAngle(50.f);
			Spot->SetSourceRadius(float(0.2 * SceneU * Cm));
			Spot->SetVolumetricScatteringIntensity(0.8f);  // many towers: light beams, not a milky fog
			Spot->SetCastShadows(K % 6 == 0);
			Spot->RegisterComponent();
		}
	}
	// Red glow under the start gate (not in daylight).
	if (!bSummer)
	{
		const FVector2D P = Oval.Point(0.0);
		UPointLightComponent* Pt = NewObject<UPointLightComponent>(this);
		Pt->SetupAttachment(RootComponent);
		Pt->SetMobility(EComponentMobility::Movable);
		Pt->SetWorldLocation(WgpCoords::Pos(P, 1.0 * W));
		Pt->SetIntensityUnits(ELightUnits::Candelas);
		Pt->SetIntensity(float(NightLightScale() * 6.0 * W * W));
		Pt->SetLightColor(FLinearColor(1.f, 0.08f, 0.06f));
		Pt->SetAttenuationRadius(float(4.0 * W * Cm));
		Pt->SetCastShadows(false);
		Pt->RegisterComponent();
		// The gate lit up: white floods from the track on both sides onto its sign and posts.
		const FVector2D Tg = Oval.Tangent(0.0);
		const FVector Sign = WgpCoords::Pos(P, 1.1 * W);
		for (double Dir : {-1.0, 1.0})
		{
			// Level with the sign and a narrow beam, so none of it lands on the track (a source low
			// on a small course left a hot patch on the road in front of the grid).
			const FVector Src = WgpCoords::Pos(P + Tg * Dir * 2.2 * W, 0.95 * W);
			USpotLightComponent* GateSpot = NewObject<USpotLightComponent>(this);
			GateSpot->SetupAttachment(RootComponent);
			GateSpot->SetMobility(EComponentMobility::Movable);
			GateSpot->SetWorldLocationAndRotation(Src, (Sign - Src).Rotation());
			const double Dm = (Sign - Src).Size() / Cm;
			GateSpot->SetIntensityUnits(ELightUnits::Candelas);
			GateSpot->SetIntensity(float(NightLightScale() * 4.0 * Dm * Dm));
			GateSpot->SetVolumetricScatteringIntensity(0.f);
			GateSpot->SetLightColor(FLinearColor(1.f, 0.95f, 0.9f));
			GateSpot->SetAttenuationRadius(float(3.0 * Dm * Cm));
			GateSpot->SetInnerConeAngle(12.f);
			GateSpot->SetOuterConeAngle(22.f);
			GateSpot->SetCastShadows(false);
			GateSpot->RegisterComponent();
		}
	}

	// LED strips on top of the barriers (no cat's-eyes: beside the track is grass now).
	{
		TArray<FVector> V;
		TArray<int32> T;
		const int32 Segs = Oval.bStraight ? 64 * StraightLaps : Oval.bCircuit ? 720 : 240;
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
		int32 Section = CourseMesh->GetNumSections();
		AddSection(CourseMesh, Section++, V, T, WgpMat::MakeGlow(this, FLinearColor(1.f, 0.05f, 0.08f), 8.f));
	}
}
