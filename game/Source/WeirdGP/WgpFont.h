#pragma once

#include "CoreMinimal.h"
#include "Fonts/SlateFontInfo.h"

/**
 * The game's UI font, by size, for every script (kana, kanji, Latin, digits):
 *   BigSize and up: Dela Gothic One (very heavy, for titles, names, numbers)
 *   below:          M PLUS 1p Bold (readable small labels and hints)
 * Both are in Content/Fonts (SIL OFL). Use in place of FCoreStyle::GetDefaultFontStyle.
 */
namespace WgpFont
{
	constexpr float BigSize = 28.0f;
	constexpr float BigScale = 0.8f;  // Dela's size relative to the asked size
	/** Face is kept for the callers' sake (each font has one weight). Skew > 0 leans the
	 *  letters forward (italic-like). */
	FSlateFontInfo Style(const FName Face, float Size, float Skew = 0.0f);
}
