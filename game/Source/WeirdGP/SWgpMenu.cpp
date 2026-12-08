#include "SWgpMenu.h"

#include "WgpGameMode.h"
#include "WgpInput.h"
#include "WgpSimSubsystem.h"
#include "Engine/GameInstance.h"
#include "Framework/Application/SlateApplication.h"
#include "Kismet/GameplayStatics.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Styling/CoreStyle.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SSpacer.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

namespace
{
	const FLinearColor Accent(1.0f, 0.78f, 0.1f);
	const FLinearColor Dim(0.75f, 0.75f, 0.75f);

	FString Clock(double T)
	{
		const int32 M = int32(T / 60.0);
		return FString::Printf(TEXT("%d:%05.2f"), M, T - M * 60.0);
	}

	FString TrainHint(const TCHAR* ModeArg)
	{
		return FString::Printf(TEXT("lab フォルダで学習すると、ここに自動で出ます:\n  uv run python -m wgp.train <機体名> --backend gpu %s"), ModeArg);
	}
}

void SWgpMenu::Construct(const FArguments& InArgs)
{
	GameMode = InArgs._GameMode;
	ChildSlot
	[
		SNew(SBorder)
		.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
		.BorderBackgroundColor(FLinearColor(0.02f, 0.02f, 0.03f, 0.72f))
		.HAlign(HAlign_Center)
		.VAlign(VAlign_Center)
		[
			SAssignNew(Content, SBox)
			.WidthOverride(980.f)
			.MaxDesiredHeight(860.f)
		]
	];
	ShowTitle();
}

UWgpSimSubsystem* SWgpMenu::Sim() const
{
	if (!GameMode.IsValid() || !GameMode->GetGameInstance())
	{
		return nullptr;
	}
	return GameMode->GetGameInstance()->GetSubsystem<UWgpSimSubsystem>();
}

void SWgpMenu::StopTimer()
{
	if (Timer.IsValid())
	{
		UnRegisterActiveTimer(Timer.ToSharedRef());
		Timer.Reset();
	}
}

TSharedRef<SWidget> SWgpMenu::MakeText(const FString& S, int32 Size, FLinearColor Color)
{
	return SNew(STextBlock)
		.Text(FText::FromString(S))
		.Font(FCoreStyle::GetDefaultFontStyle("Regular", Size))
		.ColorAndOpacity(Color)
		.AutoWrapText(true);
}

TSharedRef<SWidget> SWgpMenu::MakeButton(const FText& Label, TFunction<void()> OnClick, bool bEnabled)
{
	TSharedPtr<SButton> Btn;
	SAssignNew(Btn, SButton)
		.IsEnabled(bEnabled)
		.ContentPadding(FMargin(18.f, 10.f))
		.OnClicked_Lambda([OnClick]() { OnClick(); return FReply::Handled(); })
		[
			SNew(STextBlock)
			.Text(Label)
			.Font(FCoreStyle::GetDefaultFontStyle("Bold", 20))
		];
	TWeakPtr<SButton> Weak = Btn;
	Btn->SetBorderBackgroundColor(TAttribute<FSlateColor>::CreateLambda([Weak]() {
		const TSharedPtr<SButton> B = Weak.Pin();
		const bool bFocus = B.IsValid() && (B->HasAnyUserFocus().IsSet() || B->IsHovered());
		return FSlateColor(bFocus ? Accent : FLinearColor(0.35f, 0.35f, 0.38f));
	}));
	if (!FirstFocus.IsValid() && bEnabled)
	{
		FirstFocus = Btn;
	}
	return SNew(SBox).Padding(FMargin(0.f, 4.f))[Btn.ToSharedRef()];
}

void SWgpMenu::SetScreen(EScreen S, const FString& Title, TSharedRef<SWidget> Body)
{
	Screen = S;
	Content->SetContent(
		SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 18)
		[
			SNew(STextBlock)
			.Text(FText::FromString(Title))
			.Font(FCoreStyle::GetDefaultFontStyle("Bold", 34))
			.ColorAndOpacity(Accent)
		]
		+ SVerticalBox::Slot().FillHeight(1.f)
		[
			SNew(SScrollBox)
			+ SScrollBox::Slot()[Body]
		]);
	FocusFirst();
}

