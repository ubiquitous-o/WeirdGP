#include "SWgpMenu.h"

#include "WeirdGP.h"
#include "WgpFont.h"

#include "WgpGameMode.h"
#include "WgpAudio.h"
#include "WgpInput.h"
#include "WgpSimSubsystem.h"
#include "Components/AudioComponent.h"
#include "Engine/GameInstance.h"
#include "Misc/CommandLine.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/Parse.h"
#include "Sound/SoundWave.h"
#include "Framework/Application/SlateApplication.h"
#include "Kismet/GameplayStatics.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Styling/CoreStyle.h"
#include "Types/NavigationMetaData.h"
#include "Widgets/Layout/SScaleBox.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SSpacer.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SOverlay.h"
#include "WgpShowroom.h"
#include "Engine/World.h"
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
	WgpButtons::ApplySlateNavigation();
	ChildSlot
	[
		SNew(SOverlay)
		+ SOverlay::Slot()
		[
			SAssignNew(SelectLayer, SBox)
		]
		+ SOverlay::Slot()
		[
		SAssignNew(Backdrop, SBorder)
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
		]
		+ SOverlay::Slot()
		[
			SAssignNew(WipeLayer, SBox)
		]
	];
	WipeLayer->SetContent(BuildWipe());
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
		.Font(WgpFont::Style("Regular", Size))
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
			PlaySe(true);
			OnClick();
			PendingFocus = INDEX_NONE;
			return FReply::Handled();
		})
		[
			SNew(STextBlock)
			.Text(Label)
			.Font(WgpFont::Style("Bold", 20))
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
	SelectLayer->SetContent(SNullWidget::NullWidget);
	Backdrop->SetVisibility(EVisibility::Visible);
	if (GameMode.IsValid() && GameMode->GetShowroom())
	{
		GameMode->CloseShowroom();
	}
	if (GameMode.IsValid())
	{
		GameMode->EndDemo();
	}
	TSharedRef<SVerticalBox> Root = SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 18)
		[
			SNew(STextBlock)
			.Text(FText::FromString(Title))
			.Font(WgpFont::Style("Bold", 34))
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
	if (InFocusEvent.GetCause() == EFocusCause::Navigation && PreviousFocusPath.IsValid() && NewWidgetPath.IsValid()
		&& PreviousFocusPath.GetLastWidget() != NewWidgetPath.GetLastWidget().ToSharedPtr())
	{
		PlaySe(false);
	}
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

FReply SWgpMenu::OnPreviewKeyDown(const FGeometry& MyGeometry, const FKeyEvent& InKeyEvent)
{
	// Every key the menu sees, before any button takes it: to check what a pad really sends.
	if (!InKeyEvent.IsRepeat())
	{
		LastKey = WgpButtons::Describe(InKeyEvent.GetKey());
		LastKeyTime = Now();
		UE_LOG(LogWgp, Display, TEXT("key: %s  [screen %d, %s layout]"), *LastKey, int32(Screen), WgpButtons::LayoutName());
	}
	return FReply::Unhandled();
}

FReply SWgpMenu::OnKeyDown(const FGeometry& MyGeometry, const FKeyEvent& InKeyEvent)
{
	const FKey K = InKeyEvent.GetKey();
	if (Screen == EScreen::Select)
	{
		return SelectKey(K) ? FReply::Handled() : FReply::Unhandled();
	}
	if (Screen == EScreen::Title)
	{
		return TitleKey(K) ? FReply::Handled() : FReply::Unhandled();
	}
	if (K == EKeys::Escape || K == WgpButtons::B() || K == EKeys::BackSpace)
	{
		Back();
		return FReply::Handled();
	}
	return FReply::Unhandled();
}

void SWgpMenu::PlaySe(bool bConfirm)
{
	UWorld* World = GameMode.IsValid() ? GameMode->GetWorld() : nullptr;
	if (UAudioComponent* Prev = LastCursorSe.Get())
	{
		Prev->Stop();  // a fast run of cursor moves: one hit at a time, not a pile
	}
	UAudioComponent* C = WgpAudio::PlaySe(World, bConfirm ? TEXT("S_SeConfirm") : TEXT("S_SeCursor"));
	LastCursorSe = bConfirm ? nullptr : C;
}

void SWgpMenu::Back()
{
	switch (Screen)
	{
	case EScreen::Title:
		break;
	case EScreen::Select:
		if (!bSelStoic && Picking > 0)
		{
			--Picking;
			Picked.Pop();
		}
		else if (!bSelStoic && Mode == EWgpMode::ArcadeMulti)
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
		.Font(WgpFont::Style("Regular", 18))
		.AutoWrapText(true)
		.Text_Lambda([this]() { UWgpSimSubsystem* S2 = Sim(); return FText::FromString(S2 ? S2->GetStatus() : TEXT("no sim subsystem")); })
	];
	Box->AddSlot().AutoHeight().Padding(0, 12)
	[
		SNew(STextBlock)
		.Font(WgpFont::Style("Regular", 12))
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
			ShowWaiting([this]() { ShowSelect(false); });
		})];
	}
	Box->AddSlot().AutoHeight()[MakeButton(FText::FromString(TEXT("戻る")), [this]() { ShowTitle(); })];
	SetScreen(EScreen::PlayerCount, TEXT("マルチプレイ: 人数"), Box);
}

void SWgpMenu::StartArcade()
{
	FWgpRaceSetup Setup;
	Setup.Mode = Mode;
	Setup.bStraight = bStraight;
	Setup.bCircuit = bCircuit;
	Setup.NumHumans = Picked.Num();
	for (int32 I = 0; I < Picked.Num(); ++I)
	{
		FWgpRacerSetup& R = Setup.Racers.AddDefaulted_GetRef();
		R.Entry = Picked[I];
		R.bHuman = true;
		R.PlayerIndex = I;
	}
	for (const FWgpEntry& E : WgpPickNpcs(LatestPerMachine(), Picked,FMath::Min(NumNpcs, WgpMaxRacers - Setup.Racers.Num())))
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
		.Font(WgpFont::Style("Regular", 16))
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
		.Font(WgpFont::Style("Regular", 13))
		.AutoWrapText(true)
	];
	Box->AddSlot().AutoHeight()[MakeButton(FText::FromString(TEXT("メニューへ")), [this]() { ShowTitle(); })];
	SetScreen(EScreen::Message, Title, Box);
}

// ---------------------------------------------------------------------------------------
// Machine select: the showroom stage behind, Persona-like red / black / white text on top.
// ---------------------------------------------------------------------------------------

namespace
{
	const FLinearColor SRed(0.86f, 0.02f, 0.04f);
	const FLinearColor SBlack(0.0f, 0.0f, 0.0f, 0.92f);
	const FLinearColor SWhite(1.f, 1.f, 1.f);

	/** Rotate (degrees, clockwise on screen), slant (x shear) and scale around the pivot, then move. */
	FSlateRenderTransform Xf(float RotDeg, float Shear = 0.f, FVector2D Move = FVector2D::ZeroVector, float Scale = 1.f)
	{
		const float A = FMath::DegreesToRadians(RotDeg);
		const float C = FMath::Cos(A), S = FMath::Sin(A);
		// Row vectors: p' = p * Shear * Rotation.
		return FSlateRenderTransform(FMatrix2x2(Scale * C, Scale * S, Scale * (Shear * C - S), Scale * (Shear * S + C)), FVector2f(Move));
	}

	float EaseOut(double T)
	{
		const float X = FMath::Clamp(float(T), 0.f, 1.f);
		return 1.f - FMath::Pow(1.f - X, 3.f);
	}

	FSlateFontInfo SFont(int32 Size, int32 Outline = 0, FLinearColor OutlineColor = FLinearColor::Black, const char* Face = "Bold")
	{
		FSlateFontInfo F = WgpFont::Style(Face, Size);
		F.OutlineSettings.OutlineSize = Outline;
		F.OutlineSettings.OutlineColor = OutlineColor;
		return F;
	}

	/** A flat slab of colour. */
	TSharedRef<SWidget> Slab(FLinearColor Color, float W, float H)
	{
		return SNew(SBox).WidthOverride(W).HeightOverride(H)
		[
			SNew(SImage).Image(FCoreStyle::Get().GetBrush("WhiteBrush")).ColorAndOpacity(Color)
		];
	}

	/** A key cap and what it does, for the legend at the bottom. */
	TSharedRef<SWidget> Key(const FString& Cap, TAttribute<FText> What)
	{
		return SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
			[
				SNew(SBorder)
				.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
				.BorderBackgroundColor(SWhite)
				.Padding(FMargin(10.f, 2.f))
				.RenderTransformPivot(FVector2D(0.5f, 0.5f))
				.RenderTransform(Xf(0.f, -0.2f))
				[
					SNew(STextBlock).Text(FText::FromString(Cap)).Font(SFont(18)).ColorAndOpacity(FLinearColor::Black)
				]
			]
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(8.f, 0.f, 26.f, 0.f)
			[
				SNew(STextBlock).Text(What).Font(SFont(18)).ColorAndOpacity(SWhite)
			];
	}

	FString Hms(double S)
	{
		const int32 T = FMath::RoundToInt(S);
		return T >= 3600 ? FString::Printf(TEXT("%d時間%02d分"), T / 3600, (T / 60) % 60) : FString::Printf(TEXT("%d分%02d秒"), T / 60, T % 60);
	}
}

double SWgpMenu::Now() const
{
	return GameMode.IsValid() && GameMode->GetWorld() ? GameMode->GetWorld()->GetTimeSeconds() : 0.0;
}

int32 SWgpMenu::SelFocus() const
{
	const AWgpShowroom* R = GameMode.IsValid() ? GameMode->GetShowroom() : nullptr;
	return R ? R->GetFocus() : 0;
}

