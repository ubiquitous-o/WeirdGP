#include "WgpShowroom.h"

#include "WeirdGP.h"
#include "WgpGlb.h"
#include "WgpMachineActor.h"
#include "WgpMaterials.h"
#include "WgpSimSubsystem.h"
#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Components/ExponentialHeightFogComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/SpotLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/ExponentialHeightFog.h"
#include "Engine/GameInstance.h"
#include "Engine/GameViewportClient.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "HAL/PlatformTime.h"
#include "Materials/MaterialInstanceDynamic.h"

namespace
{
	constexpr double EmoteS = 1.8;
	constexpr double SpinDegPerS = 24.0;   // the focused machine turns about its vertical axis
	constexpr double SettleS = 1.5;        // the sim lets the machines land before the stage opens
	constexpr double FovDeg = 40.0;        // horizontal
	constexpr double PopS = 0.45;          // a machine grows in when its mesh arrives
	// Where the focused machine sits on screen and how much of it it may fill: the spec card
	// covers the right, the name plate the bottom left (SWgpMenu::BuildSelectOverlay).
	constexpr double ScreenX = 0.45, ScreenY = 0.40;  // centre, from the left / top
	constexpr double FillX = 0.42, FillY = 0.40;      // half extent / half screen

	const FLinearColor Red(1.0f, 0.02f, 0.03f);

	UStaticMesh* Shape(const TCHAR* Name)
	{
		return LoadObject<UStaticMesh>(nullptr, *FString::Printf(TEXT("/Engine/BasicShapes/%s.%s"), Name, Name));
	}

	double ViewAspect()
	{
		FVector2D Size(16, 9);
		if (GEngine && GEngine->GameViewport)
		{
			GEngine->GameViewport->GetViewportSize(Size);
		}
		return Size.Y > 1.0 ? FMath::Clamp(Size.X / Size.Y, 0.5, 4.0) : 16.0 / 9.0;
	}

	/** Camera distance and elevation (degrees down) that frame a machine of this size. */
	void Frame(double Rxy, double Height, double Aspect, double& OutDist, double& OutElev)
	{
		// Flat machines (a closed laptop, a ladder lying down) are seen from higher up.
		const double Flat = FMath::Clamp(1.0 - Height / FMath::Max(2.0 * Rxy, 1e-3), 0.0, 1.0);
		OutElev = 14.0 + 22.0 * Flat;
		const double E = FMath::DegreesToRadians(OutElev);
		const double TanH = FMath::Tan(FMath::DegreesToRadians(FovDeg / 2.0));
		const double TanV = TanH / Aspect;
		// Turning, it sweeps a cylinder of radius Rxy: that is its half width on screen, and
		// the cylinder's side and top seen from E give its half height.
		const double HalfV = 0.5 * (Height * FMath::Cos(E) + 2.0 * Rxy * FMath::Sin(E));
		OutDist = FMath::Max(Rxy / (FillX * TanH), HalfV / (FillY * TanV)) + Rxy;  // + Rxy: its near side is closer
		OutDist = FMath::Max(OutDist, 30.0);
	}

	double EaseOutBack(double T)
	{
		T = FMath::Clamp(T, 0.0, 1.0);
		const double C = 1.7, U = T - 1.0;
		return 1.0 + (C + 1.0) * U * U * U + C * U * U;
	}

	double PedestalTop(const FWgpShowSlot& S)
	{
		return FMath::Clamp(0.45 * S.PedR + 6.0, 8.0, 26.0);
	}
}

AWgpShowroom::AWgpShowroom()
{
	PrimaryActorTick.bCanEverTick = true;
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
}

UStaticMeshComponent* AWgpShowroom::AddMesh(UStaticMesh* Mesh, const FTransform& T, UMaterialInterface* Mat, bool bShadow)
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

