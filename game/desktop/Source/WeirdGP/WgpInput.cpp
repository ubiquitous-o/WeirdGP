#include "WgpInput.h"

#include "WeirdGP.h"
#include "WgpTypes.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Framework/Application/IInputProcessor.h"
#include "Framework/Application/NavigationConfig.h"
#include "Framework/Application/SlateApplication.h"
#include "GameFramework/PlayerController.h"
#include "HAL/PlatformProcess.h"
#include "InputCoreTypes.h"
#include "Misc/CommandLine.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/Parse.h"
#include "UnrealEngine.h"
#include "Widgets/SWindow.h"

namespace WgpDebug
{
	namespace
	{
		bool& State()
		{
			static bool bOn = FParse::Param(FCommandLine::Get(), TEXT("WgpDebug"));
			return bOn;
		}
	}
	bool IsOn() { return State(); }
	void Toggle()
	{
		State() = !State();
		UE_LOG(LogWgp, Display, TEXT("debug drawing %s"), State() ? TEXT("on") : TEXT("off"));
	}
}

namespace WgpFullscreen
{
	namespace
	{
		TSharedPtr<SWindow> GameWindow()
		{
			return GEngine && GEngine->GameViewport ? GEngine->GameViewport->GetWindow() : nullptr;
		}

		struct FState
		{
			FIntPoint WindowedSize = FIntPoint::ZeroValue;  // client size before going fullscreen
			FVector2D WindowedPos = FVector2D::ZeroVector;  // window position then
			bool bHaveWindowed = false;
			int32 RestoreFrames = 0;  // frames left to put the window back where it was
			bool bStartFullscreen = false;  // go fullscreen as soon as the game window exists
		};
		FState& State()
		{
			static FState S;
			return S;
		}

		class FProcessor : public IInputProcessor
		{
		public:
			virtual void Tick(const float DeltaTime, FSlateApplication& SlateApp, TSharedRef<ICursor> Cursor) override
			{
				// The resolution change is applied by the engine a frame later; once the window
				// is windowed again, move it back to where it was.
				FState& S = State();
				if (S.bStartFullscreen)
				{
					if (const TSharedPtr<SWindow> W = GameWindow())
					{
						S.bStartFullscreen = false;
						UE_LOG(LogWgp, Display, TEXT("fullscreen: start fullscreen (-windowed or -ResX/-ResY keep the window); window is %s"), *Describe());
						if (W->GetWindowMode() == EWindowMode::Windowed)
						{
							Toggle();
						}
					}
				}
				if (S.RestoreFrames > 0)
				{
					--S.RestoreFrames;
					const TSharedPtr<SWindow> W = GameWindow();
					if (W && W->GetWindowMode() == EWindowMode::Windowed)
					{
						W->MoveWindowTo(S.WindowedPos);
						S.RestoreFrames = 0;
						UE_LOG(LogWgp, Display, TEXT("fullscreen: off, %s"), *Describe());
					}
				}
			}
			virtual bool HandleKeyDownEvent(FSlateApplication& SlateApp, const FKeyEvent& E) override
			{
				if (E.GetKey() != Key() || E.IsRepeat())
				{
					return false;
				}
				Toggle();
				return true;  // nothing else sees it (the viewport's own F11 would toggle again)
			}
			virtual bool HandleKeyUpEvent(FSlateApplication& SlateApp, const FKeyEvent& E) override
			{
				return E.GetKey() == Key();
			}
			virtual const TCHAR* GetDebugName() const override { return TEXT("WgpFullscreen"); }
		};
		TSharedPtr<FProcessor>& Processor()
		{
			static TSharedPtr<FProcessor> P;
			return P;
		}
	}

	void Install()
	{
		if (!FSlateApplication::IsInitialized() || Processor().IsValid())
		{
			return;
		}
		Processor() = MakeShared<FProcessor>();
		FSlateApplication::Get().RegisterInputPreProcessor(Processor(), 0);

		// Start fullscreen (borderless), once per run. -windowed or -ResX / -ResY (the autotests)
		// keep the window; so does play-in-editor. F11 then goes back to the window it opened as.
		static bool bStarted = false;
		const TCHAR* Cmd = FCommandLine::Get();
		int32 Res = 0;
		const bool bWindowedAsked = FParse::Param(Cmd, TEXT("windowed")) || FParse::Value(Cmd, TEXT("ResX="), Res) || FParse::Value(Cmd, TEXT("ResY="), Res);
		if (!bStarted && !GIsEditor && !bWindowedAsked)
		{
			State().bStartFullscreen = true;  // done in Tick, once the game window is up
		}
		bStarted = true;
	}

