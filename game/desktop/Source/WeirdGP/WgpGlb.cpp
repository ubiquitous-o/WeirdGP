#include "WgpGlb.h"

#include "WeirdGP.h"
#include "WgpMaterials.h"
#include "WgpTypes.h"
#include "Async/Async.h"
#include "Engine/Texture2D.h"
#include "HAL/PlatformTime.h"
#include "Misc/Paths.h"
#include "Misc/ScopeLock.h"
#include "Dom/JsonObject.h"
#include "Misc/FileHelper.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
	struct FCtx
	{
		TSharedPtr<FJsonObject> Root;
		const uint8* Bin = nullptr;
		int64 BinSize = 0;
		FString Error;

		const TArray<TSharedPtr<FJsonValue>>* Arr(const TCHAR* Name) const
		{
			const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
			Root->TryGetArrayField(Name, A);
			return A;
		}

		TSharedPtr<FJsonObject> Item(const TCHAR* Name, int32 I) const
		{
			const TArray<TSharedPtr<FJsonValue>>* A = Arr(Name);
			return (A && A->IsValidIndex(I)) ? (*A)[I]->AsObject() : nullptr;
		}

		/** Byte span of a bufferView in the BIN chunk (only buffer 0 of a .glb). */
		bool View(int32 Index, const uint8*& OutPtr, int64& OutLen, int32& OutStride) const
		{
			TSharedPtr<FJsonObject> V = Item(TEXT("bufferViews"), Index);
			if (!V)
			{
				return false;
			}
			int64 Off = 0, Len = 0;
			int32 Stride = 0;
			V->TryGetNumberField(TEXT("byteOffset"), Off);
			V->TryGetNumberField(TEXT("byteLength"), Len);
			V->TryGetNumberField(TEXT("byteStride"), Stride);
			if (Off < 0 || Off + Len > BinSize)
			{
				return false;
			}
			OutPtr = Bin + Off;
			OutLen = Len;
			OutStride = Stride;
			return true;
		}

		/** Float accessor with N components, or integer indices (N == 1). */
		bool ReadAccessor(int32 Index, int32 N, TArray<double>& Out) const
		{
			TSharedPtr<FJsonObject> A = Item(TEXT("accessors"), Index);
			if (!A)
			{
				return false;
			}
			int32 ViewIndex = -1, Comp = 0, Count = 0;
			int64 Off = 0;
			if (!A->TryGetNumberField(TEXT("bufferView"), ViewIndex))
			{
				return false;  // sparse / empty accessors are not used by the garage
			}
			A->TryGetNumberField(TEXT("componentType"), Comp);
			A->TryGetNumberField(TEXT("count"), Count);
			A->TryGetNumberField(TEXT("byteOffset"), Off);
			const uint8* Ptr = nullptr;
			int64 Len = 0;
			int32 Stride = 0;
			if (!View(ViewIndex, Ptr, Len, Stride))
			{
				return false;
			}
			const int32 CompSize = (Comp == 5126 || Comp == 5125) ? 4 : (Comp == 5123 || Comp == 5122) ? 2 : 1;
			if (Stride == 0)
			{
				Stride = CompSize * N;
			}
			if (Count > 0 && Off + int64(Count - 1) * Stride + CompSize * N > Len)
			{
				return false;
			}
			Out.SetNumUninitialized(Count * N);
			for (int32 I = 0; I < Count; ++I)
			{
				const uint8* E = Ptr + Off + int64(I) * Stride;
				for (int32 C = 0; C < N; ++C)
				{
					const uint8* P = E + C * CompSize;
					double V = 0.0;
					switch (Comp)
					{
					case 5126: { float F; FMemory::Memcpy(&F, P, 4); V = F; break; }
					case 5125: { uint32 U; FMemory::Memcpy(&U, P, 4); V = U; break; }
					case 5123: { uint16 U; FMemory::Memcpy(&U, P, 2); V = U; break; }
					case 5121: V = *P; break;
					default: return false;
					}
					Out[I * N + C] = V;
				}
			}
			return true;
		}
	};

	/** Node local transform as an Unreal row-vector matrix (math only: still glTF/MuJoCo axes). */
	FMatrix LocalMatrix(const TSharedPtr<FJsonObject>& Node)
	{
		const TArray<TSharedPtr<FJsonValue>>* M = nullptr;
		if (Node->TryGetArrayField(TEXT("matrix"), M) && M->Num() == 16)
		{
			FMatrix R;
			for (int32 I = 0; I < 4; ++I)
			{
				for (int32 J = 0; J < 4; ++J)
				{
					R.M[I][J] = (*M)[I * 4 + J]->AsNumber();  // column-major array = transposed rows
				}
			}
			return R;
		}
		FVector T(0), S(1);
		FQuat Q = FQuat::Identity;
		const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
		if (Node->TryGetArrayField(TEXT("translation"), A) && A->Num() == 3)
		{
			T = FVector((*A)[0]->AsNumber(), (*A)[1]->AsNumber(), (*A)[2]->AsNumber());
		}
		if (Node->TryGetArrayField(TEXT("rotation"), A) && A->Num() == 4)
		{
			Q = FQuat((*A)[0]->AsNumber(), (*A)[1]->AsNumber(), (*A)[2]->AsNumber(), (*A)[3]->AsNumber());
		}
		if (Node->TryGetArrayField(TEXT("scale"), A) && A->Num() == 3)
		{
			S = FVector((*A)[0]->AsNumber(), (*A)[1]->AsNumber(), (*A)[2]->AsNumber());
		}
		return FTransform(Q, T, S).ToMatrixWithScale();
	}

	void AddMesh(const FCtx& Ctx, int32 MeshIndex, const FMatrix& M, TArray<FWgpMeshSection>& Out)
	{
		TSharedPtr<FJsonObject> Mesh = Ctx.Item(TEXT("meshes"), MeshIndex);
		const TArray<TSharedPtr<FJsonValue>>* Prims = nullptr;
		if (!Mesh || !Mesh->TryGetArrayField(TEXT("primitives"), Prims))
		{
			return;
		}
		const FMatrix NormalM = M.Inverse().GetTransposed();
		for (const TSharedPtr<FJsonValue>& PV : *Prims)
		{
			TSharedPtr<FJsonObject> Prim = PV->AsObject();
			int32 Mode = 4;
			Prim->TryGetNumberField(TEXT("mode"), Mode);
			const TSharedPtr<FJsonObject>* Attr = nullptr;
			if (Mode != 4 || !Prim->TryGetObjectField(TEXT("attributes"), Attr))
			{
				continue;
			}
			int32 PosAcc = -1, NrmAcc = -1, UvAcc = -1, IdxAcc = -1;
			(*Attr)->TryGetNumberField(TEXT("POSITION"), PosAcc);
			(*Attr)->TryGetNumberField(TEXT("NORMAL"), NrmAcc);
			(*Attr)->TryGetNumberField(TEXT("TEXCOORD_0"), UvAcc);
			Prim->TryGetNumberField(TEXT("indices"), IdxAcc);
			TArray<double> P, N, UV, Idx;
			if (!Ctx.ReadAccessor(PosAcc, 3, P))
			{
				continue;
			}
			const int32 NV = P.Num() / 3;
			const bool bN = NrmAcc >= 0 && Ctx.ReadAccessor(NrmAcc, 3, N) && N.Num() == P.Num();
			const bool bUV = UvAcc >= 0 && Ctx.ReadAccessor(UvAcc, 2, UV) && UV.Num() == NV * 2;
			if (IdxAcc >= 0)
			{
				if (!Ctx.ReadAccessor(IdxAcc, 1, Idx))
				{
					continue;
				}
			}
			else
			{
				Idx.SetNum(NV);
				for (int32 I = 0; I < NV; ++I)
				{
					Idx[I] = I;
				}
			}

			FWgpMeshSection& Sec = Out.AddDefaulted_GetRef();
			Prim->TryGetNumberField(TEXT("material"), Sec.Material);
			Sec.Verts.SetNum(NV);
			Sec.Normals.SetNum(NV);
			Sec.UVs.SetNum(NV);
			for (int32 I = 0; I < NV; ++I)
			{
				const FVector Pm = M.TransformPosition(FVector(P[3 * I], P[3 * I + 1], P[3 * I + 2]));
				Sec.Verts[I] = WgpCoords::Pos(Pm.X, Pm.Y, Pm.Z);
				if (bN)
				{
					const FVector Nm = NormalM.TransformVector(FVector(N[3 * I], N[3 * I + 1], N[3 * I + 2])).GetSafeNormal();
					Sec.Normals[I] = WgpCoords::Dir(Nm.X, Nm.Y, Nm.Z);
				}
				Sec.UVs[I] = bUV ? FVector2D(UV[2 * I], UV[2 * I + 1]) : FVector2D::ZeroVector;
			}
			const int32 NT = Idx.Num() / 3;
			Sec.Tris.Reserve(NT * 3);
			for (int32 T = 0; T < NT; ++T)
			{
				const int32 A = int32(Idx[3 * T]), B = int32(Idx[3 * T + 1]), C = int32(Idx[3 * T + 2]);
				if (A >= NV || B >= NV || C >= NV)
				{
					continue;
				}
				// The y mirror flips handedness: reverse the winding so faces stay front-facing.
				Sec.Tris.Append({A, C, B});
			}
			if (bN)
			{
				// Make the winding agree with the file's normals under Unreal's convention
				// (face normal = (B - C) x (A - C)), whatever the mirror did to it.
				int32 Agree = 0;
				for (int32 T = 0; T + 2 < Sec.Tris.Num(); T += 3)
				{
					const FVector& A = Sec.Verts[Sec.Tris[T]];
					const FVector& B = Sec.Verts[Sec.Tris[T + 1]];
					const FVector& C = Sec.Verts[Sec.Tris[T + 2]];
					const FVector Avg = Sec.Normals[Sec.Tris[T]] + Sec.Normals[Sec.Tris[T + 1]] + Sec.Normals[Sec.Tris[T + 2]];
					Agree += (((B - C) ^ (A - C)) | Avg) >= 0.0 ? 1 : -1;
				}
				if (Agree < 0)
				{
					for (int32 T = 0; T + 2 < Sec.Tris.Num(); T += 3)
					{
						Swap(Sec.Tris[T + 1], Sec.Tris[T + 2]);
					}
				}
			}
			else
			{
				for (int32 T = 0; T + 2 < Sec.Tris.Num(); T += 3)
				{
					const FVector& A = Sec.Verts[Sec.Tris[T]];
					const FVector& B = Sec.Verts[Sec.Tris[T + 1]];
					const FVector& C = Sec.Verts[Sec.Tris[T + 2]];
					const FVector Fn = ((B - C) ^ (A - C)).GetSafeNormal();
					Sec.Normals[Sec.Tris[T]] += Fn;
					Sec.Normals[Sec.Tris[T + 1]] += Fn;
					Sec.Normals[Sec.Tris[T + 2]] += Fn;
				}
				for (FVector& Nv : Sec.Normals)
				{
					Nv = Nv.GetSafeNormal();
				}
			}
		}
	}

	void Walk(const FCtx& Ctx, int32 NodeIndex, const FMatrix& Parent, TArray<FWgpMeshSection>& Out, int32 Depth)
	{
		TSharedPtr<FJsonObject> Node = Ctx.Item(TEXT("nodes"), NodeIndex);
		if (!Node || Depth > 32)
		{
			return;
		}
		const FMatrix M = LocalMatrix(Node) * Parent;
		int32 MeshIndex = -1;
		if (Node->TryGetNumberField(TEXT("mesh"), MeshIndex))
		{
			AddMesh(Ctx, MeshIndex, M, Out);
		}
		const TArray<TSharedPtr<FJsonValue>>* Children = nullptr;
		if (Node->TryGetArrayField(TEXT("children"), Children))
		{
			for (const TSharedPtr<FJsonValue>& C : *Children)
			{
				Walk(Ctx, int32(C->AsNumber()), M, Out, Depth + 1);
			}
		}
	}
}

