#include "WgpMaterials.h"

#include "WeirdGP.h"
#include "Engine/Texture2D.h"
#include "IImageWrapper.h"
#include "IImageWrapperModule.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Modules/ModuleManager.h"

namespace
{
	UMaterialInterface* GTextured = nullptr;
	UMaterialInterface* GPlain = nullptr;
	bool GLoaded = false;

	void LoadBases()
	{
		if (GLoaded)
		{
			return;
		}
		GLoaded = true;
		GTextured = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/WeirdGP/M_WgpPart.M_WgpPart"), nullptr, LOAD_NoWarn | LOAD_Quiet);
		GPlain = LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"));
		if (GTextured)
		{
			GTextured->AddToRoot();
		}
		else
		{
			UE_LOG(LogWgp, Warning, TEXT("/Game/WeirdGP/M_WgpPart not found (run Scripts/make_assets.py): machines are drawn without textures"));
		}
		if (GPlain)
		{
			GPlain->AddToRoot();
		}
	}

	UTexture2D* MakeTexture(int32 W, int32 H, const void* Bgra)
	{
		UTexture2D* Tex = UTexture2D::CreateTransient(W, H, PF_B8G8R8A8);
		if (!Tex)
		{
			return nullptr;
		}
		Tex->SRGB = true;
		FTexture2DMipMap& Mip = Tex->GetPlatformData()->Mips[0];
		void* Dst = Mip.BulkData.Lock(LOCK_READ_WRITE);
		FMemory::Memcpy(Dst, Bgra, int64(W) * H * 4);
		Mip.BulkData.Unlock();
		return Tex;
	}
}

bool WgpMat::HasTexturedBase()
{
	LoadBases();
	return GTextured != nullptr;
}

UMaterialInstanceDynamic* WgpMat::Make(UObject* Outer, const FLinearColor& Color, UTexture* Tex, double Roughness)
{
	LoadBases();
	if (GTextured)
	{
		UMaterialInstanceDynamic* M = UMaterialInstanceDynamic::Create(GTextured, Outer);
		M->SetVectorParameterValue(TEXT("BaseColor"), Color);
		M->SetScalarParameterValue(TEXT("Roughness"), Roughness);
		if (Tex)
		{
			M->SetTextureParameterValue(TEXT("BaseColorTex"), Tex);
		}
		return M;
	}
	if (!GPlain)
	{
		return nullptr;
	}
	UMaterialInstanceDynamic* M = UMaterialInstanceDynamic::Create(GPlain, Outer);
	M->SetVectorParameterValue(TEXT("Color"), Color);
	return M;
}

UMaterialInstanceDynamic* WgpMat::MakeGhost(UObject* Outer, const FLinearColor& Color, double Opacity)
{
	static UMaterialInterface* Ghost = []() {
		UMaterialInterface* M = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/WeirdGP/M_WgpGhost.M_WgpGhost"), nullptr, LOAD_NoWarn | LOAD_Quiet);
		if (M)
		{
			M->AddToRoot();
		}
		else
		{
			UE_LOG(LogWgp, Warning, TEXT("/Game/WeirdGP/M_WgpGhost not found (run Scripts/make_assets.py): hidden parts are drawn opaque"));
		}
		return M;
	}();
	if (!Ghost)
	{
		return Make(Outer, Color);
	}
	UMaterialInstanceDynamic* M = UMaterialInstanceDynamic::Create(Ghost, Outer);
	M->SetVectorParameterValue(TEXT("BaseColor"), Color);
	M->SetScalarParameterValue(TEXT("Opacity"), Opacity);
	return M;
}

UTexture2D* WgpMat::Decode(const TArray<uint8>& Bytes)
{
	if (Bytes.Num() == 0)
	{
		return nullptr;
	}
	IImageWrapperModule& Mod = FModuleManager::LoadModuleChecked<IImageWrapperModule>(TEXT("ImageWrapper"));
	const EImageFormat Fmt = Mod.DetectImageFormat(Bytes.GetData(), Bytes.Num());
	if (Fmt == EImageFormat::Invalid)
	{
		return nullptr;
	}
	TSharedPtr<IImageWrapper> W = Mod.CreateImageWrapper(Fmt);
	TArray<uint8> Raw;
	if (!W || !W->SetCompressed(Bytes.GetData(), Bytes.Num()) || !W->GetRaw(ERGBFormat::BGRA, 8, Raw))
	{
		return nullptr;
	}
	UTexture2D* Tex = MakeTexture(W->GetWidth(), W->GetHeight(), Raw.GetData());
	if (Tex)
	{
		Tex->UpdateResource();
	}
	return Tex;
}

UTexture2D* WgpMat::Checker(const FColor& A, const FColor& B)
{
	const FColor Px[4] = {A, B, B, A};
	UTexture2D* Tex = MakeTexture(2, 2, Px);
	if (Tex)
	{
		Tex->Filter = TF_Nearest;
		Tex->AddressX = TA_Wrap;
		Tex->AddressY = TA_Wrap;
		Tex->UpdateResource();
	}
	return Tex;
}
