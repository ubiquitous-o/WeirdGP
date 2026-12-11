#include "WgpSimSubsystem.h"

#include "WeirdGP.h"
#include "Dom/JsonObject.h"
#include "HAL/PlatformProcess.h"
#include "IPAddress.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "Sockets.h"
#include "SocketSubsystem.h"

namespace
{
	constexpr int32 GaragePort = 8765;
	const TCHAR* GarageUrl = TEXT("http://127.0.0.1:8765");
}

FWgpEntry FWgpEntry::FromJson(const TSharedPtr<FJsonObject>& J)
{
	FWgpEntry E;
	E.Run = J->GetStringField(TEXT("run"));
	E.Machine = J->GetStringField(TEXT("machine"));
	E.Mode = J->GetStringField(TEXT("mode"));
	J->TryGetStringField(TEXT("class"), E.Class);
	J->TryGetStringField(TEXT("note"), E.Note);
	J->TryGetStringField(TEXT("glb"), E.Glb);
	E.SpeedMax = J->GetNumberField(TEXT("speed_max"));
	E.BodyLength = J->GetNumberField(TEXT("body_length"));
	J->TryGetNumberField(TEXT("joints"), E.Joints);
	J->TryGetNumberField(TEXT("iters"), E.Iters);
	J->TryGetNumberField(TEXT("mtime"), E.Mtime);
	double Stamp = 0.0;
	if (J->TryGetNumberField(TEXT("stamp"), Stamp) && Stamp > 0.0)
	{
		E.Mtime = Stamp;  // the folder's YYYYMMDD_HHMM_ is when the run started; sort and show by it
	}
	if (!J->TryGetStringField(TEXT("base"), E.Base))
	{
		E.Base = E.Run;
	}
	J->TryGetStringField(TEXT("command"), E.Command);
	J->TryGetStringField(TEXT("assist"), E.Assist);
	J->TryGetBoolField(TEXT("free_pose"), E.bFreePose);
	J->TryGetBoolField(TEXT("assist_ff"), E.bAssistFF);
	J->TryGetNumberField(TEXT("trained_s"), E.TrainSeconds);
	J->TryGetNumberField(TEXT("look_ahead"), E.LookAhead);
	J->TryGetBoolField(TEXT("sprint"), E.bSprint);
	J->TryGetBoolField(TEXT("steer"), E.bSteer);
	return E;
}

void UWgpSimSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);

	GameDir = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir());
	LabDir = FPaths::ConvertRelativePathToFull(FPaths::Combine(GameDir, TEXT("../../lab")));
	// A distributed build brings its own Python and lab files (WgpDist): no uv, no ../../lab.
	BundledPython = WgpDist::Dir() / TEXT("python/python.exe");
	if (FPaths::FileExists(BundledPython))
	{
		LabDir = WgpDist::Dir() / TEXT("lab");
	}
	else
	{
		BundledPython.Reset();
	}
	FParse::Value(FCommandLine::Get(), TEXT("WgpLab="), LabDir);
	FParse::Value(FCommandLine::Get(), TEXT("WgpPort="), Port);
	UvExe = TEXT("uv");
	FParse::Value(FCommandLine::Get(), TEXT("WgpUv="), UvExe);
	bLaunch = !FParse::Param(FCommandLine::Get(), TEXT("WgpNoLaunch"));
	FPaths::NormalizeDirectoryName(LabDir);
	FPaths::CollapseRelativeDirectories(LabDir);

	TickHandle = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateUObject(this, &UWgpSimSubsystem::Tick), 0.1f);
	if (bLaunch)
	{
		LaunchServer();
	}
}

void UWgpSimSubsystem::Deinitialize()
{
	FTSTicker::GetCoreTicker().RemoveTicker(TickHandle);
	Disconnect();
	for (FProcHandle* H : {&ServerProc, &GarageProc})
	{
		if (H->IsValid())
		{
			FPlatformProcess::TerminateProc(*H, true);
			FPlatformProcess::CloseProc(*H);
		}
	}
	FPlatformProcess::ClosePipe(ServerReadPipe, ServerWritePipe);
	FPlatformProcess::ClosePipe(GarageReadPipe, GarageWritePipe);
	ServerReadPipe = ServerWritePipe = GarageReadPipe = GarageWritePipe = nullptr;
	Super::Deinitialize();
}

