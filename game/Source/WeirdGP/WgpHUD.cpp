#include "WgpHUD.h"

#include "WgpInput.h"

#include "WgpGameMode.h"
#include "WgpRace.h"
#include "CanvasItem.h"
#include "Engine/Canvas.h"
#include "Engine/Engine.h"
#include "Engine/Font.h"
#include "Engine/GameInstance.h"
#include "Engine/LocalPlayer.h"
#include "GameFramework/PlayerController.h"

namespace
{
	FString Clock(double T)
	{
		const int32 M = int32(T / 60.0);
		return FString::Printf(TEXT("%d:%05.2f"), M, T - M * 60.0);
	}
}

void AWgpHUD::Text(const FString& S, double X, double Y, double Scale, FLinearColor Color, bool bCenter)
{
	UFont* Font = GEngine->GetLargeFont();
	FCanvasTextItem Item(FVector2D(X, Y), FText::FromString(S), Font, Color);
	Item.Scale = FVector2D(Scale, Scale);
	Item.EnableShadow(FLinearColor(0, 0, 0, 0.8f));
	Item.bCentreX = bCenter;
	Canvas->DrawItem(Item);
}

void AWgpHUD::DrawHUD()
{
	Super::DrawHUD();
	const AWgpGameMode* GM = GetWorld()->GetAuthGameMode<AWgpGameMode>();
	const AWgpRace* Race = GM ? GM->GetRace() : nullptr;
	if (!Race || !Canvas || Race->GetRacers().Num() == 0 || Race->IsIntro())
	{
		return;  // the intro is all camera and plates (SWgpRaceOverlay)
	}
	const double W = Canvas->ClipX, H = Canvas->ClipY;
	const double U = FMath::Clamp(H / 720.0, 0.6, 2.0);  // scale with the viewport height
	const TArray<FWgpRacer>& Racers = Race->GetRacers();
	const FWgpRaceSetup& Setup = Race->GetSetup();

	int32 PlayerIndex = 0;
	if (PlayerOwner && PlayerOwner->GetLocalPlayer())
	{
		PlayerIndex = GetGameInstance()->GetLocalPlayers().IndexOfByKey(PlayerOwner->GetLocalPlayer());
	}

	// Countdown and GO are drawn by SWgpRaceOverlay.
	const double X = 24 * U;
	double Y = 20 * U;
	const double Line = 26 * U;
	if (Setup.NumHumans > 0)
	{
		const int32 RI = Race->RacerForPlayer(PlayerIndex);
		if (!Racers.IsValidIndex(RI))
		{
			return;
		}
		const FWgpRacer& R = Racers[RI];
		Text(R.Name, X, Y, 1.2 * U, FLinearColor(1, 0.85f, 0.1f));
		Y += Line * 1.3;
		Text(FString::Printf(TEXT("LAP  %d / %d"), FMath::Min(R.Laps + 1, Race->GetTotalLaps()), Race->GetTotalLaps()), X, Y, U);
		Y += Line;
		Text(FString::Printf(TEXT("POS  %d / %d"), Race->RankOf(RI), Racers.Num()), X, Y, U);
		Y += Line;
		Text(FString::Printf(TEXT("TIME %s"), *Clock(R.bFinished ? R.FinishTime : Race->GetRaceTime())), X, Y, U);
		Y += Line;
		double Best = 0.0;
		for (double T : R.LapTimes)
		{
			Best = Best == 0.0 ? T : FMath::Min(Best, T);
		}
		Text(FString::Printf(TEXT("LAP  %s   BEST %s"), *Clock(R.bFinished ? 0.0 : Race->GetRaceTime() - R.LapStart), Best > 0 ? *Clock(Best) : TEXT("-")), X, Y, U);
		Y += Line;
		if (WgpDebug::IsOn())
		{
			Text(FString::Printf(TEXT("PROGRESS %.0f %%"), 100.0 * FMath::Max(0.0, R.Progress) / Race->GetOval().Length), X, Y, U);
			Y += Line;
			Text(FString::Printf(TEXT("COMMAND %.0f %%   SPEED %.0f %%"), 100.0 * R.Cmd.Size() / R.SpeedMax, 100.0 * R.Vel.Size() / R.SpeedMax), X, Y, U);
			Y += Line;
		}
		if (R.bFinished)
		{
			Text(TEXT("FINISH"), W / 2, H * 0.35, 3.0 * U, FLinearColor(0.3f, 1, 0.4f), true);
		}
		if (R.Dev > Race->GetOval().HalfWidth)
		{
			Text(TEXT("OFF COURSE"), W / 2, H * 0.55, 1.6 * U, FLinearColor(1, 0.3f, 0.2f), true);
		}
		if (R.Pads.Num() == 0 && !R.bKeyboard)
		{
			Text(TEXT("NO GAMEPAD FOR THIS PLAYER"), W / 2, H * 0.62, 1.2 * U, FLinearColor(1, 0.3f, 0.2f), true);
		}
		const bool bNin = WgpButtons::IsNintendo();
		const TCHAR* Rt = bNin ? TEXT("ZR") : TEXT("RT");
		const TCHAR* Bk = bNin ? TEXT("-") : TEXT("Back");
		const TCHAR* St = bNin ? TEXT("+") : TEXT("Start");
		const FString Help = R.bKeyboard
			? FString::Printf(TEXT("Stick/Arrows: direction   %s: speed   A/Shift: boost   RS/Q E: camera   %s/Enter: respawn   %s/Esc: menu   F11: fullscreen"), Rt, Bk, St)
			: FString::Printf(TEXT("Stick: direction   %s: speed   A: boost   RS: camera   %s: respawn   %s: menu"), Rt, Bk, St);
		if (WgpDebug::IsOn())
		{
			Text(Help, X, H - 34 * U, 0.75 * U, FLinearColor(1, 1, 1, 0.8f));
		}
		return;
	}

	// Watching (stoic): standings are drawn by SWgpRaceOverlay; only the camera keys here,
	// with debug drawing on (F3 / left-stick click).
	if (!WgpDebug::IsOn())
	{
		return;
	}
	const FLinearColor Hint(1, 1, 1, 0.8f);
	// Button names as printed on the pad (WgpButtons): a Nintendo-layout pad says L / R, +.
	const bool bN = WgpButtons::IsNintendo();
	const TCHAR* LR = bN ? TEXT("L/R") : TEXT("LB/RB");
	const TCHAR* Start = bN ? TEXT("+") : TEXT("Start");
	const TCHAR* RTLT = bN ? TEXT("ZR,ZL") : TEXT("RT,LT");
	if (Race->IsFreeCam())
	{
		Text(FString::Printf(TEXT("FREE CAMERA   L stick / WASD: move   R stick / arrows / right-drag: look   %s / E,Q: up, down   A / Shift: fast"), RTLT), X, H - 58 * U, 0.75 * U, Hint);
		Text(FString::Printf(TEXT("Y / C: follow camera   R stick click / V: reset   D-pad <> / %s or Z/X: follow next   %s / Esc: menu   F11: fullscreen"), LR, Start), X, H - 34 * U, 0.75 * U, Hint);
	}
	else
	{
		Text(TEXT("R stick / A,D: orbit   R stick up,down / R,F: tilt   L stick / W,S: zoom   R stick click / V: reset"), X, H - 58 * U, 0.75 * U, Hint);
		Text(FString::Printf(TEXT("Y / C: free camera   D-pad <> / %s or Z/X: switch machine   %s / Esc: menu   F11: fullscreen"), LR, Start), X, H - 34 * U, 0.75 * U, Hint);
	}
}
