#pragma once

#include "CoreMinimal.h"
#include "Widgets/SCompoundWidget.h"
#include "WgpTypes.h"

class AWgpGameMode;
class SBox;
class UWgpSimSubsystem;
class FActiveTimerHandle;

/**
 * All menus, in Slate (no assets): title, player count, machine select, stoic entry,
 * garage, results and error screens. Works with mouse, keyboard and gamepad
 * (A / Enter = select, B / Esc = back).
 */
class SWgpMenu : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SWgpMenu) {}
		SLATE_ARGUMENT(TWeakObjectPtr<AWgpGameMode>, GameMode)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);

	void ShowTitle();
	void ShowResults(const TArray<FWgpResult>& Results);
	void ShowMessage(const FString& Title, const FString& Body);
	void FocusFirst();

	virtual bool SupportsKeyboardFocus() const override { return true; }
	virtual FReply OnKeyDown(const FGeometry& MyGeometry, const FKeyEvent& InKeyEvent) override;

private:
	enum class EScreen : uint8 { Title, Waiting, PlayerCount, Machines, Stoic, Garage, Results, Message };

	void ShowPlayerCount();
	void ShowMachines();
	void ShowStoic();
	void ShowGarage();
	/** Wait for the sim sidecar, then continue. */
	void ShowWaiting(TFunction<void()> Then);
	void Back();
	void StartArcade();

	void SetScreen(EScreen S, const FString& Title, TSharedRef<SWidget> Body);
	TSharedRef<SWidget> MakeButton(const FText& Label, TFunction<void()> OnClick, bool bEnabled = true);
	TSharedRef<SWidget> MakeText(const FString& S, int32 Size = 18, FLinearColor Color = FLinearColor::White);
	UWgpSimSubsystem* Sim() const;
	void StopTimer();

	TWeakObjectPtr<AWgpGameMode> GameMode;
	TSharedPtr<SBox> Content;
	TSharedPtr<SWidget> FirstFocus;
	TSharedPtr<FActiveTimerHandle> Timer;
	EScreen Screen = EScreen::Title;

	// Flow state
	EWgpMode Mode = EWgpMode::ArcadeSingle;
	int32 NumPlayers = 1;
	int32 Picking = 0;
	int32 NumNpcs = 2;
	TArray<FWgpEntry> Picked;
	TArray<FWgpEntry> Entries;
	TArray<FString> StoicPicked;
};
