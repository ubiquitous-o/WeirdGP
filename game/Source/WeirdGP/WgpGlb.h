#pragma once

#include "CoreMinimal.h"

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