const FWgpEntry* SWgpMenu::SelEntry(int32 Index) const
{
	if (!SelMachines.IsValidIndex(Index))
	{
		return nullptr;
	}
	const TArray<FWgpEntry>* Runs = SelRuns.Find(SelMachines[Index]);
	if (!Runs || Runs->Num() == 0)
	{
		return nullptr;
	}
	const int32* R = SelRun.Find(SelMachines[Index]);
	return &(*Runs)[R ? FMath::Clamp(*R, 0, Runs->Num() - 1) : 0];
}

void SWgpMenu::ShowSelect(bool bStoic)
{
	StopTimer();
	FirstFocus.Reset();
	bSelStoic = bStoic;
	Mode = bStoic ? EWgpMode::Stoic : Mode;
	FString Error;
	UWgpSimSubsystem* S = Sim();
	const double T0 = FPlatformTime::Seconds();
	if (!S || !S->ListEntries(Entries, Error))
	{
		ShowMessage(TEXT("機体の一覧を取れませんでした"), Error + TEXT("\n\n") + (S ? S->GetServerLogTail() : FString()));
		return;
	}
	Entries.RemoveAll([bStoic](const FWgpEntry& E) { return E.IsArcade() == bStoic; });
	if (Entries.Num() == 0)
	{
		ShowMessage(bStoic ? TEXT("ストイック用の機体がまだありません") : TEXT("アーケード用の機体がまだありません"),
			bStoic ? TrainHint(TEXT("--sprint --free-pose")) : TrainHint(TEXT("--mode arcade")));
		return;
	}

	// One pedestal per machine, smallest first; its runs newest first.
	SelRuns.Reset();
	for (const FWgpEntry& E : Entries)
	{
		SelRuns.FindOrAdd(E.Machine).Add(E);
	}
	SelMachines.Reset();
	SelMaxSpeed = 1e-3;
	for (TPair<FString, TArray<FWgpEntry>>& P : SelRuns)
	{
		P.Value.Sort([](const FWgpEntry& A, const FWgpEntry& B) { return A.Mtime > B.Mtime; });
		SelMachines.Add(P.Key);
		for (const FWgpEntry& E : P.Value)
		{
			SelMaxSpeed = FMath::Max(SelMaxSpeed, E.SpeedMax);
		}
	}
	SelMachines.Sort([this](const FString& A, const FString& B) {
		const double LA = SelRuns[A][0].BodyLength, LB = SelRuns[B][0].BodyLength;
		return LA != LB ? LA < LB : A < B;
	});
	TArray<FWgpEntry> Shown;
	for (int32 I = 0; I < SelMachines.Num(); ++I)
	{
		Shown.Add(*SelEntry(I));
	}

	const double T1 = FPlatformTime::Seconds();
	AWgpShowroom* Room = GameMode.IsValid() ? GameMode->OpenShowroom(Shown, Error) : nullptr;
	UE_LOG(LogWgp, Display, TEXT("select: machine list %.0f ms, showroom open %.0f ms"), 1000.0 * (T1 - T0), 1000.0 * (FPlatformTime::Seconds() - T1));
	if (!Room)
	{
		ShowMessage(TEXT("機体選択の舞台を作れませんでした"), Error + TEXT("\n\n") + (S ? S->GetServerLogTail() : FString()));
		return;
	}
	for (int32 I = 0; I < SelMachines.Num(); ++I)
	{
		Room->SetEntry(I, *SelEntry(I));
		Room->SetPicked(I, bStoic && StoicPicked.ContainsByPredicate([this, I](const FString& Run) {
			return SelRuns[SelMachines[I]].ContainsByPredicate([&Run](const FWgpEntry& E) { return E.Run == Run; });
		}));
	}

	Screen = EScreen::Select;
	Backdrop->SetVisibility(EVisibility::Collapsed);
	SelectLayer->SetContent(BuildSelectOverlay());
	FocusFirst();
}

bool SWgpMenu::SelectKey(const FKey& K)
{
	AWgpShowroom* Room = GameMode.IsValid() ? GameMode->GetShowroom() : nullptr;
	if (!Room)
	{
		return false;
	}
	if (Now() < SelBusyUntil)
	{
		return true;  // the machine is dancing; wait
	}
	const int32 Focus = Room->GetFocus();
	auto Any = [&K](std::initializer_list<FKey> Keys) {
		for (const FKey& X : Keys)
		{
			if (K == X)
			{
				return true;
			}
		}
		return false;
	};
	// A pad may send a shoulder for a lettered button (WgpButtons): the letter wins.
	const bool bLetter = WgpButtons::IsLetter(K);
	if (!bLetter && Any({EKeys::Left, EKeys::A, EKeys::Gamepad_DPad_Left, EKeys::Gamepad_LeftStick_Left, EKeys::Gamepad_LeftShoulder}))
	{
		Room->Step(-1);
		PlaySe(false);
	}
	else if (!bLetter && Any({EKeys::Right, EKeys::D, EKeys::Gamepad_DPad_Right, EKeys::Gamepad_LeftStick_Right, EKeys::Gamepad_RightShoulder}))
	{
		Room->Step(1);
		PlaySe(false);
	}
	else if (Any({EKeys::Up, EKeys::W, EKeys::Gamepad_DPad_Up, EKeys::Gamepad_LeftStick_Up, EKeys::Down, EKeys::S, EKeys::Gamepad_DPad_Down, EKeys::Gamepad_LeftStick_Down}))
	{
		// Another run (training) of the same machine.
		const bool bUp = Any({EKeys::Up, EKeys::W, EKeys::Gamepad_DPad_Up, EKeys::Gamepad_LeftStick_Up});
		const FString& M = SelMachines[Focus];
		const int32 Count = SelRuns[M].Num();
		int32& R = SelRun.FindOrAdd(M);
		R = (R + (bUp ? Count - 1 : 1)) % FMath::Max(Count, 1);
		Room->SetEntry(Focus, *SelEntry(Focus));
		PlaySe(false);
	}
	else if (Any({EKeys::Enter, EKeys::SpaceBar, WgpButtons::A()}))
	{
		PlaySe(true);
		SelConfirm();
	}
	else if (Any({EKeys::C, WgpButtons::Y()}))
	{
		// Oval -> circuit -> straight -> oval.
		const bool bWasCircuit = bCircuit;
		bCircuit = !bStraight && !bCircuit;
		bStraight = bWasCircuit;
		PlaySe(false);
	}
	else if (Any({EKeys::N, EKeys::Tab, WgpButtons::X()}))
	{
		if (bSelStoic)
		{
			PlaySe(true);
			SelStartStoic();
		}
		else
		{
			NumNpcs = (NumNpcs + 1) % (WgpMaxRacers - FMath::Max(NumPlayers, 1) + 1);
			PlaySe(false);
		}
	}
	else if (bSelStoic && Any({EKeys::R, EKeys::Delete, EKeys::Gamepad_Special_Left}))
	{
		PlaySe(false);
		SelClearStoic();
	}
	else if (Any({EKeys::Escape, EKeys::BackSpace, WgpButtons::B()}))
	{
		Back();
	}
	else
	{
		return false;
	}
	return true;
}

FString SWgpMenu::StoicNames(int32 Column) const
{
	// Column 0: entries 1-4, column 1: 5-8, column 2: 9-12, one name per line.
	FString S;
	for (int32 I = Column * StoicPerColumn; I < FMath::Min(StoicPicked.Num(), (Column + 1) * StoicPerColumn); ++I)
	{
		const FString& Run = StoicPicked[I];
		if (const FWgpEntry* E = Entries.FindByPredicate([&Run](const FWgpEntry& X) { return X.Run == Run; }))
		{
			S += (S.IsEmpty() ? TEXT("") : TEXT("\n")) + WgpDisplayName(E->Machine).En;
		}
	}
	return S;
}

TSharedRef<SWidget> SWgpMenu::StoicColumn(int32 Column)
{
	// Left-aligned names; a column only shows (with its gap) once it has a name in it.
	return SNew(SBox).Padding(FMargin(Column > 0 ? 24.f : 0.f, 0.f, 0.f, 0.f))
		.Visibility_Lambda([this, Column]() { return StoicPicked.Num() > Column * StoicPerColumn ? EVisibility::HitTestInvisible : EVisibility::Collapsed; })
		[
			SNew(STextBlock).Font(SFont(15, 2)).ColorAndOpacity(SWhite)
			.Text(TAttribute<FText>::CreateLambda([this, Column]() { return FText::FromString(StoicNames(Column)); }))
		];
}

void SWgpMenu::SelClearStoic()
{
	// Take every machine off the grid at once.
	if (StoicPicked.Num() == 0)
	{
		return;
	}
	StoicPicked.Reset();
	if (AWgpShowroom* Room = GameMode.IsValid() ? GameMode->GetShowroom() : nullptr)
	{
		for (int32 I = 0; I < SelMachines.Num(); ++I)
		{
			Room->SetPicked(I, false);
		}
	}
	SelStamp = TEXT("CLEAR!");
	SelStampTime = Now();
}

void SWgpMenu::SelConfirm()
{
	AWgpShowroom* Room = GameMode.IsValid() ? GameMode->GetShowroom() : nullptr;
	const int32 Focus = SelFocus();
	const FWgpEntry* E = SelEntry(Focus);
	if (!Room || !E)
	{
		return;
	}
	if (bSelStoic)
	{
		// One run per machine: pressing again takes it off the grid.
		const TArray<FWgpEntry>& Runs = SelRuns[SelMachines[Focus]];
		const bool bOn = StoicPicked.ContainsByPredicate([&Runs](const FString& Run) {
			return Runs.ContainsByPredicate([&Run](const FWgpEntry& X) { return X.Run == Run; });
		});
		StoicPicked.RemoveAll([&Runs](const FString& Run) {
			return Runs.ContainsByPredicate([&Run](const FWgpEntry& X) { return X.Run == Run; });
		});
		if (bOn || StoicPicked.Num() >= WgpMaxRacers)
		{
			Room->SetPicked(Focus, false);
			SelStamp = bOn ? TEXT("CANCEL") : TEXT("FULL!");
			SelStampTime = Now();
			return;
		}
		StoicPicked.Add(E->Run);
		Room->SetPicked(Focus, true);
		Room->Emote(Focus);
		SelStamp = TEXT("ENTRY!");
		SelStampTime = Now();
		SelBusyUntil = Now() + 0.6;
		return;
	}

	// Arcade: this player's machine. Dance, then the next player or the race.
	Picked.Add(*E);
	Room->SetPicked(Focus, true);
	Room->Emote(Focus);
	SelStamp = TEXT("DECIDED!!");
	SelStampTime = Now();
	SelBusyUntil = Now() + 1.9;
	Timer = RegisterActiveTimer(1.9f, FWidgetActiveTimerDelegate::CreateLambda([this](double, float) {
		Timer.Reset();
		if (Picked.Num() < NumPlayers)
		{
			++Picking;
			if (AWgpShowroom* R = GameMode.IsValid() ? GameMode->GetShowroom() : nullptr)
			{
				R->SetPicked(R->GetFocus(), false);
			}
		}
		else
		{
			StartArcade();
		}
		return EActiveTimerReturnType::Stop;
	}));
}

