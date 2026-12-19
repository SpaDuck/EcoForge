#pragma once

#include "TownTypes.h"

// Short-lived resolve result. The character retains the clips through its UPROPERTYs.
struct ECOFORGE_API FTownVisualClips
{
	UAnimSequence* Idle = nullptr;
	UAnimSequence* Walk = nullptr;
	UAnimSequence* Run = nullptr;
	UAnimSequence* Action = nullptr;
	UAnimSequence* Interact = nullptr;
	UAnimSequence* Sit = nullptr;
	UAnimSequence* Sleep = nullptr;
	UAnimSequence* Work = nullptr;

	static bool Fits(const USkeletalMesh& Mesh, const UAnimSequence& Sequence);
	bool Load(USkeletalMesh* Mesh, const FNPCAnimationSetRow* Set, FString& Error);
};
