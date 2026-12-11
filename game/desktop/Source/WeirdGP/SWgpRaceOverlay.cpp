#include "SWgpRaceOverlay.h"

#include "WgpFont.h"

#include "WgpInput.h"

#include "WgpRace.h"
#include "Styling/CoreStyle.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Text/STextBlock.h"
#include "Widgets/SLeafWidget.h"
#include "Rendering/DrawElements.h"
#include "Styling/SlateBrush.h"
#include "Fonts/FontMeasure.h"
#include "Framework/Application/SlateApplication.h"

namespace
{
	const FLinearColor Red(0.86f, 0.02f, 0.04f);
	const FLinearColor Black(0.f, 0.f, 0.f, 0.92f);
	const FLinearColor White(1.f, 1.f, 1.f);

	FSlateRenderTransform Xf(float RotDeg, float Shear = 0.f, FVector2D Move = FVector2D::ZeroVector, float Scale = 1.f)
	{
		const float A = FMath::DegreesToRadians(RotDeg);
		const float C = FMath::Cos(A), S = FMath::Sin(A);
		return FSlateRenderTransform(FMatrix2x2(Scale * C, Scale * S, Scale * (Shear * C - S), Scale * (Shear * S + C)), FVector2f(Move));
	}

	/**
	 * The minimap: the course from above (MuJoCo x right, y up), every machine a dot with its
	 * place in it, players in their colours (P1 red, P2 blue, P3 yellow, P4 green), NPCs
	 * white, the machine the camera follows ringed.
	 */
	class SWgpMinimap : public SLeafWidget
	{
	public:
		SLATE_BEGIN_ARGS(SWgpMinimap) {}
			SLATE_ARGUMENT(TWeakObjectPtr<AWgpRace>, Race)
		SLATE_END_ARGS()

		void Construct(const FArguments& InArgs) { Race = InArgs._Race; }
		virtual FVector2D ComputeDesiredSize(float) const override { return FVector2D(320.0, 250.0); }

