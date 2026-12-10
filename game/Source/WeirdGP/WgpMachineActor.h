#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "WgpMachineActor.generated.h"

class FJsonValue;
class UTexture2D;
struct FWgpGlbAsset;

/**
 * What a machine looks like. One scene component per MuJoCo body; its transform is set from
 * the body pose (xpos, xquat) every frame. Meshes come from lab/machines/<name>.glb, or, when
 * there is none, from the collision geoms in body.json drawn with engine shapes.
 */
UCLASS()
class WEIRDGP_API AWgpMachineActor : public AActor
{
	GENERATED_BODY()

public:
	AWgpMachineActor();

	/** Bodies in MuJoCo order (body 1..nbody-1); Geoms[i] = body.json geoms of body i. */
	void Build(const TArray<FString>& BodyNames, const TArray<TArray<TSharedPtr<FJsonValue>>>& Geoms, const FString& GlbPath, FString& OutWarning);
	/** The same with the glb already loaded (WgpGlbCache); null: collision geoms. */
	void Build(const TArray<FString>& BodyNames, const TArray<TArray<TSharedPtr<FJsonValue>>>& Geoms, const TSharedPtr<FWgpGlbAsset>& Glb, FString& OutWarning);

	/** World poses (Unreal units) per body. */
	void SetPoses(const TArray<FTransform>& Poses);
	/** The translucent markers for hidden parts (ballast): shown only with debug drawing. */
	void SetMarkersVisible(bool bVisible);

private:
	/** bOnlyHidden: only the non-colliding geoms (for a body the glb has no node for). */
	void BuildFromGeoms(int32 Body, const TArray<TSharedPtr<FJsonValue>>& Geoms, bool bOnlyHidden = false);

	UPROPERTY()
	TArray<TObjectPtr<USceneComponent>> Frames;

	UPROPERTY()
	TArray<TObjectPtr<UTexture2D>> Textures;

	UPROPERTY()
	TArray<TObjectPtr<USceneComponent>> Markers;
	bool bMarkersVisible = false;
};
