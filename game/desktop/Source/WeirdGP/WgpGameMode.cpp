#include "WgpGameMode.h"

#include "SWgpMenu.h"
#include "SWgpRaceOverlay.h"
#include "WgpShowroom.h"
#include "WeirdGP.h"
#include "WgpHUD.h"
#include "WgpAudio.h"
#include "WgpInput.h"
#include "WgpRace.h"
#include "WgpSimSubsystem.h"
#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Components/AudioComponent.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/SkyAtmosphereComponent.h"
#include "Components/SkyLightComponent.h"
#include "Engine/DirectionalLight.h"
#include "Engine/GameViewportClient.h"
#include "Engine/LocalPlayer.h"
#include "Engine/SkyLight.h"
#include "Engine/World.h"
#include "Framework/Application/SlateApplication.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/GameplayStatics.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/Paths.h"
#include "Sound/SoundWave.h"
#include "TimerManager.h"
#include "UnrealClient.h"
#include "Widgets/SWeakWidget.h"

#if PLATFORM_WINDOWS
#include "Windows/AllowWindowsPlatformTypes.h"
#include <imm.h>
#include "Windows/HideWindowsPlatformTypes.h"
#pragma comment(lib, "imm32.lib")
#endif

namespace
{
	// The game has no text entry, and with a Japanese (or other) IME switched on the letter
	// keys go to the IME instead of the game (C, Z, X, WASD... do nothing; arrows and Enter
	// still work). Detach the IME from the game window. Not in the editor (PIE shares its window).
	void DisableIme()
	{
#if PLATFORM_WINDOWS
		if (GIsEditor || !GEngine || !GEngine->GameViewport)
		{
			UE_LOG(LogWgp, Display, TEXT("ime: left alone (editor or no viewport)"));
			return;
		}
		const TSharedPtr<SWindow> Win = GEngine->GameViewport->GetWindow();
		const TSharedPtr<FGenericWindow> Native = Win.IsValid() ? Win->GetNativeWindow() : nullptr;
		if (HWND Hwnd = Native.IsValid() ? static_cast<HWND>(Native->GetOSWindowHandle()) : nullptr)
		{
			const bool bOk = ::ImmAssociateContextEx(Hwnd, nullptr, IACE_CHILDREN) != 0;
			::ImmAssociateContext(Hwnd, nullptr);
			UE_LOG(LogWgp, Display, TEXT("ime: detached from the game window (%s)"), bOk ? TEXT("ok") : TEXT("failed"));
		}
		else
		{
			UE_LOG(LogWgp, Display, TEXT("ime: no game window"));
		}
#endif
	}
}

namespace
{
	// -WgpAutoFollowAt=<s>: when the watch autotest takes watch_follow (later = into the race).
	double AutoFollowAt()
	{
		double At = 5.0;
		FParse::Value(FCommandLine::Get(), TEXT("WgpAutoFollowAt="), At);
		return At;
	}
}

AWgpGameMode::AWgpGameMode()
{
	DefaultPawnClass = nullptr;
	HUDClass = AWgpHUD::StaticClass();
}

void AWgpGameMode::BeginPlay()
{
	Super::BeginPlay();
	WgpFullscreen::Install();
	// The game window is not up yet here: a moment later.
	FTimerHandle ImeTimer;
	GetWorldTimerManager().SetTimer(ImeTimer, FTimerDelegate::CreateLambda([]() { DisableIme(); }), 1.0f, false);
	SpawnEnvironment();
	ShowMenu();
	PlayBgm(EBgm::Menu);
	if (FParse::Value(FCommandLine::Get(), TEXT("WgpAutoTest="), AutoRun))
	{
		FParse::Value(FCommandLine::Get(), TEXT("WgpAutoNpc="), AutoNpcs);
		FParse::Value(FCommandLine::Get(), TEXT("WgpAutoFullscreen="), AutoFsEvery);
		UE_LOG(LogWgp, Display, TEXT("autotest: run=%s npcs=%d"), *AutoRun, AutoNpcs);
		GetWorldTimerManager().SetTimer(AutoTimer, this, &AWgpGameMode::AutoStep, 0.5f, true);
	}
}

void AWgpGameMode::AutoShot(const FString& Name)
{
	const FString File = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("Screenshots") / FString::Printf(TEXT("WgpAuto_%s.png"), *Name));
	FScreenshotRequest::RequestScreenshot(File, true, false);
	UE_LOG(LogWgp, Display, TEXT("autotest: screenshot %s"), *File);
}

