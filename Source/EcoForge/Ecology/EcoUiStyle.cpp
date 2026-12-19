#include "EcoUiStyle.h"
#include "Misc/Paths.h"
#include "Styling/CoreStyle.h"

namespace
{
	FString ResolveEcoFont(bool bBold)
	{
#if PLATFORM_WINDOWS
		const FString YaHei = bBold ? TEXT("C:/Windows/Fonts/msyhbd.ttc") : TEXT("C:/Windows/Fonts/msyh.ttc");
		if (FPaths::FileExists(YaHei)) return YaHei;
#endif
		const FString Droid = FPaths::EngineContentDir() / TEXT("Slate/Fonts/DroidSansFallback.ttf");
		return FPaths::FileExists(Droid) ? Droid : FString();
	}
}

FSlateFontInfo FEcoUiStyle::MakeFont(int32 Size, bool bBold)
{
	static const FString Regular = ResolveEcoFont(false);
	static const FString Bold = ResolveEcoFont(true);
	const FString& FontFilename = bBold ? Bold : Regular;
	if (!FontFilename.IsEmpty())
	{
		// UE 5.5 caches a lazy-loaded composite font for this path (TTC face 0).
		return FSlateFontInfo(FontFilename, Size);
	}
	return FCoreStyle::GetDefaultFontStyle(bBold ? "Bold" : "Regular", Size);
}

const TCHAR* FEcoUiStyle::WeatherToChinese(ETownWeatherType Weather)
{
	switch (Weather)
	{
	case ETownWeatherType::Sunny: return TEXT("晴天");
	case ETownWeatherType::Rainy: return TEXT("小雨");
	case ETownWeatherType::Stormy: return TEXT("暴雨");
	}
	return TEXT("未知");
}