bool AWgpShowroom::Begin(const TArray<FWgpEntry>& Machines, FString& OutError)
{
	BeginTime = FPlatformTime::Seconds();
	Sim = GetGameInstance()->GetSubsystem<UWgpSimSubsystem>();
	if (!Sim || !Sim->EnsureConnected())
	{
		OutError = Sim ? Sim->GetStatus() : TEXT("no sim subsystem");
		return false;
	}
	if (Machines.Num() == 0)
	{
		OutError = TEXT("no machines");
		return false;
	}

	// Every machine in its own sim world at the origin, joints held (no policy), left to land
	// and settle before the reply, so its box (aabb) is the machine at rest.
	TSharedRef<FJsonObject> Msg = MakeShared<FJsonObject>();
	Msg->SetStringField(TEXT("op"), TEXT("start"));
	Msg->SetNumberField(TEXT("settle"), SettleS);
	TArray<TSharedPtr<FJsonValue>> Entries;
	for (const FWgpEntry& E : Machines)
	{
		TSharedRef<FJsonObject> J = MakeShared<FJsonObject>();
		J->SetStringField(TEXT("run"), E.Run);
		J->SetNumberField(TEXT("x"), 0.0);
		J->SetNumberField(TEXT("y"), 0.0);
		J->SetNumberField(TEXT("yaw"), 0.0);  // the way it runs = +x
		Entries.Add(MakeShared<FJsonValueObject>(J));
	}
	Msg->SetArrayField(TEXT("entries"), Entries);
	TSharedPtr<FJsonObject> Reply = Sim->Request(Msg, OutError, 120.0);
	if (!Reply)
	{
		return false;
	}
	bSimStarted = true;
	Reply->TryGetNumberField(TEXT("dt"), Dt);
	const double TSim = FPlatformTime::Seconds();

	const int32 N = Machines.Num();
	const TArray<TSharedPtr<FJsonValue>>& Ms = Reply->GetArrayField(TEXT("machines"));
	TArray<FBox> Boxes;
	for (int32 I = 0; I < N && I < Ms.Num(); ++I)
	{
		const TSharedPtr<FJsonObject> M = Ms[I]->AsObject();
		FWgpShowSlot& S = Slots.AddDefaulted_GetRef();
		S.Entry = Machines[I];
		M->TryGetNumberField(TEXT("mass"), S.Mass);
		S.BodyLength = M->GetNumberField(TEXT("body_length"));
		for (const TSharedPtr<FJsonValue>& BV : M->GetArrayField(TEXT("bodies")))
		{
			S.BodyNames.Add(BV->AsObject()->GetStringField(TEXT("name")));
			S.Geoms.Add(BV->AsObject()->GetArrayField(TEXT("geoms")));
		}
		M->TryGetStringField(TEXT("glb"), S.Glb);
		S.Cur.Init(FTransform::Identity, S.BodyNames.Num());
		S.Prev = S.Cur;

		// The box in Unreal units (MuJoCo y is flipped).
		FBox Box(FVector(-5.0), FVector(5.0));
		const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
		if (M->TryGetArrayField(TEXT("aabb"), A) && A->Num() == 6)
		{
			const FVector P0 = WgpCoords::Pos((*A)[0]->AsNumber(), (*A)[1]->AsNumber(), (*A)[2]->AsNumber());
			const FVector P1 = WgpCoords::Pos((*A)[3]->AsNumber(), (*A)[4]->AsNumber(), (*A)[5]->AsNumber());
			Box = FBox(P0.ComponentMin(P1), P0.ComponentMax(P1));
		}
		Boxes.Add(Box);
		const FVector Ext = Box.GetSize();
		S.Rxy = FMath::Max(0.5 * FVector2D(Ext.X, Ext.Y).Size(), 2.0);
		S.Height = FMath::Max(Ext.Z, 1.0);
		S.PedR = FMath::Max(1.12 * S.Rxy + 4.0, 10.0);
		Frame(S.Rxy, S.Height, 16.0 / 9.0, S.CamDist, S.CamElev);

		// Mesh: read and decoded on the thread pool, built when it arrives (FinishLoads).
		if (!S.Glb.IsEmpty())
		{
			S.Load = WgpGlbCache::GetAsync(S.Glb, S.BodyNames);
		}
	}
	Layout();

	UStaticMesh* Cyl = Shape(TEXT("Cylinder"));
	UStaticMesh* Cube = Shape(TEXT("Cube"));
	UMaterialInstanceDynamic* Pedestal = WgpMat::Make(this, FLinearColor(0.012f, 0.012f, 0.014f), nullptr, 0.25);
	UMaterialInstanceDynamic* Floor = WgpMat::Make(this, FLinearColor(0.006f, 0.006f, 0.007f), nullptr, 0.12);
	double MaxPedR = 0.0, MaxCam = 0.0;
	for (FWgpShowSlot& S : Slots)
	{
		MaxPedR = FMath::Max(MaxPedR, S.PedR);
		MaxCam = FMath::Max(MaxCam, S.CamDist);
		// Pedestal (sized to its machine) and its glowing rim; both turn with the ring (Place()).
		// Engine shapes are 100 cm across and centred on their pivot.
		const double Top = PedestalTop(S);
		S.Rim = AddMesh(Cyl, FTransform(FQuat::Identity, FVector::ZeroVector, FVector(2.3 * S.PedR / 100.0, 2.3 * S.PedR / 100.0, 0.03)), nullptr, false);
		S.RimMat = WgpMat::MakeGlow(this, FLinearColor(0.2f, 0.2f, 0.2f), 0.3);
		S.Rim->SetMaterial(0, S.RimMat);
		UStaticMeshComponent* Ped = AddMesh(Cyl, FTransform(FQuat::Identity, FVector(0, 0, Top / 2.0 - 1.5), FVector(2.0 * S.PedR / 100.0, 2.0 * S.PedR / 100.0, Top / 100.0)), Pedestal);
		Ped->AttachToComponent(S.Rim, FAttachmentTransformRules::KeepWorldTransform);
		if (S.Glb.IsEmpty())
		{
			S.bLoaded = true;  // no glb: drawn from the collision geoms right away
			FActorSpawnParameters SP;
			SP.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
			S.Visual = GetWorld()->SpawnActor<AWgpMachineActor>(AWgpMachineActor::StaticClass(), FTransform::Identity, SP);
			Spawned.Add(S.Visual);
			FString Warn;
			S.Visual->Build(S.BodyNames, S.Geoms, TSharedPtr<FWgpGlbAsset>(), Warn);
		}
	}

	// Stage: a glossy black floor, a red ring of light inside the pedestals, and a skyline
	// of black and red slanted slabs all around (the "Persona" look: red, black, white), out
	// beyond where the camera goes for the biggest machine.
	const double FloorR = Radius + MaxCam + 400.0;
	AddMesh(Cyl, FTransform(FQuat::Identity, FVector(0, 0, -1), FVector(FloorR / 50.0, FloorR / 50.0, 0.02)), Floor, false);
	UMaterialInstanceDynamic* RedGlow = WgpMat::MakeGlow(this, Red, 6.0);
	UMaterialInstanceDynamic* DimRed = WgpMat::MakeGlow(this, Red, 1.2);
	UMaterialInstanceDynamic* Black = WgpMat::Make(this, FLinearColor(0.01f, 0.01f, 0.01f), nullptr, 0.4);
	const double InnerR = FMath::Max(Radius - MaxPedR - 60.0, 0.4 * Radius);
	for (int32 K = 0; K < 96; ++K)
	{
		const double A = 2 * UE_DOUBLE_PI * K / 96;
		const FVector P(InnerR * FMath::Cos(A), InnerR * FMath::Sin(A), 0.5);
		const double Len = 2 * UE_DOUBLE_PI * InnerR / 96 * 0.62;
		AddMesh(Cube, FTransform(FRotator(0, FMath::RadiansToDegrees(A) + 90.0, 0), P, FVector(Len / 100.0, 0.06, 0.01)), RedGlow, false);
	}
	FRandomStream Rng(7);
	for (int32 K = 0; K < 64; ++K)
	{
		const double A = 2 * UE_DOUBLE_PI * (K + Rng.FRandRange(-0.3, 0.3)) / 64;
		const double Rr = Radius + MaxCam + 300.0 + Rng.FRandRange(0.0, 600.0);
		const double H = Rng.FRandRange(300.0, 1400.0) * FMath::Max(1.0, MaxCam / 900.0);
		const double W = Rng.FRandRange(80.0, 260.0) * FMath::Max(1.0, MaxCam / 900.0);
		const bool bRed = K % 3 == 0;
		const FVector P(Rr * FMath::Cos(A), Rr * FMath::Sin(A), H / 2 - 40.0);
		AddMesh(Cube, FTransform(FRotator(0, FMath::RadiansToDegrees(A) + 90.0, Rng.FRandRange(-14.0, 14.0)), P, FVector(W / 100.0, 0.3, H / 100.0)),
			bRed ? DimRed : Black, false);
	}

	// Lights: a white spotlight on the focused machine (seen as a beam in the fog) and a red
	// glow behind it; both follow the camera's framing (Place()).
	Spot = NewObject<USpotLightComponent>(this);
	Spot->SetupAttachment(RootComponent);
	Spot->SetMobility(EComponentMobility::Movable);
	Spot->SetIntensityUnits(ELightUnits::Candelas);
	Spot->SetLightColor(FLinearColor(1.0f, 0.95f, 0.88f));
	Spot->SetVolumetricScatteringIntensity(3.f);
	Spot->SetCastShadows(true);
	Spot->RegisterComponent();

	BackLight = NewObject<UPointLightComponent>(this);
	BackLight->SetupAttachment(RootComponent);
	BackLight->SetMobility(EComponentMobility::Movable);
	BackLight->SetIntensityUnits(ELightUnits::Candelas);
	BackLight->SetLightColor(Red);
	BackLight->SetCastShadows(false);
	BackLight->RegisterComponent();

	FActorSpawnParameters SP;
	SP.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AExponentialHeightFog* Fog = GetWorld()->SpawnActor<AExponentialHeightFog>(AExponentialHeightFog::StaticClass(), FTransform(FVector(0, 0, -50)), SP);
	if (UExponentialHeightFogComponent* F = Fog->GetComponent())
	{
		F->SetFogDensity(0.03f);
		F->SetFogHeightFalloff(0.4f);
		F->SetFogInscatteringColor(FLinearColor(0.02f, 0.004f, 0.006f));
		F->SetVolumetricFog(true);
		F->SetVolumetricFogScatteringDistribution(0.6f);
		F->SetVolumetricFogExtinctionScale(1.5f);
	}
	Spawned.Add(Fog);

	Camera = GetWorld()->SpawnActor<ACameraActor>(ACameraActor::StaticClass(), FTransform::Identity, SP);
	Spawned.Add(Camera);
	UCameraComponent* CC = Camera->GetCameraComponent();
	CC->SetFieldOfView(float(FovDeg));
	CC->bConstrainAspectRatio = false;
	CC->PostProcessSettings.bOverride_VignetteIntensity = true;
	CC->PostProcessSettings.VignetteIntensity = 0.75f;
	CC->PostProcessSettings.bOverride_BloomIntensity = true;
	CC->PostProcessSettings.BloomIntensity = 1.4f;
	CC->PostProcessSettings.bOverride_SceneFringeIntensity = true;
	CC->PostProcessSettings.SceneFringeIntensity = 0.6f;

	FocusTime = GetWorld()->GetTimeSeconds();
	if (!StepSim())
	{
		OutError = Error;
		return false;
	}
	// Turn about the middle of the machine's box: its offset in the root body's frame, so it
	// stays the middle when the machine shifts on its pedestal.
	for (int32 I = 0; I < Slots.Num(); ++I)
	{
		FWgpShowSlot& S = Slots[I];
		S.Prev = S.Cur;
		if (S.Cur.Num() > 0)
		{
			const FVector C = Boxes[I].GetCenter();
			S.PivotLocal = S.Cur[0].GetRotation().UnrotateVector(C - S.Cur[0].GetLocation());
		}
	}
	Place(1.0, 0.f);
	UE_LOG(LogWgp, Display, TEXT("showroom: %d machines, sim start + settle %.0f ms, stage %.0f ms; meshes load in the background"),
		Slots.Num(), 1000.0 * (TSim - BeginTime), 1000.0 * (FPlatformTime::Seconds() - TSim));
	return true;
}