void SWgpMenu::FocusFirst()
{
	if (!FSlateApplication::IsInitialized())
	{
		return;
	}
	TSharedPtr<SWidget> Target = FirstFocus.IsValid() ? FirstFocus : TSharedPtr<SWidget>(AsShared());
	FSlateApplication::Get().SetAllUserFocus(Target, EFocusCause::SetDirectly);
	// Input-mode changes apply their focus at the end of the frame, and a freshly built screen may
	// not be in the window yet; try again next frame unless the user already moved somewhere inside.
	TWeakPtr<SWidget> WeakTarget = Target;
	RegisterActiveTimer(0.f, FWidgetActiveTimerDelegate::CreateLambda([this, WeakTarget](double, float) {
		const TSharedPtr<SWidget> T = WeakTarget.Pin();
		if (T.IsValid() && T == FirstFocus)
		{
			if (!HasFocusedDescendants())
			{
				FSlateApplication::Get().SetAllUserFocus(T, EFocusCause::SetDirectly);
			}
		}
		return EActiveTimerReturnType::Stop;
	}));
}

FReply SWgpMenu::OnFocusReceived(const FGeometry& MyGeometry, const FFocusEvent& InFocusEvent)
{
	if (FirstFocus.IsValid())
	{
		return FReply::Handled().SetUserFocus(FirstFocus.ToSharedRef(), EFocusCause::SetDirectly, true);
	}
	return FReply::Handled();
}

FReply SWgpMenu::OnKeyDown(const FGeometry& MyGeometry, const FKeyEvent& InKeyEvent)
{
	const FKey K = InKeyEvent.GetKey();
	if (K == EKeys::Escape || K == EKeys::Gamepad_FaceButton_Right || K == EKeys::BackSpace)
	{
		Back();
		return FReply::Handled();
	}
	return FReply::Unhandled();
}

void SWgpMenu::Back()
{
	switch (Screen)
	{
	case EScreen::Title:
		break;
	case EScreen::Machines:
		if (Picking > 0)
		{
			--Picking;
			Picked.Pop();
			ShowMachines();
		}
		else if (Mode == EWgpMode::ArcadeMulti)
		{
			ShowPlayerCount();
		}
		else
		{
			ShowTitle();
		}
		break;
	case EScreen::Results:
		if (GameMode.IsValid())
		{
			GameMode->ReturnToTitle();
		}
		break;
	default:
		ShowTitle();
		break;
	}
}

void SWgpMenu::ShowTitle()
{
	StopTimer();
	FirstFocus.Reset();
	TSharedRef<SVerticalBox> Box = SNew(SVerticalBox);
	Box->AddSlot().AutoHeight().Padding(0, 0, 0, 16)[MakeText(TEXT("日用品が、学習した動きで走る。"), 18, Dim)];
	Box->AddSlot().AutoHeight()[MakeButton(FText::FromString(TEXT("アーケード  1人プレイ")), [this]() {
		Mode = EWgpMode::ArcadeSingle;
		NumPlayers = 1;
		Picking = 0;
		Picked.Reset();
		ShowWaiting([this]() { ShowMachines(); });
	})];
	Box->AddSlot().AutoHeight()[MakeButton(FText::FromString(TEXT("アーケード  マルチプレイ（画面分割）")), [this]() {
		Mode = EWgpMode::ArcadeMulti;
		ShowPlayerCount();
	})];
	Box->AddSlot().AutoHeight()[MakeButton(FText::FromString(TEXT("ガレージ")), [this]() { ShowGarage(); })];
	Box->AddSlot().AutoHeight()[MakeButton(FText::FromString(TEXT("ストイックモード")), [this]() {
		Mode = EWgpMode::Stoic;
		ShowWaiting([this]() { ShowStoic(); });
	})];
	Box->AddSlot().AutoHeight()[MakeButton(FText::FromString(TEXT("終了")), [this]() {
		if (GameMode.IsValid())
		{
			UKismetSystemLibrary::QuitGame(GameMode.Get(), UGameplayStatics::GetPlayerController(GameMode.Get(), 0), EQuitPreference::Quit, false);
		}
	})];
	Box->AddSlot().AutoHeight().Padding(0, 20, 0, 0)
	[
		SNew(STextBlock)
		.Font(FCoreStyle::GetDefaultFontStyle("Regular", 14))
		.ColorAndOpacity(Dim)
		.AutoWrapText(true)
		.Text_Lambda([this]() { UWgpSimSubsystem* S = Sim(); return FText::FromString(S ? S->GetStatus() : FString()); })
	];
	SetScreen(EScreen::Title, TEXT("WEIRD GP"), Box);

	// Warm up the sidecar connection while the player looks at the title.
	Timer = RegisterActiveTimer(1.0f, FWidgetActiveTimerDelegate::CreateLambda([this](double, float) {
		UWgpSimSubsystem* S = Sim();
		if (S && !S->IsConnected())
		{
			S->EnsureConnected();
		}
		return EActiveTimerReturnType::Continue;
	}));
}

