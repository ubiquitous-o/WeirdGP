#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"

// MuJoCo (metres, z up, right-handed, quaternion w x y z) <-> Unreal (cm, z up, left-handed).
// Unreal's frame is MuJoCo's mirrored in y, so positions flip y and rotations flip x and z.
namespace WgpCoords
{
	constexpr double CmPerM = 100.0;
	inline FVector Pos(double X, double Y, double Z) { return FVector(X * CmPerM, -Y * CmPerM, Z * CmPerM); }
	inline FVector Pos(const FVector2D& P, double Z = 0.0) { return Pos(P.X, P.Y, Z); }
	inline FVector Dir(double X, double Y, double Z) { return FVector(X, -Y, Z); }
	inline FQuat Rot(double W, double X, double Y, double Z) { return FQuat(-X, Y, -Z, W); }
	// Camera azimuth in MuJoCo degrees (counter-clockwise from +x) -> Unreal yaw.
	inline double Yaw(double AzimuthDeg) { return -AzimuthDeg; }
}

enum class EWgpMode : uint8
{
	ArcadeSingle,
	ArcadeMulti,
	Stoic,
};

/** One drivable policy, as wgp_server "list" reports it (runs/<run>/policy.npz). */
struct FWgpEntry
{
	FString Run;
	FString Machine;
	FString Mode;  // "arcade" or "stoic"
	FString Class;
	FString Note;
	FString Glb;
	double SpeedMax = 0.0;
	double BodyLength = 0.0;
	int32 Joints = 0;
	int32 Iters = 0;
	double Mtime = 0.0;  // policy.npz write time, unix seconds
	bool bFreePose = false;
	bool bAssistFF = false;

	bool IsArcade() const { return Mode == TEXT("arcade"); }
	/** Which kind of run this is, from the lab's naming (runs/<machine> = main, exp_ / free_ = trials). */
	FString Kind() const
	{
		if (Run.StartsWith(TEXT("free_")) || bFreePose)
		{
			return TEXT("試し・姿勢自由");
		}
		if (Run.StartsWith(TEXT("exp_")))
		{
			return TEXT("実験");
		}
		return Run == Machine ? TEXT("本番") : TEXT("その他");
	}
	static FWgpEntry FromJson(const TSharedPtr<FJsonObject>& J);
};

struct FWgpRacerSetup
{
	FWgpEntry Entry;
	bool bHuman = false;
	int32 PlayerIndex = -1;  // local player (split-screen slot) for humans
};

struct FWgpRaceSetup
{
	EWgpMode Mode = EWgpMode::ArcadeSingle;
	TArray<FWgpRacerSetup> Racers;
	int32 NumHumans = 0;
};

/**
 * NPC opponents for an arcade race: the machines closest in size to the players' first
 * (the course is sized for the biggest entrant, design.md 3.4 classes), the players' own
 * machines last, repeating when there are not enough.
 */
inline TArray<FWgpEntry> WgpPickNpcs(const TArray<FWgpEntry>& Pool, const TArray<FWgpEntry>& Players, int32 Count)
{
	TArray<FWgpEntry> Sorted = Pool;
	const double Ref = Players.Num() > 0 ? FMath::Max(Players[0].BodyLength, 1e-3) : 1.0;
	auto Key = [&Players, Ref](const FWgpEntry& E) {
		const bool bTaken = Players.ContainsByPredicate([&E](const FWgpEntry& P) { return P.Machine == E.Machine; });
		return (bTaken ? 100.0 : 0.0) + FMath::Abs(FMath::Loge(FMath::Max(E.BodyLength, 1e-3) / Ref));
	};
	Sorted.Sort([&Key](const FWgpEntry& A, const FWgpEntry& B) { return Key(A) < Key(B); });
	TArray<FWgpEntry> Out;
	for (int32 I = 0; I < Count && Sorted.Num() > 0; ++I)
	{
		Out.Add(Sorted[I % Sorted.Num()]);
	}
	return Out;
}

/** Result line for the results screen. */
struct FWgpResult
{
	FString Name;
	bool bHuman = false;
	int32 PlayerIndex = -1;
	bool bFinished = false;
	double Time = 0.0;
	double BestLap = 0.0;
	int32 Laps = 0;
};
