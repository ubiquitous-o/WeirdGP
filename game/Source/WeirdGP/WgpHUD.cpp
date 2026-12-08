#include "WgpHUD.h"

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
	if (!Race || !Canvas || Race->GetRacers().Num() == 0)
	{
		return;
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

	// Countdown / GO / finish banner.
	if (Race->GetPhase() == EWgpRacePhase::Countdown)
	{
		Text(FString::Printf(TEXT("%d"), FMath::CeilToInt(Race->GetCountdown())), W / 2, H * 0.35, 4.0 * U, FLinearColor(1, 0.85f, 0.1f), true);
	}
	else if (Race->GetPhase() == EWgpRacePhase::Running && Race->GetRaceTime() < 1.0)
	{
		Text(TEXT("GO!"), W / 2, H * 0.35, 4.0 * U, FLinearColor(0.3f, 1, 0.4f), true);
	}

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
		Text(FString::Printf(TEXT("PROGRESS %.0f %%"), 100.0 * FMath::Max(0.0, R.Progress) / Race->GetOval().Length), X, Y, U);
		Y += Line;
		Text(FString::Printf(TEXT("COMMAND %.0f %%   SPEED %.0f %%"), 100.0 * R.Cmd.Size() / R.SpeedMax, 100.0 * R.Vel.Size() / R.SpeedMax), X, Y, U);
		Y += Line;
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
		const FString Help = R.bKeyboard
			? TEXT("Stick/Arrows: direction   RT: speed   A/Shift: boost   RS/Q E: camera   Back/Enter: respawn   Start/Esc: menu")
			: TEXT("Stick: direction   RT: speed   A: boost   RS: camera   Back: respawn   Start: menu");
		Text(Help, X, H - 34 * U, 0.75 * U, FLinearColor(1, 1, 1, 0.8f));
		return;
	}

	// Watching (stoic): standings of everyone.
	Text(FString::Printf(TEXT("STOIC   LAPS %d   TIME %s"), Race->GetTotalLaps(), *Clock(Race->GetRaceTime())), X, Y, 1.1 * U, FLinearColor(1, 0.85f, 0.1f));
	Y += Line * 1.4;
	TArray<int32> Order;
	for (int32 I = 0; I < Racers.Num(); ++I)
	{
		Order.Add(I);
	}
	Order.Sort([Race](int32 A, int32 B) { return Race->RankOf(A) < Race->RankOf(B); });
	for (int32 I : Order)
	{
		const FWgpRacer& R = Racers[I];
		const FString State = R.bFinished ? Clock(R.FinishTime) : FString::Printf(TEXT("lap %d  %.0f %%"), R.Laps + 1, 100.0 * FMath::Max(0.0, R.Progress) / Race->GetOval().Length);
		const FLinearColor C = I == Race->GetFollowIndex() ? FLinearColor(0.3f, 0.9f, 1.0f) : FLinearColor::White;
		Text(FString::Printf(TEXT("%d. %-22s %s   %.2f m/s"), Race->RankOf(I), *R.Name, *State, R.Vel.Size()), X, Y, U, C);
		Y += Line;
	}
	const FLinearColor Hint(1, 1, 1, 0.8f);
	if (Race->IsFreeCam())
	{
		Text(TEXT("FREE CAMERA   L stick / WASD: move   R stick / arrows / right-drag: look   RT,LT / E,Q: up, down   A / Shift: fast"), X, H - 58 * U, 0.75 * U, Hint);
		Text(TEXT("Y / C: follow camera   R3 / V: reset   LB/RB or Z/X: follow next   Start/Esc: menu"), X, H - 34 * U, 0.75 * U, Hint);
	}
	else
	{
		Text(TEXT("R stick / A,D: orbit   R stick up,down / R,F: tilt   L stick / W,S: zoom   R3 / V: reset"), X, H - 58 * U, 0.75 * U, Hint);
		Text(TEXT("Y / C: free camera   LB/RB or Z/X: switch machine   Start/Esc: menu"), X, H - 34 * U, 0.75 * U, Hint);
	}
}