		virtual int32 OnPaint(const FPaintArgs& Args, const FGeometry& G, const FSlateRect& Clip, FSlateWindowElementList& Out, int32 Layer, const FWidgetStyle& Style, bool bParentEnabled) const override
		{
			const AWgpRace* X = Race.Get();
			if (!X)
			{
				return Layer;
			}
			const FWgpOval& O = X->GetOval();
			const FVector2D Size = G.GetLocalSize();
			static const FSlateBrush* Solid = FCoreStyle::Get().GetBrush("WhiteBrush");
			static const FSlateRoundedBoxBrush Panel(FLinearColor::White, 14.f);
			// A round brush per diameter (the corner radius must not pass half the size).
			auto Round = [](float D) -> const FSlateBrush* {
				static TMap<int32, TUniquePtr<FSlateRoundedBoxBrush>> Brushes;
				const int32 K = FMath::RoundToInt(D);
				TUniquePtr<FSlateRoundedBoxBrush>& B = Brushes.FindOrAdd(K);
				if (!B)
				{
					B = MakeUnique<FSlateRoundedBoxBrush>(FLinearColor::White, K * 0.5f);
				}
				return B.Get();
			};

			// Panel: dark glass with a red bar on top.
			FSlateDrawElement::MakeBox(Out, Layer, G.ToPaintGeometry(), &Panel, ESlateDrawEffect::None, FLinearColor(0.f, 0.f, 0.f, 0.55f));
			FSlateDrawElement::MakeBox(Out, Layer + 1, G.ToPaintGeometry(FVector2f(Size.X - 28.f, 5.f), FSlateLayoutTransform(FVector2f(14.f, 0.f))), Solid, ESlateDrawEffect::None, Red);

			// Fit the course into the panel, keeping its shape.
			const double Pad = 26.0;
			const double Len = O.Length;
			const double S0 = 0.0, S1 = Len;
			FVector2D Lo(TNumericLimits<double>::Max()), Hi(-TNumericLimits<double>::Max());
			const int32 N = O.bStraight ? 2 : 240;
			TArray<FVector2D> Pts;
			for (int32 I = 0; I <= N; ++I)
			{
				const FVector2D P = O.Point(S0 + (S1 - S0) * I / N);
				Pts.Add(P);
				Lo = FVector2D::Min(Lo, P);
				Hi = FVector2D::Max(Hi, P);
			}
			const FVector2D Span = FVector2D::Max(Hi - Lo, FVector2D(1e-6));
			const double Scale = FMath::Min((Size.X - 2 * Pad) / Span.X, (Size.Y - 2 * Pad) / Span.Y);
			const FVector2D Mid = (Lo + Hi) / 2;
			auto ToLocal = [&](const FVector2D& P) {
				return FVector2f(float(Size.X / 2 + (P.X - Mid.X) * Scale), float(Size.Y / 2 + 3.0 - (P.Y - Mid.Y) * Scale));
			};
			TArray<FVector2f> Line;
			for (const FVector2D& P : Pts)
			{
				Line.Add(ToLocal(P));
			}
			const float Thick = FMath::Clamp(float(2.0 * O.HalfWidth * Scale), 4.f, 12.f);
			FSlateDrawElement::MakeLines(Out, Layer + 1, G.ToPaintGeometry(), Line, ESlateDrawEffect::None, FLinearColor(0.f, 0.f, 0.f, 0.8f), true, Thick + 4.f);
			FSlateDrawElement::MakeLines(Out, Layer + 2, G.ToPaintGeometry(), Line, ESlateDrawEffect::None, FLinearColor(0.85f, 0.85f, 0.88f, 0.95f), true, Thick);
			// Start line (and the goal on the straight): a red tick across the track.
			auto Tick = [&](double S) {
				const FVector2D T = O.Tangent(S), Nn(-T.Y, T.X);
				const double H = FMath::Max(O.HalfWidth * 1.6, (Thick + 6.0) / Scale / 2);
				TArray<FVector2f> L = {ToLocal(O.Point(S) - Nn * H), ToLocal(O.Point(S) + Nn * H)};
				FSlateDrawElement::MakeLines(Out, Layer + 3, G.ToPaintGeometry(), L, ESlateDrawEffect::None, Red, true, 4.f);
			};
			Tick(0.0);
			if (O.bStraight)
			{
				Tick(Len);
			}

			// Machines: last place drawn first so the leader is on top.
			static const FLinearColor PlayerColors[] = {FLinearColor(0.95f, 0.08f, 0.1f), FLinearColor(0.1f, 0.4f, 1.f), FLinearColor(1.f, 0.82f, 0.05f), FLinearColor(0.1f, 0.8f, 0.3f)};
			const TArray<FWgpRacer>& Racers = X->GetRacers();
			TArray<int32> Order;
			for (int32 I = 0; I < Racers.Num(); ++I)
			{
				Order.Add(I);
			}
			Order.Sort([X](int32 A, int32 B) { return X->RankOf(A) > X->RankOf(B); });
			const FSlateFontInfo Font = WgpFont::Style("Bold", 14);
			const TSharedRef<FSlateFontMeasure> Measure = FSlateApplication::Get().GetRenderer()->GetFontMeasureService();
			for (int32 I : Order)
			{
				const FWgpRacer& R = Racers[I];
				const bool bHuman = R.Setup.bHuman;
				const FLinearColor C = bHuman ? PlayerColors[FMath::Clamp(R.Setup.PlayerIndex, 0, 3)] : FLinearColor(0.95f, 0.95f, 0.95f);
				const bool bFollow = X->GetSetup().NumHumans == 0 && !X->IsFreeCam() && I == X->GetFollowIndex();
				const float D = bHuman || bFollow ? 26.f : 22.f;
				const FVector2f P = ToLocal(R.Pos);
				if (bFollow)
				{
					FSlateDrawElement::MakeBox(Out, Layer + 4, G.ToPaintGeometry(FVector2f(D + 8.f, D + 8.f), FSlateLayoutTransform(P - FVector2f((D + 8.f) / 2))), Round(D + 8.f), ESlateDrawEffect::None, Red);
				}
				FSlateDrawElement::MakeBox(Out, Layer + 4, G.ToPaintGeometry(FVector2f(D + 3.f, D + 3.f), FSlateLayoutTransform(P - FVector2f((D + 3.f) / 2))), Round(D + 3.f), ESlateDrawEffect::None, FLinearColor::Black);
				FSlateDrawElement::MakeBox(Out, Layer + 4, G.ToPaintGeometry(FVector2f(D, D), FSlateLayoutTransform(P - FVector2f(D / 2))), Round(D), ESlateDrawEffect::None, C);
				const FString Num = FString::FromInt(X->RankOf(I));
				const FVector2D Ts = Measure->Measure(Num, Font);
				const FLinearColor Ink = bHuman && R.Setup.PlayerIndex != 2 ? FLinearColor::White : FLinearColor::Black;
				FSlateDrawElement::MakeText(Out, Layer + 5, G.ToPaintGeometry(FVector2f(Ts), FSlateLayoutTransform(P - FVector2f(Ts) / 2 + FVector2f(0.f, 0.5f))), Num, Font, ESlateDrawEffect::None, Ink);
			}
			return Layer + 5;
		}

	private:
		TWeakObjectPtr<AWgpRace> Race;
	};

	float EaseOut(double T)
	{
		const float X = FMath::Clamp(float(T), 0.f, 1.f);
		return 1.f - FMath::Pow(1.f - X, 3.f);
	}

	FSlateFontInfo Font(int32 Size, int32 Outline = 0, FLinearColor OutlineColor = FLinearColor::Black)
	{
		FSlateFontInfo F = WgpFont::Style("Bold", Size);
		F.OutlineSettings.OutlineSize = Outline;
		F.OutlineSettings.OutlineColor = OutlineColor;
		return F;
	}

	TSharedRef<SWidget> Slab(FLinearColor Color, float W, float H)
	{
		return SNew(SBox).WidthOverride(W).HeightOverride(H)
		[
			SNew(SImage).Image(FCoreStyle::Get().GetBrush("WhiteBrush")).ColorAndOpacity(Color)
		];
	}

	FString Ordinal(int32 N)
	{
		return N == 1 ? TEXT("st") : N == 2 ? TEXT("nd") : N == 3 ? TEXT("rd") : TEXT("th");
	}
}