bool FWgpGlb::Load(const FString& Path, const TArray<FString>& PartNames, FString& OutError)
{
	TArray<uint8> File;
	if (!FFileHelper::LoadFileToArray(File, *Path))
	{
		OutError = FString::Printf(TEXT("cannot read %s"), *Path);
		return false;
	}
	auto U32 = [&File](int64 Off) { uint32 V = 0; FMemory::Memcpy(&V, File.GetData() + Off, 4); return V; };
	if (File.Num() < 20 || U32(0) != 0x46546C67 || U32(4) != 2)
	{
		OutError = FString::Printf(TEXT("%s is not a glTF 2.0 binary"), *Path);
		return false;
	}
	FCtx Ctx;
	int64 Off = 12;
	FString JsonText;
	while (Off + 8 <= File.Num())
	{
		const uint32 Len = U32(Off), Type = U32(Off + 4);
		if (Off + 8 + int64(Len) > int64(File.Num()))
		{
			break;
		}
		if (Type == 0x4E4F534A)  // JSON
		{
			JsonText = FString(FUTF8ToTCHAR(reinterpret_cast<const ANSICHAR*>(File.GetData() + Off + 8), Len));
		}
		else if (Type == 0x004E4942)  // BIN
		{
			Ctx.Bin = File.GetData() + Off + 8;
			Ctx.BinSize = Len;
		}
		Off += 8 + ((Len + 3) & ~3u);
	}
	TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(JsonText);
	if (!FJsonSerializer::Deserialize(Reader, Ctx.Root) || !Ctx.Root)
	{
		OutError = FString::Printf(TEXT("%s: bad glTF JSON"), *Path);
		return false;
	}

	if (const TArray<TSharedPtr<FJsonValue>>* Mats = Ctx.Arr(TEXT("materials")))
	{
		for (const TSharedPtr<FJsonValue>& MV : *Mats)
		{
			FWgpGlbMaterial& Mat = Materials.AddDefaulted_GetRef();
			const TSharedPtr<FJsonObject>* Pbr = nullptr;
			if (MV->AsObject()->TryGetObjectField(TEXT("pbrMetallicRoughness"), Pbr))
			{
				const TArray<TSharedPtr<FJsonValue>>* F = nullptr;
				if ((*Pbr)->TryGetArrayField(TEXT("baseColorFactor"), F) && F->Num() == 4)
				{
					Mat.BaseColor = FLinearColor((*F)[0]->AsNumber(), (*F)[1]->AsNumber(), (*F)[2]->AsNumber(), (*F)[3]->AsNumber());
				}
				const TSharedPtr<FJsonObject>* Tex = nullptr;
				int32 TexIndex = -1;
				if ((*Pbr)->TryGetObjectField(TEXT("baseColorTexture"), Tex) && (*Tex)->TryGetNumberField(TEXT("index"), TexIndex))
				{
					if (TSharedPtr<FJsonObject> T = Ctx.Item(TEXT("textures"), TexIndex))
					{
						T->TryGetNumberField(TEXT("source"), Mat.Image);
					}
				}
			}
		}
	}
	if (const TArray<TSharedPtr<FJsonValue>>* Imgs = Ctx.Arr(TEXT("images")))
	{
		for (const TSharedPtr<FJsonValue>& IV : *Imgs)
		{
			FWgpGlbImage& Img = Images.AddDefaulted_GetRef();
			int32 View = -1;
			const uint8* Ptr = nullptr;
			int64 Len = 0;
			int32 Stride = 0;
			if (IV->AsObject()->TryGetNumberField(TEXT("bufferView"), View) && Ctx.View(View, Ptr, Len, Stride))
			{
				Img.Bytes.Append(Ptr, Len);
			}
		}
	}

	int32 SceneIndex = 0;
	Ctx.Root->TryGetNumberField(TEXT("scene"), SceneIndex);
	TSharedPtr<FJsonObject> Scene = Ctx.Item(TEXT("scenes"), SceneIndex);
	const TArray<TSharedPtr<FJsonValue>>* Roots = nullptr;
	if (!Scene || !Scene->TryGetArrayField(TEXT("nodes"), Roots))
	{
		OutError = FString::Printf(TEXT("%s: no scene"), *Path);
		return false;
	}
	for (const TSharedPtr<FJsonValue>& RV : *Roots)
	{
		const int32 NodeIndex = int32(RV->AsNumber());
		TSharedPtr<FJsonObject> Node = Ctx.Item(TEXT("nodes"), NodeIndex);
		if (!Node)
		{
			continue;
		}
		FString Name;
		Node->TryGetStringField(TEXT("name"), Name);
		if (PartNames.Contains(Name))
		{
			// The part node's own transform is the rest pose; the runtime supplies the live one.
			TArray<FWgpMeshSection>& Out = Parts.FindOrAdd(Name);
			int32 MeshIndex = -1;
			if (Node->TryGetNumberField(TEXT("mesh"), MeshIndex))
			{
				AddMesh(Ctx, MeshIndex, FMatrix::Identity, Out);
			}
			const TArray<TSharedPtr<FJsonValue>>* Children = nullptr;
			if (Node->TryGetArrayField(TEXT("children"), Children))
			{
				for (const TSharedPtr<FJsonValue>& C : *Children)
				{
					Walk(Ctx, int32(C->AsNumber()), FMatrix::Identity, Out, 1);
				}
			}
		}
		else if (PartNames.Num() > 0)
		{
			Walk(Ctx, NodeIndex, FMatrix::Identity, Parts.FindOrAdd(PartNames[0]), 0);
		}
	}
	if (Parts.Num() == 0)
	{
		OutError = FString::Printf(TEXT("%s: no part nodes"), *Path);
		return false;
	}
	return true;
}

