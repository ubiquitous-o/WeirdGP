#pragma once

#include "CoreMinimal.h"
#include "InputCoreTypes.h"

class APlayerController;

/**
 * Face buttons by the letter printed on them: A = accept, B = back, X, Y. XInput and Unreal
 * name the buttons by position (Xbox: A bottom, B right, X left, Y top). Layouts:
 *   Xbox      A bottom, B right, X left, Y top
 *   Nintendo  A right, B bottom, X top, Y left (Switch Pro, 8BitDo in Switch mode, ...)
 *   Custom    each letter's Unreal key from [WeirdGP] PadA / PadB / PadX / PadY, e.g.
 *             PadA=Gamepad_FaceButton_Left (a pad or remapper that sends odd buttons)
 * -WgpPad=xbox|nintendo|custom, else [WeirdGP] PadLayout in DefaultGame.ini. Any PadA..PadY
 * set in the ini also overrides that letter in the other layouts. The log line "key: ..."
 * shows what a button really sends.
 */
/** Debug drawing (command / velocity arrows, ballast markers, key hints): off until F3 or a
 *  left-stick click in a race; -WgpDebug starts with it on. */
namespace WgpDebug
{
	bool IsOn();
	void Toggle();
}

/** Fullscreen toggle on F11 (F is the watching camera's tilt): windowed <-> borderless
 *  fullscreen on the window's monitor; back to the window size and place it had before.
 *  An input preprocessor, so it works whatever Slate widget has focus (menus, race, watching).
 *  Install() also starts the game fullscreen unless -windowed or -ResX/-ResY is given. */
namespace WgpFullscreen
{
	inline const FKey& Key() { return EKeys::F11; }
	void Install();
	void Uninstall();
	void Toggle();
	bool IsOn();
	/** "windowed 1600x900" etc., for the log. */
	FString Describe();
}

namespace WgpButtons
{
	const TCHAR* LayoutName();
	bool IsNintendo();  // button names on screen: L/R, ZL/ZR, +/-
	FKey A();
	FKey B();
	FKey X();
	FKey Y();
	bool IsLetter(const FKey& K);
	/** XINPUT_GAMEPAD_* bit of the button printed Label ('A', 'B', 'X', 'Y'); 0 if it maps to none. */
	uint16 XInputMask(TCHAR Label);
	/** Bits of all four lettered buttons (a shoulder used for a letter is not a shoulder then). */
	uint16 LetterMask();
	/** Slate's accept / back (buttons, lists) follow the printed A / B. */
	void ApplySlateNavigation();
	/** Readable name of a key for the log and the on-screen check, e.g. "Gamepad_FaceButton_Right (= A)". */
	FString Describe(const FKey& K);
}

/** One input sample, as lab/wgp/play.py Pad. Stick: (x right, y up), unit length or zero. */
struct FWgpPad
{
	FVector2D Stick = FVector2D::ZeroVector;
	double Speed = 0.0;  // trigger 0..1
	double CamX = 0.0;   // right stick x (camera turn)
	bool bBoost = false;
	bool bRespawn = false;
	bool bMenu = false;
	bool bPrev = false;  // LB: previous camera target (stoic)
	bool bNext = false;  // RB: next camera target (stoic)
	bool bAccept = false;
	// Watching-camera extras (stoic); pads only, the keyboard is read separately for these.
	FVector2D Move = FVector2D::ZeroVector;  // left stick, analog (dead zone removed)
	double CamY = 0.0;         // right stick y
	double LeftTrigger = 0.0;  // 0..1
	bool bCamMode = false;     // Y: follow <-> free camera
	bool bCamReset = false;    // right stick click: reset the view

	void Merge(const FWgpPad& O);
};

/**
 * XInput pads read directly (like play.py), so pad N is always player N no matter how
 * Unreal maps controllers to local players; the keyboard comes from player 0's controller.
 */
class FWgpInput
{
public:
	FWgpInput();
	~FWgpInput();

	int32 CountPads() const;
	bool ReadPad(int32 Index, FWgpPad& Out) const;
	static FWgpPad ReadKeyboard(const APlayerController* PC);

private:
	void* Dll = nullptr;
	void* GetStateFn = nullptr;
};