void SWgpMenu::ShowWaiting(TFunction<void()> Then)
{
	StopTimer();
	UWgpSimSubsystem* S = Sim();
	if (S && S->EnsureConnected())
	{
		Then();
		return;
	}
	FirstFocus.Reset();
	TSharedRef<SVerticalBox> Box = SNew(SVerticalBox);
	Box->AddSlot().AutoHeight()
	[
		SNew(STextBlock)
		.Font(FCoreStyle::GetDefaultFontStyle("Regular", 18))
		.AutoWrapText(true)
		.Text_Lambda([this]() { UWgpSimSubsystem* S2 = Sim(); return FText::FromString(S2 ? S2->GetStatus() : TEXT("no sim subsystem")); })
	];
	Box->AddSlot().AutoHeight().Padding(0, 12)
	[
		SNew(STextBlock)
		.Font(FCoreStyle::GetDefaultFontStyle("Regular", 12))
		.ColorAndOpacity(Dim)
		.AutoWrapText(true)
		.Text_Lambda([this]() { UWgpSimSubsystem* S2 = Sim(); return FText::FromString(S2 ? S2->GetServerLogTail() : FString()); })
	];
	Box->AddSlot().AutoHeight()[MakeButton(FText::FromString(TEXT("戻る")), [this]() { ShowTitle(); })];
	SetScreen(EScreen::Waiting, TEXT("物理サーバを待っています"), Box);
	Timer = RegisterActiveTimer(0.5f, FWidgetActiveTimerDelegate::CreateLambda([this, Then](double, float) {
		UWgpSimSubsystem* S2 = Sim();
		if (S2 && S2->EnsureConnected())
		{
			Timer.Reset();
			Then();
			return EActiveTimerReturnType::Stop;
		}
		return EActiveTimerReturnType::Continue;
	}));
}

void SWgpMenu::ShowPlayerCount()
{
	StopTimer();
	FirstFocus.Reset();
	FWgpInput Input;
	const int32 Pads = Input.CountPads();
	TSharedRef<SVerticalBox> Box = SNew(SVerticalBox);
	Box->AddSlot().AutoHeight().Padding(0, 0, 0, 12)[MakeText(FString::Printf(
		TEXT("接続中のゲームパッド: %d 台\nパッドが人数より少ないときは P1 がキーボード、P2 から順にパッド 1, 2, … を使います。"), Pads), 16, Dim)];
	for (int32 N = 2; N <= 4; ++N)
	{
		Box->AddSlot().AutoHeight()[MakeButton(FText::FromString(FString::Printf(TEXT("%d 人"), N)), [this, N]() {
			NumPlayers = N;
			Picking = 0;
			Picked.Reset();
			ShowWaiting([this]() { ShowMachines(); });
		})];
	}
	Box->AddSlot().AutoHeight()[MakeButton(FText::FromString(TEXT("戻る")), [this]() { ShowTitle(); })];
	SetScreen(EScreen::PlayerCount, TEXT("マルチプレイ: 人数"), Box);
}