void SWgpRaceOverlay::Tick(const FGeometry& AllottedGeometry, const double InCurrentTime, const float InDeltaTime)
{
	SCompoundWidget::Tick(AllottedGeometry, InCurrentTime, InDeltaTime);
	Time = InCurrentTime;
	Track();
	if (const AWgpRace* R = Race.Get())
	{
		// The plate slides in again on each intro shot and each switch of machine.
		const int32 Key = R->GetIntroIndex() != INDEX_NONE ? 1000 + R->GetIntroIndex()
			: R->GetPhase() == EWgpRacePhase::Countdown || R->IsStartShot() ? -2 : R->GetFollowIndex();
		if (Key != LastFollow)
		{
			LastFollow = Key;
			FollowSince = InCurrentTime;
		}
	}
}

void SWgpRaceOverlay::Construct(const FArguments& InArgs)
{
	Race = InArgs._Race;
	SetCanTick(true);
	auto R = [this]() { return Race.Get(); };
	auto Txt = [](TFunction<FString()> F) { return TAttribute<FText>::CreateLambda([F]() { return FText::FromString(F()); }); };
	auto Watching = [R]() { const AWgpRace* X = R(); return X && X->GetSetup().NumHumans == 0; };
	// The plate's machine: the one being introduced, else the one the camera follows.
	auto PlateIndex = [R]() -> int32 {
		const AWgpRace* X = R();
		return !X ? INDEX_NONE : X->GetIntroIndex() != INDEX_NONE ? X->GetIntroIndex() : X->GetFollowIndex();
	};
	auto Followed = [R, PlateIndex]() -> const FWgpRacer* {
		const AWgpRace* X = R();
		const int32 I = PlateIndex();
		return X && X->GetRacers().IsValidIndex(I) ? &X->GetRacers()[I] : nullptr;
	};
	// Seconds since the countdown number (or GO) appeared, for the pop.
	auto CountAge = [R]() -> double {
		const AWgpRace* X = R();
		if (!X)
		{
			return 10.0;
		}
		if (X->GetPhase() == EWgpRacePhase::Countdown)
		{
			const double C = X->GetCountdown();
			return C > 3.0 ? 10.0 : 1.0 - (C - FMath::FloorToDouble(C));
		}
		return X->GetRaceTime();
	};

	ChildSlot
	[
		SNew(SOverlay)
		.Visibility(EVisibility::HitTestInvisible)
		// Minimap, bottom right, from the countdown to the finish (not in the intro).
		+ SOverlay::Slot().HAlign(HAlign_Right).VAlign(VAlign_Bottom).Padding(FMargin(0.f, 0.f, 40.f, 40.f))
		[
			SNew(SWgpMinimap).Race(Race)
			.Visibility_Lambda([R]() { const AWgpRace* X = R(); return X && !X->IsIntro() && X->GetPhase() != EWgpRacePhase::Done ? EVisibility::HitTestInvisible : EVisibility::Collapsed; })
		]
		// GO: a quick white flash.
		+ SOverlay::Slot()
		[
			MakeBurst()
		]
		// Countdown and GO: a red band across the screen, the number huge on it.
		+ SOverlay::Slot().HAlign(HAlign_Fill).VAlign(VAlign_Center).Padding(FMargin(0.f, 0.f, 0.f, 160.f))
		[
			SNew(SOverlay)
			.Visibility_Lambda([R]() {
				const AWgpRace* X = R();
				const bool bShow = X && ((X->GetPhase() == EWgpRacePhase::Countdown && !X->IsIntro()) || (X->GetPhase() == EWgpRacePhase::Running && X->GetRaceTime() < 1.1));
				return bShow ? EVisibility::HitTestInvisible : EVisibility::Collapsed;
			})
			+ SOverlay::Slot().VAlign(VAlign_Center)
			[
				SNew(SBox).HeightOverride(150.f).RenderTransformPivot(FVector2D(0.5f, 0.5f))
				.RenderTransform_Lambda([CountAge]() { return Xf(-4.f, 0.f, FVector2D::ZeroVector, 1.f); })
				[
					SNew(SImage).Image(FCoreStyle::Get().GetBrush("WhiteBrush"))
					.ColorAndOpacity_Lambda([R]() {
						const AWgpRace* X = R();
						return FSlateColor(X && X->GetPhase() == EWgpRacePhase::Running ? FLinearColor(1.f, 1.f, 1.f, 0.95f) : FLinearColor(Red.R, Red.G, Red.B, 0.9f));
					})
				]
			]
			+ SOverlay::Slot().VAlign(VAlign_Center).Padding(FMargin(0.f, 168.f, 0.f, 0.f))
			[
				SNew(SBox).HeightOverride(14.f).RenderTransformPivot(FVector2D(0.5f, 0.5f)).RenderTransform(Xf(-4.f))
				[
					SNew(SImage).Image(FCoreStyle::Get().GetBrush("WhiteBrush")).ColorAndOpacity(FLinearColor::Black)
				]
			]
			+ SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Center)
			[
				SNew(STextBlock).Font(Font(190, 7)).ColorAndOpacity(White)
				.ColorAndOpacity_Lambda([R]() {
					const AWgpRace* X = R();
					return FSlateColor(X && X->GetPhase() == EWgpRacePhase::Running ? Red : White);
				})
				.RenderTransformPivot(FVector2D(0.5f, 0.5f))
				.RenderTransform_Lambda([CountAge]() { return Xf(-4.f, -0.25f, FVector2D::ZeroVector, 1.f + 1.2f * (1.f - EaseOut(CountAge() / 0.2))); })
				.Text(Txt([R]() {
					const AWgpRace* X = R();
					if (!X)
					{
						return FString();
					}
					if (X->GetPhase() == EWgpRacePhase::Countdown)
					{
						return X->GetCountdown() > 3.0 ? FString(TEXT("READY?")) : FString::Printf(TEXT("%d"), FMath::CeilToInt(X->GetCountdown()));
					}
					return FString(TEXT("GO!!"));
				}))
			]
		]
		// FINAL LAP: a black band slides through with the words on it.
		+ SOverlay::Slot().VAlign(VAlign_Center).Padding(FMargin(0.f, 0.f, 0.f, 300.f))
		[
			MakeBanner(TEXT("FINAL LAP"), TEXT("ラスト 1 周"), [this]() { return Time - FinalLapAt; }, 2.4, FLinearColor(0.f, 0.f, 0.f, 0.92f), Red)
		]
		// FINISH: a red band with chequered edges and the winner's name.
		+ SOverlay::Slot().VAlign(VAlign_Center).Padding(FMargin(0.f, 0.f, 0.f, 120.f))
		[
			MakeFinish()
		]
		// Intro: how to skip it, bottom right.
		+ SOverlay::Slot().HAlign(HAlign_Right).VAlign(VAlign_Bottom).Padding(FMargin(0.f, 0.f, 48.f, 40.f))
		[
			SNew(SBorder).BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush")).BorderBackgroundColor(Black).Padding(FMargin(14.f, 2.f))
			.RenderTransformPivot(FVector2D(0.5f, 0.5f)).RenderTransform(Xf(-4.f, -0.3f))
			.Visibility_Lambda([R]() { const AWgpRace* X = R(); return X && X->GetIntroIndex() != INDEX_NONE ? EVisibility::HitTestInvisible : EVisibility::Collapsed; })
			[
				SNew(STextBlock).Font(Font(18)).ColorAndOpacity(White).Text(FText::FromString(TEXT("A / Space  Skip")))
			]
		]
		// Standings, top left (watching).
		+ SOverlay::Slot().HAlign(HAlign_Left).VAlign(VAlign_Top).Padding(FMargin(36.f, 22.f, 0.f, 0.f))
		[
			MakeStandings()
		]
		// Camera mode, top right (watching).
		+ SOverlay::Slot().HAlign(HAlign_Right).VAlign(VAlign_Top).Padding(FMargin(0.f, 24.f, 40.f, 0.f))
		[
			SNew(SVerticalBox)
			.Visibility_Lambda([Watching, R]() { const AWgpRace* X = R(); return Watching() && X && X->GetPhase() != EWgpRacePhase::Countdown && !X->IsStartShot() ? EVisibility::HitTestInvisible : EVisibility::Collapsed; })
			+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Right)
			[
				SNew(SBorder).BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush")).BorderBackgroundColor(Red).Padding(FMargin(22.f, 2.f))
				.RenderTransformPivot(FVector2D(0.5f, 0.5f)).RenderTransform(Xf(-4.f, -0.3f))
				[
					SNew(STextBlock).Font(Font(34, 2)).ColorAndOpacity(White)
					.Text(Txt([R]() { const AWgpRace* X = R(); return X && X->IsFreeCam() ? FString(TEXT("FREE CAM")) : FString(TEXT("FOCUS CAM")); }))
				]
			]
			+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Right).Padding(FMargin(0.f, 8.f, 0.f, 0.f))
			[
				SNew(SBorder).BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush")).BorderBackgroundColor(Black).Padding(FMargin(14.f, 2.f))
				.RenderTransformPivot(FVector2D(0.5f, 0.5f)).RenderTransform(Xf(-4.f, -0.3f))
				[
					// Pad and keyboard keys for watching (WgpHUD's debug legend has the full list).
					SNew(STextBlock).Font(Font(16)).ColorAndOpacity(White).Justification(ETextJustify::Right)
					.Text(Txt([R]() {
						const bool bN = WgpButtons::IsNintendo();
						const AWgpRace* X = R();
						if (X && X->IsFreeCam())
						{
							return FString::Printf(TEXT("L Stick / WASD  Move     R Stick / Arrows  Look     %s / E Q  Up, Down     A / Shift  Fast\n")
							                       TEXT("Y / Space  Focus Camera     %s / Esc  Menu"), bN ? TEXT("ZR ZL") : TEXT("RT LT"), bN ? TEXT("+") : TEXT("Start"));
						}
						return FString::Printf(TEXT("◀ ▶ / %s / Z X  Switch Machine     Y / Space  Free Camera\n")
						                       TEXT("R Stick / A D, R F  Orbit     L Stick / W S  Zoom     %s / Esc  Menu"),
						                       bN ? TEXT("L R") : TEXT("LB RB"), bN ? TEXT("+") : TEXT("Start"));
					}))
				]
			]
		]
		// Focused machine plate, bottom left (watching, focus camera).
		+ SOverlay::Slot().HAlign(HAlign_Left).VAlign(VAlign_Bottom).Padding(FMargin(-70.f, 0.f, 0.f, 110.f))
		[
			SNew(SBox)
			.Visibility_Lambda([R, Watching]() {
				const AWgpRace* X = R();
				const bool bIntroShot = X && X->GetIntroIndex() != INDEX_NONE;
				const bool bFollow = Watching() && X && !X->IsFreeCam() && X->GetPhase() != EWgpRacePhase::Countdown && !X->IsStartShot();
				return bIntroShot || bFollow ? EVisibility::HitTestInvisible : EVisibility::Collapsed;
			})
			.RenderTransformPivot(FVector2D(0.f, 0.5f))
			.RenderTransform_Lambda([this]() { return Xf(-4.f, 0.f, FVector2D(-900.0 * (1.0 - EaseOut((Time - FollowSince) / 0.3)), 0.0)); })
			[
				SNew(SOverlay)
				// Both bands take the width of the text (the overlay sizes to it), a little past its end.
				+ SOverlay::Slot().VAlign(VAlign_Bottom).Padding(FMargin(0.f, 0.f, -30.f, -12.f))[SNew(SBox).HeightOverride(14.f)[SNew(SImage).Image(FCoreStyle::Get().GetBrush("WhiteBrush")).ColorAndOpacity(Red)]]
				+ SOverlay::Slot()
				[
					SNew(SBox).HeightOverride(190.f).RenderTransformPivot(FVector2D(0.5f, 0.5f)).RenderTransform(Xf(0.f, -0.3f))[SNew(SImage).Image(FCoreStyle::Get().GetBrush("WhiteBrush")).ColorAndOpacity(Black)]
				]
				+ SOverlay::Slot().Padding(FMargin(110.f, 4.f, 90.f, 0.f))
				[
					SNew(SHorizontalBox)
					// Place: huge red number.
					+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
					[
						SNew(STextBlock).Font(Font(120, 5, White)).ColorAndOpacity(Red)
						.Visibility_Lambda([R]() { const AWgpRace* X = R(); return X && X->IsIntro() ? EVisibility::Collapsed : EVisibility::HitTestInvisible; })  // no places in the intro
						.RenderTransformPivot(FVector2D(0.5f, 0.5f)).RenderTransform(Xf(0.f, -0.25f))
						.Text(Txt([R, PlateIndex]() { const AWgpRace* X = R(); return !X ? FString() : FString::Printf(TEXT("%d"), X->IsIntro() ? X->GetGridPos(PlateIndex()) : X->RankOf(PlateIndex())); }))
					]
					+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(2.f, 0.f, 24.f, 30.f))
					[
						SNew(STextBlock).Font(Font(34, 2)).ColorAndOpacity(White)
						.Visibility_Lambda([R]() { const AWgpRace* X = R(); return X && X->IsIntro() ? EVisibility::Collapsed : EVisibility::HitTestInvisible; })
						.Text(Txt([R, PlateIndex]() { const AWgpRace* X = R(); return !X ? FString() : Ordinal(X->IsIntro() ? X->GetGridPos(PlateIndex()) : X->RankOf(PlateIndex())); }))
					]
					+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
					[
						SNew(SVerticalBox)
						+ SVerticalBox::Slot().AutoHeight()
						[
							SNew(STextBlock).Font(Font(70, 4)).ColorAndOpacity(White)
							.RenderTransformPivot(FVector2D(0.f, 0.5f)).RenderTransform(Xf(0.f, -0.22f))
							.Text(Txt([Followed]() { const FWgpRacer* F = Followed(); return F ? WgpDisplayName(F->Setup.Entry.Machine).En : FString(); }))
						]
						+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(12.f, 0.f, 0.f, 0.f))
						[
							SNew(SHorizontalBox)
							+ SHorizontalBox::Slot().AutoWidth()
							[
								SNew(SBorder).BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush")).BorderBackgroundColor(White).Padding(FMargin(12.f, 0.f))
								.RenderTransformPivot(FVector2D(0.5f, 0.5f)).RenderTransform(Xf(0.f, -0.3f))
								[
									SNew(STextBlock).Font(Font(22)).ColorAndOpacity(FLinearColor::Black)
									.Text(Txt([Followed]() { const FWgpRacer* F = Followed(); return F ? WgpDisplayName(F->Setup.Entry.Machine).Ja : FString(); }))
								]
							]
							// In the entry intro: the machine's epithet, in the red tag the select screen uses.
							+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(14.f, 0.f, 0.f, 0.f)).VAlign(VAlign_Center)
							[
								SNew(SBorder).BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush")).BorderBackgroundColor(Red).Padding(FMargin(14.f, 3.f))
								.RenderTransformPivot(FVector2D(0.5f, 0.5f)).RenderTransform(Xf(0.f, -0.3f))
								.Visibility_Lambda([R]() { const AWgpRace* X = R(); return X && X->IsIntro() ? EVisibility::HitTestInvisible : EVisibility::Collapsed; })
								[
									SNew(STextBlock).Font(Font(22)).ColorAndOpacity(White)
									.Text(Txt([Followed]() {
										const FWgpRacer* F = Followed();
										if (!F)
										{
											return FString();
										}
										const FString N = WgpDisplayName(F->Setup.Entry.Machine).Nick;
										return !N.IsEmpty() ? N : F->Setup.Entry.Kind();
									}))
								]
							]
							+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(18.f, 0.f, 0.f, 0.f)).VAlign(VAlign_Center)
							[
								SNew(STextBlock).Font(Font(22, 2)).ColorAndOpacity(White)
								.Visibility_Lambda([R]() { const AWgpRace* X = R(); return X && X->IsIntro() ? EVisibility::Collapsed : EVisibility::HitTestInvisible; })
								.Text(Txt([R, Followed]() {
									const AWgpRace* X = R();
									const FWgpRacer* F = Followed();
									if (!X || !F)
									{
										return FString();
									}
									const double Len = FMath::Max(X->GetOval().Length, 1e-3);
									const FString Where = F->bFinished ? FString(TEXT("FINISH")) : X->GetOval().bStraight
										? FString::Printf(TEXT("%.0f%%"), 100.0 * FMath::Clamp(F->Progress / Len, 0.0, 1.0))
										: FString::Printf(TEXT("LAP %d/%d"), FMath::Min(F->Laps + 1, X->GetTotalLaps()), X->GetTotalLaps());
									return FString::Printf(TEXT("%.2f m/s     %s"), F->Vel.Size(), *Where);
								}))
							]
						]
					]
				]
			]
		]
	];
}

