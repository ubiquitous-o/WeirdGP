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
	/** Focus the first button now and once more on the next frame (after deferred input-mode focus). */
	void FocusFirst();
	TSharedPtr<SWidget> GetFirstFocus() const { return FirstFocus; }

	virtual bool SupportsKeyboardFocus() const override { return true; }
	/** Focus that lands on the menu itself is passed to the first button, so the d-pad has somewhere to start. */
	virtual FReply OnFocusReceived(const FGeometry& MyGeometry, const FFocusEvent& InFocusEvent) override;
	virtual FReply OnKeyDown(const FGeometry& MyGeometry, const FKeyEvent& InKeyEvent) override;
	/** Keeps the focused button visible in the scrolling list. */
	virtual void OnFocusChanging(const FWeakWidgetPath& PreviousFocusPath, const FWidgetPath& NewWidgetPath, const FFocusEvent& InFocusEvent) override;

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

	/** Body scrolls; Footer (buttons that must always be reachable) stays below it. */
	void SetScreen(EScreen S, const FString& Title, TSharedRef<SWidget> Body, TSharedPtr<SWidget> Footer = nullptr);
	/** Newest run of each machine: the NPC pool, and what gets the "最新" mark. */
	TArray<FWgpEntry> LatestPerMachine() const;
	TSharedRef<SWidget> MakeButton(const FText& Label, TFunction<void()> OnClick, bool bEnabled = true);
	TSharedRef<SWidget> MakeText(const FString& S, int32 Size = 18, FLinearColor Color = FLinearColor::White);
	UWgpSimSubsystem* Sim() const;
	void StopTimer();

	TWeakObjectPtr<AWgpGameMode> GameMode;
	TSharedPtr<SBox> Content;
	TSharedPtr<SWidget> FirstFocus;
	TSharedPtr<class SScrollBox> Scroll;
	/** Buttons of the screen being built, in order; wired up/down in SetScreen. Pad navigation
	 *  only finds widgets on screen, so rows scrolled out of view need explicit links. */
	TArray<TPair<TSharedRef<SWidget>, bool>> Order;  // (button, in footer)
	bool bBuildingFooter = false;
	/** A button that rebuilds its own screen keeps the focus (index into Order). */
	int32 PendingFocus = INDEX_NONE;
	EScreen PendingScreen = EScreen::Title;
	TSharedPtr<FActiveTimerHandle> Timer;
	EScreen Screen = EScreen::Title;

	// Flow state
	EWgpMode Mode = EWgpMode::ArcadeSingle;
	int32 NumPlayers = 1;
	int32 Picking = 0;
	int32 NumNpcs = 2;
	bool bStraight = false;  // course: oval laps or a straight to a goal
	TSharedRef<SWidget> MakeCourseButton(TFunction<void()> Refresh);
	TArray<FWgpEntry> Picked;
	TArray<FWgpEntry> Entries;
	TArray<FString> StoicPicked;
};