void SWgpMenu::SelStartStoic()
{
	if (StoicPicked.Num() == 0)
	{
		SelStamp = TEXT("NO ENTRY");
		SelStampTime = Now();
		return;
	}
	FWgpRaceSetup Setup;
	Setup.Mode = EWgpMode::Stoic;
	Setup.bStraight = bStraight;
	Setup.bCircuit = bCircuit;
	for (const FString& Run : StoicPicked)
	{
		if (const FWgpEntry* E = Entries.FindByPredicate([&Run](const FWgpEntry& X) { return X.Run == Run; }))
		{
			Setup.Racers.AddDefaulted_GetRef().Entry = *E;
		}
	}
	if (GameMode.IsValid() && Setup.Racers.Num() > 0)
	{
		GameMode->StartRace(Setup);
	}
}

TSharedRef<SWidget> SWgpMenu::BuildSelectOverlay()
{
	auto Room = [this]() { return GameMode.IsValid() ? GameMode->GetShowroom() : nullptr; };
	auto Cur = [this]() { return SelEntry(SelFocus()); };
	auto Since = [this, Room]() { const AWgpShowroom* R = Room(); return R ? Now() - R->GetFocusTime() : 10.0; };
	auto Name = [Cur]() { const FWgpEntry* E = Cur(); return E ? WgpDisplayName(E->Machine) : FWgpDisplayName(); };
	auto Txt = [](TFunction<FString()> F) { return TAttribute<FText>::CreateLambda([F]() { return FText::FromString(F()); }); };

	// One stat row: label, value, and a slanted bar (Frac 0..1, < 0: no bar).
	auto Row = [&Txt](const FString& Label, TFunction<FString()> Value, TFunction<float()> Frac) -> TSharedRef<SWidget> {
		TSharedRef<SVerticalBox> Box = SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight()
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Bottom)
				[
					SNew(STextBlock).Text(FText::FromString(Label)).Font(SFont(13)).ColorAndOpacity(FLinearColor(0.75f, 0.75f, 0.75f))
				]
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Bottom)
				[
					SNew(STextBlock).Text(Txt(Value)).Font(SFont(21)).ColorAndOpacity(SWhite)
				]
			];
		if (Frac)
		{
			Box->AddSlot().AutoHeight().Padding(0.f, 2.f, 0.f, 0.f)
			[
				SNew(SBox).HeightOverride(6.f).RenderTransformPivot(FVector2D(0.5f, 0.5f)).RenderTransform(Xf(0.f, -0.8f))
				[
					SNew(SOverlay)
					+ SOverlay::Slot()[SNew(SImage).Image(FCoreStyle::Get().GetBrush("WhiteBrush")).ColorAndOpacity(FLinearColor(0.18f, 0.18f, 0.18f))]
					+ SOverlay::Slot().HAlign(HAlign_Left)
					[
						SNew(SBox).WidthOverride_Lambda([Frac]() { return FOptionalSize(330.f * FMath::Clamp(Frac(), 0.02f, 1.f)); })
						[
							SNew(SImage).Image(FCoreStyle::Get().GetBrush("WhiteBrush")).ColorAndOpacity(SRed)
						]
					]
				]
			];
		}
		return SNew(SBox).Padding(FMargin(0.f, 3.f))[Box];
	};

	const FTimespan ToLocal = FDateTime::Now() - FDateTime::UtcNow();
	TSharedRef<SVerticalBox> Stats = SNew(SVerticalBox);
	Stats->AddSlot().AutoHeight().Padding(0.f, 0.f, 0.f, 6.f)
	[
		SNew(STextBlock).Text(FText::FromString(TEXT("SPEC"))).Font(SFont(28, 0)).ColorAndOpacity(SRed)
		.RenderTransformPivot(FVector2D(0.f, 0.5f)).RenderTransform(Xf(0.f, -0.25f))
	];
	Stats->AddSlot().AutoHeight()[Row(TEXT("最高速（学習）"), [Cur]() { const FWgpEntry* E = Cur(); return E ? FString::Printf(TEXT("%.2f m/s"), E->SpeedMax) : FString(); },
		[this, Cur]() { const FWgpEntry* E = Cur(); return E ? float(E->SpeedMax / SelMaxSpeed) : 0.f; })];
	Stats->AddSlot().AutoHeight()[Row(TEXT("体長"), [Cur]() { const FWgpEntry* E = Cur(); return E ? FString::Printf(TEXT("%.2f m"), E->BodyLength) : FString(); },
		[Cur]() { const FWgpEntry* E = Cur(); return E ? float(E->BodyLength / 1.6) : 0.f; })];
	Stats->AddSlot().AutoHeight()[Row(TEXT("重さ"), [this, Room]() {
		const AWgpShowroom* R = Room();
		const int32 F = SelFocus();
		return R && R->GetSlots().IsValidIndex(F) ? FString::Printf(TEXT("%.2f kg"), R->GetSlots()[F].Mass) : FString();
	}, [this, Room]() {
		const AWgpShowroom* R = Room();
		const int32 F = SelFocus();
		return R && R->GetSlots().IsValidIndex(F) ? float(FMath::Loge(1.0 + R->GetSlots()[F].Mass) / FMath::Loge(1.0 + 60.0)) : 0.f;
	})];
	Stats->AddSlot().AutoHeight()[Row(TEXT("関節"), [Cur]() { const FWgpEntry* E = Cur(); return E ? FString::Printf(TEXT("%d"), E->Joints) : FString(); },
		[Cur]() { const FWgpEntry* E = Cur(); return E ? float(E->Joints / 8.0) : 0.f; })];
	Stats->AddSlot().AutoHeight()[Row(TEXT("学習"), [Cur]() { const FWgpEntry* E = Cur(); return E ? FString::Printf(TEXT("%d 回"), E->Iters) : FString(); },
		[Cur]() { const FWgpEntry* E = Cur(); return E ? float(E->Iters / 1500.0) : 0.f; })];
	Stats->AddSlot().AutoHeight()[Row(TEXT("学習した時間"), [Cur]() { const FWgpEntry* E = Cur(); return E && E->TrainSeconds > 0 ? Hms(E->TrainSeconds) : FString(TEXT("-")); }, nullptr)];
	Stats->AddSlot().AutoHeight()[Row(TEXT("学習した日"), [Cur, ToLocal]() {
		const FWgpEntry* E = Cur();
		return E ? (FDateTime::FromUnixTimestamp(int64(E->Mtime)) + ToLocal).ToString(TEXT("%m/%d %H:%M")) : FString();
	}, nullptr)];
	Stats->AddSlot().AutoHeight().Padding(0.f, 10.f, 0.f, 0.f)
	[
		SNew(SBorder)
		.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
		.BorderBackgroundColor(FLinearColor(1.f, 1.f, 1.f, 0.08f))
		.Padding(FMargin(10.f, 6.f))
		[
			SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight()
			[
				SNew(STextBlock).Font(SFont(15)).ColorAndOpacity(SWhite).Text(Txt([this]() {
					const int32 F = SelFocus();
					if (!SelMachines.IsValidIndex(F))
					{
						return FString();
					}
					const int32 Count = SelRuns[SelMachines[F]].Num();
					const int32* R = SelRun.Find(SelMachines[F]);
					return FString::Printf(TEXT("▲▼ 学習版  %d / %d%s"), (R ? *R : 0) + 1, Count, (R ? *R : 0) == 0 ? TEXT("  （最新）") : TEXT(""));
				}))
			]
			+ SVerticalBox::Slot().AutoHeight()
			[
				SNew(STextBlock).Font(SFont(12, 0, FLinearColor::Black, "Regular")).ColorAndOpacity(FLinearColor(0.7f, 0.7f, 0.7f)).Text(Txt([Cur]() {
					const FWgpEntry* E = Cur();
					return E ? E->Run : FString();
				}))
			]
		]
	];

	return SNew(SOverlay)
		// Header: a red slab with the screen's name, tilted.
		+ SOverlay::Slot().HAlign(HAlign_Left).VAlign(VAlign_Top).Padding(FMargin(-60.f, 58.f, 0.f, 0.f))
		[
			SNew(SOverlay)
			+ SOverlay::Slot()
			[
				SNew(SBox).RenderTransformPivot(FVector2D(0.f, 0.5f)).RenderTransform(Xf(-5.f, -0.35f))[Slab(SRed, 900.f, 118.f)]
			]
			+ SOverlay::Slot().Padding(FMargin(110.f, 4.f, 0.f, 0.f))
			[
				SNew(STextBlock).Font(SFont(66, 3)).ColorAndOpacity(SWhite)
				.RenderTransformPivot(FVector2D(0.f, 0.5f)).RenderTransform(Xf(-5.f, -0.25f))
				.Text(Txt([this]() { return bSelStoic ? FString(TEXT("ENTRY SELECT")) : FString(TEXT("MACHINE SELECT")); }))
			]
			+ SOverlay::Slot().Padding(FMargin(150.f, 118.f, 0.f, 0.f))
			[
				SNew(SBorder).BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush")).BorderBackgroundColor(SWhite).Padding(FMargin(16.f, 2.f))
				.RenderTransformPivot(FVector2D(0.f, 0.5f)).RenderTransform(Xf(-5.f, -0.3f))
				[
					SNew(STextBlock).Font(SFont(22)).ColorAndOpacity(FLinearColor::Black).Text(Txt([this]() {
						if (bSelStoic)
						{
							return FString(FString::Printf(TEXT("出走させる機体を選べ（最大%d台）"), WgpMaxRacers));
						}
						return Mode == EWgpMode::ArcadeMulti ? FString::Printf(TEXT("P%d の機体を選べ"), Picking + 1) : FString(TEXT("相棒を選べ"));
					}))
				]
			]
		]
		// Index: big outlined number at the top right; pops on every turn of the ring.
		+ SOverlay::Slot().HAlign(HAlign_Right).VAlign(VAlign_Top).Padding(FMargin(0.f, 18.f, 60.f, 0.f))
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Bottom)
			[
				SNew(STextBlock).Font(SFont(92, 5, SRed)).ColorAndOpacity(SWhite)  // Dela is tall: kept clear of ENTRY below
				.RenderTransformPivot(FVector2D(0.5f, 0.5f))
				.RenderTransform_Lambda([Since]() { return Xf(-8.f, -0.2f, FVector2D::ZeroVector, 1.f + 0.35f * (1.f - EaseOut(Since() / 0.25))); })
				.Text(Txt([this]() { return FString::Printf(TEXT("%02d"), SelFocus() + 1); }))
			]
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Bottom).Padding(FMargin(6.f, 0.f, 0.f, 22.f))
			[
				SNew(STextBlock).Font(SFont(40, 2)).ColorAndOpacity(SRed)
				.RenderTransformPivot(FVector2D(0.5f, 0.5f)).RenderTransform(Xf(-8.f, -0.2f))
				.Text(Txt([this]() { return FString::Printf(TEXT("/%02d"), SelMachines.Num()); }))
			]
		]
		// Stoic entries so far, under the index.
		+ SOverlay::Slot().HAlign(HAlign_Right).VAlign(VAlign_Top).Padding(FMargin(0.f, 190.f, 60.f, 0.f))
		[
			// The count, then the names in three columns of up to four (1-4, 5-8, 9-12), smaller
			// than the count, so the list stays clear of the spec card below.
			SNew(SVerticalBox)
			.Visibility_Lambda([this]() { return bSelStoic ? EVisibility::HitTestInvisible : EVisibility::Collapsed; })
			+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Right)
			[
				SNew(STextBlock).Font(SFont(20, 2)).ColorAndOpacity(SWhite)
				.Text(Txt([this]() { return FString::Printf(TEXT("ENTRY  %d / %d"), StoicPicked.Num(), WgpMaxRacers); }))
			]
			+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Right).Padding(FMargin(0.f, 4.f, 0.f, 0.f))
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().AutoWidth()[StoicColumn(0)]
				+ SHorizontalBox::Slot().AutoWidth()[StoicColumn(1)]
				+ SHorizontalBox::Slot().AutoWidth()[StoicColumn(2)]
			]
		]
		// Spec card on the right, slides in from the right.
		+ SOverlay::Slot().HAlign(HAlign_Right).VAlign(VAlign_Bottom).Padding(FMargin(0.f, 0.f, 70.f, 92.f))
		[
			SNew(SBox).WidthOverride(370.f)
			.RenderTransformPivot(FVector2D(0.5f, 0.5f))
			.RenderTransform_Lambda([Since]() { return Xf(0.f, 0.f, FVector2D(520.0 * (1.0 - EaseOut((Since() - 0.05) / 0.3)), 0.0)); })
			[
				SNew(SOverlay)
				+ SOverlay::Slot()
				[
					SNew(SBox).RenderTransformPivot(FVector2D(0.5f, 0.5f)).RenderTransform(Xf(-2.f, -0.12f))
					[
						SNew(SBorder).BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush")).BorderBackgroundColor(SBlack)
					]
				]
				+ SOverlay::Slot().HAlign(HAlign_Left).VAlign(VAlign_Fill).Padding(FMargin(-10.f, 0.f, 0.f, 0.f))
				[
					SNew(SBox).RenderTransformPivot(FVector2D(0.5f, 0.5f)).RenderTransform(Xf(-2.f, -0.12f))[Slab(SRed, 10.f, 10.f)]
				]
				+ SOverlay::Slot().Padding(FMargin(24.f, 14.f, 24.f, 16.f))
				[
					Stats
				]
			]
		]
		// Name plate: black band from the left edge, the name huge and tilted, slides in.
		+ SOverlay::Slot().HAlign(HAlign_Left).VAlign(VAlign_Bottom).Padding(FMargin(-80.f, 0.f, 0.f, 120.f))
		[
			SNew(SBox)
			.RenderTransformPivot(FVector2D(0.f, 0.5f))
			.RenderTransform_Lambda([Since]() { return Xf(-4.f, 0.f, FVector2D(-900.0 * (1.0 - EaseOut(Since() / 0.28)), 0.0)); })
			[
				SNew(SOverlay)
				// Both bands take the width of the name (the overlay sizes to it), a little past its end.
				+ SOverlay::Slot().VAlign(VAlign_Bottom).Padding(FMargin(0.f, 0.f, -30.f, -14.f))[SNew(SBox).HeightOverride(16.f)[SNew(SImage).Image(FCoreStyle::Get().GetBrush("WhiteBrush")).ColorAndOpacity(SRed)]]
				+ SOverlay::Slot()
				[
					SNew(SBox).HeightOverride(210.f).RenderTransformPivot(FVector2D(0.5f, 0.5f)).RenderTransform(Xf(0.f, -0.3f))[SNew(SImage).Image(FCoreStyle::Get().GetBrush("WhiteBrush")).ColorAndOpacity(SBlack)]
				]
				+ SOverlay::Slot().Padding(FMargin(150.f, 6.f, 100.f, 0.f))
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight()
					[
						SNew(STextBlock).Font(SFont(96, 4)).ColorAndOpacity(SWhite)
						.RenderTransformPivot(FVector2D(0.f, 0.5f)).RenderTransform(Xf(0.f, -0.22f))
						.Text(Txt([Name]() { return Name().En; }))
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(20.f, 0.f, 0.f, 0.f))
					[
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().AutoWidth()
						[
							SNew(SBorder).BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush")).BorderBackgroundColor(SWhite).Padding(FMargin(14.f, 1.f))
							.RenderTransformPivot(FVector2D(0.5f, 0.5f)).RenderTransform(Xf(0.f, -0.3f))
							[
								SNew(STextBlock).Font(SFont(28)).ColorAndOpacity(FLinearColor::Black).Text(Txt([Name]() { return Name().Ja; }))
							]
						]
						+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(14.f, 0.f, 0.f, 0.f))
						[
							SNew(SBorder).BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush")).BorderBackgroundColor(SRed).Padding(FMargin(14.f, 3.f))
							.RenderTransformPivot(FVector2D(0.5f, 0.5f)).RenderTransform(Xf(0.f, -0.3f))
							[
								SNew(STextBlock).Font(SFont(22)).ColorAndOpacity(SWhite).Text(Txt([Cur, Name]() { const FWgpEntry* E = Cur(); const FString N = Name().Nick; return !N.IsEmpty() ? N : E ? E->Kind() : FString(); }))
							]
						]
					]
				]
			]
		]
		// Machines still loading in the background (they pop onto their pedestals as they
		// arrive): a slanted counter under the header, and "LOADING" where the focused machine
		// will stand while it is not there yet.
		+ SOverlay::Slot().HAlign(HAlign_Left).VAlign(VAlign_Top).Padding(FMargin(170.f, 190.f, 0.f, 0.f))
		[
			SNew(SBorder).BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush")).BorderBackgroundColor(SBlack).Padding(FMargin(16.f, 3.f))
			.Visibility_Lambda([Room]() { const AWgpShowroom* R = Room(); return R && R->GetLoaded() < R->GetSlots().Num() ? EVisibility::HitTestInvisible : EVisibility::Collapsed; })
			.RenderTransformPivot(FVector2D(0.f, 0.5f)).RenderTransform(Xf(-5.f, -0.3f))
			[
				SNew(STextBlock).Font(SFont(20)).ColorAndOpacity(SWhite).Text(Txt([this, Room]() {
					const AWgpShowroom* R = Room();
					const int32 Dots = int32(Now() * 3.0) % 4;
					return R ? FString::Printf(TEXT("NOW LOADING%s  %d / %d"), *FString::ChrN(Dots, TEXT('.')), R->GetLoaded(), R->GetSlots().Num()) : FString();
				}))
			]
		]
		+ SOverlay::Slot().HAlign(HAlign_Left).VAlign(VAlign_Top).Padding(FMargin(560.f, 330.f, 0.f, 0.f))
		[
			SNew(STextBlock).Font(SFont(54, 3, SRed)).ColorAndOpacity(SWhite)
			.Visibility_Lambda([Room]() { const AWgpShowroom* R = Room(); return R && !R->IsFocusLoaded() ? EVisibility::HitTestInvisible : EVisibility::Collapsed; })
			.RenderTransformPivot(FVector2D(0.5f, 0.5f))
			.RenderTransform_Lambda([this]() { return Xf(-8.f, -0.25f, FVector2D::ZeroVector, 1.f + 0.06f * FMath::Sin(float(Now()) * 8.f)); })
			.Text(FText::FromString(TEXT("LOADING")))
		]
		// "DECIDED!!" stamp while the machine dances.
		+ SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Center).Padding(FMargin(0.f, 0.f, 0.f, 180.f))
		[
			SNew(SBorder).BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush")).BorderBackgroundColor(SRed).Padding(FMargin(40.f, 4.f))
			.Visibility_Lambda([this]() { return Now() - SelStampTime < 1.4 ? EVisibility::HitTestInvisible : EVisibility::Collapsed; })
			.RenderTransformPivot(FVector2D(0.5f, 0.5f))
			.RenderTransform_Lambda([this]() { return Xf(-9.f, -0.3f, FVector2D::ZeroVector, 1.f + 1.5f * (1.f - EaseOut((Now() - SelStampTime) / 0.18))); })
			[
				SNew(STextBlock).Font(SFont(84, 4)).ColorAndOpacity(SWhite).Text(Txt([this]() { return SelStamp; }))
			]
		]
		// Legend along the bottom.
		+ SOverlay::Slot().HAlign(HAlign_Fill).VAlign(VAlign_Bottom)
		[
			SNew(SBorder).BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush")).BorderBackgroundColor(SBlack).Padding(FMargin(40.f, 14.f))
			[
				// Shrinks to fit when the keys are wider than the screen (stoic has one more).
				SNew(SScaleBox).Stretch(EStretch::ScaleToFit).StretchDirection(EStretchDirection::DownOnly).HAlign(HAlign_Left)
				[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().AutoWidth()[Key(TEXT("◀ ▶ / ← →"), FText::FromString(TEXT("Machine")))]
				+ SHorizontalBox::Slot().AutoWidth()[Key(TEXT("▲ ▼ / ↑ ↓"), FText::FromString(TEXT("Version")))]
				+ SHorizontalBox::Slot().AutoWidth()[Key(TEXT("A / Space"), Txt([this]() { return bSelStoic ? FString(TEXT("Add / Remove")) : FString(TEXT("Select")); }))]
				+ SHorizontalBox::Slot().AutoWidth()[Key(TEXT("X / Tab"), Txt([this]() { return bSelStoic ? FString(TEXT("Start Race")) : FString::Printf(TEXT("NPC: %d"), NumNpcs); }))]
				+ SHorizontalBox::Slot().AutoWidth()[SNew(SBox).Visibility_Lambda([this]() { return bSelStoic ? EVisibility::Visible : EVisibility::Collapsed; })[Key(TEXT("− / R"), FText::FromString(TEXT("Clear All")))]]
				+ SHorizontalBox::Slot().AutoWidth()[Key(TEXT("Y / C"), Txt([this]() { return FString(bStraight ? TEXT("Course: Straight") : bCircuit ? TEXT("Course: Circuit") : TEXT("Course: Oval")); }))]
				+ SHorizontalBox::Slot().AutoWidth()[Key(TEXT("B / Esc"), FText::FromString(TEXT("Back")))]
				+ SHorizontalBox::Slot().AutoWidth()[Key(TEXT("F11"), FText::FromString(TEXT("Fullscreen")))]
				]
			]
		];
}

