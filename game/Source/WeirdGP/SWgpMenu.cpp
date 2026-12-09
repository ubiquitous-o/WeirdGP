#include "SWgpMenu.h"

#include "WgpGameMode.h"
#include "WgpInput.h"
#include "WgpSimSubsystem.h"
#include "Engine/GameInstance.h"
#include "Framework/Application/SlateApplication.h"
#include "Kismet/GameplayStatics.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Styling/CoreStyle.h"
#include "Types/NavigationMetaData.h"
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
			.WidthOverride(1080.f)
			// Never taller than the screen (minus a margin), whatever the window size or DPI,
			// so the list scrolls instead of running off the bottom.
			.MaxDesiredHeight_Lambda([this]() {
				const float H = GetCachedGeometry().GetLocalSize().Y;
				return FOptionalSize(H > 200.f ? H - 80.f : 860.f);
			})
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
	const int32 MyIndex = Order.Num();
	SAssignNew(Btn, SButton)
		.IsEnabled(bEnabled)
		.ContentPadding(FMargin(18.f, 10.f))
		.OnClicked_Lambda([this, OnClick, MyIndex]() {
			PendingFocus = MyIndex;
			PendingScreen = Screen;
			OnClick();
			PendingFocus = INDEX_NONE;
			return FReply::Handled();
		})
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
	Order.Emplace(Btn.ToSharedRef(), bBuildingFooter);
	return SNew(SBox).Padding(FMargin(0.f, 4.f))[Btn.ToSharedRef()];
}

void SWgpMenu::SetScreen(EScreen S, const FString& Title, TSharedRef<SWidget> Body, TSharedPtr<SWidget> Footer)
{
	Screen = S;
	TSharedRef<SVerticalBox> Root = SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 18)
		[
			SNew(STextBlock)
			.Text(FText::FromString(Title))
			.Font(FCoreStyle::GetDefaultFontStyle("Bold", 34))
			.ColorAndOpacity(Accent)
		]
		+ SVerticalBox::Slot().FillHeight(1.f)
		[
			SAssignNew(Scroll, SScrollBox)
			+ SScrollBox::Slot().Padding(0, 0, 16, 0)[Body]
		];
	if (Footer.IsValid())
	{
		Root->AddSlot().AutoHeight().Padding(0, 12, 0, 0)[Footer.ToSharedRef()];
	}

	// Up / down: list buttons in order, the last one leads to the footer, the footer leads
	// back up to the last list button. Left / right stay geometric (footer is a row).
	TArray<TSharedRef<SWidget>> List, Foot;
	for (const TPair<TSharedRef<SWidget>, bool>& P : Order)
	{
		if (P.Key->IsEnabled())
		{
			(P.Value ? Foot : List).Add(P.Key);
		}
	}
	auto Nav = [](const TSharedRef<SWidget>& W) {
		TSharedPtr<FNavigationMetaData> M = W->GetMetaData<FNavigationMetaData>();
		if (!M.IsValid())
		{
			M = MakeShared<FNavigationMetaData>();
			W->AddMetadata(M.ToSharedRef());
		}
		return M;
	};
	for (int32 I = 0; I < List.Num(); ++I)
	{
		if (I > 0)
		{
			Nav(List[I])->SetNavigationExplicit(EUINavigation::Up, List[I - 1]);
		}
		if (I + 1 < List.Num())
		{
			Nav(List[I])->SetNavigationExplicit(EUINavigation::Down, List[I + 1]);
		}
		else if (Foot.Num() > 0)
		{
			Nav(List[I])->SetNavigationExplicit(EUINavigation::Down, Foot[0]);
		}
	}
	if (List.Num() > 0)
	{
		for (const TSharedRef<SWidget>& F : Foot)
		{
			Nav(F)->SetNavigationExplicit(EUINavigation::Up, List.Last());
		}
	}
	if (PendingFocus != INDEX_NONE && PendingScreen == S && Order.IsValidIndex(PendingFocus) && Order[PendingFocus].Key->IsEnabled())
	{
		FirstFocus = Order[PendingFocus].Key;
	}
	PendingFocus = INDEX_NONE;
	Order.Reset();
	bBuildingFooter = false;

	Content->SetContent(Root);
	FocusFirst();
}

void SWgpMenu::OnFocusChanging(const FWeakWidgetPath& PreviousFocusPath, const FWidgetPath& NewWidgetPath, const FFocusEvent& InFocusEvent)
{
	SCompoundWidget::OnFocusChanging(PreviousFocusPath, NewWidgetPath, InFocusEvent);
	if (Scroll.IsValid() && NewWidgetPath.IsValid() && NewWidgetPath.ContainsWidget(Scroll.Get()))
	{
		Scroll->ScrollDescendantIntoView(NewWidgetPath.GetLastWidget(), true, EDescendantScrollDestination::IntoView, 60.f);
	}
}