void SWgpRaceOverlay::Track()
{
	const AWgpRace* R = Race.Get();
	if (!R)
	{
		return;
	}
	const TArray<FWgpRacer>& Racers = R->GetRacers();
	int32 MaxLaps = 0;
	int32 Winner = INDEX_NONE;
	for (int32 I = 0; I < Racers.Num(); ++I)
	{
		MaxLaps = FMath::Max(MaxLaps, Racers[I].Laps);
		if (Racers[I].bFinished && (Winner == INDEX_NONE || Racers[I].FinishTime < Racers[Winner].FinishTime))
		{
			Winner = I;
		}
	}
	if (!R->GetOval().bStraight && R->GetTotalLaps() > 1 && MaxLaps == R->GetTotalLaps() - 1 && !bFinalLapShown)
	{
		bFinalLapShown = true;
		FinalLapAt = Time;
	}
	if (Winner != INDEX_NONE && WinnerIndex == INDEX_NONE)
	{
		WinnerIndex = Winner;
		FinishAt = Time;
	}
	if (R->GetPhase() == EWgpRacePhase::Running && !bGoSeen)
	{
		bGoSeen = true;
		GoAt = Time;
	}
}

TSharedRef<SWidget> SWgpRaceOverlay::MakeBurst()
{
	const FSlateBrush* W = FCoreStyle::Get().GetBrush("WhiteBrush");
	auto Age = [this]() { return bGoSeen ? Time - GoAt : 10.0; };
	TSharedRef<SOverlay> Burst = SNew(SOverlay)
		.Visibility_Lambda([Age]() { return Age() < 1.2 ? EVisibility::HitTestInvisible : EVisibility::Collapsed; });
	// GO: just a quick white flash (no rays behind the word).
	Burst->AddSlot()
	[
		SNew(SImage).Image(W)
		.ColorAndOpacity_Lambda([Age]() { const double A = Age(); return FSlateColor(FLinearColor(1.f, 1.f, 1.f, A < 0.3 ? 0.7f * float(1.0 - A / 0.3) : 0.f)); })
	];
	return Burst;
}