	void Uninstall()
	{
		if (Processor().IsValid() && FSlateApplication::IsInitialized())
		{
			FSlateApplication::Get().UnregisterInputPreProcessor(Processor());
		}
		Processor().Reset();
	}

	bool IsOn()
	{
		const TSharedPtr<SWindow> W = GameWindow();
		return W && W->GetWindowMode() != EWindowMode::Windowed;
	}

	FString Describe()
	{
		const TSharedPtr<SWindow> W = GameWindow();
		if (!W)
		{
			return TEXT("no window");
		}
		const EWindowMode::Type M = W->GetWindowMode();
		const FVector2D Size = W->GetClientSizeInScreen(), Pos = W->GetPositionInScreen();
		return FString::Printf(TEXT("%s %dx%d at (%d, %d)"),
			M == EWindowMode::Windowed ? TEXT("windowed") : M == EWindowMode::WindowedFullscreen ? TEXT("borderless fullscreen") : TEXT("fullscreen"),
			int32(Size.X), int32(Size.Y), int32(Pos.X), int32(Pos.Y));
	}

	void Toggle()
	{
		const TSharedPtr<SWindow> W = GameWindow();
		if (!W)
		{
			return;
		}
		FState& S = State();
		if (W->GetWindowMode() == EWindowMode::Windowed)
		{
			const FVector2D Size = W->GetClientSizeInScreen();
			S.WindowedSize = FIntPoint(FMath::RoundToInt(Size.X), FMath::RoundToInt(Size.Y));
			S.WindowedPos = W->GetPositionInScreen();
			S.bHaveWindowed = true;
			S.RestoreFrames = 0;
			// Borderless on the monitor the window is on (the size is the monitor's then).
			FDisplayMetrics DM;
			FSlateApplication::Get().GetCachedDisplayMetrics(DM);
			FIntPoint Full(DM.PrimaryDisplayWidth, DM.PrimaryDisplayHeight);
			const FVector2D Mid = S.WindowedPos + Size * 0.5;
			for (const FMonitorInfo& Mon : DM.MonitorInfo)
			{
				if (Mid.X >= Mon.DisplayRect.Left && Mid.X < Mon.DisplayRect.Right && Mid.Y >= Mon.DisplayRect.Top && Mid.Y < Mon.DisplayRect.Bottom)
				{
					Full = FIntPoint(Mon.NativeWidth, Mon.NativeHeight);
				}
			}
			UE_LOG(LogWgp, Display, TEXT("fullscreen: on (requested %dx%d; borderless takes the monitor size), was %s"), Full.X, Full.Y, *Describe());
			FSystemResolution::RequestResolutionChange(Full.X, Full.Y, EWindowMode::WindowedFullscreen);
		}
		else
		{
			const FIntPoint Size = S.bHaveWindowed ? S.WindowedSize : FIntPoint(1600, 900);
			UE_LOG(LogWgp, Display, TEXT("fullscreen: back to windowed %dx%d"), Size.X, Size.Y);
			FSystemResolution::RequestResolutionChange(Size.X, Size.Y, EWindowMode::Windowed);
			S.RestoreFrames = S.bHaveWindowed ? 30 : 0;
		}
	}
}

namespace WgpButtons
{
	namespace
	{
		struct FLayout
		{
			FString Name = TEXT("Nintendo");
			bool bNintendoNames = true;
			FKey Keys[4];  // A, B, X, Y
		};