// ---------------------------------------------------------------------------------------
// Title: the WEIRD GP logotype slams in letter by letter over a rotating sunburst and speed
// stripes, then the menu cascades in. A red / black wipe covers every screen change.
// ---------------------------------------------------------------------------------------

void SWgpMenu::Wipe(TFunction<void()> Then)
{
	WipeStart = Now();
	TSharedPtr<FActiveTimerHandle> Pending;
	RegisterActiveTimer(0.24f, FWidgetActiveTimerDelegate::CreateLambda([Then](double, float) {
		if (Then)
		{
			Then();
		}
		return EActiveTimerReturnType::Stop;
	}));
}

TSharedRef<SWidget> SWgpMenu::BuildWipe()
{
	// Two slanted slabs, red then black, sweep left to right; the screen changes while they
	// cover it.
	auto Slide = [this](float Lag) {
		return [this, Lag]() {
			const FVector2D Size = GetCachedGeometry().GetLocalSize();
			const double T = (Now() - WipeStart - Lag) / 0.5;
			const float E = T <= 0.0 ? 0.f : T >= 1.0 ? 1.f : float(0.5 - 0.5 * FMath::Cos(UE_DOUBLE_PI * T));
			return Xf(0.f, -0.45f, FVector2D(FMath::Lerp(-2.0 * Size.X, 1.6 * Size.X, double(E)), 0.0));
		};
	};
	auto Slab2 = [this](FLinearColor C, float Lag, TFunction<FSlateRenderTransform()> Move) {
		return SNew(SImage).Image(FCoreStyle::Get().GetBrush("WhiteBrush")).ColorAndOpacity(C)
			.RenderTransformPivot(FVector2D(0.5f, 0.5f))
			.RenderTransform_Lambda([Move]() { return TOptional<FSlateRenderTransform>(Move()); });
	};
	return SNew(SOverlay)
		.Visibility_Lambda([this]() { return Now() - WipeStart < 0.62 ? EVisibility::HitTestInvisible : EVisibility::Collapsed; })
		+ SOverlay::Slot()[Slab2(SRed, 0.f, Slide(0.f))]
		+ SOverlay::Slot()[Slab2(FLinearColor(0.01f, 0.01f, 0.01f), 0.06f, Slide(0.06f))];
}