void AWgpGameMode::AutoStep()
{
	const double Now = GetWorld()->GetTimeSeconds();
	const double InStage = Now - AutoStageTime;
	auto Next = [this, Now]() { ++AutoStage; AutoStageTime = Now; };
	auto Quit = [this](const TCHAR* Why) {
		UE_LOG(LogWgp, Display, TEXT("autotest: end (%s)"), Why);
		GetWorldTimerManager().ClearTimer(AutoTimer);
		UKismetSystemLibrary::QuitGame(this, UGameplayStatics::GetPlayerController(this, 0), EQuitPreference::Quit, false);
	};
	if (Now > 600.0)
	{
		Quit(TEXT("timeout"));
		return;
	}
	// -WgpAutoFullscreen=<s>: every <s> seconds press F11 (through Slate, as a real key) and,
	// a second later, log the window and take a shot; works alongside any run.
	if (AutoFsEvery > 0.0)
	{
		if (AutoFsShotAt > 0.0 && Now >= AutoFsShotAt)
		{
			AutoFsShotAt = 0.0;
			UE_LOG(LogWgp, Display, TEXT("autotest: fullscreen %d stage=%d: %s"), AutoFsCount, AutoStage, *WgpFullscreen::Describe());
			AutoShot(FString::Printf(TEXT("fs_%d_%s"), AutoFsCount, WgpFullscreen::IsOn() ? TEXT("full") : TEXT("window")));
		}
		else if (Now >= AutoFsEvery * (AutoFsCount + 1))
		{
			++AutoFsCount;
			FSlateApplication& App = FSlateApplication::Get();
			App.ProcessKeyDownEvent(FKeyEvent(WgpFullscreen::Key(), FModifierKeysState(), 0, false, 0, 0));
			App.ProcessKeyUpEvent(FKeyEvent(WgpFullscreen::Key(), FModifierKeysState(), 0, false, 0, 0));
			AutoFsShotAt = Now + 1.0;
		}
	}
	UWgpSimSubsystem* Sim = GetGameInstance()->GetSubsystem<UWgpSimSubsystem>();
	switch (AutoStage)
	{
	case 0:  // title screen with the sidecar connected
		if (Sim && Sim->EnsureConnected() && InStage > 2.0 && (!Menu || Menu->IsTitleSettled() || InStage > 15.0))
		{
			// Gamepad check: the first button must hold focus, and d-pad down / up must move it.
			FSlateApplication& App = FSlateApplication::Get();
			auto Describe = [this, &App]() {
				const TSharedPtr<SWidget> W = App.GetUserFocusedWidget(0);
				const TSharedPtr<SWidget> First = Menu ? Menu->GetFirstFocus() : nullptr;
				return FString::Printf(TEXT("%s first=%s"), W.IsValid() ? *W->GetTypeAsString() : TEXT("none"), W.IsValid() && W == First ? TEXT("yes") : TEXT("no"));
			};
			auto Press = [&App](const FKey& K) {
				App.ProcessKeyDownEvent(FKeyEvent(K, FModifierKeysState(), 0, false, 0, 0));
				App.ProcessKeyUpEvent(FKeyEvent(K, FModifierKeysState(), 0, false, 0, 0));
			};
			UE_LOG(LogWgp, Display, TEXT("autotest: pad focus start: %s"), *Describe());
			Press(EKeys::Gamepad_DPad_Down);
			UE_LOG(LogWgp, Display, TEXT("autotest: pad focus after down: %s"), *Describe());
			Press(EKeys::Gamepad_DPad_Up);
			UE_LOG(LogWgp, Display, TEXT("autotest: pad focus after up: %s"), *Describe());
			AutoShot(TEXT("menu"));
			Next();
			if (AutoRun == TEXT("watch"))
			{
				AutoStage = 200;  // watching-camera check (stoic camera), no menu walk
			}
			if (AutoRun == TEXT("select"))
			{
				AutoStage = 300;  // machine select (stoic) -> race start -> watching
			}
			if (AutoRun == TEXT("menu"))
			{
				// Menu-only check: open the machine list with the pad (A) and walk to its end.
				AutoStage = 100;
				Press(WgpButtons::A());  // the pad's A, as the layout maps it
			}
		}
		break;
	case 200:  // all-NPC race (the stoic camera path) with scripted camera input
	{
		if (InStage < 1.0)
		{
			break;
		}
		TArray<FWgpEntry> Entries;
		FString Err;
		if (!Sim->ListEntries(Entries, Err))
		{
			Quit(TEXT("list failed"));
			return;
		}
		FWgpRaceSetup Setup;
		Setup.Mode = EWgpMode::Stoic;
		Setup.bStraight = FParse::Param(FCommandLine::Get(), TEXT("WgpAutoStraight"));
		Setup.bCircuit = !Setup.bStraight && FParse::Param(FCommandLine::Get(), TEXT("WgpAutoCircuit"));
		FString Names;
		if (FParse::Value(FCommandLine::Get(), TEXT("WgpAutoWatch="), Names, false))
		{
			// Runs by name (without the date stamp: the newest of that name).
			Entries.Sort([](const FWgpEntry& A, const FWgpEntry& B) { return A.Mtime > B.Mtime; });
			TArray<FString> Want;
			Names.ParseIntoArray(Want, TEXT(","));
			for (const FString& W : Want)
			{
				if (const FWgpEntry* E = Entries.FindByPredicate([&W](const FWgpEntry& X) { return X.Run == W || X.Base == W; }))
				{
					Setup.Racers.AddDefaulted_GetRef().Entry = *E;
				}
			}
		}
		else
		{
			Entries.RemoveAll([](const FWgpEntry& E) { return !E.IsArcade(); });
			TSet<FString> Seen;
			for (const FWgpEntry& E : Entries)
			{
				if (!Seen.Contains(E.Machine) && Setup.Racers.Num() < 3 && E.BodyLength < 1.0)
				{
					Seen.Add(E.Machine);
					Setup.Racers.AddDefaulted_GetRef().Entry = E;
				}
			}
		}
		StartRace(Setup);
		if (!Race)
		{
			Quit(TEXT("race did not start"));
			return;
		}
		Next();
		break;
	}
	case 201:
	case 203:
	case 205:
		// Each entry intro shot, twice (a third in and two thirds in), when the intro plays
		// (no -WgpNoIntro): watch_introN_a / _b.
		if (AutoStage == 201 && Race && Race->IsIntro() && Race->GetIntroIndex() != INDEX_NONE)
		{
			static int32 LastShot = 0;
			static double ShotAt = 0.0;
			static int32 Taken = 0;
			const int32 Shot = Race->GetIntroShotNumber();
			if (Shot != LastShot)
			{
				LastShot = Shot;
				ShotAt = InStage;
				Taken = 0;
			}
			if (Taken < 2 && InStage - ShotAt > (Taken == 0 ? 0.9 : 1.8))
			{
				AutoShot(*FString::Printf(TEXT("watch_intro%d_%s"), Shot, Taken == 0 ? TEXT("a") : TEXT("b")));
				++Taken;
			}
		}
		// The grid shot as the countdown runs (after the entry intro), once.
		if (AutoStage == 201 && Race && AutoSub == 0 && Race->GetPhase() == EWgpRacePhase::Countdown && !Race->IsIntro() && Race->GetCountdown() < 2.6)
		{
			AutoShot(TEXT("watch_count"));
			AutoSub = 1;
		}
		if (Race && InStage > (AutoStage == 201 ? AutoFollowAt() : 1.5))
		{
			const FTransform T = Race->GetWatchCameraTransform();
			const TCHAR* Shot = AutoStage == 201 ? TEXT("watch_follow") : AutoStage == 203 ? TEXT("watch_orbit") : TEXT("watch_free");
			UE_LOG(LogWgp, Display, TEXT("autotest: %s free=%d cam=%s rot=%s"), Shot, Race->IsFreeCam() ? 1 : 0, *T.GetLocation().ToString(), *T.Rotator().ToString());
			AutoShot(Shot);
			Race->DebugPad = FWgpPad();
			if (AutoStage == 201)
			{
				Race->DebugPad.CamX = 1.0;     // orbit for 1.5 s (~180 deg)
				Race->DebugPad.Move.Y = -1.0;  // and zoom out
			}
			else if (AutoStage == 203)
			{
				// To the free camera, then fly forward and up. -WgpAutoKeys: with the keyboard's C
				// as a real key through Slate (released at stage 204), not the scripted pad.
				if (FParse::Param(FCommandLine::Get(), TEXT("WgpAutoKeys")))
				{
					FSlateApplication::Get().ProcessKeyDownEvent(FKeyEvent(EKeys::C, FModifierKeysState(), 0, false, 'C', 'C'));
				}
				else
				{
					Race->DebugPad.bCamMode = true;
				}
			}
			Next();
		}
		break;
	case 202:
		Next();
		break;
	case 204:
		if (Race && InStage > 0.2)
		{
			if (FParse::Param(FCommandLine::Get(), TEXT("WgpAutoKeys")))
			{
				FSlateApplication::Get().ProcessKeyUpEvent(FKeyEvent(EKeys::C, FModifierKeysState(), 0, false, 'C', 'C'));
				UE_LOG(LogWgp, Display, TEXT("autotest: key C -> free=%d"), Race->IsFreeCam() ? 1 : 0);
			}
			Race->DebugPad = FWgpPad();
			Race->DebugPad.Move.Y = 1.0;
			Race->DebugPad.Speed = 1.0;
			Next();
		}
		break;
	case 206:
	{
		double Secs = 0.0;  // -WgpAutoWatchSecs=<s>: keep the race going this long
		FParse::Value(FCommandLine::Get(), TEXT("WgpAutoWatchSecs="), Secs);
		// -WgpAutoTrackTour=<n>: before the end, n close-ups of the road evenly round the lap
		// (WgpAuto_track_<k>.png), each held 0.8 s so the exposure settles before the shot.
		int32 Tour = 0;
		if (Race && Secs > 2.0 && MenuCamera && FParse::Value(FCommandLine::Get(), TEXT("WgpAutoTrackTour="), Tour) && Tour > 0)
		{
			const double T0 = Secs - 2.0 - 0.8 * Tour, Tn = Race->GetRaceTime() - T0;
			const int32 K = FMath::FloorToInt(Tn / 0.8);
			if (Tn >= 0.0 && K < Tour)
			{
				const FWgpOval& Ov = Race->GetOval();
				const double S = (K + 0.5) / Tour * Ov.Length, Hm = 1.2 * Ov.HalfWidth + 0.5;
				const FVector2D P = Ov.Point(S), T = Ov.Tangent(S);
				const FVector Eye = WgpCoords::Pos(P - T * 0.9 * Hm, Hm);
				MenuCamera->SetActorLocationAndRotation(Eye, (WgpCoords::Pos(P + T * 0.6 * Hm, 0.0) - Eye).Rotation());
				if (APlayerController* PC = UGameplayStatics::GetPlayerController(this, 0))
				{
					PC->SetViewTarget(MenuCamera);
				}
				if (Tn - K * 0.8 > 0.6 && AutoTourDone < K)
				{
					AutoShot(FString::Printf(TEXT("track_%d"), K));
					AutoTourDone = K;
				}
			}
		}
		// -WgpAutoAerial: the last 2 s (and the watch_end shot) from high above the course.
		if (Race && Secs > 2.0 && Race->GetRaceTime() >= Secs - 2.0 && MenuCamera && FParse::Param(FCommandLine::Get(), TEXT("WgpAutoAerial")))
		{
			const FVector2D Ex = Race->GetOval().Extent() + FVector2D(5.0 * Race->GetOval().HalfWidth);
			double Near = 1.25;  // -WgpAutoAerialScale=<k>: smaller = closer over the course
			FParse::Value(FCommandLine::Get(), TEXT("WgpAutoAerialScale="), Near);
			const double H = Near * FMath::Max(Ex.X, Ex.Y * 16.0 / 9.0) * WgpCoords::CmPerM;
			MenuCamera->SetActorLocationAndRotation(FVector(0.0, -0.75 * H, 0.95 * H), FRotator(-52.0, 90.0, 0.0));
			// -WgpAutoTrackShot=<fraction of the lap>: instead, close over the road there, looking
			// down along it (to check the road surface).
			double At = -1.0;
			if (FParse::Value(FCommandLine::Get(), TEXT("WgpAutoTrackShot="), At) && At >= 0.0)
			{
				const FWgpOval& Ov = Race->GetOval();
				const double S = At * Ov.Length, Hm = 1.2 * Ov.HalfWidth + 0.5;
				const FVector2D P = Ov.Point(S), T = Ov.Tangent(S);
				const FVector Eye = WgpCoords::Pos(P - T * 0.9 * Hm, Hm);
				const FVector Target = WgpCoords::Pos(P + T * 0.6 * Hm, 0.0);
				MenuCamera->SetActorLocationAndRotation(Eye, (Target - Eye).Rotation());
			}
			if (APlayerController* PC = UGameplayStatics::GetPlayerController(this, 0))
			{
				PC->SetViewTarget(MenuCamera);
			}
		}
		// The FINISH banner shortly after the first machine is in, and the results once all are.
		if (Race && AutoSub == 0 && Race->GetRacers().ContainsByPredicate([](const FWgpRacer& X) { return X.bFinished; }))
		{
			AutoSub = 1;
			AutoMark = InStage;
		}
		else if (Race && AutoSub == 1 && InStage > AutoMark + 0.6)
		{
			AutoShot(TEXT("finish"));
			AutoSub = 2;
		}
		if (Race && Race->GetPhase() == EWgpRacePhase::Done && AutoSub < 3)
		{
			AutoSub = 3;
			AutoMark = InStage;
			break;
		}
		if (AutoSub == 3 && InStage < AutoMark + 2.0)
		{
			break;
		}
		if (AutoSub == 3)
		{
			AutoShot(TEXT("results"));
			AutoSub = 4;  // quit on the next step, after the shot is written
			break;
		}
		if (InStage > 1.0 && (!Race || Race->GetRaceTime() >= Secs || Race->GetPhase() == EWgpRacePhase::Done))
		{
			if (Secs > 0.0)
			{
				AutoShot(TEXT("watch_end"));
			}
			if (Race)
			{
				UE_LOG(LogWgp, Display, TEXT("autotest: course %s length=%.2f m, race time %.1f s"), Race->GetOval().bStraight ? TEXT("straight") : Race->GetOval().bCircuit ? TEXT("circuit") : TEXT("oval"), Race->GetOval().Length, Race->GetRaceTime());
				for (const FWgpRacer& R : Race->GetRacers())
				{
					UE_LOG(LogWgp, Display, TEXT("autotest: racer %s (%s) laps=%d progress=%.2f m finished=%d time=%.2f dev=%.2f up=%.2f respawns=%d"), *R.Name, *R.Setup.Entry.Base,
						R.Laps, R.Progress, R.bFinished ? 1 : 0, R.FinishTime, R.Dev, R.Up, R.Respawns);
				}
			}
			Quit(TEXT("watch done"));
		}
		break;
	}
	case 300:
		if (InStage > 0.5 && Menu)
		{
			Menu->ShowSelect(true);
			Next();
		}
		break;
	case 301:
		// The stage opens at once and the meshes arrive in the background: shoot the first
		// frame, then wait for every machine (logged with the time it took). Keys are pressed
		// a moment after each shot (a shot is taken at the end of the frame).
		if (InStage > 0.3 && Showroom && AutoSub == 0)
		{
			AutoShot(TEXT("select_loading"));
			AutoSub = 1;
		}
		if (Showroom && (Showroom->GetLoaded() == Showroom->GetSlots().Num() || InStage > 30.0) && InStage > 3.0 && AutoSub == 1)
		{
			UE_LOG(LogWgp, Display, TEXT("autotest: showroom loaded %d / %d after %.1f s"), Showroom->GetLoaded(), Showroom->GetSlots().Num(), InStage);
			AutoShot(TEXT("select_1"));  // the smallest machine
			AutoSub = 2;
			AutoStageTime = Now;
		}
		else if (AutoSub == 2 && InStage > 0.3)
		{
			AutoSub = 0;
			Menu->PressForTest(EKeys::Left);  // smallest -> biggest (wraps)
			Next();
		}
		break;
	case 302:
		if (InStage > 2.0 && AutoSub == 0)
		{
			AutoShot(TEXT("select_big"));
			AutoSub = 1;
		}
		else if (AutoSub == 1 && InStage > 2.3)
		{
			Menu->PressForTest(EKeys::Right);
			Menu->PressForTest(EKeys::Right);
			Menu->PressForTest(EKeys::Right);
			AutoSub = 2;
			AutoStageTime = Now;
		}
		else if (AutoSub == 2 && InStage > 2.0)
		{
			AutoShot(TEXT("select_2"));
			AutoSub = 3;
		}
		else if (AutoSub == 3 && InStage > 2.3)
		{
			AutoSub = 0;
			Menu->PressForTest(WgpButtons::A());  // the pad's A (by printed letter) enters it
			Next();
		}
		break;
	case 303:
		if (InStage > 0.4)
		{
			AutoShot(TEXT("select_emote"));
			Next();
		}
		break;
	case 304:
		if (InStage > 1.5)
		{
			Menu->PressForTest(EKeys::Right);
			Menu->PressForTest(EKeys::Enter);
			Next();
		}
		break;
	case 305:
		if (InStage > 1.0)
		{
			for (int32 K = 0; K < 4; ++K)
			{
				Menu->PressForTest(EKeys::Left);
			}
			Menu->PressForTest(EKeys::Enter);
			Next();
		}
		break;
	case 306:
		if (InStage > 1.5)
		{
			Menu->PressForTest(EKeys::Up);
			Next();
		}
		break;
	case 307:
		// -WgpAutoSelectMany: clear what is picked (shoot it empty), then fill the grid with ten
		// more machines (one every 0.8 s) and shoot the entry list; the race runs with them.
		if (FParse::Param(FCommandLine::Get(), TEXT("WgpAutoSelectMany")) && AutoSub < 100)
		{
			if (AutoSub == 0 && InStage > 1.0)
			{
				Menu->PressForTest(EKeys::R);
				AutoSub = 1;
			}
			else if (AutoSub == 1 && InStage > 1.6)
			{
				AutoShot(TEXT("select_clear"));
				AutoSub = 2;
			}
			else if (AutoSub >= 2 && AutoSub < 12 && InStage > 2.0 + 0.8 * (AutoSub - 2))
			{
				Menu->PressForTest(EKeys::Right);
				Menu->PressForTest(EKeys::Enter);
				++AutoSub;
			}
			else if (AutoSub == 12 && InStage > 11.0)
			{
				AutoSub = 100;
				AutoMark = InStage;
			}
			break;
		}
		if (InStage > (AutoSub == 100 ? AutoMark + 1.0 : 1.0))
		{
			AutoShot(AutoSub == 100 ? TEXT("select_many") : TEXT("select_3"));
			AutoSub = 0;
			Next();
		}
		break;
	case 308:
		if (!Race && InStage > 0.3 && AutoSub == 0)
		{
			Menu->PressForTest(WgpButtons::X());  // the pad's X: start watching
			AutoSub = 1;
		}
		if (Race && InStage > 0.8)
		{
			AutoShot(TEXT("race_ready"));  // the first intro shot
			AutoSub = 0;
			Next();
		}
		break;
	case 309:
		// The entry intro: a later machine's shot, the flight to the grid, then the countdown.
		if (Race && AutoSub == 0 && Race->IsIntro() && Race->GetIntroIndex() != INDEX_NONE && InStage > 3.6)
		{
			AutoShot(TEXT("race_intro2"));
			AutoSub = 1;
		}
		else if (Race && AutoSub == 1 && Race->IsIntro() && Race->GetIntroIndex() == INDEX_NONE)
		{
			AutoSub = 2;
			AutoMark = InStage;
		}
		else if (Race && AutoSub == 2 && InStage > AutoMark + 1.0)
		{
			AutoShot(TEXT("race_fly"));
			AutoSub = 3;
		}
		else if (Race && AutoSub == 3 && Race->GetPhase() == EWgpRacePhase::Countdown && !Race->IsIntro() && Race->GetCountdown() < 2.6)
		{
			AutoShot(TEXT("race_count"));
			AutoSub = 0;
			Next();
		}
		break;
	case 310:
		if (Race && Race->GetPhase() == EWgpRacePhase::Running && Race->GetRaceTime() > 0.2)
		{
			AutoShot(TEXT("race_go"));
			Next();
		}
		break;
	case 311:
		if (Race && Race->GetRaceTime() > 6.0)
		{
			AutoShot(TEXT("race_follow"));
			Race->DebugPad = FWgpPad();
			Race->DebugPad.bNext = true;
			Next();
		}
		break;
	case 312:
		if (Race && InStage > 0.4)
		{
			Race->DebugPad = FWgpPad();
			Next();
		}
		break;
	case 313:
		if (Race && InStage > 1.5)
		{
			AutoShot(TEXT("race_follow2"));
			Race->DebugPad.bCamMode = true;
			Next();
		}
		break;
	case 314:
		if (Race && InStage > 0.4)
		{
			Race->DebugPad = FWgpPad();
			Race->DebugPad.Speed = 1.0;  // rise a little in the free camera
			Next();
		}
		break;
	case 315:
		if (InStage > 1.5)
		{
			AutoShot(TEXT("race_free"));
			if (Race)
			{
				Race->DebugPad = FWgpPad();
				for (const FWgpRacer& R : Race->GetRacers())
				{
					UE_LOG(LogWgp, Display, TEXT("autotest: racer %s progress=%.2f up=%.2f respawns=%d"), *R.Name, R.Progress, R.Up, R.Respawns);
				}
			}
			Next();
		}
		break;
	case 316:
		// Back to the menu mid-race, collect garbage, and open the select screen again: the
		// machines are rebuilt from engine shapes that must still be loaded.
		if (InStage > 1.0)
		{
			EndRace();
			Next();
		}
		break;
	case 317:
		if (InStage > 0.5)
		{
			GEngine->ForceGarbageCollection(true);
			Next();
		}
		break;
	case 318:
		if (InStage > 0.5 && Menu)
		{
			Menu->ShowSelect(true);
			Next();
		}
		break;
	case 319:
		if (InStage > 4.0)
		{
			AutoShot(TEXT("select_again"));
			Quit(TEXT("select done"));
		}
		break;
	case 100:
		if (InStage > 1.5)
		{
			AutoShot(TEXT("machines"));
			Next();
		}
		break;
	case 101:
		if (InStage > 1.0)
		{
			FSlateApplication& App = FSlateApplication::Get();
			for (int32 I = 0; I < 40; ++I)
			{
				App.ProcessKeyDownEvent(FKeyEvent(EKeys::Gamepad_DPad_Down, FModifierKeysState(), 0, false, 0, 0));
				App.ProcessKeyUpEvent(FKeyEvent(EKeys::Gamepad_DPad_Down, FModifierKeysState(), 0, false, 0, 0));
			}
			const TSharedPtr<SWidget> W = App.GetUserFocusedWidget(0);
			UE_LOG(LogWgp, Display, TEXT("autotest: after 40x down focus=%s"), W.IsValid() ? *W->ToString() : TEXT("none"));
			Next();
		}
		break;
	case 102:
		if (InStage > 1.5)
		{
			AutoShot(TEXT("machines_end"));
			Next();
		}
		break;
	case 103:
		if (InStage > 1.5)
		{
			Quit(TEXT("menu done"));
		}
		break;
	case 1:
	{
		if (InStage < 1.0)
		{
			break;
		}
		TArray<FWgpEntry> Entries;
		FString Err;
		if (!Sim->ListEntries(Entries, Err))
		{
			UE_LOG(LogWgp, Error, TEXT("autotest: list failed: %s"), *Err);
			Quit(TEXT("list failed"));
			return;
		}
		Entries.RemoveAll([](const FWgpEntry& E) { return !E.IsArcade(); });
		for (const FWgpEntry& E : Entries)
		{
			UE_LOG(LogWgp, Display, TEXT("autotest: entry %s (%s) v=%.2f bl=%.3f glb=%s"), *E.Run, *E.Machine, E.SpeedMax, E.BodyLength, E.Glb.IsEmpty() ? TEXT("no") : TEXT("yes"));
		}
		// By folder name, or by name without the date stamp (then the newest of that name).
		Entries.Sort([](const FWgpEntry& A, const FWgpEntry& B) { return A.Mtime > B.Mtime; });
		const FWgpEntry* Pick = AutoRun == TEXT("first") && Entries.Num() > 0 ? &Entries[0] : Entries.FindByPredicate([this](const FWgpEntry& E) { return E.Run == AutoRun || E.Base == AutoRun; });
		if (!Pick)
		{
			Quit(TEXT("run not found"));
			return;
		}
		FWgpRaceSetup Setup;
		Setup.Mode = EWgpMode::ArcadeSingle;
		Setup.NumHumans = 1;
		Setup.bStraight = FParse::Param(FCommandLine::Get(), TEXT("WgpAutoStraight"));
		Setup.bCircuit = !Setup.bStraight && FParse::Param(FCommandLine::Get(), TEXT("WgpAutoCircuit"));
		FWgpRacerSetup& P = Setup.Racers.AddDefaulted_GetRef();
		P.Entry = *Pick;
		P.bHuman = true;
		P.PlayerIndex = 0;
		for (const FWgpEntry& E : WgpPickNpcs(Entries, {*Pick}, AutoNpcs))
		{
			Setup.Racers.AddDefaulted_GetRef().Entry = E;
		}
		StartRace(Setup);
		if (!Race)
		{
			Quit(TEXT("race did not start"));
			return;
		}
		Race->bAutoPilot = true;
		Next();
		break;
	}
	case 2:
		if (!Race)
		{
			Quit(TEXT("race ended early"));
			return;
		}
		if (Race->GetRaceTime() > 8.0)
		{
			AutoShot(TEXT("race"));
			Next();
		}
		break;
	case 3:
		if (!Race)
		{
			Quit(TEXT("race ended early"));
			return;
		}
		// The FINISH banner, shortly after the first machine crosses the line.
		if (AutoSub == 0 && Race->GetRacers().ContainsByPredicate([](const FWgpRacer& X) { return X.bFinished; }))
		{
			AutoSub = 1;
			AutoMark = InStage;
		}
		else if (AutoSub == 1 && InStage > AutoMark + 0.6)
		{
			AutoShot(TEXT("finish"));
			AutoSub = 2;
		}
		if (Race->GetPhase() == EWgpRacePhase::Done)
		{
			AutoSub = 0;
			for (const FWgpResult& R : Race->MakeResults())
			{
				UE_LOG(LogWgp, Display, TEXT("autotest: result %s finished=%d time=%.2f laps=%d best=%.2f"), *R.Name, R.bFinished ? 1 : 0, R.Time, R.Laps, R.BestLap);
			}
			for (const FWgpRacer& R : Race->GetRacers())
			{
				UE_LOG(LogWgp, Display, TEXT("autotest: racer %s respawns=%d rollbacks=%d"), *R.Name, R.Respawns, R.Rollbacks);
			}
			Next();
		}
		break;
	case 4:
		if (InStage > 1.5)
		{
			AutoShot(TEXT("results"));
			Next();
		}
		break;
	default:
		if (InStage > 1.5)
		{
			Quit(TEXT("done"));
		}
		break;
	}
}