		const FLayout& Layout()
		{
			static const FLayout L = []() {
				FLayout Out;
				FString Name;
				// A distributed build names its own layout (Runtime/dist.txt) and ignores the
				// developer's PadLayout / PadA..PadY in the ini.
				const bool bDist = WgpDist::Get(TEXT("PadLayout"), Name);
				if (!FParse::Value(FCommandLine::Get(), TEXT("WgpPad="), Name) && !bDist && GConfig)
				{
					GConfig->GetString(TEXT("WeirdGP"), TEXT("PadLayout"), Name, GGameIni);
				}
				const bool bXbox = Name.Equals(TEXT("xbox"), ESearchCase::IgnoreCase);
				const bool bCustom = Name.Equals(TEXT("custom"), ESearchCase::IgnoreCase);
				Out.Name = bXbox ? TEXT("Xbox") : bCustom ? TEXT("Custom") : TEXT("Nintendo");
				Out.bNintendoNames = !bXbox;
				if (bXbox)
				{
					Out.Keys[0] = EKeys::Gamepad_FaceButton_Bottom; Out.Keys[1] = EKeys::Gamepad_FaceButton_Right;
					Out.Keys[2] = EKeys::Gamepad_FaceButton_Left;   Out.Keys[3] = EKeys::Gamepad_FaceButton_Top;
				}
				else
				{
					Out.Keys[0] = EKeys::Gamepad_FaceButton_Right;  Out.Keys[1] = EKeys::Gamepad_FaceButton_Bottom;
					Out.Keys[2] = EKeys::Gamepad_FaceButton_Top;    Out.Keys[3] = EKeys::Gamepad_FaceButton_Left;
				}
				const TCHAR* Names[4] = {TEXT("PadA"), TEXT("PadB"), TEXT("PadX"), TEXT("PadY")};
				for (int32 I = 0; I < 4 && GConfig && !bDist; ++I)
				{
					FString KeyName;
					if (GConfig->GetString(TEXT("WeirdGP"), Names[I], KeyName, GGameIni) && !KeyName.IsEmpty())
					{
						const FKey K(*KeyName);
						if (K.IsValid())
						{
							Out.Keys[I] = K;
						}
						else
						{
							UE_LOG(LogWgp, Warning, TEXT("pad layout: %s=%s is not a key name"), Names[I], *KeyName);
						}
					}
				}
				UE_LOG(LogWgp, Display, TEXT("pad layout: %s (A = %s, B = %s, X = %s, Y = %s)"), *Out.Name,
					*Out.Keys[0].GetFName().ToString(), *Out.Keys[1].GetFName().ToString(), *Out.Keys[2].GetFName().ToString(), *Out.Keys[3].GetFName().ToString());
				return Out;
			}();
			return L;
		}

		uint16 MaskOf(const FKey& K)
		{
			if (K == EKeys::Gamepad_FaceButton_Bottom) return 0x1000;
			if (K == EKeys::Gamepad_FaceButton_Right) return 0x2000;
			if (K == EKeys::Gamepad_FaceButton_Left) return 0x4000;
			if (K == EKeys::Gamepad_FaceButton_Top) return 0x8000;
			if (K == EKeys::Gamepad_LeftShoulder) return 0x0100;
			if (K == EKeys::Gamepad_RightShoulder) return 0x0200;
			if (K == EKeys::Gamepad_Special_Left) return 0x0020;
			if (K == EKeys::Gamepad_Special_Right) return 0x0010;
			if (K == EKeys::Gamepad_LeftThumbstick) return 0x0040;
			if (K == EKeys::Gamepad_RightThumbstick) return 0x0080;
			return 0;
		}
	}

	bool IsNintendo() { return Layout().bNintendoNames; }
	const TCHAR* LayoutName() { return *Layout().Name; }
	FKey A() { return Layout().Keys[0]; }
	FKey B() { return Layout().Keys[1]; }
	FKey X() { return Layout().Keys[2]; }
	FKey Y() { return Layout().Keys[3]; }
	bool IsLetter(const FKey& K) { return K == A() || K == B() || K == X() || K == Y(); }

	uint16 XInputMask(TCHAR Label)
	{
		switch (Label)
		{
		case 'A': return MaskOf(A());
		case 'B': return MaskOf(B());
		case 'X': return MaskOf(X());
		case 'Y': return MaskOf(Y());
		default: return 0;
		}
	}

	uint16 LetterMask() { return XInputMask('A') | XInputMask('B') | XInputMask('X') | XInputMask('Y'); }

	void ApplySlateNavigation()
	{
		if (!FSlateApplication::IsInitialized())
		{
			return;
		}
		TSharedRef<FNavigationConfig> Nav = MakeShared<FNavigationConfig>();
		Nav->KeyActionRules.Add(A(), EUINavigationAction::Accept);
		Nav->KeyActionRules.Add(B(), EUINavigationAction::Back);
		FSlateApplication::Get().SetNavigationConfig(Nav);
	}

