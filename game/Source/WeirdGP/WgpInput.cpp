#include "WgpInput.h"

#include "GameFramework/PlayerController.h"
#include "HAL/PlatformProcess.h"
#include "InputCoreTypes.h"

namespace
{
	constexpr double StickDeadzone = 0.2;  // play.py STICK_DEADZONE

	struct FXInputState  // XINPUT_STATE
	{
		uint32 PacketNumber;
		uint16 Buttons;
		uint8 LeftTrigger;
		uint8 RightTrigger;
		int16 ThumbLX;
		int16 ThumbLY;
		int16 ThumbRX;
		int16 ThumbRY;
	};
	typedef uint32 (*FXInputGetState)(uint32, FXInputState*);

	constexpr uint16 BtnStart = 0x0010, BtnBack = 0x0020, BtnLB = 0x0100, BtnRB = 0x0200, BtnA = 0x1000, BtnY = 0x8000, BtnRThumb = 0x0080;
}

void FWgpPad::Merge(const FWgpPad& O)
{
	if (Stick.IsNearlyZero() && !O.Stick.IsNearlyZero())
	{
		Stick = O.Stick;
		Speed = O.Speed;
	}
	else if (Stick.IsNearlyZero() && O.Stick.IsNearlyZero())
	{
		Speed = FMath::Max(Speed, O.Speed);  // trigger alone (watching camera: up)
	}
	if (FMath::Abs(O.CamX) > FMath::Abs(CamX))
	{
		CamX = O.CamX;
	}
	bBoost |= O.bBoost;
	bRespawn |= O.bRespawn;
	bMenu |= O.bMenu;
	bPrev |= O.bPrev;
	bNext |= O.bNext;
	bAccept |= O.bAccept;
	if (O.Move.SizeSquared() > Move.SizeSquared())
	{
		Move = O.Move;
	}
	if (FMath::Abs(O.CamY) > FMath::Abs(CamY))
	{
		CamY = O.CamY;
	}
	LeftTrigger = FMath::Max(LeftTrigger, O.LeftTrigger);
	bCamMode |= O.bCamMode;
	bCamReset |= O.bCamReset;
}

FWgpInput::FWgpInput()
{
#if PLATFORM_WINDOWS
	for (const TCHAR* Name : {TEXT("xinput1_4.dll"), TEXT("xinput1_3.dll"), TEXT("xinput9_1_0.dll")})
	{
		Dll = FPlatformProcess::GetDllHandle(Name);
		if (Dll)
		{
			GetStateFn = FPlatformProcess::GetDllExport(Dll, TEXT("XInputGetState"));
			if (GetStateFn)
			{
				break;
			}
			FPlatformProcess::FreeDllHandle(Dll);
			Dll = nullptr;
		}
	}
#endif
}

FWgpInput::~FWgpInput()
{
	if (Dll)
	{
		FPlatformProcess::FreeDllHandle(Dll);
	}
}

int32 FWgpInput::CountPads() const
{
	int32 N = 0;
	FWgpPad Unused;
	for (int32 I = 0; I < 4; ++I)
	{
		N += ReadPad(I, Unused) ? 1 : 0;
	}
	return N;
}

bool FWgpInput::ReadPad(int32 Index, FWgpPad& Out) const
{
	Out = FWgpPad();
	if (!GetStateFn || Index < 0 || Index > 3)
	{
		return false;
	}
	FXInputState St = {};
	if (reinterpret_cast<FXInputGetState>(GetStateFn)(uint32(Index), &St) != 0)
	{
		return false;
	}
	const double LX = St.ThumbLX / 32767.0, LY = St.ThumbLY / 32767.0;
	const double Mag = FMath::Sqrt(LX * LX + LY * LY);
	Out.Stick = Mag < StickDeadzone ? FVector2D::ZeroVector : FVector2D(LX / Mag, LY / Mag);
	Out.Speed = St.RightTrigger / 255.0;
	const double RX = St.ThumbRX / 32767.0;
	Out.CamX = FMath::Abs(RX) < StickDeadzone ? 0.0 : RX;
	Out.bBoost = (St.Buttons & BtnA) != 0;
	Out.bAccept = Out.bBoost;
	Out.bRespawn = (St.Buttons & BtnBack) != 0;
	Out.bMenu = (St.Buttons & BtnStart) != 0;
	Out.bPrev = (St.Buttons & BtnLB) != 0;
	Out.bNext = (St.Buttons & BtnRB) != 0;
	Out.Move = Mag < StickDeadzone ? FVector2D::ZeroVector : FVector2D(LX, LY) / Mag * FMath::Min(1.0, (Mag - StickDeadzone) / (1.0 - StickDeadzone));
	const double RY = St.ThumbRY / 32767.0;
	Out.CamY = FMath::Abs(RY) < StickDeadzone ? 0.0 : RY;
	Out.LeftTrigger = St.LeftTrigger / 255.0;
	Out.bCamMode = (St.Buttons & BtnY) != 0;
	Out.bCamReset = (St.Buttons & BtnRThumb) != 0;
	return true;
}

FWgpPad FWgpInput::ReadKeyboard(const APlayerController* PC)
{
	FWgpPad P;
	if (!PC)
	{
		return P;
	}
	auto Down = [PC](const FKey& K) { return PC->IsInputKeyDown(K); };
	const double X = (Down(EKeys::Right) || Down(EKeys::D) ? 1.0 : 0.0) - (Down(EKeys::Left) || Down(EKeys::A) ? 1.0 : 0.0);
	const double Y = (Down(EKeys::Up) || Down(EKeys::W) ? 1.0 : 0.0) - (Down(EKeys::Down) || Down(EKeys::S) ? 1.0 : 0.0);
	const double Mag = FMath::Sqrt(X * X + Y * Y);
	P.Stick = Mag == 0.0 ? FVector2D::ZeroVector : FVector2D(X / Mag, Y / Mag);
	P.Speed = Mag > 0.0 ? 0.9 : 0.0;  // play.py: keyboard = 0.9 of the trigger
	P.CamX = (Down(EKeys::E) ? 1.0 : 0.0) - (Down(EKeys::Q) ? 1.0 : 0.0);
	P.bBoost = Down(EKeys::LeftShift) || Down(EKeys::RightShift);
	P.bRespawn = Down(EKeys::Enter);
	P.bMenu = Down(EKeys::Escape);
	P.bPrev = Down(EKeys::Z);
	P.bNext = Down(EKeys::X);
	P.bAccept = Down(EKeys::SpaceBar) || Down(EKeys::Enter);
	return P;
}