void AWgpShowroom::Layout()
{
	// Pedestals around the ring, each arc as wide as its pedestal plus a gap that grows with
	// the bigger neighbour, so a small machine is not framed against a huge one next door.
	const int32 N = Slots.Num();
	TArray<double> Arc;
	double Total = 0.0;
	for (int32 K = 0; K < N; ++K)
	{
		const double Next = Slots[(K + 1) % N].PedR;
		const double Gap = 30.0 + 0.6 * FMath::Max(Slots[K].PedR, Next);
		// Half of this slot's own width before it, half after (plus the gap to the next).
		Arc.Add(Slots[K].PedR + Gap + Next);
		Total += Arc.Last();
	}
	Radius = FMath::Max(Total / (2.0 * UE_DOUBLE_PI), 320.0);
	const double Scale = 2.0 * UE_DOUBLE_PI * Radius / FMath::Max(Total, 1e-3);  // spread out when the ring is roomier
	double At = 0.0;
	for (int32 K = 0; K < N; ++K)
	{
		Slots[K].Theta = At * Scale / Radius;
		At += Arc[K];
	}
}

double AWgpShowroom::AngleAt(double Raw) const
{
	const int32 N = Slots.Num();
	if (N == 0)
	{
		return 0.0;
	}
	auto At = [this, N](int64 I) {
		const int64 Wraps = I >= 0 ? I / N : -((-I + N - 1) / N);
		const int32 K = int32(I - Wraps * N);
		return Slots[K].Theta + 2.0 * UE_DOUBLE_PI * double(Wraps);
	};
	const double F = FMath::Floor(Raw);
	const int64 I = int64(F);
	return FMath::Lerp(At(I), At(I + 1), Raw - F);
}