	FString Describe(const FKey& K)
	{
		const TCHAR* Label = K == A() ? TEXT(" (= A)") : K == B() ? TEXT(" (= B)") : K == X() ? TEXT(" (= X)") : K == Y() ? TEXT(" (= Y)") : TEXT("");
		return K.GetFName().ToString() + Label;
	}
}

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

	constexpr uint16 BtnStart = 0x0010, BtnBack = 0x0020, BtnLB = 0x0100, BtnRB = 0x0200, BtnRThumb = 0x0080;

	FString ButtonNames(uint16 B)
	{
		static const TPair<uint16, const TCHAR*> Names[] = {
			{0x0001, TEXT("DPadUp")}, {0x0002, TEXT("DPadDown")}, {0x0004, TEXT("DPadLeft")}, {0x0008, TEXT("DPadRight")},
			{0x0010, TEXT("Start")}, {0x0020, TEXT("Back")}, {0x0040, TEXT("LThumb")}, {0x0080, TEXT("RThumb")},
			{0x0100, TEXT("LB")}, {0x0200, TEXT("RB")}, {0x1000, TEXT("Bottom")}, {0x2000, TEXT("Right")}, {0x4000, TEXT("Left")}, {0x8000, TEXT("Top")}};
		FString S;
		for (const TPair<uint16, const TCHAR*>& N : Names)
		{
			if (B & N.Key)
			{
				S += S.IsEmpty() ? N.Value : FString(TEXT("+")) + N.Value;
			}
		}
		return S.IsEmpty() ? FString(TEXT("-")) : S;
	}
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
	// Log every change of the buttons, by position (XInput) and by printed letter, so a pad
	// whose buttons do the wrong thing can be checked in Saved/Logs/WeirdGP.log.
	static uint16 LastButtons[4] = {0, 0, 0, 0};
	if (St.Buttons != LastButtons[Index])
	{
		const uint16 Pressed = St.Buttons & ~LastButtons[Index];
		LastButtons[Index] = St.Buttons;
		if (Pressed)
		{
			FString Letters;
			for (TCHAR L : {TEXT('A'), TEXT('B'), TEXT('X'), TEXT('Y')})
			{
				if (Pressed & WgpButtons::XInputMask(L))
				{
					Letters.AppendChar(L);
				}
			}
			UE_LOG(LogWgp, Display, TEXT("pad %d (xinput): pressed %s%s%s  [%s layout]"), Index, *ButtonNames(Pressed),
				Letters.IsEmpty() ? TEXT("") : TEXT(" = "), *Letters, WgpButtons::LayoutName());
		}
	}
	const double LX = St.ThumbLX / 32767.0, LY = St.ThumbLY / 32767.0;
	const double Mag = FMath::Sqrt(LX * LX + LY * LY);
	Out.Stick = Mag < StickDeadzone ? FVector2D::ZeroVector : FVector2D(LX / Mag, LY / Mag);
	Out.Speed = St.RightTrigger / 255.0;
	const double RX = St.ThumbRX / 32767.0;
	Out.CamX = FMath::Abs(RX) < StickDeadzone ? 0.0 : RX;
	Out.bBoost = (St.Buttons & WgpButtons::XInputMask('A')) != 0;
	Out.bAccept = Out.bBoost;
	Out.bRespawn = (St.Buttons & BtnBack) != 0;
	Out.bMenu = (St.Buttons & BtnStart) != 0;
	// A shoulder used for a lettered button (custom layout) does not also switch machines.
	// D-pad left / right always switch machines too.
	constexpr uint16 DPadLeft = 0x0004, DPadRight = 0x0008;
	Out.bPrev = (St.Buttons & ((BtnLB & ~WgpButtons::LetterMask()) | DPadLeft)) != 0;
	Out.bNext = (St.Buttons & ((BtnRB & ~WgpButtons::LetterMask()) | DPadRight)) != 0;
	Out.Move = Mag < StickDeadzone ? FVector2D::ZeroVector : FVector2D(LX, LY) / Mag * FMath::Min(1.0, (Mag - StickDeadzone) / (1.0 - StickDeadzone));
	const double RY = St.ThumbRY / 32767.0;
	Out.CamY = FMath::Abs(RY) < StickDeadzone ? 0.0 : RY;
	Out.LeftTrigger = St.LeftTrigger / 255.0;
	Out.bCamMode = (St.Buttons & WgpButtons::XInputMask('Y')) != 0;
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