// ---------------------------------------------------------------------------------------
// Cache
// ---------------------------------------------------------------------------------------

namespace
{
	FCriticalSection GGlbLock;
	TMap<FString, TSharedPtr<FWgpGlbAsset>> GGlbCache;

	FString GlbKey(const FString& Path, const TArray<FString>& PartNames)
	{
		return Path + TEXT("|") + FString::Join(PartNames, TEXT(","));
	}
}

TSharedPtr<FWgpGlbAsset> WgpGlbCache::Get(const FString& Path, const TArray<FString>& PartNames)
{
	if (Path.IsEmpty())
	{
		return nullptr;
	}
	const FString Key = GlbKey(Path, PartNames);
	{
		FScopeLock Lock(&GGlbLock);
		if (const TSharedPtr<FWgpGlbAsset>* Found = GGlbCache.Find(Key))
		{
			return *Found;
		}
	}
	// The image decoder must be loaded before any texture decodes (DecodePixels fails without
	// it). GetAsync does this; a race built without the machine select first (the title's
	// attract run) comes here directly, and its machines lost their textures. (On a pool
	// thread GetAsync has done it already.)
	if (IsInGameThread())
	{
		WgpMat::PrepareDecode();
	}
	const double T0 = FPlatformTime::Seconds();
	TSharedPtr<FWgpGlbAsset> A = MakeShared<FWgpGlbAsset>();
	A->Path = Path;
	A->bOk = A->Glb.Load(Path, PartNames, A->Error);
	if (A->bOk)
	{
		// Only the images some material shows as its base colour.
		TSet<int32> Used;
		for (const FWgpGlbMaterial& M : A->Glb.Materials)
		{
			Used.Add(M.Image);
		}
		A->Mips.SetNum(A->Glb.Images.Num());
		A->Sizes.SetNum(A->Glb.Images.Num());
		for (int32 I = 0; I < A->Glb.Images.Num(); ++I)
		{
			if (Used.Contains(I))
			{
				WgpMat::DecodePixels(A->Glb.Images[I].Bytes, MaxTextureSize, A->Mips[I], A->Sizes[I]);
			}
			A->Glb.Images[I].Bytes.Empty();
		}
	}
	A->Seconds = FPlatformTime::Seconds() - T0;
	UE_LOG(LogWgp, Display, TEXT("glb %s: %s in %.0f ms"), *FPaths::GetCleanFilename(Path), A->bOk ? TEXT("read + decoded") : *A->Error, 1000.0 * A->Seconds);
	FScopeLock Lock(&GGlbLock);
	if (const TSharedPtr<FWgpGlbAsset>* Found = GGlbCache.Find(Key))
	{
		return *Found;  // another thread got there first
	}
	GGlbCache.Add(Key, A);
	return A;
}

TFuture<TSharedPtr<FWgpGlbAsset>> WgpGlbCache::GetAsync(const FString& Path, const TArray<FString>& PartNames)
{
	WgpMat::PrepareDecode();
	return Async(EAsyncExecution::ThreadPool, [Path, PartNames]() { return Get(Path, PartNames); });
}

const TArray<UTexture2D*>& WgpGlbCache::Textures(FWgpGlbAsset& A)
{
	check(IsInGameThread());
	if (!A.bTexturesMade)
	{
		A.bTexturesMade = true;
		A.Textures.Init(nullptr, A.Mips.Num());
		if (WgpMat::HasTexturedBase())
		{
			for (int32 I = 0; I < A.Mips.Num(); ++I)
			{
				if (A.Mips[I].Num() > 0)
				{
					A.Textures[I] = WgpMat::MakeTextureMips(A.Mips[I], A.Sizes[I]);
					if (A.Textures[I])
					{
						A.Textures[I]->AddToRoot();  // kept with the cache for the session
					}
				}
			}
		}
		A.Mips.Empty();
	}
	return A.Textures;
}