int32 AWgpShowroom::GetFocus() const
{
	const int32 N = FMath::Max(1, Slots.Num());
	return ((FocusRaw % N) + N) % N;
}

int32 AWgpShowroom::GetLoaded() const
{
	int32 N = 0;
	for (const FWgpShowSlot& S : Slots)
	{
		N += S.bLoaded ? 1 : 0;
	}
	return N;
}

bool AWgpShowroom::IsFocusLoaded() const
{
	return Slots.IsValidIndex(GetFocus()) && Slots[GetFocus()].bLoaded;
}

void AWgpShowroom::Step(int32 Steps)
{
	if (Slots.Num() == 0 || Steps == 0)
	{
		return;
	}
	FocusRaw += Steps;
	FocusTime = GetWorld()->GetTimeSeconds();
}

void AWgpShowroom::Emote(int32 Index)
{
	if (Slots.IsValidIndex(Index))
	{
		Slots[Index].EmoteT = 0.0;
	}
}

bool AWgpShowroom::IsEmoting() const
{
	return Slots.ContainsByPredicate([](const FWgpShowSlot& S) { return S.EmoteT >= 0.0; });
}

void AWgpShowroom::SetPicked(int32 Index, bool bPicked)
{
	if (Slots.IsValidIndex(Index))
	{
		Slots[Index].bPicked = bPicked;
	}
}

