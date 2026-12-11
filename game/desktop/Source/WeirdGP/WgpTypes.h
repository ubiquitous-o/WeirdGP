#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

// A distributed build (itch.io) carries <project>/Runtime/: its own Python (Runtime/python),
// the lab files the sidecar needs (Runtime/lab) and Runtime/dist.txt, "Key=Value" lines that
// override settings for players (WatchOnly=True, PadLayout=Xbox). Scripts/make_dist.py makes it.
namespace WgpDist
{
	inline FString Dir() { return FPaths::ConvertRelativePathToFull(FPaths::ProjectDir() / TEXT("Runtime")); }
	inline bool Get(const TCHAR* Key, FString& Out)
	{
		static const TMap<FString, FString> Map = []() {
			TMap<FString, FString> M;
			TArray<FString> Lines;
			if (FFileHelper::LoadFileToStringArray(Lines, *(Dir() / TEXT("dist.txt"))))
			{
				for (const FString& L : Lines)
				{
					FString K, V;
					if (!L.TrimStart().StartsWith(TEXT("#")) && L.Split(TEXT("="), &K, &V))
					{
						M.Add(K.TrimStartAndEnd().ToLower(), V.TrimStartAndEnd());
					}
				}
			}
			return M;
		}();
		const FString* V = Map.Find(FString(Key).ToLower());
		if (V)
		{
			Out = *V;
		}
		return V != nullptr;
	}
	inline bool IsTrue(const TCHAR* Key)
	{
		FString V;
		return Get(Key, V) && V.ToBool();
	}
}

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
	double Mtime = 0.0;  // when the run was made (folder stamp, else policy.npz write time), unix seconds
	bool bFreePose = false;
	bool bAssistFF = false;
	FString Base;     // run folder name without the YYYYMMDD_HHMM_ stamp
	FString Command;  // policy meta "command": "drive" (forward + turn) or velocity
	FString Assist;   // policy meta "assist", e.g. "swing"
	double TrainSeconds = 0.0;  // folder stamp to the last policy write (0 if unknown)
	double LookAhead = 0.0;     // policy meta "look_ahead", seconds
	bool bSprint = false;       // trained to run straight flat out
	bool bSteer = false;        // trained to run flat out along a bending line

	bool IsArcade() const { return Mode == TEXT("arcade"); }
	/** Which kind of run this is, from the lab's naming of Base (lab session, 2026-12-09). */
	FString Kind() const
	{
		const FString& B = Base.IsEmpty() ? Run : Base;
		if (bSteer || B.StartsWith(TEXT("steer_")))
		{
			return TEXT("全開・曲がれる");
		}
		if (bSprint || B.StartsWith(TEXT("sprint_")))
		{
			return TEXT("全開・まっすぐ");
		}
		if (B.StartsWith(TEXT("ballast_")))
		{
			return TEXT("アシストなし・重り付き");
		}
		if (B.StartsWith(TEXT("drive_")) || Command == TEXT("drive"))
		{
			return TEXT("アシストなし・前進＋旋回");
		}
		if (B.StartsWith(TEXT("move_")))
		{
			return TEXT("アシストなし・姿勢自由");
		}
		if (B.StartsWith(TEXT("swing_")) || B.StartsWith(TEXT("mass_")) || B.StartsWith(TEXT("wide_")) || Assist == TEXT("swing"))
		{
			return TEXT("試し・浮いた部品だけ押す");
		}
		if (B.StartsWith(TEXT("free_")) || bFreePose)
		{
			return TEXT("試し・姿勢自由");
		}
		if (B.StartsWith(TEXT("exp_")))
		{
			return TEXT("実験");
		}
		return B.StartsWith(TEXT("ph_")) || B == Machine ? TEXT("本番") : TEXT("その他");
	}
	static FWgpEntry FromJson(const TSharedPtr<FJsonObject>& J);
};

/** Names for the screen: big English name and the Japanese one, from the machine id. */
struct FWgpDisplayName
{
	FString En;
	FString Ja;
	FString Nick;  // ring name style epithet, shown on the select screen (empty: the run's kind)
};

