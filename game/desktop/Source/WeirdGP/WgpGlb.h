#pragma once

#include "CoreMinimal.h"
#include "Async/Future.h"

/** One triangle list with one material, in Unreal units relative to its part frame. */
struct FWgpMeshSection
{
	TArray<FVector> Verts;
	TArray<FVector> Normals;
	TArray<FVector2D> UVs;
	TArray<int32> Tris;
	int32 Material = -1;
};

struct FWgpGlbMaterial
{
	FLinearColor BaseColor = FLinearColor::White;
	int32 Image = -1;
};

struct FWgpGlbImage
{
	TArray<uint8> Bytes;
};

/**
 * Minimal glTF-binary reader for garage machines (lab/wgp/garage.py): one top-level node per
 * part, named like the part, z up, metres. A part node's own transform is the part frame at
 * rest and is replaced at runtime by the MuJoCo body pose, so meshes are kept relative to it.
 */
struct FWgpGlb
{
	TMap<FString, TArray<FWgpMeshSection>> Parts;
	TArray<FWgpGlbMaterial> Materials;
	TArray<FWgpGlbImage> Images;

	/** PartNames: MuJoCo body names. Top-level nodes that match none go to PartNames[0]. */
	bool Load(const FString& Path, const TArray<FString>& PartNames, FString& OutError);
};

class UTexture2D;

/** A machine's glb read and its base-colour images decoded, ready to build on the game thread. */
struct FWgpGlbAsset
{
	FString Path;
	FWgpGlb Glb;                         // Images' bytes are dropped once decoded
	bool bOk = false;
	FString Error;
	double Seconds = 0.0;                // reading + decoding, on whatever thread did it
	// Per glb image: mip chain from WgpMat::DecodePixels; empty when no material uses it as
	// its base colour (normal / roughness maps are not drawn) or it did not decode. Freed once
	// the textures are made.
	TArray<TArray<TArray<FColor>>> Mips;
	TArray<FIntPoint> Sizes;
	TArray<UTexture2D*> Textures;        // game thread, made once, kept for the session
	bool bTexturesMade = false;
};

/**
 * Loads glb machines once per session (keyed by path and part names), on the thread pool if
 * asked. The machine select starts every load at once and shows each machine as it arrives;
 * the race then finds them already loaded.
 */
namespace WgpGlbCache
{
	/** Largest texture side kept (the source can be 8k; nothing on screen needs that). */
	constexpr int32 MaxTextureSize = 1024;

	/** Any thread. Null only for an empty path; check bOk. */
	TSharedPtr<FWgpGlbAsset> Get(const FString& Path, const TArray<FString>& PartNames);
	/** Game thread: Get() on the thread pool. */
	TFuture<TSharedPtr<FWgpGlbAsset>> GetAsync(const FString& Path, const TArray<FString>& PartNames);
	/** Game thread: one texture per image (null where unused), made on first call. */
	const TArray<UTexture2D*>& Textures(FWgpGlbAsset& Asset);
}