void AWgpGameMode::EndPlay(const EEndPlayReason::Type Reason)
{
	ShowRaceOverlay(false);
	HideMenu();
	WgpFullscreen::Uninstall();
	Super::EndPlay(Reason);
}

void AWgpGameMode::SpawnEnvironment()
{
	UWorld* W = GetWorld();
	FActorSpawnParameters SP;
	SP.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;

	Sun = W->SpawnActor<ADirectionalLight>(ADirectionalLight::StaticClass(), FTransform(FRotator(-38.f, -35.f, 0.f)), SP);
	if (UDirectionalLightComponent* L = Cast<UDirectionalLightComponent>(Sun->GetLightComponent()))
	{
		L->SetMobility(EComponentMobility::Movable);
		L->SetIntensity(6.f);
		L->SetAtmosphereSunLight(true);
		L->SetCastShadows(true);
	}

	AActor* Sky = W->SpawnActor<AActor>(AActor::StaticClass(), FTransform::Identity, SP);
	USkyAtmosphereComponent* Atmo = NewObject<USkyAtmosphereComponent>(Sky, TEXT("Atmosphere"));
	Sky->SetRootComponent(Atmo);
	Atmo->RegisterComponent();

	SkyLight = W->SpawnActor<ASkyLight>(ASkyLight::StaticClass(), FTransform::Identity, SP);
	if (USkyLightComponent* L = SkyLight->GetLightComponent())
	{
		L->SetMobility(EComponentMobility::Movable);
		L->bRealTimeCapture = true;
		L->SetIntensity(1.0f);
		L->RecaptureSky();
	}

	MenuCamera = W->SpawnActor<ACameraActor>(ACameraActor::StaticClass(), FTransform(FRotator(8.f, -35.f, 0.f), FVector(0, 0, 150)), SP);
}