TSharedRef<SWidget> SWgpRaceOverlay::MakeBanner(const FString& En, const FString& Ja, TFunction<double()> Age, double Dur, FLinearColor Band, FLinearColor Ink)
{
	const FSlateBrush* W = FCoreStyle::Get().GetBrush("WhiteBrush");
	// In from the right (0.25 s), hold, out to the left (0.25 s).
	auto Move = [this, Age, Dur]() {
		const double A = Age();
		const double Wd = GetCachedGeometry().GetLocalSize().X + 400.0;
		const double In = 1.0 - EaseOut(A / 0.25);
		const double Out = A > Dur - 0.25 ? EaseOut((A - (Dur - 0.25)) / 0.25) : 0.0;
		return FVector2D(Wd * In - Wd * Out, 0.0);
	};
	return SNew(SOverlay)
		.Visibility_Lambda([Age, Dur]() { const double A = Age(); return A >= 0.0 && A < Dur ? EVisibility::HitTestInvisible : EVisibility::Collapsed; })
		+ SOverlay::Slot().VAlign(VAlign_Center)
		[
			SNew(SBox).HeightOverride(150.f).RenderTransformPivot(FVector2D(0.5f, 0.5f))
			.RenderTransform_Lambda([Move]() { return Xf(-5.f, 0.f, Move() * 0.8, 1.2f); })
			[SNew(SImage).Image(W).ColorAndOpacity(Band)]
		]
		+ SOverlay::Slot().VAlign(VAlign_Center).Padding(FMargin(0.f, 175.f, 0.f, 0.f))
		[
			SNew(SBox).HeightOverride(12.f).RenderTransformPivot(FVector2D(0.5f, 0.5f))
			.RenderTransform_Lambda([Move]() { return Xf(-5.f, 0.f, Move() * 0.6, 1.2f); })
			[SNew(SImage).Image(W).ColorAndOpacity(Ink)]
		]
		+ SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Center)
		[
			SNew(SHorizontalBox)
			.RenderTransformPivot(FVector2D(0.5f, 0.5f))
			.RenderTransform_Lambda([Move, Age]() {
				const float Pulse = 1.f + 0.04f * FMath::Sin(float(Age()) * 14.f);
				return Xf(-5.f, -0.3f, Move(), Pulse);
			})
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
			[
				SNew(STextBlock).Text(FText::FromString(En)).Font(Font(110, 6, White)).ColorAndOpacity(Ink)
			]
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(26.f, 40.f, 0.f, 0.f))
			[
				SNew(SBorder).BorderImage(W).BorderBackgroundColor(White).Padding(FMargin(12.f, 0.f))
				[
					SNew(STextBlock).Text(FText::FromString(Ja)).Font(Font(28)).ColorAndOpacity(FLinearColor::Black)
				]
			]
		];
}

