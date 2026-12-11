#pragma once

#include "CoreMinimal.h"
#include "Widgets/SCompoundWidget.h"
#include "WgpTypes.h"

class AWgpGameMode;
class UAudioComponent;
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
	/** Machine select on the showroom stage (arcade: pick per player; stoic: up to 4). */
	void ShowSelect(bool bStoic);
	/** For -WgpAutoTest: feed a key to the select screen as if pressed. */
	void PressForTest(const FKey& Key) { if (Screen == EScreen::Title) { TitleKey(Key); } else { SelectKey(Key); } }
	/** Focus the first button now and once more on the next frame (after deferred input-mode focus). */
	void FocusFirst();
	TSharedPtr<SWidget> GetFirstFocus() const { return FirstFocus; }
	/** The title's featured machine is on stage (or there will be none). */
	bool IsTitleSettled() const;

	virtual bool SupportsKeyboardFocus() const override { return true; }
	/** Focus that lands on the menu itself is passed to the first button, so the d-pad has somewhere to start. */
	virtual FReply OnFocusReceived(const FGeometry& MyGeometry, const FFocusEvent& InFocusEvent) override;
	virtual FReply OnKeyDown(const FGeometry& MyGeometry, const FKeyEvent& InKeyEvent) override;
	/** Logs every key the menu receives (see WgpButtons: which pad button is which). */
	virtual FReply OnPreviewKeyDown(const FGeometry& MyGeometry, const FKeyEvent& InKeyEvent) override;
	/** Keeps the focused button visible in the scrolling list. */
	virtual void OnFocusChanging(const FWeakWidgetPath& PreviousFocusPath, const FWidgetPath& NewWidgetPath, const FFocusEvent& InFocusEvent) override;

private:
	enum class EScreen : uint8 { Title, Waiting, PlayerCount, Select, Garage, Results, Message };

	void ShowPlayerCount();
	// Title: animated logotype and a cascading menu; screen changes behind a red wipe.
	TSharedRef<SWidget> BuildTitle();
	TSharedRef<SWidget> BuildWipe();
	bool TitleKey(const FKey& Key);
	void TitleConfirm(int32 Index);
	void Wipe(TFunction<void()> Then);
	struct FTitleItem { FString En, Ja; TFunction<void()> Do; bool bEnabled = true; };
	int32 TitleStep(int32 From, int32 Dir) const;  // the next enabled item that way (wraps)
	TArray<FTitleItem> TitleItems;
	int32 TitleSel = 0;
	double TitleStart = 0.0, TitleSelTime = -10.0, TitlePickTime = -10.0;
	double WipeStart = -10.0;
	// Title: one machine, picked at random, turning on a pedestal behind the menu.
	void OpenTitleFeature();
	bool HasTitleFeature() const;  // its mesh is on stage
	TOptional<FWgpEntry> TitleFeature;
	bool bTitleFeatureTried = false;
	double TitleFeatureAt = -10.0;  // Now() when its mesh appeared
	TSharedPtr<SBox> WipeLayer;
	void ShowGarage();
	bool SelectKey(const FKey& Key);
	TSharedRef<SWidget> BuildSelectOverlay();
	/** The run shown for showroom slot Index (the newest unless changed with up/down). */
	const FWgpEntry* SelEntry(int32 Index) const;
	int32 SelFocus() const;
	double Now() const;
	FString StoicNames(int32 Column) const;
	TSharedRef<SWidget> StoicColumn(int32 Column);
	void SelClearStoic();
	static constexpr int32 StoicPerColumn = 4;
	void SelConfirm();
	void SelStartStoic();
	/** Wait for the sim sidecar, then continue. */
	void ShowWaiting(TFunction<void()> Then);
	void Back();
	/** Menu sound: S_SeCursor (cursor moved) or S_SeConfirm (confirmed). */
	void PlaySe(bool bConfirm);
	TWeakObjectPtr<UAudioComponent> LastCursorSe;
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
	TSharedPtr<SWidget> Backdrop;   // dark panel behind the ordinary screens
	TSharedPtr<SBox> SelectLayer;  // machine select text over the showroom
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
	bool bCircuit = true;    // course: laps of the winding circuit (the default)
	TArray<FWgpEntry> Picked;
	TArray<FWgpEntry> Entries;
	TArray<FString> StoicPicked;

	// Machine select
	bool bSelStoic = false;
	TArray<FString> SelMachines;               // showroom slot order
	TMap<FString, TArray<FWgpEntry>> SelRuns;  // per machine, newest first
	TMap<FString, int32> SelRun;               // shown run per machine
	double SelBusyUntil = 0.0;                 // input ignored while an emote plays
	double SelStampTime = -100.0;              // "DECIDED" stamp
	FString LastKey;                           // last key the menu got (on-screen pad check)
	double LastKeyTime = -100.0;
	FString SelStamp;
	double SelMaxSpeed = 1.0;
};