bool UWgpSimSubsystem::LaunchServer()
{
	if (ServerProc.IsValid() && FPlatformProcess::IsProcRunning(ServerProc))
	{
		return true;
	}
	if (ServerProc.IsValid())
	{
		FPlatformProcess::CloseProc(ServerProc);
	}
	if (!ServerReadPipe)
	{
		FPlatformProcess::CreatePipe(ServerReadPipe, ServerWritePipe);
	}
	const FString Script = FPaths::Combine(GameDir, TEXT("Sim/wgp_server.py"));
	const bool bBundled = !BundledPython.IsEmpty();
	// Bundled: the shipped python.exe, isolated (-I: no user site-packages or PYTHON* variables),
	// told where the lab files are. Otherwise uv runs it in the lab's environment.
	const FString Exe = bBundled ? BundledPython : UvExe;
	const FString Args = bBundled
		? FString::Printf(TEXT("-I -u \"%s\" --port %d --once"), *Script, Port)
		: FString::Printf(TEXT("run --project \"%s\" python -u \"%s\" --port %d --once"), *LabDir, *Script, Port);
	if (bBundled)
	{
		FPlatformMisc::SetEnvironmentVar(TEXT("WGP_LAB"), *LabDir);
	}
	UE_LOG(LogWgp, Log, TEXT("starting sidecar: %s %s"), *Exe, *Args);
	ServerProc = FPlatformProcess::CreateProc(*Exe, *Args, false, true, true, nullptr, 0, *GameDir, ServerWritePipe, nullptr);
	LaunchTime = FPlatformTime::Seconds();
	if (!ServerProc.IsValid())
	{
		LastError = FString::Printf(TEXT("could not start \"%s %s\" (is uv on PATH? use -WgpUv=<path>)"), *UvExe, *Args);
		UE_LOG(LogWgp, Error, TEXT("%s"), *LastError);
		return false;
	}
	LastError.Reset();
	return true;
}

bool UWgpSimSubsystem::IsPortOpen(int32 InPort)
{
	ISocketSubsystem* SS = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM);
	FSocket* S = SS->CreateSocket(NAME_Stream, TEXT("wgp-probe"), false);
	if (!S)
	{
		return false;
	}
	TSharedRef<FInternetAddr> Addr = SS->CreateInternetAddr();
	Addr->SetIp(0x7F000001);
	Addr->SetPort(InPort);
	const bool bOk = S->Connect(*Addr);
	S->Close();
	SS->DestroySocket(S);
	return bOk;
}

bool UWgpSimSubsystem::EnsureConnected()
{
	if (Socket)
	{
		return true;
	}
	if (bLaunch && !(ServerProc.IsValid() && FPlatformProcess::IsProcRunning(ServerProc)))
	{
		if (!LaunchServer())
		{
			return false;
		}
	}
	ISocketSubsystem* SS = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM);
	FSocket* S = SS->CreateSocket(NAME_Stream, TEXT("wgp-sim"), false);
	if (!S)
	{
		return false;
	}
	TSharedRef<FInternetAddr> Addr = SS->CreateInternetAddr();
	Addr->SetIp(0x7F000001);
	Addr->SetPort(Port);
	if (!S->Connect(*Addr))
	{
		S->Close();
		SS->DestroySocket(S);
		return false;
	}
	S->SetNoDelay(true);
	Socket = S;
	RecvBuffer.Reset();

	TSharedRef<FJsonObject> Hello = MakeShared<FJsonObject>();
	Hello->SetStringField(TEXT("op"), TEXT("hello"));
	FString Err;
	TSharedPtr<FJsonObject> Reply = Request(Hello, Err, 10.0);
	if (!Reply)
	{
		LastError = Err;
		return false;
	}
	FString ServerLab;
	if (Reply->TryGetStringField(TEXT("lab"), ServerLab))
	{
		LabDir = ServerLab;
	}
	UE_LOG(LogWgp, Log, TEXT("connected to sidecar (lab %s)"), *LabDir);
	LastError.Reset();
	return true;
}

