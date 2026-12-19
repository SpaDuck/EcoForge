#include "TownGrant.h"
#include "NPCAbility.h"
#include "TownTags.h"
#include <charconv>

bool FTownGrant::CheckDefinition(const FNPCAbilityDefinitionRow& Def, FString& Error)
{
	using T = ENPCParameterType;
	auto Fail = [&](FString Why){ Error = Def.AbilityTag.ToString() + TEXT(" / ") + Why; return false; };
	if (Def.bDefaultGranted && !Def.GrantParameters.IsEmpty()) return Fail(TEXT("带授予参数的能力必须显式授予"));
	if (Def.bPassive && (!Def.Steps.IsEmpty() || !Def.RequiredFunctions.IsEmpty() || !Def.ActivationFunctions.IsEmpty()))
		return Fail(TEXT("被动能力不能配置执行步骤或执行门槛"));
	TSet<FString> Seen;
	for (const auto& Spec : Def.GrantParameters)
	{
		if (Spec.Key.TrimStartAndEnd().IsEmpty() || Spec.Key != Spec.Key.TrimStartAndEnd() || Seen.Contains(Spec.Key))
			return Fail(TEXT("参数键缺失或重复 ") + Spec.Key);
		Seen.Add(Spec.Key);
		const bool bChoice = Spec.Type == T::Enum || Spec.Type == T::GameplayTag;
		if (bChoice == Spec.Options.IsEmpty()) return Fail(TEXT("仅枚举和标签需要选项 ") + Spec.Key);
		TSet<FString> Choices;
		for (const auto& Option : Spec.Options)
		{
			if (Option.TrimStartAndEnd().IsEmpty() || Choices.Contains(Option) ||
				(Spec.Type == T::GameplayTag && !FGameplayTag::RequestGameplayTag(FName(*Option),false).IsValid()))
				return Fail(TEXT("参数选项无效 ") + Spec.Key + TEXT(" / ") + Option);
			Choices.Add(Option);
		}
	}
	if (Def.AbilityTag == TownTags::Ability_Disguise || Def.AbilityClass == UNPCAbility_Disguise::StaticClass())
	{
		if (Def.AbilityTag != TownTags::Ability_Disguise || Def.AbilityClass != UNPCAbility_Disguise::StaticClass() ||
			!Def.bPassive || Def.bDefaultGranted || Def.GrantParameters.Num() != 1 ||
			Def.GrantParameters[0].Key != TEXT("TargetFaction") || Def.GrantParameters[0].Type != T::Enum)
			return Fail(TEXT("伪装必须是带 TargetFaction 枚举的专属被动能力"));
		for (const auto& Name : Def.GrantParameters[0].Options)
			if (StaticEnum<ENPCFaction>()->GetValueByNameString(Name) == INDEX_NONE) return Fail(TEXT("无效阵营 ") + Name);
	}
	return true;
}

bool FTownGrant::Parse(const FNPCAbilityDefinitionRow& Def, const FNPCAbilityGrant& Grant, ENPCFaction Side, FString& Error)
{
	using T = ENPCParameterType;
	auto Fail = [&](FString Why){ Error = Def.AbilityTag.ToString() + TEXT(" / ") + Why; return false; };
	if (Def.AbilityTag != Grant.AbilityTag || Def.GrantParameters.Num() != Grant.Parameters.Num())
		return Fail(TEXT("能力不匹配或参数数量不正确"));
	decltype(Values) Parsed;
	for (const auto& Param : Grant.Parameters)
	{
		const auto* Spec = Def.GrantParameters.FindByPredicate([&](const auto& S){return S.Key == Param.Key;});
		const FString& S = Param.Value;
		if (!Spec || Parsed.Contains(Param.Key) || S.IsEmpty() || S != S.TrimStartAndEnd())
			return Fail(TEXT("未知、重复或空参数 ") + Param.Key);
		auto& Value = Parsed.Add(Param.Key);
		switch (Spec->Type)
		{
		case T::Boolean:
			if (S != TEXT("true") && S != TEXT("false")) return Fail(Param.Key);
			Value.Emplace<bool>(S == TEXT("true"));
			break;
		case T::Integer:
		{
			TCHAR* End = nullptr;
			const int64 N = FCString::Strtoi64(*S, &End, 10);
			if (*End || N < MIN_int32 || N > MAX_int32) return Fail(Param.Key);
			Value.Emplace<int32>(static_cast<int32>(N));
			break;
		}
		case T::Float:
		{
			const FTCHARToUTF8 Text(*S);
			const char* End = Text.Get() + Text.Length();
			float N = 0.f;
			const auto Result = std::from_chars(Text.Get(), End, N);
			if (Result.ec != std::errc{} || Result.ptr != End || !FMath::IsFinite(N)) return Fail(Param.Key);
			Value.Emplace<float>(N);
			break;
		}
		case T::Enum:
			if (!Spec->Options.Contains(S)) return Fail(Param.Key);
			if (Grant.AbilityTag == TownTags::Ability_Disguise && S == StaticEnum<ENPCFaction>()->GetNameStringByValue(static_cast<int64>(Side)))
				return Fail(TEXT("伪装阵营不能与真实阵营相同"));
			Value.Emplace<FString>(S);
			break;
		case T::GameplayTag:
		{
			const auto Tag = FGameplayTag::RequestGameplayTag(FName(*S),false);
			if (!Tag.IsValid() || !Spec->Options.Contains(S)) return Fail(Param.Key);
			Value.Emplace<FGameplayTag>(Tag);
			break;
		}
		default: return Fail(Param.Key);
		}
	}
	Values = MoveTemp(Parsed);
	return true;
}