void SWgpMenu::ShowTitle()
{
	StopTimer();
	FirstFocus.Reset();
	TitleItems.Reset();
	TitleItems.Add({TEXT("ARCADE"), TEXT("アーケード 1人プレイ"), [this]() {
		Mode = EWgpMode::ArcadeSingle;
		NumPlayers = 1;
		Picking = 0;
		Picked.Reset();
		ShowWaiting([this]() { ShowSelect(false); });
	}});
	TitleItems.Add({TEXT("VERSUS"), TEXT("マルチプレイ（画面分割）"), [this]() {
		Mode = EWgpMode::ArcadeMulti;
		ShowPlayerCount();
	}});
	TitleItems.Add({TEXT("STOIC"), TEXT("ストイック（観戦）"), [this]() {
		Mode = EWgpMode::Stoic;
		ShowWaiting([this]() { ShowSelect(true); });
	}});
	TitleItems.Add({TEXT("GARAGE"), TEXT("ガレージ"), [this]() { ShowGarage(); }});
	TitleItems.Add({TEXT("QUIT"), TEXT("終了"), [this]() {
		if (GameMode.IsValid())
		{
			UKismetSystemLibrary::QuitGame(GameMode.Get(), UGameplayStatics::GetPlayerController(GameMode.Get(), 0), EQuitPreference::Quit, false);
		}
	}});
	// A public build (Config/DefaultGame.ini [WeirdGP] WatchOnly=True, or -WgpWatchOnly) offers
	// only watching and quitting: the arcade modes and the garage are shown greyed out.
	bool bWatchOnly = FParse::Param(FCommandLine::Get(), TEXT("WgpWatchOnly")) || WgpDist::IsTrue(TEXT("WatchOnly"));
	if (!bWatchOnly && GConfig)
	{
		GConfig->GetBool(TEXT("WeirdGP"), TEXT("WatchOnly"), bWatchOnly, GGameIni);
	}
	if (bWatchOnly)
	{
		for (FTitleItem& It : TitleItems)
		{
			It.bEnabled = It.En == TEXT("STOIC") || It.En == TEXT("QUIT");
		}
	}
	TitleSel = FMath::Clamp(TitleSel, 0, TitleItems.Num() - 1);
	if (!TitleItems[TitleSel].bEnabled)
	{
		TitleSel = TitleStep(TitleSel, 1);
	}

	Screen = EScreen::Title;
	if (GameMode.IsValid() && GameMode->GetShowroom())
	{
		GameMode->CloseShowroom();
	}
	if (GameMode.IsValid())
	{
		GameMode->EndDemo();
	}
	TitleStart = Now();
	TitleFeature.Reset();
	bTitleFeatureTried = false;
	TitleFeatureAt = -10.0;
	Backdrop->SetVisibility(EVisibility::Collapsed);
	SelectLayer->SetContent(BuildTitle());
	FocusFirst();

	// Warm up the sidecar connection while the player looks at the title; once the logo is
	// in, put a machine on stage behind it.
	Timer = RegisterActiveTimer(0.25f, FWidgetActiveTimerDelegate::CreateLambda([this](double, float) {
		UWgpSimSubsystem* S = Sim();
		if (S && !S->IsConnected())
		{
			S->EnsureConnected();
		}
		if (S && S->IsConnected() && !bTitleFeatureTried && Now() - TitleStart > 1.4 && Now() - WipeStart > 0.6)
		{
			OpenTitleFeature();
		}
		if (TitleFeatureAt < 0.0 && HasTitleFeature())
		{
			TitleFeatureAt = Now();
		}
		return EActiveTimerReturnType::Continue;
	}));
}

void SWgpMenu::OpenTitleFeature()
{
	bTitleFeatureTried = true;
	if (FParse::Param(FCommandLine::Get(), TEXT("WgpNoTitleDemo")))
	{
		return;  // -WgpNoTitleDemo: the plain title (tests)
	}
	UWgpSimSubsystem* S = Sim();
	TArray<FWgpEntry> All;
	FString Error;
	if (!S || !GameMode.IsValid() || !S->ListEntries(All, Error) || All.Num() == 0)
	{
		return;
	}
	// The newest run of each machine trained to steer flat out (it laps the circuit; one-joint
	// machines cannot turn), machines with a ring name first.
	TMap<FString, FWgpEntry> Newest;
	for (const FWgpEntry& E : All)
	{
		const FString& B = E.Base.IsEmpty() ? E.Run : E.Base;
		if (!(E.bSteer || B.StartsWith(TEXT("steer_"))) || E.Joints < 2)
		{
			continue;
		}
		// Only machines whose steer run actually follows a turning heading at a good pace
		// (lab eval_steer: mean heading error well under 45 deg, several m in 20 s).
		static const TSet<FString> GoodSteerers = {TEXT("ph_cabinet"), TEXT("sf_ender3"), TEXT("ph_binoculars"), TEXT("ph_toolchest"),
			TEXT("ph_vice"), TEXT("ph_microscope"), TEXT("sf_turntable"), TEXT("ph_laptop")};
		if (!GoodSteerers.Contains(E.Machine))
		{
			continue;
		}
		FWgpEntry* Have = Newest.Find(E.Machine);
		if (!Have || E.Mtime > Have->Mtime)
		{
			Newest.Add(E.Machine, E);
		}
	}
	TArray<FWgpEntry> Pool;
	for (const TPair<FString, FWgpEntry>& P : Newest)
	{
		if (!WgpDisplayName(P.Key).Nick.IsEmpty())
		{
			Pool.Add(P.Value);
		}
	}
	if (Pool.Num() == 0)
	{
		Newest.GenerateValueArray(Pool);
	}
	if (Pool.Num() == 0)
	{
		UE_LOG(LogWgp, Display, TEXT("title: no machine that can lap the circuit (%d entries)"), All.Num());
		return;
	}
	FString Forced;  // -WgpTitleMachine=<machine>: always this one (screenshots)
	FParse::Value(FCommandLine::Get(), TEXT("WgpTitleMachine="), Forced);
	const FWgpEntry* Pick = Forced.IsEmpty() ? nullptr : Pool.FindByPredicate([&Forced](const FWgpEntry& E) { return E.Machine == Forced || E.Machine.EndsWith(TEXT("_") + Forced); });
	const FWgpEntry E = Pick ? *Pick : Pool[FMath::RandRange(0, Pool.Num() - 1)];
	if (!GameMode->StartDemo(E))
	{
		UE_LOG(LogWgp, Warning, TEXT("title: no featured machine"));
		return;
	}
	TitleFeature = E;
	UE_LOG(LogWgp, Display, TEXT("title: featuring %s (%s)"), *E.Machine, *E.Run);
}