void UWgpSimSubsystem::Disconnect()
{
	if (Socket)
	{
		Socket->Close();
		ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM)->DestroySocket(Socket);
		Socket = nullptr;
	}
}

TSharedPtr<FJsonObject> UWgpSimSubsystem::Request(const TSharedRef<FJsonObject>& Msg, FString& OutError, double TimeoutS)
{
	if (!Socket)
	{
		OutError = TEXT("not connected to the sim sidecar");
		return nullptr;
	}
	FString Line;
	TSharedRef<TJsonWriter<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>> W = TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&Line);
	FJsonSerializer::Serialize(Msg, W);
	Line += TEXT("\n");
	FTCHARToUTF8 Utf8(*Line);
	int32 Offset = 0;
	while (Offset < Utf8.Length())
	{
		int32 Sent = 0;
		if (!Socket->Send(reinterpret_cast<const uint8*>(Utf8.Get()) + Offset, Utf8.Length() - Offset, Sent) || Sent <= 0)
		{
			OutError = TEXT("lost connection to the sim sidecar (send failed)");
			LastError = OutError;
			Disconnect();
			return nullptr;
		}
		Offset += Sent;
	}

	const double Deadline = FPlatformTime::Seconds() + TimeoutS;
	int32 Newline = INDEX_NONE;
	while ((Newline = RecvBuffer.Find('\n')) == INDEX_NONE)
	{
		const double Left = Deadline - FPlatformTime::Seconds();
		if (Left <= 0.0)
		{
			OutError = FString::Printf(TEXT("sim sidecar did not answer within %.0f s"), TimeoutS);
			LastError = OutError;
			Disconnect();
			return nullptr;
		}
		if (!Socket->Wait(ESocketWaitConditions::WaitForRead, FTimespan::FromSeconds(FMath::Min(Left, 0.5))))
		{
			continue;
		}
		uint8 Buf[65536];
		int32 Read = 0;
		if (!Socket->Recv(Buf, sizeof(Buf), Read) || Read <= 0)
		{
			OutError = TEXT("lost connection to the sim sidecar (it may have crashed; see its log)");
			LastError = OutError;
			Disconnect();
			return nullptr;
		}
		RecvBuffer.Append(Buf, Read);
	}

	const FString Text = FString(FUTF8ToTCHAR(reinterpret_cast<const ANSICHAR*>(RecvBuffer.GetData()), Newline));
	RecvBuffer.RemoveAt(0, Newline + 1);
	TSharedPtr<FJsonObject> Reply;
	TSharedRef<TJsonReader<>> R = TJsonReaderFactory<>::Create(Text);
	if (!FJsonSerializer::Deserialize(R, Reply) || !Reply)
	{
		OutError = FString::Printf(TEXT("bad reply from the sim sidecar: %s"), *Text.Left(200));
		return nullptr;
	}
	bool bOk = false;
	Reply->TryGetBoolField(TEXT("ok"), bOk);
	if (!bOk)
	{
		Reply->TryGetStringField(TEXT("error"), OutError);
		return nullptr;
	}
	return Reply;
}

bool UWgpSimSubsystem::ListEntries(TArray<FWgpEntry>& Out, FString& OutError)
{
	Out.Reset();
	if (!EnsureConnected())
	{
		OutError = GetStatus();
		return false;
	}
	TSharedRef<FJsonObject> Msg = MakeShared<FJsonObject>();
	Msg->SetStringField(TEXT("op"), TEXT("list"));
	TSharedPtr<FJsonObject> Reply = Request(Msg, OutError);
	if (!Reply)
	{
		return false;
	}
	for (const TSharedPtr<FJsonValue>& V : Reply->GetArrayField(TEXT("entries")))
	{
		Out.Add(FWgpEntry::FromJson(V->AsObject()));
	}
	return true;
}

