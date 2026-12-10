#include "WgpMachineActor.h"

#include "WeirdGP.h"
#include "WgpGlb.h"
#include "WgpMaterials.h"
#include "WgpTypes.h"
#include "Components/StaticMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture2D.h"
#include "HAL/PlatformTime.h"
#include "Misc/Paths.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "ProceduralMeshComponent.h"

AWgpMachineActor::AWgpMachineActor()
{
	PrimaryActorTick.bCanEverTick = false;
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
}

void AWgpMachineActor::Build(const TArray<FString>& BodyNames, const TArray<TArray<TSharedPtr<FJsonValue>>>& Geoms, const FString& GlbPath, FString& OutWarning)
{
	// Cached: the machine select usually loaded it already.
	Build(BodyNames, Geoms, WgpGlbCache::Get(GlbPath, BodyNames), OutWarning);
}

void AWgpMachineActor::Build(const TArray<FString>& BodyNames, const TArray<TArray<TSharedPtr<FJsonValue>>>& Geoms, const TSharedPtr<FWgpGlbAsset>& Asset, FString& OutWarning)
{
	const double T0 = FPlatformTime::Seconds();
	for (int32 B = 0; B < BodyNames.Num(); ++B)
	{
		USceneComponent* F = NewObject<USceneComponent>(this, *FString::Printf(TEXT("Body_%s"), *BodyNames[B]));
		F->SetMobility(EComponentMobility::Movable);
		F->SetupAttachment(RootComponent);
		F->RegisterComponent();
		Frames.Add(F);
	}

	if (Asset && Asset->bOk)
	{
		const FWgpGlb& Glb = Asset->Glb;
		const TArray<UTexture2D*>& Decoded = WgpGlbCache::Textures(*Asset);
		TArray<UMaterialInstanceDynamic*> Mats;
		for (const FWgpGlbMaterial& M : Glb.Materials)
		{
			UTexture2D* T = Decoded.IsValidIndex(M.Image) ? Decoded[M.Image] : nullptr;
			// Without a texture fall back to a neutral grey so untextured parts stay visible.
			const FLinearColor C = (!T && M.Image >= 0) ? FLinearColor(0.6f, 0.6f, 0.6f) : M.BaseColor;
			Mats.Add(WgpMat::Make(this, C, T));
		}
		UMaterialInstanceDynamic* DefaultMat = WgpMat::Make(this, FLinearColor(0.7f, 0.7f, 0.7f));

		for (int32 B = 0; B < BodyNames.Num(); ++B)
		{
			const TArray<FWgpMeshSection>* Secs = Glb.Parts.Find(BodyNames[B]);
			if (!Secs)
			{
				// Not in the glb (e.g. the ballast weight the lab adds inside a machine): show
				// its non-colliding geoms as translucent markers so its motion can be seen.
				if (Geoms.IsValidIndex(B))
				{
					BuildFromGeoms(B, Geoms[B], true);
				}
				continue;
			}
			UProceduralMeshComponent* PM = NewObject<UProceduralMeshComponent>(this, *FString::Printf(TEXT("Mesh_%s"), *BodyNames[B]));
			PM->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			PM->SetupAttachment(Frames[B]);
			PM->RegisterComponent();
			for (int32 S = 0; S < Secs->Num(); ++S)
			{
				const FWgpMeshSection& Sec = (*Secs)[S];
				PM->CreateMeshSection_LinearColor(S, Sec.Verts, Sec.Tris, Sec.Normals, Sec.UVs, TArray<FLinearColor>(), TArray<FProcMeshTangent>(), false);
				PM->SetMaterial(S, Mats.IsValidIndex(Sec.Material) && Mats[Sec.Material] ? Mats[Sec.Material] : DefaultMat);
			}
		}
		UE_LOG(LogWgp, Display, TEXT("machine %s: built in %.0f ms on the game thread (glb loaded in %.0f ms)"),
			*FPaths::GetBaseFilename(Asset->Path), 1000.0 * (FPlatformTime::Seconds() - T0), 1000.0 * Asset->Seconds);
		return;
	}
	if (Asset)
	{
		OutWarning = Asset->Error;
		UE_LOG(LogWgp, Warning, TEXT("%s; drawing collision boxes instead"), *Asset->Error);
	}
	for (int32 B = 0; B < BodyNames.Num() && B < Geoms.Num(); ++B)
	{
		BuildFromGeoms(B, Geoms[B]);
	}
}

