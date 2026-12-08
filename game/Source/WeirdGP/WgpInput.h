#pragma once

#include "CoreMinimal.h"

class APlayerController;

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