FString UWgpSimSubsystem::GetStatus() const
{
	if (Socket)
	{
		return TEXT("物理サーバ: 接続済み");
	}
	if (!LastError.IsEmpty())
	{
		return FString::Printf(TEXT("物理サーバ: エラー  %s"), *LastError);
	}
	if (bLaunch && ServerProc.IsValid())
	{
		if (!FPlatformProcess::IsProcRunning(const_cast<FProcHandle&>(ServerProc)))
		{
			return TEXT("物理サーバ: 終了しました（ログを確認してください）");
		}
		return FString::Printf(TEXT("物理サーバ: 起動中… %.0f 秒"), FPlatformTime::Seconds() - LaunchTime);
	}
	return FString::Printf(TEXT("物理サーバ: 127.0.0.1:%d に接続待ち"), Port);
}

FString UWgpSimSubsystem::GetServerLogTail(int32 Lines) const
{
	const int32 Start = FMath::Max(0, ServerLog.Num() - Lines);
	FString Out;
	for (int32 I = Start; I < ServerLog.Num(); ++I)
	{
		Out += ServerLog[I];
		Out += TEXT("\n");
	}
	return Out;
}

void UWgpSimSubsystem::PumpPipe(void* ReadPipe, FString& Partial, const TCHAR* Prefix, TArray<FString>* Keep)
{
	if (!ReadPipe)
	{
		return;
	}
	FString Chunk = FPlatformProcess::ReadPipe(ReadPipe);
	if (Chunk.IsEmpty())
	{
		return;
	}
	Partial += Chunk;
	int32 Nl;
	while (Partial.FindChar(TEXT('\n'), Nl))
	{
		FString L = Partial.Left(Nl).TrimEnd();
		Partial.RightChopInline(Nl + 1);
		UE_LOG(LogWgp, Log, TEXT("%s %s"), Prefix, *L);
		if (Keep)
		{
			Keep->Add(L);
			if (Keep->Num() > 200)
			{
				Keep->RemoveAt(0, Keep->Num() - 200);
			}
		}
	}
}

bool UWgpSimSubsystem::Tick(float DeltaTime)
{
	PumpPipe(ServerReadPipe, ServerPartial, TEXT("[sim]"), &ServerLog);
	PumpPipe(GarageReadPipe, GaragePartial, TEXT("[garage]"), nullptr);
	if (GarageOpenAt >= 0.0)
	{
		if (IsPortOpen(GaragePort))
		{
			FPlatformProcess::LaunchURL(GarageUrl, nullptr, nullptr);
			GarageStatus = FString::Printf(TEXT("ブラウザで %s を開きました"), GarageUrl);
			GarageOpenAt = -1.0;
		}
		else if (GarageProc.IsValid() && !FPlatformProcess::IsProcRunning(GarageProc))
		{
			GarageStatus = TEXT("ガレージのサーバが終了しました（Output Log の [garage] を確認してください）");
			GarageOpenAt = -1.0;
		}
		else if (FPlatformTime::Seconds() - GarageOpenAt > 60.0)
		{
			GarageStatus = TEXT("ガレージのサーバが 60 秒以内に起動しませんでした");
			GarageOpenAt = -1.0;
		}
	}
	return true;
}

void UWgpSimSubsystem::OpenGarage()
{
	if (IsPortOpen(GaragePort))
	{
		FPlatformProcess::LaunchURL(GarageUrl, nullptr, nullptr);
		GarageStatus = FString::Printf(TEXT("ブラウザで %s を開きました"), GarageUrl);
		return;
	}
	if (!(GarageProc.IsValid() && FPlatformProcess::IsProcRunning(GarageProc)))
	{
		if (GarageProc.IsValid())
		{
			FPlatformProcess::CloseProc(GarageProc);
		}
		if (!GarageReadPipe)
		{
			FPlatformProcess::CreatePipe(GarageReadPipe, GarageWritePipe);
		}
		const FString Args = TEXT("run python -u -m wgp.garage");
		GarageProc = FPlatformProcess::CreateProc(*UvExe, *Args, false, true, true, nullptr, 0, *LabDir, GarageWritePipe, nullptr);
		if (!GarageProc.IsValid())
		{
			GarageStatus = FString::Printf(TEXT("ガレージを起動できませんでした: \"%s %s\"（%s）"), *UvExe, *Args, *LabDir);
			return;
		}
	}
	GarageStatus = TEXT("ガレージを起動中…");
	GarageOpenAt = FPlatformTime::Seconds();
}