void AWgpGameMode::SetShowroomMood(bool bOn)
{
	if (Sun)
	{
		if (UDirectionalLightComponent* L = Cast<UDirectionalLightComponent>(Sun->GetLightComponent()))
		{
			L->SetIntensity(bOn ? 0.04f : 6.f);
			L->SetLightColor(FLinearColor::White);
			Sun->SetActorRotation(FRotator(-38.f, -35.f, 0.f));
		}
	}
	if (SkyLight && SkyLight->GetLightComponent())
	{
		SkyLight->GetLightComponent()->SetIntensity(bOn ? 0.08f : 1.0f);
	}
}

void AWgpGameMode::SetRaceMood()
{
	// The circuit: a blazing midsummer day, the sun high and white off to the side of the
	// main straight (glaring into the follow shots that face it). Elsewhere: dusk, the sun just above
	// the horizon, orange; the sky turns to sunset by itself.
	const bool bSummer = false;  // every course races at night, as WgpRace::BuildLighting
	if (Sun)
	{
		if (UDirectionalLightComponent* L = Cast<UDirectionalLightComponent>(Sun->GetLightComponent()))
		{
			L->SetIntensity(bSummer ? 8.f : 1.2f);
			L->SetLightColor(bSummer ? FLinearColor(1.f, 0.95f, 0.85f) : FLinearColor(1.f, 0.62f, 0.38f));
		}
		FRotator SunRot(-7.f, -150.f, 0.f);
		if (bSummer)
		{
			// High, and shining straight down the main straight from behind the grid (square to the
			// start gate, its shadow symmetric): the shadow falls ahead of the line, not on the machines.
			const FVector2D T0 = Race->GetOval().Tangent(0.0);
			SunRot = FRotator(-62.f, float(WgpCoords::Dir(T0.X, T0.Y, 0.0).Rotation().Yaw), 0.f);
		}
		Sun->SetActorRotation(SunRot);
	}
	if (SkyLight && SkyLight->GetLightComponent())
	{
		SkyLight->GetLightComponent()->SetIntensity(bSummer ? 4.5f : 0.35f);  // summer: shadows stay readable
	}
}

