#include "WgpFont.h"

#include "WeirdGP.h"
#include "Fonts/CompositeFont.h"
#include "HAL/FileManager.h"
#include "Misc/Paths.h"
#include "Styling/CoreStyle.h"

namespace WgpFont
{
	namespace
	{
		/** One file for every face name (each font has a single weight), for all characters; the
		 *  engine's last-resort font only for glyphs the file lacks. */
		TSharedPtr<const FCompositeFont> Build(const TCHAR* File)
		{
			const FSlateFontInfo Def = FCoreStyle::GetDefaultFontStyle("Regular", 10);
			const FString Path = FPaths::ConvertRelativePathToFull(FPaths::ProjectContentDir() / TEXT("Fonts") / File);
			if (!IFileManager::Get().FileExists(*Path))
			{
				UE_LOG(LogWgp, Warning, TEXT("font: %s is missing; using the engine font"), *Path);
				return Def.CompositeFont;
			}
			TSharedRef<FStandaloneCompositeFont> F = MakeShared<FStandaloneCompositeFont>();
			for (const TCHAR* Face : {TEXT("Regular"), TEXT("Bold"), TEXT("BoldItalic"), TEXT("Italic"), TEXT("Light"), TEXT("Black")})
			{
				F->DefaultTypeface.AppendFont(Face, Path, EFontHinting::Default, EFontLoadingPolicy::LazyLoad);
			}
			if (Def.CompositeFont.IsValid())
			{
				F->FallbackTypeface = Def.CompositeFont->FallbackTypeface;
			}
			UE_LOG(LogWgp, Display, TEXT("font: %s"), *Path);
			return F;
		}
	}

	FSlateFontInfo Style(const FName Face, float Size, float Skew)
	{
		static const TSharedPtr<const FCompositeFont> Big = Build(TEXT("DelaGothicOne-Regular.ttf"));
		static const TSharedPtr<const FCompositeFont> Small = Build(TEXT("MPLUS1p-Bold.ttf"));
		// Dela is much wider than the Roboto the layouts were made with: drawn smaller.
		const bool bBig = Size >= BigSize;
		FSlateFontInfo Info(bBig ? Big : Small, bBig ? Size * BigScale : Size, Face);
		Info.SkewAmount = Skew;
		return Info;
	}
}
