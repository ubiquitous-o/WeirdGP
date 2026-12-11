#pragma once

#include "CoreMinimal.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "Containers/Ticker.h"
#include "WgpTypes.h"
#include "WgpSimSubsystem.generated.h"

class FSocket;

/**
 * Owns the Python sidecar (game/desktop/Sim/wgp_server.py: MuJoCo + policy, docs/unreal.md) and
 * the TCP connection to it, and the garage web tool process.
 *
 * Command line:
 *   -WgpLab=<dir>     lab folder (default: <project>/../../lab)
 *   -WgpPort=<n>      sidecar port (default 8790)
 *   -WgpNoLaunch      do not start the sidecar; connect to one started by hand
 *   -WgpUv=<exe>      uv executable (default: uv on PATH)
 */
UCLASS()
class WEIRDGP_API UWgpSimSubsystem : public UGameInstanceSubsystem
{
	GENERATED_BODY()

public:
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;

	/** Start the sidecar if needed and try to connect once (non-blocking if it is not up yet). */
	bool EnsureConnected();
	bool IsConnected() const { return Socket != nullptr; }

	/** Blocking request/reply. Null on failure (OutError says why, verbatim). */
	TSharedPtr<FJsonObject> Request(const TSharedRef<FJsonObject>& Msg, FString& OutError, double TimeoutS = 20.0);

	/** Policies the game can drive (refreshed from runs/ on every call). */
	bool ListEntries(TArray<FWgpEntry>& Out, FString& OutError);

	/** Human-readable connection status for the menus. */
	FString GetStatus() const;
	/** Last lines the sidecar printed (for error screens). */
	FString GetServerLogTail(int32 Lines = 12) const;

	FString GetLabDir() const { return LabDir; }

	// Garage (lab/wgp/garage.py, http://127.0.0.1:8765)
	void OpenGarage();
	FString GetGarageStatus() const { return GarageStatus; }

	void Disconnect();

private:
	bool LaunchServer();
	bool Tick(float DeltaTime);
	void PumpPipe(void* ReadPipe, FString& Partial, const TCHAR* Prefix, TArray<FString>* Keep);
	static bool IsPortOpen(int32 InPort);

	FString LabDir;
	FString GameDir;
	FString UvExe;
	FString BundledPython;  // Runtime/python/python.exe of a distributed build, else empty
	int32 Port = 8790;
	bool bLaunch = true;

	FProcHandle ServerProc;
	void* ServerReadPipe = nullptr;
	void* ServerWritePipe = nullptr;
	TArray<FString> ServerLog;
	FString ServerPartial;
	FString GaragePartial;
	FString LastError;
	double LaunchTime = 0.0;

	FSocket* Socket = nullptr;
	TArray<uint8> RecvBuffer;

	FProcHandle GarageProc;
	void* GarageReadPipe = nullptr;
	void* GarageWritePipe = nullptr;
	FString GarageStatus;
	double GarageOpenAt = -1.0;

	FTSTicker::FDelegateHandle TickHandle;
};