bool AWgpGameMode::StartDemo(const FWgpEntry& Machine)
{
	CloseShowroom();  // the sim runs one set of machines at a time
	EndRace();
	FWgpRaceSetup Setup;
	Setup.Mode = EWgpMode::Stoic;
	Setup.bCircuit = true;
	Setup.bDemo = true;
	Setup.Racers.AddDefaulted_GetRef().Entry = Machine;
	FActorSpawnParameters SP;
	SP.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	Race = GetWorld()->SpawnActor<AWgpRace>(AWgpRace::StaticClass(), FTransform::Identity, SP);
	FString Error;
	if (!Race->Begin(Setup, Error))
	{
		UE_LOG(LogWgp, Warning, TEXT("title: demo run could not start: %s"), *Error);
		EndRace();
		return false;
	}
	SetShowroomMood(true);  // the stage is lit by its own lights, as in the showroom
	return true;
}

void AWgpGameMode::EndDemo()
{
	if (Race && Race->GetSetup().bDemo)
	{
		EndRace();
	}
}

bool AWgpGameMode::IsDemoShowing() const
{
	return Race && Race->GetSetup().bDemo && Race->GetPhase() == EWgpRacePhase::Running && Race->GetRaceTime() > 0.4;
}

AWgpShowroom* AWgpGameMode::OpenShowroom(const TArray<FWgpEntry>& Machines, FString& OutError)
{
	EndDemo();
	if (Showroom)
	{
		// Same machines in the same order: keep it (the menu comes back to it after a pick).
		bool bSame = Showroom->GetSlots().Num() == Machines.Num();
		for (int32 I = 0; bSame && I < Machines.Num(); ++I)
		{
			bSame = Showroom->GetSlots()[I].Entry.Machine == Machines[I].Machine;
		}
		if (bSame)
		{
			return Showroom;
		}
		CloseShowroom();
	}
	FActorSpawnParameters SP;
	SP.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	Showroom = GetWorld()->SpawnActor<AWgpShowroom>(AWgpShowroom::StaticClass(), FTransform::Identity, SP);
	if (!Showroom->Begin(Machines, OutError))
	{
		Showroom->Destroy();
		Showroom = nullptr;
		return nullptr;
	}
	SetShowroomMood(true);
	if (APlayerController* PC = UGameplayStatics::GetPlayerController(this, 0))
	{
		PC->SetViewTarget(Showroom->GetCamera());
	}
	return Showroom;
}