void AWgpShowroom::SetEntry(int32 Index, const FWgpEntry& Entry)
{
	if (Slots.IsValidIndex(Index))
	{
		Slots[Index].Entry = Entry;
	}
}

void AWgpShowroom::FinishLoads()
{
	// Meshes whose glb has been read: build them here (game thread), the focused machine and
	// its neighbours first, at most two per frame so the stage keeps moving.
	const int32 N = Slots.Num();
	const int32 Focus = GetFocus();
	TArray<int32> Ready;
	for (int32 K = 0; K < N; ++K)
	{
		const FWgpShowSlot& S = Slots[K];
		if (!S.bLoaded && S.Load.IsValid() && S.Load.IsReady())
		{
			Ready.Add(K);
		}
	}
	Ready.Sort([Focus, N](int32 A, int32 B) {
		auto D = [Focus, N](int32 K) { const int32 X = FMath::Abs(K - Focus) % N; return FMath::Min(X, N - X); };
		return D(A) < D(B);
	});
	for (int32 J = 0; J < Ready.Num() && J < 2; ++J)
	{
		FWgpShowSlot& S = Slots[Ready[J]];
		TSharedPtr<FWgpGlbAsset> Asset = S.Load.Get();
		S.Load = TFuture<TSharedPtr<FWgpGlbAsset>>();
		FActorSpawnParameters SP;
		SP.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		S.Visual = GetWorld()->SpawnActor<AWgpMachineActor>(AWgpMachineActor::StaticClass(), FTransform::Identity, SP);
		Spawned.Add(S.Visual);
		FString Warn;
		S.Visual->Build(S.BodyNames, S.Geoms, Asset, Warn);
		S.Visual->SetActorScale3D(FVector(0.01));
		S.bLoaded = true;
		S.ShownAt = GetWorld()->GetTimeSeconds();
	}
	if (!bAllLoadedLogged && GetLoaded() == N)
	{
		bAllLoadedLogged = true;
		UE_LOG(LogWgp, Display, TEXT("showroom: all %d machines on stage %.2f s after it opened"), N, FPlatformTime::Seconds() - BeginTime);
	}
}

