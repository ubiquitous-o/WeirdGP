#pragma once

#include "CoreMinimal.h"

class UAudioComponent;
class USoundWave;

/**
 * Sound effects and music from /Game/WeirdGP/Audio (Scripts/import_audio.py). Volumes:
 * [WeirdGP] BgmVolume / SeVolume in DefaultGame.ini (0 = off), or -WgpBgm= / -WgpSe=.
 */
namespace WgpAudio
{
	float BgmVolume();
	float SeVolume();
	/** /Game/WeirdGP/Audio/<Name>, kept loaded; null (warned once) if it is not imported. */
	USoundWave* Load(const TCHAR* Name);
	/** Plays a sound effect once, 2D, also while paused; null if off or missing. */
	UAudioComponent* PlaySe(const UObject* WorldContext, const TCHAR* Name, float VolumeMul = 1.0f, float StartTime = 0.0f);
}
