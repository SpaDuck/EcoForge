#pragma once

#include "CoreMinimal.h"
#include "Town/TownTypes.h"
#include "Fonts/SlateFontInfo.h"

struct ECOFORGE_API FEcoUiStyle
{
	static FSlateFontInfo MakeFont(int32 Size, bool bBold = false);

	static const TCHAR* WeatherToChinese(ETownWeatherType Weather);
};