bool AWgpShowroom::StepSim()
{
	TArray<TSharedPtr<FJsonValue>> Cmds, Hold, Emotes;
	for (const FWgpShowSlot& S : Slots)
	{
		Cmds.Add(MakeShared<FJsonValueArray>(TArray<TSharedPtr<FJsonValue>>{MakeShared<FJsonValueNumber>(0.0), MakeShared<FJsonValueNumber>(0.0)}));
		Hold.Add(MakeShared<FJsonValueBoolean>(true));
		Emotes.Add(MakeShared<FJsonValueNumber>(S.EmoteT));
	}
	TSharedRef<FJsonObject> Msg = MakeShared<FJsonObject>();
	Msg->SetStringField(TEXT("op"), TEXT("step"));
	Msg->SetArrayField(TEXT("cmds"), Cmds);
	Msg->SetArrayField(TEXT("hold"), Hold);
	Msg->SetArrayField(TEXT("emote"), Emotes);
	FString Err;
	TSharedPtr<FJsonObject> Reply = Sim->Request(Msg, Err, 10.0);
	if (!Reply)
	{
		Error = Err;
		return false;
	}
	const TArray<TSharedPtr<FJsonValue>>& M = Reply->GetArrayField(TEXT("m"));
	for (int32 I = 0; I < Slots.Num() && I < M.Num(); ++I)
	{
		FWgpShowSlot& S = Slots[I];
		S.Prev = S.Cur;
		const TArray<TSharedPtr<FJsonValue>>& Bodies = M[I]->AsObject()->GetArrayField(TEXT("b"));
		for (int32 B = 0; B < Bodies.Num() && B < S.Cur.Num(); ++B)
		{
			const TArray<TSharedPtr<FJsonValue>>& X = Bodies[B]->AsArray();
			S.Cur[B] = FTransform(WgpCoords::Rot(X[3]->AsNumber(), X[4]->AsNumber(), X[5]->AsNumber(), X[6]->AsNumber()),
			                      WgpCoords::Pos(X[0]->AsNumber(), X[1]->AsNumber(), X[2]->AsNumber()));
		}
		if (S.EmoteT >= 0.0)
		{
			S.EmoteT += Dt;
			if (S.EmoteT > EmoteS)
			{
				S.EmoteT = -1.0;
			}
		}
	}
	return true;
}