void SWgpMenu::ShowMachines()
{
	StopTimer();
	FirstFocus.Reset();
	FString Error;
	UWgpSimSubsystem* S = Sim();
	if (!S || !S->ListEntries(Entries, Error))
	{
		ShowMessage(TEXT("機体の一覧を取れませんでした"), Error + TEXT("\n\n") + (S ? S->GetServerLogTail() : FString()));
		return;
	}
	Entries.RemoveAll([](const FWgpEntry& E) { return !E.IsArcade(); });

	TSharedRef<SVerticalBox> Box = SNew(SVerticalBox);
	if (Entries.Num() == 0)
	{
		Box->AddSlot().AutoHeight().Padding(0, 0, 0, 12)[MakeText(TEXT("アーケード用に学習した機体がまだありません。\n") + TrainHint(TEXT("--mode arcade")), 18)];
	}
	for (const FWgpEntry& E : Entries)
	{
		const FString Label = FString::Printf(TEXT("%s    関節 %d · ゲーム速度 %.2f m/s · 体長 %.2f m · 学習 %d 回%s"),
			*E.Machine, E.Joints, E.SpeedMax, E.BodyLength, E.Iters, E.Run != E.Machine ? *FString::Printf(TEXT(" · %s"), *E.Run) : TEXT(""));
		Box->AddSlot().AutoHeight()[MakeButton(FText::FromString(Label), [this, E]() {
			Picked.Add(E);
			if (Picked.Num() < NumPlayers)
			{
				++Picking;
				ShowMachines();
			}
			else
			{
				StartArcade();
			}
		})];
	}
	if (Picking == 0)
	{
		Box->AddSlot().AutoHeight().Padding(0, 12, 0, 0)[MakeButton(FText::FromString(FString::Printf(TEXT("NPC: %d 台（押して変更）"), NumNpcs)), [this]() {
			NumNpcs = (NumNpcs + 1) % 4;
			ShowMachines();
		})];
	}
	Box->AddSlot().AutoHeight()[MakeButton(FText::FromString(TEXT("一覧を更新")), [this]() { ShowMachines(); })];
	Box->AddSlot().AutoHeight()[MakeButton(FText::FromString(TEXT("戻る")), [this]() { Back(); })];
	Box->AddSlot().AutoHeight().Padding(0, 12, 0, 0)[MakeText(TEXT("lab/runs/<名前>/policy.npz のあるアーケード用の機体が並びます（学習中の機体も、書き出された時点で出ます）。NPC は大きさの近い機体から選びます。いまは機体どうしはぶつかりません。"), 14, Dim)];

	const FString Title = Mode == EWgpMode::ArcadeMulti ? FString::Printf(TEXT("P%d の機体"), Picking + 1) : FString(TEXT("機体を選ぶ"));
	SetScreen(EScreen::Machines, Title, Box);
}

void SWgpMenu::StartArcade()
{
	FWgpRaceSetup Setup;
	Setup.Mode = Mode;
	Setup.NumHumans = Picked.Num();
	for (int32 I = 0; I < Picked.Num(); ++I)
	{
		FWgpRacerSetup& R = Setup.Racers.AddDefaulted_GetRef();
		R.Entry = Picked[I];
		R.bHuman = true;
		R.PlayerIndex = I;
	}
	for (const FWgpEntry& E : WgpPickNpcs(Entries, Picked, FMath::Min(NumNpcs, 8 - Setup.Racers.Num())))
	{
		Setup.Racers.AddDefaulted_GetRef().Entry = E;
	}
	Picking = 0;
	Picked.Reset();
	if (GameMode.IsValid())
	{
		GameMode->StartRace(Setup);
	}
}

void SWgpMenu::ShowStoic()
{
	StopTimer();
	FirstFocus.Reset();
	FString Error;
	UWgpSimSubsystem* S = Sim();
	if (!S || !S->ListEntries(Entries, Error))
	{
		ShowMessage(TEXT("機体の一覧を取れませんでした"), Error + TEXT("\n\n") + (S ? S->GetServerLogTail() : FString()));
		return;
	}
	Entries.RemoveAll([](const FWgpEntry& E) { return E.IsArcade(); });
	StoicPicked.RemoveAll([this](const FString& Run) { return !Entries.ContainsByPredicate([&Run](const FWgpEntry& E) { return E.Run == Run; }); });

	TSharedRef<SVerticalBox> Box = SNew(SVerticalBox);
	Box->AddSlot().AutoHeight().Padding(0, 0, 0, 12)[MakeText(TEXT("操作なし・補助推進なし。学習したままの動きと速さで NPC が走らせるのを見るモードです。出走させる機体を選んでください（最大 4）。"), 16, Dim)];
	if (Entries.Num() == 0)
	{
		Box->AddSlot().AutoHeight().Padding(0, 0, 0, 12)[MakeText(TEXT("ストイック用に学習した機体（mode: stoic）がまだありません。\n") + TrainHint(TEXT("--run <機体名>_stoic")), 18)];
	}
	for (const FWgpEntry& E : Entries)
	{
		const bool bOn = StoicPicked.Contains(E.Run);
		const FString Label = FString::Printf(TEXT("%s  %s    関節 %d · speed_max %.2f m/s · 学習 %d 回 · %s"),
			bOn ? TEXT("[x]") : TEXT("[ ]"), *E.Machine, E.Joints, E.SpeedMax, E.Iters, *E.Run);
		Box->AddSlot().AutoHeight()[MakeButton(FText::FromString(Label), [this, E]() {
			if (StoicPicked.Contains(E.Run))
			{
				StoicPicked.Remove(E.Run);
			}
			else if (StoicPicked.Num() < 4)
			{
				StoicPicked.Add(E.Run);
			}
			ShowStoic();
		})];
	}
	Box->AddSlot().AutoHeight().Padding(0, 12, 0, 0)[MakeButton(FText::FromString(TEXT("観戦スタート")), [this]() {
		FWgpRaceSetup Setup;
		Setup.Mode = EWgpMode::Stoic;
		for (const FWgpEntry& E : Entries)
		{
			if (StoicPicked.Contains(E.Run))
			{
				Setup.Racers.AddDefaulted_GetRef().Entry = E;
			}
		}
		if (GameMode.IsValid())
		{
			GameMode->StartRace(Setup);
		}
	}, StoicPicked.Num() > 0)];
	Box->AddSlot().AutoHeight()[MakeButton(FText::FromString(TEXT("一覧を更新")), [this]() { ShowStoic(); })];
	Box->AddSlot().AutoHeight()[MakeButton(FText::FromString(TEXT("戻る")), [this]() { ShowTitle(); })];
	SetScreen(EScreen::Stoic, TEXT("ストイックモード"), Box);
}

