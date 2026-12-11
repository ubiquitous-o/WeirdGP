#include "WgpMaterials.h"

#include "WeirdGP.h"
#include "Engine/StaticMesh.h"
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

namespace
{
	IImageWrapperModule* GImageModule = nullptr;

	/** Half size (floor, at least 1) by averaging 2 x 2 blocks; odd edges reuse the last row / column. */
	void HalfSize(const TArray<FColor>& Src, FIntPoint S, TArray<FColor>& Dst, FIntPoint& D)
	{
		D = FIntPoint(FMath::Max(1, S.X / 2), FMath::Max(1, S.Y / 2));
		Dst.SetNumUninitialized(D.X * D.Y);
		for (int32 Y = 0; Y < D.Y; ++Y)
		{
			const int32 Y0 = FMath::Min(2 * Y, S.Y - 1), Y1 = FMath::Min(2 * Y + 1, S.Y - 1);
			for (int32 X = 0; X < D.X; ++X)
			{
				const int32 X0 = FMath::Min(2 * X, S.X - 1), X1 = FMath::Min(2 * X + 1, S.X - 1);
				const FColor& A = Src[Y0 * S.X + X0];
				const FColor& B = Src[Y0 * S.X + X1];
				const FColor& C = Src[Y1 * S.X + X0];
				const FColor& E = Src[Y1 * S.X + X1];
				Dst[Y * D.X + X] = FColor(uint8((A.R + B.R + C.R + E.R + 2) / 4), uint8((A.G + B.G + C.G + E.G + 2) / 4),
					uint8((A.B + B.B + C.B + E.B + 2) / 4), uint8((A.A + B.A + C.A + E.A + 2) / 4));
			}
		}
	}
}

void WgpMat::PrepareDecode()
{
	check(IsInGameThread());
	if (!GImageModule)
	{
		GImageModule = &FModuleManager::LoadModuleChecked<IImageWrapperModule>(TEXT("ImageWrapper"));
	}
}

bool WgpMat::DecodePixels(const TArray<uint8>& Bytes, int32 MaxSize, TArray<TArray<FColor>>& OutMips, FIntPoint& OutSize)
{
	OutMips.Reset();
	if (!GImageModule || Bytes.Num() == 0)
	{
		return false;
	}
	const EImageFormat Fmt = GImageModule->DetectImageFormat(Bytes.GetData(), Bytes.Num());
	if (Fmt == EImageFormat::Invalid)
	{
		return false;
	}
	TSharedPtr<IImageWrapper> W = GImageModule->CreateImageWrapper(Fmt);
	TArray<uint8> Raw;
	if (!W || !W->SetCompressed(Bytes.GetData(), Bytes.Num()) || !W->GetRaw(ERGBFormat::BGRA, 8, Raw))
	{
		return false;
	}
	FIntPoint S(W->GetWidth(), W->GetHeight());
	if (S.X <= 0 || S.Y <= 0 || Raw.Num() < S.X * S.Y * 4)
	{
		return false;
	}
	TArray<FColor> Level;
	Level.SetNumUninitialized(S.X * S.Y);
	FMemory::Memcpy(Level.GetData(), Raw.GetData(), int64(S.X) * S.Y * 4);
	Raw.Empty();
	while (FMath::Max(S.X, S.Y) > MaxSize)
	{
		TArray<FColor> Next;
		FIntPoint N;
		HalfSize(Level, S, Next, N);
		Level = MoveTemp(Next);
		S = N;
	}
	OutSize = S;
	OutMips.Add(Level);
	while (S.X > 1 || S.Y > 1)
	{
		TArray<FColor> Next;
		FIntPoint N;
		HalfSize(OutMips.Last(), S, Next, N);
		OutMips.Add(MoveTemp(Next));
		S = N;
	}
	return true;
}

