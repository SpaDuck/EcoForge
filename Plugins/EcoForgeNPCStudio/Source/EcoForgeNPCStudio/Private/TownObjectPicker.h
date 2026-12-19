#pragma once
#include "CoreMinimal.h"

namespace TownObjectPicker
{
	struct FFilter
	{
		FName Type;
		FName Owner;
		bool bOwnOnly=false;
		bool bInteraction=false;
		TOptional<FVector> Origin;
		FGuid Current;
		bool Allows(FName CandidateOwner,bool bDisabled) const
		{
			return (!bInteraction || !bDisabled) && (!bOwnOnly || (!Owner.IsNone() && Owner==CandidateOwner));
		}
	};
	void Start();
	void Stop();
	TSharedRef<SWidget> Menu(UWorld& World,const FFilter& Filter,TFunction<void(FGuid)> OnSelect);
}
