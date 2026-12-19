#include "TownVisualClips.h"
#include "Animation/AnimSequence.h"
#include "Animation/Skeleton.h"
#include "Engine/SkeletalMesh.h"

bool FTownVisualClips::Fits(const USkeletalMesh& Mesh, const UAnimSequence& Sequence)
{
	const USkeleton* Source = Sequence.GetSkeleton();
	if (!Source || !Mesh.GetSkeleton() || Sequence.GetPlayLength() <= 0.f) return false;
	if (Source == Mesh.GetSkeleton()) return true;
	// UE single-node playback remaps different skeleton assets by bone name.
	// Matching names alone cannot distinguish the Medium and Large rigs.
	const auto& From = Source->GetReferenceSkeleton();
	const auto& To = Mesh.GetRefSkeleton();
	if (From.GetRawBoneNum() < 2) return false;
	for (int32 I = 0; I < From.GetRawBoneNum(); ++I)
	{
		const int32 J = To.FindBoneIndex(From.GetBoneName(I));
		if (J == INDEX_NONE) return false;
		const int32 A = From.GetParentIndex(I), B = To.GetParentIndex(J);
		if ((A == INDEX_NONE) != (B == INDEX_NONE) || (A != INDEX_NONE && From.GetBoneName(A) != To.GetBoneName(B))) return false;
		const auto& Ref = From.GetRefBonePose()[I];
		const auto& Other = To.GetRefBonePose()[J];
		if (!Ref.GetTranslation().Equals(Other.GetTranslation(), 1.0) ||
			Ref.GetRotation().AngularDistance(Other.GetRotation()) > .08 ||
			!Ref.GetScale3D().Equals(Other.GetScale3D(), .01)) return false;
	}
	return true;
}

bool FTownVisualClips::Load(USkeletalMesh* Mesh, const FNPCAnimationSetRow* Set, FString& Error)
{
	if (!Mesh || !Set) { Error = TEXT("模型或动画集缺失"); return false; }
	const FString Folder = FPaths::GetPath(Mesh->GetOutermost()->GetName());
	auto Resolve = [&](const FString& Value, UAnimSequence*& Out)
	{
		const FString Path = Value.StartsWith(TEXT("/")) ? Value : Folder / (Value + TEXT(".") + Value);
		Out = LoadObject<UAnimSequence>(nullptr, *Path, nullptr, LOAD_NoWarn);
		if (Out && Fits(*Mesh, *Out)) return true;
		Error = (Out ? TEXT("动画骨架不匹配 / ") : TEXT("缺少动画 / ")) + Path;
		return false;
	};
	return Resolve(Set->Idle, Idle) &&
		Resolve(Set->Walk, Walk) &&
		Resolve(Set->Run, Run) &&
		Resolve(Set->Action, Action) &&
		Resolve(Set->Interact, Interact) &&
		Resolve(Set->Sit, Sit) &&
		Resolve(Set->Sleep, Sleep) &&
		Resolve(Set->Work, Work);
}