UTexture2D* WgpMat::MakeTextureMips(const TArray<TArray<FColor>>& Mips, FIntPoint Size)
{
	if (Mips.Num() == 0)
	{
		return nullptr;
	}
	UTexture2D* Tex = UTexture2D::CreateTransient(Size.X, Size.Y, PF_B8G8R8A8);
	if (!Tex)
	{
		return nullptr;
	}
	Tex->SRGB = true;
	Tex->Filter = TF_Trilinear;
	FTexturePlatformData* PD = Tex->GetPlatformData();
	FIntPoint S = Size;
	for (int32 Mip = 0; Mip < Mips.Num(); ++Mip)
	{
		FTexture2DMipMap* M;
		if (Mip == 0)
		{
			M = &PD->Mips[0];
		}
		else
		{
			M = new FTexture2DMipMap(S.X, S.Y, 1);
			PD->Mips.Add(M);
		}
		M->BulkData.Lock(LOCK_READ_WRITE);
		void* Dst = M->BulkData.Realloc(int64(S.X) * S.Y * 4);
		FMemory::Memcpy(Dst, Mips[Mip].GetData(), int64(S.X) * S.Y * 4);
		M->BulkData.Unlock();
		S = FIntPoint(FMath::Max(1, S.X / 2), FMath::Max(1, S.Y / 2));
	}
	Tex->UpdateResource();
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

UMaterialInstanceDynamic* WgpMat::MakeGlow(UObject* Outer, const FLinearColor& Color, double Strength)
{
	static UMaterialInterface* Glow = []() {
		UMaterialInterface* M = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/WeirdGP/M_WgpGlow.M_WgpGlow"), nullptr, LOAD_NoWarn | LOAD_Quiet);
		if (M)
		{
			M->AddToRoot();
		}
		else
		{
			UE_LOG(LogWgp, Warning, TEXT("/Game/WeirdGP/M_WgpGlow not found (run Scripts/make_assets.py): glowing parts are drawn plain"));
		}
		return M;
	}();
	if (!Glow)
	{
		return Make(Outer, Color, nullptr, 0.4);
	}
	UMaterialInstanceDynamic* M = UMaterialInstanceDynamic::Create(Glow, Outer);
	M->SetVectorParameterValue(TEXT("Color"), Color);
	M->SetScalarParameterValue(TEXT("Strength"), Strength);
	return M;
}

namespace
{
	float Hash01(int32 X, int32 Y, int32 Seed)
	{
		uint32 H = uint32(X) * 374761393u + uint32(Y) * 668265263u + uint32(Seed) * 2246822519u;
		H = (H ^ (H >> 13)) * 1274126177u;
		return float((H ^ (H >> 16)) & 0xFFFFFF) / float(0xFFFFFF);
	}
}

float WgpMat::Noise(int32 X, int32 Y, int32 Size, int32 Cells, int32 Octaves, int32 Seed)
{
	float Sum = 0.f, Amp = 1.f, Norm = 0.f;
	for (int32 O = 0; O < Octaves; ++O)
	{
		const int32 C = FMath::Max(1, Cells << O);
		const float Fx = float(X) * C / Size, Fy = float(Y) * C / Size;
		const int32 X0 = FMath::FloorToInt(Fx), Y0 = FMath::FloorToInt(Fy);
		const float Tx = FMath::SmoothStep(0.f, 1.f, Fx - X0), Ty = FMath::SmoothStep(0.f, 1.f, Fy - Y0);
		auto V = [&](int32 A, int32 B) { return Hash01(((A % C) + C) % C, ((B % C) + C) % C, Seed + O * 101); };
		const float Top = FMath::Lerp(V(X0, Y0), V(X0 + 1, Y0), Tx);
		const float Bot = FMath::Lerp(V(X0, Y0 + 1), V(X0 + 1, Y0 + 1), Tx);
		Sum += Amp * FMath::Lerp(Top, Bot, Ty);
		Norm += Amp;
		Amp *= 0.5f;
	}
	return Sum / Norm;
}

UTexture2D* WgpMat::Generate(int32 Size, TFunctionRef<FColor(int32 X, int32 Y)> Pixel, bool bSRGB)
{
	TArray<FColor> Px;
	Px.SetNumUninitialized(Size * Size);
	for (int32 Y = 0; Y < Size; ++Y)
	{
		for (int32 X = 0; X < Size; ++X)
		{
			Px[Y * Size + X] = Pixel(X, Y);
		}
	}
	UTexture2D* Tex = UTexture2D::CreateTransient(Size, Size, PF_B8G8R8A8);
	if (!Tex)
	{
		return nullptr;
	}
	Tex->SRGB = bSRGB;
	Tex->AddressX = TA_Wrap;
	Tex->AddressY = TA_Wrap;
	Tex->Filter = TF_Trilinear;
	FTexturePlatformData* PD = Tex->GetPlatformData();
	// Box-filtered mips, so big tiled floors do not shimmer in the distance.
	TArray<FColor> Level = Px;
	int32 S = Size;
	for (int32 Mip = 0; S >= 1; ++Mip)
	{
		FTexture2DMipMap* M;
		if (Mip == 0)
		{
			M = &PD->Mips[0];
		}
		else
		{
			M = new FTexture2DMipMap(S, S, 1);
			PD->Mips.Add(M);
		}
		M->BulkData.Lock(LOCK_READ_WRITE);
		void* Dst = M->BulkData.Realloc(int64(S) * S * 4);
		FMemory::Memcpy(Dst, Level.GetData(), int64(S) * S * 4);
		M->BulkData.Unlock();
		if (S == 1)
		{
			break;
		}
		const int32 H = S / 2;
		TArray<FColor> Next;
		Next.SetNumUninitialized(H * H);
		for (int32 Y = 0; Y < H; ++Y)
		{
			for (int32 X = 0; X < H; ++X)
			{
				const FColor& A = Level[(2 * Y) * S + 2 * X];
				const FColor& B = Level[(2 * Y) * S + 2 * X + 1];
				const FColor& C = Level[(2 * Y + 1) * S + 2 * X];
				const FColor& D = Level[(2 * Y + 1) * S + 2 * X + 1];
				Next[Y * H + X] = FColor((A.R + B.R + C.R + D.R) / 4, (A.G + B.G + C.G + D.G) / 4, (A.B + B.B + C.B + D.B) / 4, (A.A + B.A + C.A + D.A) / 4);
			}
		}
		Level = MoveTemp(Next);
		S = H;
	}
	Tex->UpdateResource();
	return Tex;
}

UStaticMesh* WgpMat::Shape(const TCHAR* Path)
{
	static TMap<FString, UStaticMesh*> Cache;
	if (UStaticMesh** Found = Cache.Find(Path))
	{
		return *Found;
	}
	UStaticMesh* M = LoadObject<UStaticMesh>(nullptr, Path);
	if (M)
	{
		M->AddToRoot();
	}
	Cache.Add(Path, M);
	return M;
}

UMaterialInstanceDynamic* WgpMat::MakeSurface(UObject* Outer, UTexture* Base, UTexture* Detail, double NormalStrength, double RoughLo, double RoughHi)
{
	static TWeakObjectPtr<UMaterialInterface> Surface;
	if (!Surface.IsValid())
	{
		Surface = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/WeirdGP/M_WgpSurface.M_WgpSurface"), nullptr, LOAD_NoWarn | LOAD_Quiet);
	}
	if (!Surface.IsValid())
	{
		UE_LOG(LogWgp, Warning, TEXT("/Game/WeirdGP/M_WgpSurface not found (run Scripts/make_surface_material.py): flat surface"));
		return Make(Outer, FLinearColor::White, Base, 0.5 * (RoughLo + RoughHi));
	}
	UMaterialInstanceDynamic* M = UMaterialInstanceDynamic::Create(Surface.Get(), Outer);
	M->SetVectorParameterValue(TEXT("BaseColor"), FLinearColor::White);
	if (Base)
	{
		M->SetTextureParameterValue(TEXT("BaseColorTex"), Base);
	}
	if (Detail)
	{
		M->SetTextureParameterValue(TEXT("DetailTex"), Detail);
	}
	M->SetScalarParameterValue(TEXT("NormalStrength"), float(NormalStrength));
	M->SetScalarParameterValue(TEXT("RoughLo"), float(RoughLo));
	M->SetScalarParameterValue(TEXT("RoughHi"), float(RoughHi));
	return M;
}
