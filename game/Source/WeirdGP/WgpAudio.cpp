#include "WgpAudio.h"

#include "WeirdGP.h"
#include "Components/AudioComponent.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/CommandLine.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/Parse.h"
#include "Sound/SoundWave.h"

namespace WgpAudio
{
	namespace
	{
		float ReadVolume(const TCHAR* IniKey, const TCHAR* Arg, float Default)
		{
			float V = Default;
			if (GConfig)
			{
				GConfig->GetFloat(TEXT("WeirdGP"), IniKey, V, GGameIni);
			}
			FParse::Value(FCommandLine::Get(), Arg, V);
			return FMath::Max(V, 0.0f);
		}
	}

	float BgmVolume()
	{
		static const float V = ReadVolume(TEXT("BgmVolume"), TEXT("WgpBgm="), 0.6f);
		return V;
	}

	float SeVolume()
	{
		static const float V = ReadVolume(TEXT("SeVolume"), TEXT("WgpSe="), 0.8f);
		return V;
	}

	USoundWave* Load(const TCHAR* Name)
	{
		static TMap<FString, USoundWave*> Cache;
		if (USoundWave** Found = Cache.Find(Name))
		{
			return *Found;
		}
		const FString Path = FString::Printf(TEXT("/Game/WeirdGP/Audio/%s.%s"), Name, Name);
		USoundWave* Wave = LoadObject<USoundWave>(nullptr, *Path);
		if (Wave)
		{
			Wave->AddToRoot();
		}
		else
		{
			UE_LOG(LogWgp, Warning, TEXT("audio: %s is missing (Scripts/import_audio.py)"), *Path);
		}
		Cache.Add(Name, Wave);
		return Wave;
	}

	UAudioComponent* PlaySe(const UObject* WorldContext, const TCHAR* Name, float VolumeMul, float StartTime)
	{
		const float Volume = SeVolume() * VolumeMul;
		USoundWave* Wave = Volume > 0.0f ? Load(Name) : nullptr;
		if (!Wave || !WorldContext)
		{
			return nullptr;
		}
		UAudioComponent* C = UGameplayStatics::SpawnSound2D(WorldContext, Wave, Volume, 1.0f, StartTime, nullptr, false, true);
		if (C)
		{
			C->bIsUISound = true;
		}
		return C;
	}
}