void SWgpMenu::ShowGarage()
{
	StopTimer();
	FirstFocus.Reset();
	TSharedRef<SVerticalBox> Box = SNew(SVerticalBox);
	Box->AddSlot().AutoHeight().Padding(0, 0, 0, 12)[MakeText(
		TEXT("メッシュから機体を作る Web ツールを開きます（lab/wgp/garage.py、http://127.0.0.1:8765）。\n保存した機体は lab/machines/ に入り、学習して policy.npz ができると機体選択に出ます。"), 16, Dim)];
	Box->AddSlot().AutoHeight()[MakeButton(FText::FromString(TEXT("ガレージを開く（ブラウザ）")), [this]() {
		if (UWgpSimSubsystem* S = Sim())
		{
			S->OpenGarage();
		}
	})];
	Box->AddSlot().AutoHeight()[MakeButton(FText::FromString(TEXT("戻る")), [this]() { ShowTitle(); })];
	Box->AddSlot().AutoHeight().Padding(0, 16, 0, 0)
	[
		SNew(STextBlock)
		.Font(FCoreStyle::GetDefaultFontStyle("Regular", 16))
		.AutoWrapText(true)
		.Text_Lambda([this]() { UWgpSimSubsystem* S = Sim(); return FText::FromString(S ? S->GetGarageStatus() : FString()); })
	];
	SetScreen(EScreen::Garage, TEXT("ガレージ"), Box);
}

void SWgpMenu::ShowResults(const TArray<FWgpResult>& Results)
{
	StopTimer();
	FirstFocus.Reset();
	TSharedRef<SVerticalBox> Box = SNew(SVerticalBox);
	int32 Rank = 1;
	for (const FWgpResult& R : Results)
	{
		const FString Time = R.bFinished ? Clock(R.Time) : FString::Printf(TEXT("DNF（%d 周）"), R.Laps);
		const FString Best = R.BestLap > 0.0 ? Clock(R.BestLap) : TEXT("-");
		Box->AddSlot().AutoHeight().Padding(0, 2)[MakeText(
			FString::Printf(TEXT("%d.  %s      %s      ベストラップ %s"), Rank++, *R.Name, *Time, *Best), 22,
			R.bHuman ? Accent : FLinearColor::White)];
	}
	Box->AddSlot().AutoHeight().Padding(0, 16, 0, 0)[MakeButton(FText::FromString(TEXT("もう一度")), [this]() {
		if (GameMode.IsValid())
		{
			GameMode->RetryRace();
		}
	})];
	Box->AddSlot().AutoHeight()[MakeButton(FText::FromString(TEXT("メニューへ")), [this]() {
		if (GameMode.IsValid())
		{
			GameMode->ReturnToTitle();
		}
	})];
	SetScreen(EScreen::Results, TEXT("リザルト"), Box);
}

void SWgpMenu::ShowMessage(const FString& Title, const FString& Body)
{
	StopTimer();
	FirstFocus.Reset();
	TSharedRef<SVerticalBox> Box = SNew(SVerticalBox);
	Box->AddSlot().AutoHeight().Padding(0, 0, 0, 12)
	[
		SNew(STextBlock)
		.Text(FText::FromString(Body))
		.Font(FCoreStyle::GetDefaultFontStyle("Regular", 13))
		.AutoWrapText(true)
	];
	Box->AddSlot().AutoHeight()[MakeButton(FText::FromString(TEXT("メニューへ")), [this]() { ShowTitle(); })];
	SetScreen(EScreen::Message, Title, Box);
}