TSharedRef<SWidget> SWgpRaceOverlay::MakeFinish()
{
	const FSlateBrush* W = FCoreStyle::Get().GetBrush("WhiteBrush");
	auto Age = [this]() { return WinnerIndex == INDEX_NONE ? -1.0 : Time - FinishAt; };
	const double Dur = 3.2;
	auto Chequer = [W, Age](float Y, float Dir) {
		TSharedRef<SHorizontalBox> Row = SNew(SHorizontalBox);
		for (int32 K = 0; K < 60; ++K)
		{
			Row->AddSlot().AutoWidth()
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight()[SNew(SBox).WidthOverride(40.f).HeightOverride(20.f)[SNew(SImage).Image(W).ColorAndOpacity(K % 2 ? White : FLinearColor::Black)]]
				+ SVerticalBox::Slot().AutoHeight()[SNew(SBox).WidthOverride(40.f).HeightOverride(20.f)[SNew(SImage).Image(W).ColorAndOpacity(K % 2 ? FLinearColor::Black : White)]]
			];
		}
		return SNew(SBox).HAlign(HAlign_Center).Padding(FMargin(0.f, Y, 0.f, 0.f))
			.RenderTransformPivot(FVector2D(0.5f, 0.5f))
			.RenderTransform_Lambda([Age, Dir]() { return Xf(-5.f, 0.f, FVector2D(Dir * FMath::Fmod(Age() * 160.0, 80.0), 0.0), 1.f); })
			[Row];
	};
	return SNew(SOverlay)
		.Visibility_Lambda([Age, Dur]() { const double A = Age(); return A >= 0.0 && A < Dur ? EVisibility::HitTestInvisible : EVisibility::Collapsed; })
		+ SOverlay::Slot().VAlign(VAlign_Center)
		[
			SNew(SBox).HeightOverride(220.f).RenderTransformPivot(FVector2D(0.5f, 0.5f))
			.RenderTransform_Lambda([Age]() { return Xf(-5.f, 0.f, FVector2D::ZeroVector, 1.2f * EaseOut(Age() / 0.18)); })
			[SNew(SImage).Image(W).ColorAndOpacity(FLinearColor(Red.R, Red.G, Red.B, 0.95f))]
		]
		+ SOverlay::Slot().VAlign(VAlign_Center).Padding(FMargin(0.f, 0.f, 0.f, 260.f))[Chequer(0.f, 1.f)]
		+ SOverlay::Slot().VAlign(VAlign_Center).Padding(FMargin(0.f, 260.f, 0.f, 0.f))[Chequer(0.f, -1.f)]
		+ SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Center)
		[
			SNew(SVerticalBox)
			.RenderTransformPivot(FVector2D(0.5f, 0.5f))
			.RenderTransform_Lambda([Age]() { return Xf(-5.f, -0.3f, FVector2D::ZeroVector, 1.f + 2.f * (1.f - EaseOut(Age() / 0.16))); })
			+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center)
			[
				SNew(STextBlock).Text(FText::FromString(TEXT("FINISH!!"))).Font(Font(130, 7)).ColorAndOpacity(White)
			]
			+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center).Padding(FMargin(0.f, -10.f, 0.f, 0.f))
			[
				SNew(SBorder).BorderImage(W).BorderBackgroundColor(FLinearColor::Black).Padding(FMargin(18.f, 0.f))
				[
					SNew(STextBlock).Font(Font(30)).ColorAndOpacity(White)
					.Text_Lambda([this]() {
						const AWgpRace* R = Race.Get();
						if (!R || !R->GetRacers().IsValidIndex(WinnerIndex))
						{
							return FText();
						}
						const FWgpRacer& X = R->GetRacers()[WinnerIndex];
						const FWgpDisplayName N = WgpDisplayName(X.Setup.Entry.Machine);
						return FText::FromString(FString::Printf(TEXT("WINNER   %s   %s"), *N.En, *N.Ja));
					})
				]
			]
		];
}