void AWgpGameMode::CloseShowroom()
{
	if (Showroom)
	{
		Showroom->Destroy();
		Showroom = nullptr;
	}
	SetShowroomMood(false);
	if (!Race)
	{
		if (APlayerController* PC = UGameplayStatics::GetPlayerController(this, 0))
		{
			PC->SetViewTarget(MenuCamera);
		}
	}
}

void AWgpGameMode::ShowRaceOverlay(bool bShow)
{
	UGameViewportClient* VP = GetWorld()->GetGameViewport();
	if (!VP)
	{
		return;
	}
	if (RaceOverlay)
	{
		VP->RemoveViewportWidgetContent(RaceOverlay.ToSharedRef());
		RaceOverlay.Reset();
	}
	if (bShow && Race)
	{
		RaceOverlay = SNew(SWgpRaceOverlay).Race(Race);
		VP->AddViewportWidgetContent(RaceOverlay.ToSharedRef(), 5);
	}
}

void AWgpGameMode::ShowMenu()
{
	UGameViewportClient* VP = GetWorld()->GetGameViewport();
	if (!VP)
	{
		return;
	}
	if (!Menu)
	{
		Menu = SNew(SWgpMenu).GameMode(this);
		MenuHost = SNew(SWeakWidget).PossiblyNullContent(Menu);
	}
	if (!bMenuShown)
	{
		VP->AddViewportWidgetContent(MenuHost.ToSharedRef(), 10);
		bMenuShown = true;
	}
	if (APlayerController* PC = UGameplayStatics::GetPlayerController(this, 0))
	{
		FInputModeUIOnly Mode;
		const TSharedPtr<SWidget> First = Menu->GetFirstFocus();
		Mode.SetWidgetToFocus(First.IsValid() ? First : TSharedPtr<SWidget>(Menu));
		PC->SetInputMode(Mode);
		PC->bShowMouseCursor = true;
		if (!Race)
		{
			PC->SetViewTarget(Showroom ? Showroom->GetCamera() : MenuCamera.Get());
		}
	}
	Menu->FocusFirst();
}