void AWgpShowroom::Place(double Alpha, float DeltaSeconds)
{
	const int32 N = Slots.Num();
	if (N == 0)
	{
		return;
	}
	const double Now = GetWorld()->GetTimeSeconds();
	Ring += (FocusRaw - Ring) * (1.0 - FMath::Exp(-9.0 * DeltaSeconds));
	if (DeltaSeconds == 0.f)
	{
		Ring = FocusRaw;
	}
	const double Phi = AngleAt(Ring);
	const int32 Focus = GetFocus();
	FVector FocusPed = FVector(Radius, 0, 0);
	for (int32 K = 0; K < N; ++K)
	{
		FWgpShowSlot& S = Slots[K];
		// Angle of this slot from the front, wrapped so the ring always shows a full circle.
		const double Rel = FMath::UnwindRadians(S.Theta - Phi);
		// Next machines come in from the right of the screen (the camera looks along -x).
		const FVector Pos(Radius * FMath::Cos(Rel), -Radius * FMath::Sin(Rel), 0.0);
		if (K == Focus)
		{
			FocusPed = Pos;
		}
		const double Outward = -FMath::RadiansToDegrees(Rel);
		if (K == Focus && S.EmoteT < 0.0)
		{
			S.Spin += SpinDegPerS * DeltaSeconds;  // turns about its vertical axis while focused
		}
		else if (K != Focus)
		{
			// Others ease back to their resting angle the short way round.
			S.Spin = FMath::UnwindDegrees(S.Spin) * FMath::Exp(-3.0 * DeltaSeconds);
		}
		const double Yaw = Outward + 35.0 + S.Spin;
		S.Rim->SetRelativeLocation(Pos + FVector(0, 0, 1.5));

		const bool bWaiting = !S.bLoaded;
		const float Pulse = bWaiting ? 0.5f + 0.5f * FMath::Sin(float(Now) * 6.f + K) : 1.f;
		const FLinearColor Rim = S.bPicked ? Red : (K == Focus ? FLinearColor(1.f, 1.f, 1.f) : FLinearColor(0.25f, 0.25f, 0.25f));
		S.RimMat->SetVectorParameterValue(TEXT("Color"), Rim);
		S.RimMat->SetScalarParameterValue(TEXT("Strength"), (S.bPicked ? 10.0f : (K == Focus ? 3.0f : 0.4f)) * Pulse);

		if (!S.Visual || S.Cur.Num() == 0)
		{
			continue;
		}
		const double Pop = S.ShownAt < 0.0 ? 1.0 : FMath::Max(0.01, EaseOutBack((Now - S.ShownAt) / PopS));
		if (S.ShownAt >= 0.0)
		{
			S.Visual->SetActorScale3D(FVector(Pop));
			if (Now - S.ShownAt > PopS)
			{
				S.ShownAt = -1.0;
				S.Visual->SetActorScale3D(FVector(1.0));
			}
		}
		const FQuat Q = FRotator(0.0, Yaw, 0.0).Quaternion();
		// Turn about the middle of the machine's box (followed from its root body), standing on
		// the pedestal top: the sim floor is z = 0.
		const FVector Root = FMath::Lerp(S.Prev[0].GetLocation(), S.Cur[0].GetLocation(), Alpha);
		const FQuat RootQ = FQuat::Slerp(S.Prev[0].GetRotation(), S.Cur[0].GetRotation(), Alpha);
		FVector Pivot = Root + RootQ.RotateVector(S.PivotLocal);
		Pivot.Z = 0.0;
		const FVector Base = Pos + FVector(0, 0, PedestalTop(S));
		TArray<FTransform> Poses;
		Poses.SetNum(S.Cur.Num());
		for (int32 B = 0; B < S.Cur.Num(); ++B)
		{
			const FVector L = FMath::Lerp(S.Prev[B].GetLocation(), S.Cur[B].GetLocation(), Alpha);
			const FQuat R = FQuat::Slerp(S.Prev[B].GetRotation(), S.Cur[B].GetRotation(), Alpha);
			Poses[B].SetLocation(Base + Q.RotateVector((L - Pivot) * Pop));
			Poses[B].SetRotation(Q * R);
		}
		S.Visual->SetPoses(Poses);
	}

	// Camera: outside the ring in front of the focused pedestal, as far out as frames the
	// machine (left of the spec card, above the name plate), drifting a little; pushes in
	// during an emote. Glides from one machine's framing to the next.
	if (Camera)
	{
		const FWgpShowSlot& F = Slots[Focus];
		const double Aspect = ViewAspect();
		double WantDist, WantElev;
		Frame(F.Rxy, F.Height, Aspect, WantDist, WantElev);
		const FVector Target = FocusPed + FVector(0, 0, PedestalTop(F) + 0.5 * F.Height);
		const double K = DeltaSeconds > 0.f && bCamInit ? 1.0 - FMath::Exp(-5.0 * DeltaSeconds) : 1.0;
		CamTarget += (Target - CamTarget) * K;
		CamDist = FMath::Exp(FMath::Loge(CamDist) + (FMath::Loge(WantDist) - FMath::Loge(CamDist)) * K);
		CamElev += (WantElev - CamElev) * K;
		bCamInit = true;

		const bool bEmote = F.EmoteT >= 0.0;
		Push += ((bEmote ? 1.0 : 0.0) - Push) * (1.0 - FMath::Exp(-4.0 * DeltaSeconds));
		const double Dist = CamDist * (1.0 - 0.18 * Push);
		const double E = FMath::DegreesToRadians(CamElev - 4.0 * Push + 1.5 * FMath::Sin(Clock * 0.5));
		const double Az = FMath::DegreesToRadians(-8.0 + 3.0 * FMath::Sin(Clock * 0.35));
		FVector Out = FVector(CamTarget.X, CamTarget.Y, 0.0).GetSafeNormal();
		if (Out.IsNearlyZero())
		{
			Out = FVector::XAxisVector;
		}
		const FVector Side(-Out.Y, Out.X, 0.0);
		const FVector Horiz = Out * FMath::Cos(Az) + Side * FMath::Sin(Az);
		const FVector From = CamTarget + Horiz * Dist * FMath::Cos(E) + FVector::UpVector * Dist * FMath::Sin(E);
		// Aim off the machine so it sits at (ScreenX, ScreenY) instead of the middle.
		const FRotationMatrix View((CamTarget - From).Rotation());
		const double HalfW = Dist * FMath::Tan(FMath::DegreesToRadians(FovDeg / 2.0));
		const double HalfV = HalfW / Aspect;
		const FVector Aim = CamTarget + View.GetUnitAxis(EAxis::Y) * ((0.5 - ScreenX) * 2.0 * HalfW) - View.GetUnitAxis(EAxis::Z) * ((0.5 - ScreenY) * 2.0 * HalfV);
		Camera->SetActorLocationAndRotation(From, (Aim - From).Rotation());

		// Spotlight from above, a little in front; red back light behind. Sized with the framing.
		const double SpotH = FMath::Max(120.0, 1.1 * CamDist);
		const FVector SpotPos = CamTarget + Out * 0.25 * SpotH + FVector(0, 0, SpotH);
		const double SpotD = (SpotPos - CamTarget).Size();
		// Lights are only touched when they really change (each change re-sends the light).
		auto Moved = [](const USceneComponent* C, const FVector& P) { return !C->GetComponentLocation().Equals(P, 0.05); };
		auto Differs = [](double A, double B) { return FMath::Abs(A - B) > 0.005 * FMath::Max(FMath::Abs(B), 1e-3); };
		if (Moved(Spot, SpotPos))
		{
			Spot->SetWorldLocationAndRotation(SpotPos, (CamTarget - SpotPos).Rotation());
		}
		const double Cone = FMath::Clamp(FMath::RadiansToDegrees(FMath::Atan(0.42 * CamDist / SpotD)), 6.0, 40.0);
		if (Differs(Spot->OuterConeAngle, Cone))
		{
			Spot->SetOuterConeAngle(float(Cone));
			Spot->SetInnerConeAngle(float(0.55 * Cone));
		}
		if (Differs(Spot->Intensity, 220.0 * FMath::Square(SpotD / 420.0)))
		{
			Spot->SetIntensity(float(220.0 * FMath::Square(SpotD / 420.0)));
			Spot->SetAttenuationRadius(float(2.5 * SpotD));
		}
		const double BackD = 0.6 * CamDist;
		const FVector BackPos = CamTarget - Out * BackD + FVector(0, 0, 0.35 * CamDist);
		if (Moved(BackLight, BackPos))
		{
			BackLight->SetWorldLocation(BackPos);
		}
		if (Differs(BackLight->Intensity, 30.0 * FMath::Square(BackD / 260.0)))
		{
			BackLight->SetIntensity(float(30.0 * FMath::Square(BackD / 260.0)));
			BackLight->SetAttenuationRadius(float(3.5 * BackD));
		}
	}
}

void AWgpShowroom::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (!Sim || Slots.Num() == 0 || !Error.IsEmpty())
	{
		return;
	}
	FinishLoads();
	Clock += DeltaSeconds;
	Accum += FMath::Min(double(DeltaSeconds), 0.1);
	while (Accum >= Dt)
	{
		Accum -= Dt;
		if (!StepSim())
		{
			UE_LOG(LogWgp, Error, TEXT("showroom stopped: %s"), *Error);
			return;
		}
	}
	Place(Accum / Dt, DeltaSeconds);
}

void AWgpShowroom::EndPlay(const EEndPlayReason::Type Reason)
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