TSharedRef<SWidget> SWgpRaceOverlay::MakeStandings()
{
	const FSlateBrush* W = FCoreStyle::Get().GetBrush("WhiteBrush");
	auto R = [this]() { return Race.Get(); };
	// Not at the start: 3 s after GO the board slides in from off the left edge, a line at a
	// time from the top, each fast then settling (quintic ease-out).
	auto Slide = [R](int32 Line) {
		const AWgpRace* X = R();
		const double T = (X ? X->GetRaceTime() : 0.0) - 3.0 - 0.06 * Line;
		const double E = 1.0 - FMath::Pow(1.0 - FMath::Clamp(T / 0.45, 0.0, 1.0), 5.0);
		return Xf(-4.f, -0.25f, FVector2D(-800.0 * (1.0 - E), 0.0));
	};
	TSharedRef<SVerticalBox> Box = SNew(SVerticalBox)
		.Visibility_Lambda([R]() { const AWgpRace* X = R(); return X && X->GetSetup().NumHumans == 0 && X->GetPhase() != EWgpRacePhase::Countdown && !X->IsStartShot() ? EVisibility::HitTestInvisible : EVisibility::Collapsed; });
	// Lap (or distance) and the race clock.
	Box->AddSlot().AutoHeight()
	[
		SNew(SHorizontalBox)
		.RenderTransformPivot(FVector2D(0.f, 0.5f)).RenderTransform_Lambda([Slide]() { return Slide(0); })
		+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
		[
			SNew(SBorder).BorderImage(W).BorderBackgroundColor(Red).Padding(FMargin(16.f, 0.f))
			[
				SNew(STextBlock).Font(Font(32, 2)).ColorAndOpacity(White)
				.Text_Lambda([R]() {
					const AWgpRace* X = R();
					if (!X)
					{
						return FText();
					}
					if (X->GetOval().bStraight)
					{
						return FText::FromString(TEXT("DRAG"));
					}
					int32 Lead = 0;
					for (const FWgpRacer& Y : X->GetRacers())
					{
						Lead = FMath::Max(Lead, Y.Laps);
					}
					return FText::FromString(FString::Printf(TEXT("LAP %d/%d"), FMath::Min(Lead + 1, X->GetTotalLaps()), X->GetTotalLaps()));
				})
			]
		]
		+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
		[
			SNew(SBorder).BorderImage(W).BorderBackgroundColor(FLinearColor(0.f, 0.f, 0.f, 0.9f)).Padding(FMargin(16.f, 0.f))
			[
				SNew(STextBlock).Font(Font(32, 0)).ColorAndOpacity(White)
				.Text_Lambda([R]() {
					const AWgpRace* X = R();
					const double T = X ? X->GetRaceTime() : 0.0;
					const int32 M = int32(T / 60.0);
					return FText::FromString(FString::Printf(TEXT("%d:%05.2f"), M, T - M * 60.0));
				})
			]
		]
	];
	// One row per place (up to WgpMaxRacers): place number, name; the focused machine in white.
	for (int32 Place = 1; Place <= WgpMaxRacers; ++Place)
	{
		auto Who = [R, Place]() -> int32 {
			const AWgpRace* X = R();
			if (!X)
			{
				return INDEX_NONE;
			}
			for (int32 I = 0; I < X->GetRacers().Num(); ++I)
			{
				if (X->RankOf(I) == Place)
				{
					return I;
				}
			}
			return INDEX_NONE;
		};
		auto Focus = [R, Who]() { const AWgpRace* X = R(); return X && Who() == X->GetFollowIndex(); };
		Box->AddSlot().AutoHeight().Padding(FMargin(6.f + 8.f * Place, 3.f, 0.f, 0.f))
		[
			SNew(SHorizontalBox)
			.Visibility_Lambda([Who]() { return Who() != INDEX_NONE ? EVisibility::HitTestInvisible : EVisibility::Collapsed; })
			.RenderTransformPivot(FVector2D(0.f, 0.5f)).RenderTransform_Lambda([Slide, Place]() { return Slide(Place); })
			+ SHorizontalBox::Slot().AutoWidth()
			[
				SNew(SBox).HAlign(HAlign_Center)
				.WidthOverride_Lambda([R]() { const AWgpRace* X = R(); return FOptionalSize(X && X->GetRacers().Num() >= 10 ? 56.f : 36.f); })  // room for "10"-"12"
				[
					SNew(STextBlock).Font(Font(28, 3)).ColorAndOpacity(Place == 1 ? FLinearColor(1.f, 0.8f, 0.1f) : Red).Text(FText::AsNumber(Place))
				]
			]
			+ SHorizontalBox::Slot().AutoWidth()
			[
				SNew(SBorder).BorderImage(W).Padding(FMargin(10.f, 0.f))
				.BorderBackgroundColor_Lambda([Focus]() { return FSlateColor(Focus() ? White : FLinearColor(0.f, 0.f, 0.f, 0.8f)); })
				[
					SNew(SBox).WidthOverride(260.f)
					[
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().FillWidth(1.f)
						[
							SNew(STextBlock).Font(Font(17))
							.ColorAndOpacity_Lambda([Focus]() { return FSlateColor(Focus() ? FLinearColor::Black : White); })
							.Text_Lambda([R, Who]() {
								const AWgpRace* X = R();
								const int32 I = Who();
								return X && X->GetRacers().IsValidIndex(I) ? FText::FromString(WgpDisplayName(X->GetRacers()[I].Setup.Entry.Machine).En) : FText();
							})
						]
						+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
						[
							SNew(STextBlock).Font(Font(12))
							.ColorAndOpacity_Lambda([Focus]() { return FSlateColor(Focus() ? Red : FLinearColor(0.7f, 0.7f, 0.7f)); })
							.Text_Lambda([R, Who]() {
								const AWgpRace* X = R();
								const int32 I = Who();
								if (!X || !X->GetRacers().IsValidIndex(I))
								{
									return FText();
								}
								const FWgpRacer& Y = X->GetRacers()[I];
								if (Y.bFinished)
								{
									return FText::FromString(FString::Printf(TEXT("%.2f s"), Y.FinishTime));
								}
								return FText::FromString(FString::Printf(TEXT("%.2f m/s"), Y.Vel.Size()));
							})
						]
					]
				]
			]
		];
	}
	return Box;
}
