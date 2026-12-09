#include "WgpGameMode.h"

#include "SWgpMenu.h"
#include "WeirdGP.h"
#include "WgpHUD.h"
#include "WgpRace.h"
#include "WgpSimSubsystem.h"
#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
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
#include "Misc/Paths.h"
#include "TimerManager.h"
#include "UnrealClient.h"
#include "Widgets/SWeakWidget.h"

AWgpGameMode::AWgpGameMode()
{
	DefaultPawnClass = nullptr;
	HUDClass = AWgpHUD::StaticClass();
}

void AWgpGameMode::BeginPlay()
{
	Super::BeginPlay();
	SpawnEnvironment();
	ShowMenu();
	if (FParse::Value(FCommandLine::Get(), TEXT("WgpAutoTest="), AutoRun))
	{
		FParse::Value(FCommandLine::Get(), TEXT("WgpAutoNpc="), AutoNpcs);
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
	UWgpSimSubsystem* Sim = GetGameInstance()->GetSubsystem<UWgpSimSubsystem>();
	switch (AutoStage)
	{
	case 0:  // title screen with the sidecar connected
		if (Sim && Sim->EnsureConnected() && InStage > 2.0)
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
			if (AutoRun == TEXT("menu"))
			{
				// Menu-only check: open the machine list with the pad (A) and walk to its end.
				AutoStage = 100;
				Press(EKeys::Gamepad_FaceButton_Bottom);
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
		if (Race && InStage > (AutoStage == 201 ? 5.0 : 1.5))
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
				Race->DebugPad.bCamMode = true;  // to free camera, then fly forward and up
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
		if (InStage > 1.0 && (!Race || Race->GetRaceTime() >= Secs || Race->GetPhase() == EWgpRacePhase::Done))
		{
			if (Secs > 0.0)
			{
				AutoShot(TEXT("watch_end"));
			}
			if (Race)
			{
				UE_LOG(LogWgp, Display, TEXT("autotest: course %s length=%.2f m, race time %.1f s"), Race->GetOval().bStraight ? TEXT("straight") : TEXT("oval"), Race->GetOval().Length, Race->GetRaceTime());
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
		if (Race->GetPhase() == EWgpRacePhase::Done)
		{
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
	HideMenu();
	Super::EndPlay(Reason);
}

void AWgpGameMode::SpawnEnvironment()
{
	UWorld* W = GetWorld();
	FActorSpawnParameters SP;
	SP.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;

	ADirectionalLight* Sun = W->SpawnActor<ADirectionalLight>(ADirectionalLight::StaticClass(), FTransform(FRotator(-50.f, -35.f, 0.f)), SP);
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

	ASkyLight* SkyLight = W->SpawnActor<ASkyLight>(ASkyLight::StaticClass(), FTransform::Identity, SP);
	if (USkyLightComponent* L = SkyLight->GetLightComponent())
	{
		L->SetMobility(EComponentMobility::Movable);
		L->bRealTimeCapture = true;
		L->SetIntensity(1.0f);
		L->RecaptureSky();
	}

	MenuCamera = W->SpawnActor<ACameraActor>(ACameraActor::StaticClass(), FTransform(FRotator(8.f, -35.f, 0.f), FVector(0, 0, 150)), SP);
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
			PC->SetViewTarget(MenuCamera);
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
	EndRace();
	LastSetup = Setup;
	SetLocalPlayers(FMath::Max(1, Setup.NumHumans));

	FActorSpawnParameters SP;
	SP.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	Race = GetWorld()->SpawnActor<AWgpRace>(AWgpRace::StaticClass(), FTransform::Identity, SP);
	FString Error;
	if (!Race->Begin(Setup, Error))
	{
		UWgpSimSubsystem* Sim = GetGameInstance()->GetSubsystem<UWgpSimSubsystem>();
		EndRace();
		ShowMenu();
		Menu->ShowMessage(TEXT("レースを始められませんでした"), Error + TEXT("\n\n") + (Sim ? Sim->GetServerLogTail() : FString()));
		return;
	}
	Race->OnDone = [this]() { OnRaceDone(); };
	Race->OnAbort = [this]() { ReturnToTitle(); };

	HideMenu();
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
	ShowMenu();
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
	if (Race)
	{
		Race->OnDone = nullptr;
		Race->OnAbort = nullptr;
		Race->Destroy();
		Race = nullptr;
	}
	SetLocalPlayers(1);
	if (APlayerController* PC = UGameplayStatics::GetPlayerController(this, 0))
	{
		PC->SetViewTarget(MenuCamera);
	}
}

void AWgpGameMode::ReturnToTitle()
{
	EndRace();
	ShowMenu();
	Menu->ShowTitle();
}