bool SWgpMenu::HasTitleFeature() const
{
	return Screen == EScreen::Title && TitleFeature.IsSet() && GameMode.IsValid() && GameMode->IsDemoShowing();
}

bool SWgpMenu::IsTitleSettled() const
{
	if (Screen != EScreen::Title)
	{
		return true;
	}
	return bTitleFeatureTried && (!TitleFeature.IsSet() || Now() - TitleFeatureAt > 1.0 && TitleFeatureAt > 0.0);
}

bool SWgpMenu::TitleKey(const FKey& K)
{
	if (Now() - TitleStart < 0.3 || Now() - WipeStart < 0.6)
	{
		return true;
	}
	auto Any = [&K](std::initializer_list<FKey> Keys) {
		for (const FKey& X : Keys)
		{
			if (K == X)
			{
				return true;
			}
		}
		return false;
	};
	if (Any({EKeys::Up, EKeys::W, EKeys::Gamepad_DPad_Up, EKeys::Gamepad_LeftStick_Up}))
	{
		TitleSel = TitleStep(TitleSel, -1);
		TitleSelTime = Now();
		PlaySe(false);
	}
	else if (Any({EKeys::Down, EKeys::S, EKeys::Gamepad_DPad_Down, EKeys::Gamepad_LeftStick_Down}))
	{
		TitleSel = TitleStep(TitleSel, 1);
		TitleSelTime = Now();
		PlaySe(false);
	}
	else if (Any({EKeys::Enter, EKeys::SpaceBar, WgpButtons::A()}))
	{
		TitleConfirm(TitleSel);
	}
	else
	{
		return false;
	}
	return true;
}

int32 SWgpMenu::TitleStep(int32 From, int32 Dir) const
{
	const int32 N = TitleItems.Num();
	for (int32 K = 1; K <= N; ++K)
	{
		const int32 I = ((From + Dir * K) % N + N) % N;
		if (TitleItems[I].bEnabled)
		{
			return I;
		}
	}
	return From;
}

void SWgpMenu::TitleConfirm(int32 Index)
{
	if (!TitleItems.IsValidIndex(Index) || !TitleItems[Index].bEnabled || Now() - WipeStart < 0.6)
	{
		return;
	}
	TitleSel = Index;
	TitlePickTime = Now();
	PlaySe(true);
	TFunction<void()> Do = TitleItems[Index].Do;
	Wipe([Do]() { Do(); });
}

