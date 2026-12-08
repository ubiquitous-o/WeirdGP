#pragma once

#include "CoreMinimal.h"
#include "GameFramework/HUD.h"
#include "WgpHUD.generated.h"

/** Per-viewport race HUD (each split-screen player gets one). */
UCLASS()
class WEIRDGP_API AWgpHUD : public AHUD
{
	GENERATED_BODY()

public:
	virtual void DrawHUD() override;

private:
	void Text(const FString& S, double X, double Y, double Scale = 1.0, FLinearColor Color = FLinearColor::White, bool bCenter = false);
};