void AWgpMachineActor::BuildFromGeoms(int32 Body, const TArray<TSharedPtr<FJsonValue>>& Geoms, bool bOnlyHidden)
{
	static UStaticMesh* Cube = WgpMat::Shape(TEXT("/Engine/BasicShapes/Cube.Cube"));
	static UStaticMesh* Cylinder = WgpMat::Shape(TEXT("/Engine/BasicShapes/Cylinder.Cylinder"));
	static UStaticMesh* Sphere = WgpMat::Shape(TEXT("/Engine/BasicShapes/Sphere.Sphere"));

	int32 Index = 0;
	for (const TSharedPtr<FJsonValue>& GV : Geoms)
	{
		const TSharedPtr<FJsonObject> G = GV->AsObject();
		const FString Type = G->GetStringField(TEXT("type"));
		bool bCollide = true;
		G->TryGetBoolField(TEXT("collide"), bCollide);
		if (bOnlyHidden && bCollide)
		{
			continue;  // a colliding part missing from the glb: leave it as the glb has it
		}
		TArray<double> Size;
		for (const TSharedPtr<FJsonValue>& V : G->GetArrayField(TEXT("size")))
		{
			Size.Add(V->AsNumber());
		}
		auto Vec = [&G](const TCHAR* Name, FVector Default) {
			const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
			return (G->TryGetArrayField(Name, A) && A->Num() == 3) ? FVector((*A)[0]->AsNumber(), (*A)[1]->AsNumber(), (*A)[2]->AsNumber()) : Default;
		};

		// Pose and scale in MuJoCo terms (metres, MuJoCo axes), converted at the end.
		FVector Pos = Vec(TEXT("pos"), FVector::ZeroVector);
		FQuat Rot = FQuat::Identity;
		const FVector Euler = Vec(TEXT("euler"), FVector::ZeroVector);  // degrees, MuJoCo default "xyz"
		Rot = FQuat(FVector::XAxisVector, FMath::DegreesToRadians(Euler.X))
			* FQuat(FVector::YAxisVector, FMath::DegreesToRadians(Euler.Y))
			* FQuat(FVector::ZAxisVector, FMath::DegreesToRadians(Euler.Z));
		FVector Extent;  // full size along local x, y, z in metres
		UStaticMesh* Mesh = Cube;
		const TArray<TSharedPtr<FJsonValue>>* FromTo = nullptr;
		double HalfLen = Size.Num() > 1 ? Size[1] : 0.0;
		if (G->TryGetArrayField(TEXT("fromto"), FromTo) && FromTo->Num() == 6)
		{
			const FVector A((*FromTo)[0]->AsNumber(), (*FromTo)[1]->AsNumber(), (*FromTo)[2]->AsNumber());
			const FVector B((*FromTo)[3]->AsNumber(), (*FromTo)[4]->AsNumber(), (*FromTo)[5]->AsNumber());
			Pos = (A + B) / 2;
			HalfLen = (B - A).Size() / 2;
			Rot = FQuat::FindBetweenNormals(FVector::ZAxisVector, (B - A).GetSafeNormal());
		}
		if (Type == TEXT("box") && Size.Num() == 3)
		{
			Extent = FVector(Size[0], Size[1], Size[2]) * 2;
		}
		else if (Type == TEXT("sphere") && Size.Num() >= 1)
		{
			Mesh = Sphere;
			Extent = FVector(Size[0] * 2);
		}
		else if ((Type == TEXT("cylinder") || Type == TEXT("capsule")) && Size.Num() >= 1)
		{
			Mesh = Cylinder;
			const double H = Type == TEXT("capsule") ? 2 * (HalfLen + Size[0]) : 2 * HalfLen;
			Extent = FVector(Size[0] * 2, Size[0] * 2, H);
		}
		else
		{
			continue;
		}
		if (!bCollide && Extent.GetMax() < 0.02)
		{
			continue;  // a tiny carrier (ballast_x holds ballast_y): nothing to see
		}
		FLinearColor Color(0.7f, 0.7f, 0.7f);
		const TArray<TSharedPtr<FJsonValue>>* Rgba = nullptr;
		if (G->TryGetArrayField(TEXT("rgba"), Rgba) && Rgba->Num() >= 3)
		{
			Color = FLinearColor((*Rgba)[0]->AsNumber(), (*Rgba)[1]->AsNumber(), (*Rgba)[2]->AsNumber());
		}

		UStaticMeshComponent* C = NewObject<UStaticMeshComponent>(this, *FString::Printf(TEXT("Geom_%d_%d"), Body, Index++));
		C->SetStaticMesh(Mesh);
		C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		C->SetupAttachment(Frames[Body]);
		C->SetRelativeLocation(WgpCoords::Pos(Pos.X, Pos.Y, Pos.Z));
		C->SetRelativeRotation(WgpCoords::Rot(Rot.W, Rot.X, Rot.Y, Rot.Z));
		C->SetRelativeScale3D(Extent);  // engine shapes are 100 cm = 1 m across
		// Non-colliding parts (ballast): translucent orange, drawn after the machine's own
		// surfaces so they show through.
		C->SetMaterial(0, bCollide ? WgpMat::Make(this, Color) : WgpMat::MakeGhost(this, FLinearColor(1.0f, 0.45f, 0.05f)));
		if (!bCollide)
		{
			C->SetCastShadow(false);
			C->SetTranslucentSortPriority(10);
			C->SetVisibility(bMarkersVisible);
			Markers.Add(C);
		}
		C->RegisterComponent();
	}
}

void AWgpMachineActor::SetMarkersVisible(bool bVisible)
{
	if (bVisible == bMarkersVisible)
	{
		return;
	}
	bMarkersVisible = bVisible;
	for (USceneComponent* C : Markers)
	{
		if (C)
		{
			C->SetVisibility(bVisible);
		}
	}
}

void AWgpMachineActor::SetPoses(const TArray<FTransform>& Poses)
{
	for (int32 B = 0; B < Frames.Num() && B < Poses.Num(); ++B)
	{
		Frames[B]->SetWorldLocationAndRotation(Poses[B].GetLocation(), Poses[B].GetRotation());
	}
}