TSharedRef<SWidget> SWgpMenu::BuildTitle()
{
	auto T = [this]() { return Now() - TitleStart; };
	auto ScreenSize = [this]() { return GetCachedGeometry().GetLocalSize(); };
	const FSlateBrush* White = FCoreStyle::Get().GetBrush("WhiteBrush");
	const double TLetters = 0.3, LetterGap = 0.085;
	const double TGp = TLetters + 5 * LetterGap + 0.16;
	const double TMenu = TGp + 0.45;

	// Shake after each letter lands, a big one when GP lands; and a glitch every few seconds.
	auto Shake = [T, TLetters, LetterGap, TGp]() {
		const double Now = T();
		double Amp = 0.0;
		for (int32 K = 0; K < 5; ++K)
		{
			const double D = Now - (TLetters + K * LetterGap + 0.12);
			if (D > 0.0 && D < 0.15)
			{
				Amp = FMath::Max(Amp, 7.0 * (1.0 - D / 0.15));
			}
		}
		const double D = Now - (TGp + 0.12);
		if (D > 0.0 && D < 0.45)
		{
			Amp = FMath::Max(Amp, 26.0 * (1.0 - D / 0.45));
		}
		return FVector2D(Amp * FMath::Sin(Now * 97.0), Amp * FMath::Cos(Now * 71.0));
	};
	auto Glitch = [T, TMenu]() {
		const double Now = T() - TMenu - 1.5;
		if (Now < 0.0)
		{
			return 0.0;
		}
		const double Ph = FMath::Fmod(Now, 3.4);
		return Ph < 0.16 ? (FMath::Sin(Ph * 180.0) > 0.0 ? 1.0 : -1.0) : 0.0;
	};

	// One ransom-note letter: its own box, colour, size and tilt; drops in huge and slams down.
	struct FLetter { const TCHAR* Ch; FLinearColor Bg, Fg; int32 Size; float Rot; float Y; };
	const FLetter Letters[] = {
		{TEXT("W"), FLinearColor(0.f, 0.f, 0.f), SWhite, 150, -8.f, 0.f},
		{TEXT("E"), SWhite, FLinearColor(0.f, 0.f, 0.f), 118, 7.f, 22.f},
		{TEXT("I"), SRed, SWhite, 160, -3.f, -10.f},
		{TEXT("R"), FLinearColor(0.f, 0.f, 0.f), SRed, 128, 10.f, 14.f},
		{TEXT("D"), SWhite, SRed, 146, -6.f, -4.f},
	};
	TSharedRef<SHorizontalBox> Word = SNew(SHorizontalBox);
	for (int32 K = 0; K < 5; ++K)
	{
		const FLetter L = Letters[K];
		const double At = TLetters + K * LetterGap;
		Word->AddSlot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(K == 0 ? 0.f : -6.f, L.Y, 0.f, 0.f))
		[
			SNew(SBorder).BorderImage(White).BorderBackgroundColor(L.Bg).Padding(FMargin(16.f, -6.f, 16.f, -14.f))
			.Visibility_Lambda([T, At]() { return T() >= At ? EVisibility::HitTestInvisible : EVisibility::Hidden; })
			.RenderTransformPivot(FVector2D(0.5f, 0.5f))
			.RenderTransform_Lambda([T, At, L]() {
				const float E = EaseOut((T() - At) / 0.13);
				return Xf(L.Rot + 50.f * (1.f - E) * (L.Rot > 0 ? 1.f : -1.f), -0.12f, FVector2D(0.0, -120.0 * (1.0 - E)), 1.f + 3.f * (1.f - E));
			})
			[
				SNew(STextBlock).Text(FText::FromString(L.Ch)).Font(SFont(L.Size, L.Fg == SRed ? 0 : 0)).ColorAndOpacity(L.Fg)
			]
		];
	}
	// "GP": huge red italic with a black shadow, a cyan / red ghost when it glitches.
	auto GpText = [](FLinearColor C, int32 Outline, FLinearColor OC) {
		return SNew(STextBlock).Text(FText::FromString(TEXT("GP"))).Font(SFont(250, Outline, OC)).ColorAndOpacity(C);
	};
	TSharedRef<SWidget> Gp = SNew(SBox)
		.Visibility_Lambda([T, TGp]() { return T() >= TGp ? EVisibility::HitTestInvisible : EVisibility::Hidden; })
		.RenderTransformPivot(FVector2D(0.5f, 0.5f))
		.RenderTransform_Lambda([T, TGp]() {
			const float E = EaseOut((T() - TGp) / 0.15);
			const float Breath = 1.f + 0.015f * FMath::Sin(float(T()) * 2.4f);
			return Xf(-6.f - 30.f * (1.f - E), -0.28f, FVector2D(260.0 * (1.0 - E), 0.0), Breath * (1.f + 4.f * (1.f - E)));
		})
		[
			SNew(SOverlay)
			+ SOverlay::Slot().Padding(FMargin(14.f, 14.f, 0.f, 0.f))[GpText(FLinearColor(0.f, 0.f, 0.f, 0.9f), 0, FLinearColor::Black)]
			+ SOverlay::Slot()
			[
				SNew(SBox)
				.Visibility_Lambda([Glitch]() { return Glitch() != 0.0 ? EVisibility::HitTestInvisible : EVisibility::Hidden; })
				.RenderTransform_Lambda([Glitch]() { return Xf(0.f, 0.f, FVector2D(-22.0 * Glitch(), 4.0)); })
				[GpText(FLinearColor(0.f, 0.9f, 1.f, 0.85f), 0, FLinearColor::Black)]
			]
			+ SOverlay::Slot()[GpText(SRed, 9, SWhite)]
		];

	TSharedRef<SWidget> Logo = SNew(SBox)
		.RenderTransformPivot(FVector2D(0.5f, 0.5f))
		.RenderTransform_Lambda([Shake, Glitch]() {
			const double G = Glitch();
			return Xf(-4.f, float(0.35 * G), Shake() + FVector2D(18.0 * G, 0.0));
		})
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)[Word]
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(10.f, 0.f, 0.f, 0.f))[Gp]
		];

	// Sunburst: thin rays turning slowly behind the logo.
	TSharedRef<SOverlay> Burst = SNew(SOverlay);
	for (int32 K = 0; K < 12; ++K)
	{
		Burst->AddSlot().HAlign(HAlign_Center).VAlign(VAlign_Center)
		[
			SNew(SBox).WidthOverride(4200.f).HeightOverride(K % 2 ? 70.f : 150.f)
			.RenderTransformPivot(FVector2D(0.5f, 0.5f))
			.RenderTransform_Lambda([T, K]() {
				const float E = EaseOut(T() / 0.6);
				return Xf(float(K * 15.0 + T() * 5.0), 0.f, FVector2D::ZeroVector, E);
			})
			[
				SNew(SImage).Image(White).ColorAndOpacity(K % 2 ? FLinearColor(0.5f, 0.0f, 0.02f, 0.35f) : FLinearColor(0.35f, 0.0f, 0.01f, 0.45f))
			]
		];
	}
	// Speed stripes racing right to left.
	TSharedRef<SOverlay> Stripes = SNew(SOverlay);
	for (int32 K = 0; K < 14; ++K)
	{
		const float Wd = 6.f + float((K * 37) % 50);
		const double Speed = 900.0 + (K * 211) % 1300;
		const double Off = (K * 389) % 2600;
		Stripes->AddSlot().HAlign(HAlign_Left).VAlign(VAlign_Center)
		[
			SNew(SBox).WidthOverride(Wd).HeightOverride(2600.f)
			.RenderTransformPivot(FVector2D(0.5f, 0.5f))
			.RenderTransform_Lambda([T, ScreenSize, Speed, Off]() {
				const double Span = ScreenSize().X + 800.0;
				const double X = Span - FMath::Fmod(Off + T() * Speed, Span) - 400.0;
				return Xf(22.f, 0.f, FVector2D(X, 0.0));
			})
			[
				SNew(SImage).Image(White).ColorAndOpacity(K % 3 == 0 ? FLinearColor(1.f, 1.f, 1.f, 0.10f) : FLinearColor(0.9f, 0.05f, 0.08f, 0.22f))
			]
		];
	}

	// Menu: a diagonal cascade of items; the selected one sits on a red slab and wobbles.
	TSharedRef<SVerticalBox> Items = SNew(SVerticalBox);
	static FButtonStyle Bare = FButtonStyle().SetNormal(FSlateNoResource()).SetHovered(FSlateNoResource()).SetPressed(FSlateNoResource()).SetNormalPadding(FMargin(0)).SetPressedPadding(FMargin(0));
	for (int32 K = 0; K < TitleItems.Num(); ++K)
	{
		const double At = TMenu + 0.06 * K;
		auto Sel = [this, K]() { return TitleSel == K; };
		Items->AddSlot().AutoHeight().Padding(FMargin(-34.f * K, 0.f, 0.f, 2.f)).HAlign(HAlign_Left)
		[
			SNew(SButton).ButtonStyle(&Bare).ContentPadding(FMargin(0.f))
			.OnHovered_Lambda([this, K]() { if (TitleSel != K && TitleItems[K].bEnabled) { TitleSel = K; TitleSelTime = Now(); } })
			.OnClicked_Lambda([this, K]() { TitleConfirm(K); return FReply::Handled(); })
			.IsFocusable(false)
			[
				SNew(SBox)
				.Visibility_Lambda([T, At]() { return T() >= At ? EVisibility::Visible : EVisibility::Hidden; })
				.RenderTransformPivot(FVector2D(0.f, 0.5f))
				.RenderTransform_Lambda([this, T, At, K, Sel]() {
					const float In = EaseOut((T() - At) / 0.25);
					const bool bSel = Sel();
					const float Pop = bSel ? 1.f + 0.25f * EaseOut((Now() - TitleSelTime) / 0.12) : 1.f;
					const float Wob = bSel ? 1.5f * FMath::Sin(float(Now()) * 3.2f) : 0.f;
					// The picked item flies off to the right.
					const double Fly = Now() - TitlePickTime < 0.6 && TitleSel == K ? 900.0 * EaseOut((Now() - TitlePickTime) / 0.4) : 0.0;
					return Xf(-6.f + Wob, -0.25f, FVector2D(700.0 * (1.0 - In) + Fly, 0.0), Pop);
				})
				[
					SNew(SOverlay)
					+ SOverlay::Slot().HAlign(HAlign_Left).VAlign(VAlign_Fill).Padding(FMargin(-30.f, 6.f, 0.f, 0.f))
					[
						SNew(SBox).WidthOverride(560.f)
						.Visibility_Lambda([Sel]() { return Sel() ? EVisibility::HitTestInvisible : EVisibility::Hidden; })
						.RenderTransformPivot(FVector2D(0.f, 0.5f))
						.RenderTransform_Lambda([this]() { return Xf(-2.f, -0.5f, FVector2D(10.0, 6.0), 1.f); })
						[SNew(SImage).Image(White).ColorAndOpacity(FLinearColor(0.f, 0.f, 0.f))]
					]
					+ SOverlay::Slot().HAlign(HAlign_Left).VAlign(VAlign_Fill).Padding(FMargin(-30.f, 0.f, 0.f, 6.f))
					[
						SNew(SBox).WidthOverride(560.f)
						.Visibility_Lambda([Sel]() { return Sel() ? EVisibility::HitTestInvisible : EVisibility::Hidden; })
						.RenderTransformPivot(FVector2D(0.f, 0.5f))
						.RenderTransform_Lambda([this]() { return Xf(0.f, -0.5f, FVector2D::ZeroVector, FMath::Min(1.f, EaseOut((Now() - TitleSelTime) / 0.12) + 0.05f)); })
						[SNew(SImage).Image(White).ColorAndOpacity(SRed)]
					]
					+ SOverlay::Slot().Padding(FMargin(6.f, 0.f, 30.f, 6.f))
					[
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Bottom)
						[
							SNew(STextBlock).Text(FText::FromString(TitleItems[K].En)).Font(SFont(54, 3))
							.ColorAndOpacity_Lambda([this, Sel, K]() { return FSlateColor(!TitleItems[K].bEnabled ? FLinearColor(0.45f, 0.45f, 0.45f, 0.55f) : Sel() ? SWhite : FLinearColor(0.92f, 0.92f, 0.92f, 0.9f)); })
						]
						+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Bottom).Padding(FMargin(14.f, 0.f, 0.f, 12.f))
						[
							SNew(SBorder).BorderImage(White).Padding(FMargin(8.f, 0.f))
							.BorderBackgroundColor_Lambda([Sel]() { return FSlateColor(Sel() ? SWhite : FLinearColor(0.f, 0.f, 0.f, 0.8f)); })
							[
								SNew(STextBlock).Text(FText::FromString(TitleItems[K].Ja)).Font(SFont(17))
								.ColorAndOpacity_Lambda([this, Sel, K]() { return FSlateColor(!TitleItems[K].bEnabled ? FLinearColor(0.5f, 0.5f, 0.5f, 0.6f) : Sel() ? FLinearColor::Black : SWhite); })
							]
						]
					]
				]
			]
		];
	}

	auto Fade = [T](double At, double Dur) { return [T, At, Dur]() { return FLinearColor(1.f, 1.f, 1.f, FMath::Clamp(float((T() - At) / Dur), 0.f, 1.f)); }; };
	// The featured machine: 0 until its mesh is on stage, then up to 1. The flat backdrop fades
	// out with it, so the stage shows through on the right.
	auto Feat = [this]() { return HasTitleFeature() && TitleFeatureAt > 0.0 ? FMath::Clamp(float((Now() - TitleFeatureAt) / 0.6), 0.f, 1.f) : 0.f; };
	auto Fe = [this]() -> const FWgpEntry* { return TitleFeature.IsSet() ? &TitleFeature.GetValue() : nullptr; };
	auto FeName = [Fe]() { const FWgpEntry* E = Fe(); return E ? WgpDisplayName(E->Machine) : FWgpDisplayName(); };
	auto FeTxt = [](TFunction<FString()> F) { return TAttribute<FText>::CreateLambda([F]() { return FText::FromString(F()); }); };
	const int32 NItems = TitleItems.Num();
	return SNew(SOverlay)
		+ SOverlay::Slot()[SNew(SImage).Image(White).ColorAndOpacity_Lambda([Feat]() { return FSlateColor(FLinearColor(0.045f, 0.0f, 0.008f, 1.f - Feat())); })]
		+ SOverlay::Slot()
		[
			SNew(SBorder).BorderImage(FCoreStyle::Get().GetBrush("NoBorder")).Padding(0.f)
			.ColorAndOpacity_Lambda([Feat]() { return FLinearColor(1.f, 1.f, 1.f, 1.f - 0.9f * Feat()); })
			[Burst]
		]
		// Dark diagonal panel on the left, so the menu reads over the stage.
		+ SOverlay::Slot().HAlign(HAlign_Left)
		[
			SNew(SBox).WidthOverride_Lambda([ScreenSize]() { return FOptionalSize(float(ScreenSize().X * 0.56)); })
			.RenderTransformPivot(FVector2D(1.f, 0.5f))
			.RenderTransform_Lambda([T]() { return Xf(0.f, -0.18f, FVector2D(-1200.0 * (1.0 - EaseOut(T() / 0.4)), 0.0), 1.f); })
			[SNew(SImage).Image(White).ColorAndOpacity_Lambda([Feat]() { return FSlateColor(FLinearColor(0.f, 0.f, 0.f, 0.62f * Feat())); })]
		]
		// Its red edge.
		+ SOverlay::Slot().HAlign(HAlign_Left)
		[
			SNew(SBox).WidthOverride_Lambda([ScreenSize]() { return FOptionalSize(float(ScreenSize().X * 0.56 + 14.0)); })
			.RenderTransformPivot(FVector2D(1.f, 0.5f)).RenderTransform(Xf(0.f, -0.18f))
			[
				SNew(SBox).HAlign(HAlign_Right)
				[
					SNew(SBox).WidthOverride(10.f)
					[SNew(SImage).Image(White).ColorAndOpacity_Lambda([Feat]() { return FSlateColor(FLinearColor(SRed.R, SRed.G, SRed.B, Feat())); })]
				]
			]
		]
		+ SOverlay::Slot()[Stripes]
		// Tilted red band behind the logo, black under it, a white rule: from the left edge to
		// just past the logo, ends cut on a slant, so the featured machine on the right is clear.
		+ SOverlay::Slot().HAlign(HAlign_Left).VAlign(VAlign_Top).Padding(FMargin(0.f, 0.f, 0.f, 0.f))
		[
			SNew(SBox).HeightOverride(250.f).WidthOverride_Lambda([ScreenSize]() { return FOptionalSize(float(ScreenSize().X * 0.54)); }).RenderTransformPivot(FVector2D(0.5f, 0.5f))
			.RenderTransform_Lambda([T, ScreenSize]() { return Xf(-5.f, -0.35f, FVector2D(-ScreenSize().X * 1.4 * (1.0 - EaseOut(T() / 0.28)), 40.0), 1.3f); })
			[SNew(SImage).Image(White).ColorAndOpacity(FLinearColor(0.f, 0.f, 0.f, 0.95f))]
		]
		+ SOverlay::Slot().HAlign(HAlign_Left).VAlign(VAlign_Top)
		[
			SNew(SBox).HeightOverride(190.f).WidthOverride_Lambda([ScreenSize]() { return FOptionalSize(float(ScreenSize().X * 0.5)); }).RenderTransformPivot(FVector2D(0.5f, 0.5f))
			.RenderTransform_Lambda([T, ScreenSize]() { return Xf(-4.f, -0.35f, FVector2D(ScreenSize().X * 1.4 * (1.0 - EaseOut((T() - 0.08) / 0.28)), 40.0), 1.3f); })
			[SNew(SImage).Image(White).ColorAndOpacity(SRed)]
		]
		+ SOverlay::Slot().HAlign(HAlign_Left).VAlign(VAlign_Top).Padding(FMargin(0.f, 290.f, 0.f, 0.f))
		[
			SNew(SBox).HeightOverride(8.f).WidthOverride_Lambda([ScreenSize]() { return FOptionalSize(float(ScreenSize().X * 0.52)); }).RenderTransformPivot(FVector2D(0.5f, 0.5f))
			.RenderTransform_Lambda([T, ScreenSize]() { return Xf(-5.f, 0.f, FVector2D(-ScreenSize().X * 1.4 * (1.0 - EaseOut((T() - 0.15) / 0.3)), 0.0), 1.3f); })
			[SNew(SImage).Image(White).ColorAndOpacity(SWhite)]
		]
		// Logotype, top left, smaller than the full-screen version.
		+ SOverlay::Slot().HAlign(HAlign_Left).VAlign(VAlign_Top).Padding(FMargin(70.f, 50.f, 0.f, 0.f))
		[
			SNew(SBox).RenderTransformPivot(FVector2D(0.f, 0.f)).RenderTransform(Xf(0.f, 0.f, FVector2D::ZeroVector, 0.6f))[Logo]
		]
		// Tag line and subtitle under it.
		+ SOverlay::Slot().HAlign(HAlign_Left).VAlign(VAlign_Top).Padding(FMargin(110.f, 262.f, 0.f, 0.f))
		[
			SNew(SBorder).BorderImage(White).BorderBackgroundColor(SWhite).Padding(FMargin(18.f, 2.f))
			.ColorAndOpacity_Lambda(Fade(TGp + 0.2, 0.2))
			.BorderBackgroundColor_Lambda([Fade, TGp]() { return FSlateColor(Fade(TGp + 0.2, 0.2)()); })
			.RenderTransformPivot(FVector2D(0.5f, 0.5f))
			.RenderTransform_Lambda([T, TGp]() { return Xf(-5.f, -0.3f, FVector2D(-300.0 * (1.0 - EaseOut((T() - TGp - 0.2) / 0.25)), 0.0)); })
			[
				SNew(STextBlock).Text(FText::FromString(TEXT("アクセル全開！アクセルないけど!!!"))).Font(SFont(24)).ColorAndOpacity(FLinearColor::Black)
			]
		]
		+ SOverlay::Slot().HAlign(HAlign_Left).VAlign(VAlign_Top).Padding(FMargin(126.f, 318.f, 0.f, 0.f))
		[
			SNew(STextBlock).Text(FText::FromString(TEXT("REINFORCEMENT  LEARNING  GRAND  PRIX"))).Font(SFont(16, 2))
			.ColorAndOpacity_Lambda([Fade, TGp]() { return FSlateColor(Fade(TGp + 0.35, 0.3)()); })
			.RenderTransformPivot(FVector2D(0.5f, 0.5f)).RenderTransform(Xf(-5.f, -0.3f))
		]
		// Menu, lower left.
		+ SOverlay::Slot().HAlign(HAlign_Left).VAlign(VAlign_Bottom).Padding(FMargin(150.f + 34.f * NItems, 0.f, 0.f, 100.f))[Items]
		// Featured machine card, lower right: slides in when the machine appears.
		+ SOverlay::Slot().HAlign(HAlign_Right).VAlign(VAlign_Bottom).Padding(FMargin(0.f, 0.f, 70.f, 92.f))
		[
			SNew(SBox)
			.Visibility_Lambda([Feat]() { return Feat() > 0.f ? EVisibility::HitTestInvisible : EVisibility::Collapsed; })
			.RenderTransformPivot(FVector2D(1.f, 0.5f))
			.RenderTransform_Lambda([this, Feat]() { return Xf(-3.f, -0.15f, FVector2D(700.0 * (1.0 - EaseOut((Now() - TitleFeatureAt) / 0.35)), 0.0), 0.9f); })
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Right)
				[
					SNew(SBorder).BorderImage(White).BorderBackgroundColor(SRed).Padding(FMargin(16.f, 0.f))
					[
						SNew(STextBlock).Font(SFont(28, 0)).ColorAndOpacity(SWhite).Text(FText::FromString(TEXT("FEATURED MACHINE")))
					]
				]
				+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Right).Padding(FMargin(0.f, 2.f, 0.f, 0.f))
				[
					SNew(STextBlock).Font(SFont(80, 5, FLinearColor::Black)).ColorAndOpacity(SWhite)
					.Text(FeTxt([FeName]() { return FeName().En; }))
				]
				+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Right).Padding(FMargin(0.f, 2.f, 10.f, 0.f))
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().AutoWidth()
					[
						SNew(SBorder).BorderImage(White).BorderBackgroundColor(SWhite).Padding(FMargin(14.f, 1.f))
						[
							SNew(STextBlock).Font(SFont(24)).ColorAndOpacity(FLinearColor::Black).Text(FeTxt([FeName]() { return FeName().Ja; }))
						]
					]
					+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(10.f, 0.f, 0.f, 0.f))
					[
						SNew(SBorder).BorderImage(White).BorderBackgroundColor(SRed).Padding(FMargin(14.f, 1.f))
						.Visibility_Lambda([FeName]() { return FeName().Nick.IsEmpty() ? EVisibility::Collapsed : EVisibility::HitTestInvisible; })
						[
							SNew(STextBlock).Font(SFont(24)).ColorAndOpacity(SWhite).Text(FeTxt([FeName]() { return FeName().Nick; }))
						]
					]
				]
				+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Right).Padding(FMargin(0.f, 10.f, 20.f, 0.f))
				[
					SNew(SBorder).BorderImage(White).BorderBackgroundColor(FLinearColor(0.f, 0.f, 0.f, 0.75f)).Padding(FMargin(14.f, 2.f))
					[
						SNew(STextBlock).Font(SFont(17)).ColorAndOpacity(SWhite).Text(FeTxt([Fe]() {
							const FWgpEntry* E = Fe();
							return E ? FString::Printf(TEXT("最高速 %.2f m/s　　体長 %.2f m　　関節 %d　　学習 %d 回"), E->SpeedMax, E->BodyLength, E->Joints, E->Iters) : FString();
						}))
					]
				]
			]
		]
		// Status and legend along the bottom.
		+ SOverlay::Slot().HAlign(HAlign_Fill).VAlign(VAlign_Bottom)
		[
			SNew(SBorder).BorderImage(White).BorderBackgroundColor(SBlack).Padding(FMargin(60.f, 12.f))
			.ColorAndOpacity_Lambda(Fade(TMenu, 0.3))
			.BorderBackgroundColor_Lambda([Fade, TMenu]() { return FSlateColor(FLinearColor(0.f, 0.f, 0.f, 0.92f * Fade(TMenu, 0.3)().A)); })
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().AutoWidth()[Key(TEXT("▲ ▼ / ↑ ↓"), FText::FromString(TEXT("Select")))]
				+ SHorizontalBox::Slot().AutoWidth()[Key(TEXT("A / Space"), FText::FromString(TEXT("Confirm")))]
				+ SHorizontalBox::Slot().AutoWidth()[Key(TEXT("F11"), FText::FromString(TEXT("Fullscreen")))]
				+ SHorizontalBox::Slot().FillWidth(1.f).HAlign(HAlign_Right).VAlign(VAlign_Center)
				[
					SNew(STextBlock).Font(SFont(14)).ColorAndOpacity(FLinearColor(0.7f, 0.7f, 0.7f))
					.Text_Lambda([this]() { UWgpSimSubsystem* S = Sim(); return FText::FromString(S ? S->GetStatus() : FString()); })
				]
			]
		]
		// White flash when GP lands.
		+ SOverlay::Slot()
		[
			SNew(SImage).Image(White).Visibility(EVisibility::HitTestInvisible)
			.ColorAndOpacity_Lambda([T, TGp]() {
				const double D = T() - TGp - 0.12;
				return FSlateColor(FLinearColor(1.f, 1.f, 1.f, D > 0.0 && D < 0.3 ? 0.85f * float(1.0 - D / 0.3) : 0.f));
			})
		];
}