TArray<FWgpEntry> SWgpMenu::LatestPerMachine() const
{
	TMap<FString, FWgpEntry> Best;
	for (const FWgpEntry& E : Entries)
	{
		const FWgpEntry* Cur = Best.Find(E.Machine);
		if (!Cur || E.Mtime > Cur->Mtime)
		{
			Best.Add(E.Machine, E);
		}
	}
	TArray<FWgpEntry> Out;
	Best.GenerateValueArray(Out);
	return Out;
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
	Box->AddSlot().AutoHeight().Padding(0, 0, 0, 8)[MakeText(
		TEXT("機体ごとに、学習した方策（lab/runs の run）を新しい順に並べています。日時は学習を始めた時刻（フォルダ名の先頭）、★最新 はその機体でいちばん新しいもの。")
		TEXT("NPC には各機体の最新を使います。"), 14, Dim)];
	if (Entries.Num() == 0)
	{
		Box->AddSlot().AutoHeight().Padding(0, 0, 0, 12)[MakeText(TEXT("アーケード用に学習した機体がまだありません。\n") + TrainHint(TEXT("--mode arcade")), 18)];
	}

	// Machines, the one trained most recently first; runs of a machine newest first.
	TArray<FWgpEntry> Sorted = Entries;
	TMap<FString, double> Newest;
	for (const FWgpEntry& E : Sorted)
	{
		double& N = Newest.FindOrAdd(E.Machine, 0.0);
		N = FMath::Max(N, E.Mtime);
	}
	Sorted.Sort([&Newest](const FWgpEntry& A, const FWgpEntry& B) {
		if (A.Machine != B.Machine)
		{
			const double NA = Newest[A.Machine], NB = Newest[B.Machine];
			return NA != NB ? NA > NB : A.Machine < B.Machine;
		}
		return A.Mtime > B.Mtime;
	});
	const FTimespan ToLocal = FDateTime::Now() - FDateTime::UtcNow();
	FString Group;
	for (const FWgpEntry& E : Sorted)
	{
		if (E.Machine != Group)
		{
			Group = E.Machine;
			Box->AddSlot().AutoHeight().Padding(0, 14, 0, 2)[MakeText(FString::Printf(TEXT("%s      関節 %d · 体長 %.2f m · ゲーム速度 %.2f m/s"),
				*E.Machine, E.Joints, E.BodyLength, E.SpeedMax), 18, Accent)];
		}
		const FDateTime When = FDateTime::FromUnixTimestamp(int64(E.Mtime)) + ToLocal;
		const bool bLatest = E.Mtime >= Newest[E.Machine];
		const FString Label = FString::Printf(TEXT("%s    %s    学習 %d 回    %s%s"),
			*When.ToString(TEXT("%m/%d %H:%M")), *E.Kind(), E.Iters, *E.Base, bLatest ? TEXT("    ★最新") : TEXT(""));
		Box->AddSlot().AutoHeight().Padding(24, 0, 0, 0)[MakeButton(FText::FromString(Label), [this, E]() {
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

	TSharedRef<SHorizontalBox> Footer = SNew(SHorizontalBox);
	bBuildingFooter = true;
	if (Picking == 0)
	{
		Footer->AddSlot().AutoWidth().Padding(0, 0, 8, 0)[MakeCourseButton([this]() { ShowMachines(); })];
		Footer->AddSlot().AutoWidth().Padding(0, 0, 8, 0)[MakeButton(FText::FromString(FString::Printf(TEXT("NPC: %d 台"), NumNpcs)), [this]() {
			NumNpcs = (NumNpcs + 1) % 4;
			ShowMachines();
		})];
	}
	Footer->AddSlot().AutoWidth().Padding(0, 0, 8, 0)[MakeButton(FText::FromString(TEXT("一覧を更新")), [this]() { ShowMachines(); })];
	Footer->AddSlot().AutoWidth()[MakeButton(FText::FromString(TEXT("戻る")), [this]() { Back(); })];

	const FString Title = Mode == EWgpMode::ArcadeMulti ? FString::Printf(TEXT("P%d の機体"), Picking + 1) : FString(TEXT("機体を選ぶ"));
	SetScreen(EScreen::Machines, Title, Box, Footer);
}

TSharedRef<SWidget> SWgpMenu::MakeCourseButton(TFunction<void()> Refresh)
{
	return MakeButton(FText::FromString(bStraight ? TEXT("コース: 直線") : TEXT("コース: 楕円")), [this, Refresh]() {
		bStraight = !bStraight;
		Refresh();
	});
}

void SWgpMenu::StartArcade()
{
	FWgpRaceSetup Setup;
	Setup.Mode = Mode;
	Setup.bStraight = bStraight;
	Setup.NumHumans = Picked.Num();
	for (int32 I = 0; I < Picked.Num(); ++I)
	{
		FWgpRacerSetup& R = Setup.Racers.AddDefaulted_GetRef();
		R.Entry = Picked[I];
		R.bHuman = true;
		R.PlayerIndex = I;
	}
	for (const FWgpEntry& E : WgpPickNpcs(LatestPerMachine(), Picked,FMath::Min(NumNpcs, 8 - Setup.Racers.Num())))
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
		const FDateTime When = FDateTime::FromUnixTimestamp(int64(E.Mtime)) + (FDateTime::Now() - FDateTime::UtcNow());
		const FString Label = FString::Printf(TEXT("%s  %s    %s · %s · 関節 %d · speed_max %.2f m/s · 学習 %d 回 · %s"),
			bOn ? TEXT("[x]") : TEXT("[ ]"), *E.Machine, *When.ToString(TEXT("%m/%d %H:%M")), *E.Kind(), E.Joints, E.SpeedMax, E.Iters, *E.Base);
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
		Setup.bStraight = bStraight;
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
	Box->AddSlot().AutoHeight()[MakeCourseButton([this]() { ShowStoic(); })];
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