void AWgpGameMode::HideMenu()
{
	if (bMenuShown && MenuHost)
	{
		if (UGameViewportClient* VP = GetWorld()->GetGameViewport())
		{
			VP->RemoveViewportWidgetContent(MenuHost.ToSharedRef());
		}
	}
	bMenuShown = false;
}

void AWgpGameMode::SetLocalPlayers(int32 Count)
{
	Count = FMath::Clamp(Count, 1, 4);
	UGameInstance* GI = GetGameInstance();
	while (GI->GetNumLocalPlayers() > Count)
	{
		ULocalPlayer* LP = GI->GetLocalPlayerByIndex(GI->GetNumLocalPlayers() - 1);
		if (APlayerController* PC = LP->GetPlayerController(GetWorld()))
		{
			UGameplayStatics::RemovePlayer(PC, true);
		}
		else
		{
			GI->RemoveLocalPlayer(LP);
		}
	}
	while (GI->GetNumLocalPlayers() < Count)
	{
		if (!UGameplayStatics::CreatePlayer(this, GI->GetNumLocalPlayers(), true))
		{
			UE_LOG(LogWgp, Error, TEXT("could not create local player %d"), GI->GetNumLocalPlayers());
			break;
		}
	}
}

void AWgpGameMode::StartRace(const FWgpRaceSetup& Setup)
{
	CloseShowroom();  // the sim runs one set of machines at a time
	EndRace();
	LastSetup = Setup;
	SetLocalPlayers(FMath::Max(1, Setup.NumHumans));

	FActorSpawnParameters SP;
	SP.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	Race = GetWorld()->SpawnActor<AWgpRace>(AWgpRace::StaticClass(), FTransform::Identity, SP);
	FString Error;
	if (!Race->Begin(Setup, Error))
	{
		UE_LOG(LogWgp, Warning, TEXT("race: could not start (%d racers): %s"), Setup.Racers.Num(), *Error);
		UWgpSimSubsystem* Sim = GetGameInstance()->GetSubsystem<UWgpSimSubsystem>();
		EndRace();
		ShowMenu();
		Menu->ShowMessage(TEXT("レースを始められませんでした"), Error + TEXT("\n\n") + (Sim ? Sim->GetServerLogTail() : FString()));
		return;
	}
	SetRaceMood();
	PlayBgm(EBgm::None);  // the intro has its own sounds; the race music comes in as the camera leaves the last machine
	Race->OnMusic = [this]() { PlayBgm(EBgm::Race); };
	Race->OnDone = [this]() { OnRaceDone(); };
	Race->OnAbort = [this]() { ReturnToTitle(); };

	HideMenu();
	ShowRaceOverlay(true);
	if (APlayerController* PC = UGameplayStatics::GetPlayerController(this, 0))
	{
		PC->SetInputMode(FInputModeGameOnly());
		PC->bShowMouseCursor = false;
	}
}

