#pragma once

#include "CoreMinimal.h"

class UMaterialInstanceDynamic;
class UTexture;
class UTexture2D;
class UStaticMesh;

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
	/** An engine shape (e.g. /Engine/BasicShapes/Cube.Cube), loaded once and kept for the
	 *  session: a plain static pointer would dangle once nothing in the world uses it and it
	 *  is garbage collected (the pure-virtual crash on opening the select screen after a race). */
	UStaticMesh* Shape(const TCHAR* Path);
	UMaterialInstanceDynamic* MakeGhost(UObject* Outer, const FLinearColor& Color, double Opacity = 0.45);
	/** JPEG / PNG bytes -> transient sRGB texture, or null. */
	UTexture2D* Decode(const TArray<uint8>& Bytes);
	/** Call once on the game thread before DecodePixels runs on other threads (loads the image module). */
	void PrepareDecode();
	/**
	 * Any thread: JPEG / PNG bytes -> box-filtered mip chain (BGRA), the top level shrunk by
	 * halves to at most MaxSize on its longer side. False if the bytes do not decode.
	 */
	bool DecodePixels(const TArray<uint8>& Bytes, int32 MaxSize, TArray<TArray<FColor>>& OutMips, FIntPoint& OutSize);
	/** Game thread: transient sRGB texture from DecodePixels' output (trilinear, with the mips). */
	UTexture2D* MakeTextureMips(const TArray<TArray<FColor>>& Mips, FIntPoint Size);
	/** 2x2 checker, nearest filtering, wraps. */
	UTexture2D* Checker(const FColor& A, const FColor& B);
	/** Glowing, unlit (/Game/WeirdGP/M_WgpGlow): Color x Strength. Opaque Make() if missing. */
	UMaterialInstanceDynamic* MakeGlow(UObject* Outer, const FLinearColor& Color, double Strength = 4.0);
	/**
	 * Ground surface with bumps (/Game/WeirdGP/M_WgpSurface, Scripts/make_surface_material.py):
	 * Base colour texture, and Detail = normal X, Y in R, G and roughness (RoughLo..RoughHi) in B,
	 * all sRGB-encoded. Make() with Base if the material is missing.
	 */
	UMaterialInstanceDynamic* MakeSurface(UObject* Outer, UTexture* Base, UTexture* Detail, double NormalStrength, double RoughLo, double RoughHi);
	/** Size x Size texture from a pixel function (wraps, bilinear, with mips). */
	UTexture2D* Generate(int32 Size, TFunctionRef<FColor(int32 X, int32 Y)> Pixel, bool bSRGB = true);
	/** Tileable value noise in [0, 1], Cells cells across, Octaves layers. */
	float Noise(int32 X, int32 Y, int32 Size, int32 Cells, int32 Octaves = 3, int32 Seed = 0);
}
