#pragma once

#include "CoreMinimal.h"

class UMaterialInstanceDynamic;
class UTexture;
class UTexture2D;

/**
 * Materials made at runtime from one base material.
 * /Game/WeirdGP/M_WgpPart (made by Scripts/make_assets.py) has a texture and a colour
 * parameter. Without it the engine's BasicShapeMaterial is used: colours only, no textures.
 */
namespace WgpMat
{
	bool HasTexturedBase();
	UMaterialInstanceDynamic* Make(UObject* Outer, const FLinearColor& Color, UTexture* Tex = nullptr, double Roughness = 0.6);
	/** Translucent (/Game/WeirdGP/M_WgpGhost) for hidden parts such as the ballast; opaque Make() if missing. */
	UMaterialInstanceDynamic* MakeGhost(UObject* Outer, const FLinearColor& Color, double Opacity = 0.45);
	/** JPEG / PNG bytes -> transient sRGB texture, or null. */
	UTexture2D* Decode(const TArray<uint8>& Bytes);
	/** 2x2 checker, nearest filtering, wraps. */
	UTexture2D* Checker(const FColor& A, const FColor& B);
}
