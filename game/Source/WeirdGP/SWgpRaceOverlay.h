#pragma once

#include "CoreMinimal.h"
#include "Widgets/SCompoundWidget.h"

class AWgpRace;

/**
 * Race text drawn over the whole screen in the select screen's style (red / black / white,
 * tilted): the countdown and GO, and while watching, a plate with the focused machine's
 * name, place and speed that slides in whenever the camera switches machine.
 */
class SWgpRaceOverlay : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SWgpRaceOverlay) {}
		SLATE_ARGUMENT(TWeakObjectPtr<AWgpRace>, Race)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);
	virtual void Tick(const FGeometry& AllottedGeometry, const double InCurrentTime, const float InDeltaTime) override;

private:
	void Track();
	TSharedRef<SWidget> MakeBurst();
	TSharedRef<SWidget> MakeBanner(const FString& En, const FString& Ja, TFunction<double()> Age, double Dur, FLinearColor Band, FLinearColor Ink);
	TSharedRef<SWidget> MakeFinish();
	TSharedRef<SWidget> MakeStandings();

	TWeakObjectPtr<AWgpRace> Race;
	bool bGoSeen = false, bFinalLapShown = false;
	double GoAt = -10.0, FinalLapAt = -10.0, FinishAt = -10.0;
	int32 WinnerIndex = INDEX_NONE;
	double Time = 0.0;
	int32 LastFollow = -1;
	double FollowSince = 0.0;
};