inline FWgpDisplayName WgpDisplayName(const FString& Machine)
{
	static const TMap<FString, FWgpDisplayName> Known = {
		{TEXT("ph_laptop"), {TEXT("LAPTOP"), TEXT("ラップトップ"), TEXT("折りたたみの頭脳派")}},
		{TEXT("ph_ladder"), {TEXT("LADDER"), TEXT("脚立"), TEXT("ラダーマッチの申し子")}},
		{TEXT("ph_cabinet"), {TEXT("CABINET"), TEXT("キャビネット"), TEXT("歩く鉄壁")}},
		{TEXT("ph_stapler"), {TEXT("STAPLER"), TEXT("ホッチキス"), TEXT("綴じ込みの狂犬")}},
		{TEXT("garage_stapler"), {TEXT("STAPLER G"), TEXT("ホッチキス（ガレージ）"), TEXT("ガレージ育ちの綴じ込み屋")}},
		{TEXT("ph_desk"), {TEXT("DESK"), TEXT("事務机"), TEXT("デスクワークの帝王")}},
		{TEXT("ph_toolchest"), {TEXT("TOOL CHEST"), TEXT("工具チェスト"), TEXT("凶器持ち込みの巨漢")}},
		{TEXT("ph_stove"), {TEXT("STOVE"), TEXT("電気コンロ"), TEXT("灼熱の鉄板魔人")}},
		{TEXT("ph_patio"), {TEXT("PATIO SET"), TEXT("ガーデンチェア"), TEXT("庭先のタッグチーム")}},
		{TEXT("ph_toolbox"), {TEXT("TOOLBOX"), TEXT("工具箱"), TEXT("ガテン系の暴れ箱")}},
		{TEXT("ph_vice"), {TEXT("VICE"), TEXT("万力"), TEXT("締め技の鬼")}},
		{TEXT("ph_register"), {TEXT("REGISTER"), TEXT("レジスター"), TEXT("チャリンと鳴る守銭奴")}},
		{TEXT("ph_lighter"), {TEXT("LIGHTER"), TEXT("ライター"), TEXT("火付け役の小悪魔")}},
		{TEXT("ph_microscope"), {TEXT("MICROSCOPE"), TEXT("顕微鏡"), TEXT("千倍の眼力")}},
		{TEXT("ph_binoculars"), {TEXT("BINOCULARS"), TEXT("双眼鏡"), TEXT("双眼の狙撃手")}},
		{TEXT("ph_wrench"), {TEXT("WRENCH"), TEXT("モンキーレンチ"), TEXT("関節締めの名工")}},
		{TEXT("ph_pliers"), {TEXT("PLIERS"), TEXT("ペンチ"), TEXT("噛みつき魔")}},
		{TEXT("ph_tgpliers"), {TEXT("GROOVE PLIERS"), TEXT("プライヤー"), TEXT("万能アゴの喧嘩屋")}},
		{TEXT("sf_ender3"), {TEXT("3D PRINTER"), TEXT("3Dプリンター"), TEXT("一層ずつ這い上がる男")}},
		{TEXT("sf_form3"), {TEXT("FORM 3"), TEXT("光造形プリンター"), TEXT("紫外線の申し子")}},
		{TEXT("sf_scissors"), {TEXT("SCISSORS"), TEXT("ハサミ"), TEXT("ハサミ固めの切り裂き魔")}},
		{TEXT("sf_turntable"), {TEXT("TURNTABLE"), TEXT("ターンテーブル"), TEXT("回転地獄のDJ")}},
	};
	if (const FWgpDisplayName* N = Known.Find(Machine))
	{
		return *N;
	}
	FString En = Machine;
	int32 Us;
	if (En.FindChar(TEXT('_'), Us) && Us <= 6)
	{
		En.RightChopInline(Us + 1);
	}
	En.ReplaceInline(TEXT("_"), TEXT(" "));
	return {En.ToUpper(), Machine, FString()};
}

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
	bool bStraight = false;  // straight to a goal instead of laps on the oval
	bool bCircuit = false;   // laps of the winding circuit instead of the oval
	bool bDemo = false;      // the title's attract run: no intro, countdown or HUD, never finishes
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

/** Most machines in one race (stoic entries, or players + NPCs in arcade). */
inline constexpr int32 WgpMaxRacers = 12;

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