void AWgpGameMode::OnRaceDone()
{
	if (!Race)
	{
		return;
	}
	ShowRaceOverlay(false);
	ShowMenu();
	PlayBgm(EBgm::Menu);
	if (!Race->GetError().IsEmpty())
	{
		UWgpSimSubsystem* Sim = GetGameInstance()->GetSubsystem<UWgpSimSubsystem>();
		Menu->ShowMessage(TEXT("レースが止まりました"), Race->GetError() + TEXT("\n\n") + (Sim ? Sim->GetServerLogTail() : FString()));
		EndRace();
		return;
	}
	Menu->ShowResults(Race->MakeResults());
}

void AWgpGameMode::EndRace()
{
	ShowRaceOverlay(false);
	if (Race)
	{
		Race->OnDone = nullptr;
		Race->OnAbort = nullptr;
		Race->OnMusic = nullptr;
		Race->Destroy();
		Race = nullptr;
	}
	SetLocalPlayers(1);
	PlayBgm(EBgm::Menu);
	SetShowroomMood(false);
	if (APlayerController* PC = UGameplayStatics::GetPlayerController(this, 0))
	{
		PC->SetViewTarget(MenuCamera);
	}
}

UAudioComponent* AWgpGameMode::MakeBgm(const TCHAR* Name)
{
	USoundWave* Wave = WgpAudio::Load(Name);
	if (!Wave)
	{
		return nullptr;
	}
	Wave->bLooping = true;  // the whole track, then from the top
	UAudioComponent* C = UGameplayStatics::CreateSound2D(this, Wave, 1.0f, 1.0f, 0.0f, nullptr, false, false);
	if (C)
	{
		C->bIsUISound = true;  // keeps playing while the game is paused
		C->bAutoDestroy = false;
		UE_LOG(LogWgp, Display, TEXT("bgm: %s, %.1f s, looping"), Name, Wave->Duration);
	}
	return C;
}

void AWgpGameMode::PlayBgm(EBgm Want)
{
	if (int32(Want) == BgmState)
	{
		return;
	}
	BgmState = int32(Want);
	const float Volume = WgpAudio::BgmVolume();
	if (!BgmMenu)
	{
		BgmMenu = MakeBgm(TEXT("S_BgmMenu"));
	}
	if (!BgmRace)
	{
		BgmRace = MakeBgm(TEXT("S_BgmRace"));
	}
	UAudioComponent* On = Want == EBgm::Race ? BgmRace : Want == EBgm::Menu ? BgmMenu : nullptr;
	for (UAudioComponent* C : {BgmMenu.Get(), BgmRace.Get()})
	{
		if (C && C != On && C->IsPlaying())
		{
			C->FadeOut(0.8f, 0.0f);
		}
	}
	if (On && Volume > 0.0f)
	{
		On->SetVolumeMultiplier(Volume);
		On->FadeIn(Want == EBgm::Race ? 0.3f : 1.2f, 1.0f, 0.0f);  // each track starts from the top
	}
	const TCHAR* Names[] = {TEXT("menu"), TEXT("race"), TEXT("none")};
	UE_LOG(LogWgp, Display, TEXT("bgm: %s (volume %.2f, playing %d)"), Names[int32(Want)], Volume, On && On->IsPlaying() ? 1 : 0);
}

void AWgpGameMode::ReturnToTitle()
{
	EndRace();
	ShowMenu();
	Menu->ShowTitle();
}
