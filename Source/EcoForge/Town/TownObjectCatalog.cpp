#include "TownObjectCatalog.h"
#include "TownWorldObject.h"
#include "TownNPCCharacter.h"
#include "TownWorldSubsystem.h"
#include "Engine/World.h"
#include "Misc/PackageName.h"
#include "Engine/LevelStreaming.h"
#if WITH_EDITOR
#include "WorldPartition/WorldPartition.h"
#include "UObject/PackageFileSummary.h"
#include "HAL/FileManager.h"
#include "WorldPartition/WorldPartitionActorDescInstance.h"
#include "WorldPartition/WorldPartitionHelpers.h"
#endif

FTownObjectRecord FTownObjectRecord::Capture(const ATownWorldObject& Object)
{
	FTownObjectRecord Row;
	Row.Id=Object.InstanceId;
	Row.ActorName=Object.GetFName();
	Row.Tag=Object.ObjectTag;
	Row.EventBinding=Object.EventBinding;
	Row.Owner=Object.OwnerTag;
	Row.Address=Object.BindingKey;
	Row.Location=Object.GetActorLocation();
	Row.Stand=Object.GetStandLocation(nullptr);
	Row.Capacity=FMath::Max(1,Object.MaxSlots);
	Row.bDisabled=Object.InteractionKind()==ETownInteractionKind::Disabled;
#if WITH_EDITOR
	if (Object.GetWorld() && Object.GetWorld()->WorldType==EWorldType::Editor)
	{
		Row.EditorGuid=Object.GetActorGuid();
		Row.Label=Object.GetActorLabel();
		Row.Level=Object.GetLevel()->GetOutermost()->GetFName();
		Row.Layers=Object.GetDataLayerInstanceNames();
	}
#endif
	return Row;
}

FString UTownObjectCatalog::PackageName(FName Map)
{
	const FString Name=UWorld::RemovePIEPrefix(Map.ToString());
	return Name.StartsWith(TEXT("/Game/")) ? TEXT("/Game/EcoForge/DataTown/WorldObjects/")+Name.Mid(6) : FString();
}

FString UTownObjectCatalog::PackageName(const UWorld& World)
{
	return PackageName(World.GetOutermost()->GetFName());
}

UTownObjectCatalog* UTownObjectCatalog::LoadLevel(FName Map)
{
	const FString Package=PackageName(Map);
	if (Package.IsEmpty() || !FPackageName::DoesPackageExist(Package)) return nullptr;
	return LoadObject<UTownObjectCatalog>(nullptr,*(Package+TEXT(".")+FPackageName::GetShortName(Package)));
}

UTownObjectCatalog* UTownObjectCatalog::LoadFor(const UWorld& World)
{
	return LoadLevel(World.GetOutermost()->GetFName());
}

void FTownCatalogSnapshot::Resolve()
{
	// Detect collisions before filtering by type. Even a different type can shadow a private binding.
	TSet<FGuid> Seen;
	auto Check=[&](FGuid Id)
	{
		if (!Id.IsValid() || Seen.Contains(Id)) Conflicts.Add(Id);
		Seen.Add(Id);
	};
	for (const auto& Row : Records) Check(Row.Id);
	for (const auto& Area : Layout.Areas) Check(Area.PlaceId);
	if (!Conflicts.IsEmpty())
	{
		for (const FGuid Id : Conflicts)
			UE_LOG(LogTemp,Error,TEXT("Town · 分关卡索引 ID 缺失或重复，停用冲突实例 %s"),*Id.ToString());
		Records.RemoveAll([this](const auto& Row){ return Conflicts.Contains(Row.Id); });
		// Retain the boundaries as ambiguous so a seat cannot silently fall back to its parent.
		for (auto& Area : Layout.Areas)
			if (Conflicts.Contains(Area.PlaceId)) Area.PlaceId.Invalidate();
	}
	for (auto& Row : Records) Row.Membership=Layout.Resolve(Row.Location,Row.EventBinding);
	Records.Sort([](const auto& A,const auto& B){ return A.Id<B.Id; });
}

namespace
{
	FName SourceMap(FName Name)
	{
		return FName(*UWorld::RemovePIEPrefix(Name.ToString()));
	}

	// A sublevel can also be opened as a stand-alone map. Save in its local coordinates.
	void PlaceInWorld(FTownCatalogSnapshot& Part,const FTransform& Placement)
	{
		if (Placement.Equals(FTransform::Identity)) return;
		for (auto& Row : Part.Records)
		{
			Row.Location=Placement.TransformPosition(Row.Location);
			Row.Stand=Placement.TransformPosition(Row.Stand);
		}
		for (auto& Area : Part.Layout.Areas) Area.Transform=Area.Transform*Placement;
	}
}

FTownCatalogSnapshot UTownObjectCatalog::Assemble(UWorld& World,bool bEditorOverlay,FName OnlyType,TSet<FGuid>* Loaded)
{
	FTownCatalogSnapshot Result;
	if (Loaded) Loaded->Reset();
	auto Append=[&](FName Map,ULevel* Level,const FTransform& Placement)
	{
		FTownCatalogSnapshot Part;
#if WITH_EDITOR
		if (bEditorOverlay && Level && (Level==World.PersistentLevel || Level->bIsVisible || Level->GetOutermost()->IsDirty()))
		{
			// A loaded level replaces its entire slice, including deletions and an empty final list.
			Part=CaptureLevel(World,*Level,Loaded);
		}
		else
#endif
		{
			const auto* Asset=LoadLevel(Map);
			if (!Asset) return;
			// Do not resurrect rows from an old aggregate or a copied, unrelated map.
			if (Asset->Version!=CurrentVersion || Asset->SourceLevel!=Map)
			{
				UE_LOG(LogTemp,Warning,TEXT("Town · %s 的场所索引版本或来源不匹配，请重新导出"),*Map.ToString());
				return;
			}
#if WITH_EDITOR
			if ((bEditorOverlay || World.WorldType==EWorldType::Editor) &&
				!Asset->SourceStamp.IsEmpty() && Asset->SourceStamp!=MapStamp(Map))
			{
				UE_LOG(LogTemp,Warning,TEXT("Town · %s 与索引版本不一致，跳过旧记录。请同步配套资产或重新导出该层"),*Map.ToString());
				return;
			}
#endif
			Part.Records=Asset->Records;
			Part.Layout.Areas=Asset->Areas;
		}
		PlaceInWorld(Part,Placement);
		Result.Records.Append(MoveTemp(Part.Records));
		Result.Layout.Areas.Append(MoveTemp(Part.Layout.Areas));
	};
	Append(SourceMap(World.GetOutermost()->GetFName()),World.PersistentLevel,FTransform::Identity);
	// Read soft package names only. Never load the map or its actors to discover a faraway target.
	for (const auto* Stream : World.GetStreamingLevels())
	{
		if (!IsValid(Stream) || Stream->GetWorldPartitionCell()) continue;
		const FName Name=Stream->PackageNameToLoad.IsNone() ? Stream->GetWorldAssetPackageFName() : Stream->PackageNameToLoad;
		if (!Name.IsNone()) Append(SourceMap(Name),Stream->GetLoadedLevel(),Stream->LevelTransform);
	}
	Result.Resolve();
	if (!OnlyType.IsNone()) Result.Records.RemoveAll([OnlyType](const auto& Row){return Row.Tag.GetTagName()!=OnlyType;});
	return Result;
}

#if WITH_EDITOR
// Only read the map header. External-actor packages have independent revisions.
FString UTownObjectCatalog::MapStamp(FName Map)
{
	const FString Path=FPackageName::LongPackageNameToFilename(Map.ToString(),FPackageName::GetMapPackageExtension());
	TUniquePtr<FArchive> File(IFileManager::Get().CreateFileReader(*Path));
	if (!File) return {};
	FPackageFileSummary Header;
	*File << Header;
	if (File->IsError() || Header.GetSavedHash().IsZero()) return {};
	return LexToString(Header.GetSavedHash());
}

TArray<FTownObjectRecord> UTownObjectCatalog::EditorSnapshot(UWorld& EditorWorld,FName OnlyType,TSet<FGuid>* Loaded)
{
	return Assemble(EditorWorld,true,OnlyType,Loaded).Records;
}

FTownCatalogSnapshot UTownObjectCatalog::CaptureLevel(UWorld& EditorWorld,ULevel& Level,TSet<FGuid>* Loaded)
{
	FTownCatalogSnapshot Part;
	auto& Result=Part.Records;
	TSet<FGuid> Seen;
	for (const auto& Ref : Level.Actors)
	{
		auto* Actor=Ref.Get();
		if (!IsValid(Actor) || Actor->HasAnyFlags(RF_Transient) || Actor->IsEditorOnly()) continue;
		if (const auto* Area=Cast<ATownArea>(Actor))
			Part.Layout.Areas.Add(FTownAreaRecord::Capture(*Area));
		if (const auto* Object=Cast<ATownWorldObject>(Actor))
		{
			Seen.Add(Object->GetActorGuid());
			if (!Object->ObjectTag.IsValid()) continue;
			Result.Add(FTownObjectRecord::Capture(*Object));
			if (Loaded) Loaded->Add(Object->InstanceId);
		}
	}
	if (auto* Partition=EditorWorld.GetWorldPartition(); &Level==EditorWorld.PersistentLevel && Partition && Partition->IsInitialized())
	{
		FWorldPartitionHelpers::ForEachActorDescInstance<ATownWorldObject>(Partition,[&](const FWorldPartitionActorDescInstance* Desc){
			if (!Desc || Seen.Contains(Desc->GetGuid()) || !Desc->HasProperty("Town.Id")) return true;
			auto Value=[Desc](FName Key){ FName V; Desc->GetProperty(Key,&V); return V; };
			FTownObjectRecord Row;
			Row.EditorGuid=Desc->GetGuid();
			Seen.Add(Row.EditorGuid);
			Row.Tag=FGameplayTag::RequestGameplayTag(Value("Town.Type"),false);
			if (!Row.Tag.IsValid() || !FGuid::Parse(Value("Town.Id").ToString(),Row.Id)) return true;
			if (Desc->HasProperty("Town.EventsOff")) Row.EventBinding.Mode=ETownEventMode::None;
			else if (Desc->HasProperty("Town.Manager"))
			{
				Row.EventBinding.Mode=ETownEventMode::Manual;
				FGuid::Parse(Value("Town.Manager").ToString(),Row.EventBinding.PlaceId);
			}
			Row.Owner=FGameplayTag::RequestGameplayTag(Value("Town.Owner"),false);
			Row.Address=Value("Town.Key");
			Row.Location=Desc->GetActorTransform().GetLocation();
			if (!Row.Stand.InitFromString(Value("Town.Stand").ToString())) Row.Stand=Row.Location;
			Row.Capacity=FMath::Max(1,FCString::Atoi(*Value("Town.Capacity").ToString()));
			Row.bDisabled=Desc->HasProperty("Town.Disabled");
			Row.Label=Desc->GetActorLabelOrName().ToString();
			Row.ActorName=Desc->GetActorName();
			Row.Level=EditorWorld.GetOutermost()->GetFName();
			Row.Layers=Desc->GetDataLayers();
			Result.Add(MoveTemp(Row));
			return true;
		});
		// Legacy external actors without descriptor properties can only be recovered if the
		// descriptor still exists. Never restore a deleted actor or a row from another level.
		if (const auto* Previous=LoadFor(EditorWorld))
			for (const auto& Old : Previous->Records)
			{
				if (Old.Level!=Level.GetOutermost()->GetFName() || Seen.Contains(Old.EditorGuid)) continue;
				const auto* Desc=Partition->GetActorDescInstance(Old.EditorGuid);
				if (Desc && !Desc->IsLoaded() && !Desc->HasProperty("Town.Id")) Result.Add(Old);
			}
	}
	else if (&Level!=EditorWorld.PersistentLevel)
	{
		for (const auto* Stream : EditorWorld.GetStreamingLevels())
			if (Stream && Stream->GetLoadedLevel()==&Level)
			{
				const FTransform& Transform=Stream->LevelTransform;
				if (!Transform.Equals(FTransform::Identity) && Level.bAlreadyMovedActors)
				{
					for (auto& Row : Result)
					{
						Row.Location=Transform.InverseTransformPosition(Row.Location);
						Row.Stand=Transform.InverseTransformPosition(Row.Stand);
					}
					for (auto& Area : Part.Layout.Areas) Area.Transform=Area.Transform.GetRelativeTransform(Transform);
				}
				break;
			}
	}
	Result.Sort([](const auto& A,const auto& B){return A.Id<B.Id;});
	Part.Layout.Areas.Sort([](const auto& A,const auto& B){return A.PlaceId<B.PlaceId;});
	return Part;
}
#endif

void FTownObjectIndex::AddMembership(const FTownObjectRecord& Row)
{
	const auto& M = Row.Membership;
	if (M.bConflict || !M.Town.IsValid()) return;
	LocalGroups.FindOrAdd({Row.Tag,M.Town}).Add(Row.Id);
	if (M.Place.IsValid()) LocalGroups.FindOrAdd({Row.Tag,M.Place}).Add(Row.Id);
}

void FTownObjectIndex::UpdatePlaces(const FTownPlaceLayout& Places)
{
	LocalGroups.Reset();
	for (auto& Pair : Rows)
	{
		auto& Row = Pair.Value;
		Row.Membership = Places.Resolve(Row.Location,Row.EventBinding);
		AddMembership(Row);
	}
}

void FTownObjectIndex::Put(const FTownObjectRecord& Row)
{
	if (!Row.Id.IsValid() || !Row.Tag.IsValid()) return;
	if (auto* Current=Rows.Find(Row.Id))
	{
		if (Current->Tag==Row.Tag && Current->Owner==Row.Owner && Current->Address==Row.Address &&
			Current->Membership.Town==Row.Membership.Town && Current->Membership.Place==Row.Membership.Place &&
			Current->Membership.bConflict==Row.Membership.bConflict)
		{
			*Current=Row;
			return;
		}
		Remove(Row.Id);
	}
	Rows.Add(Row.Id,Row);
	AddMembership(Row);
	Groups.FindOrAdd({Row.Tag,FGameplayTag()}).Add(Row.Id);
	if (Row.Owner.IsValid()) Groups.FindOrAdd({Row.Tag,Row.Owner}).Add(Row.Id);
	if (!Row.Address.IsNone()) Addresses.FindOrAdd(Row.Address).Add(Row.Id);
}

void FTownObjectIndex::SetOccupancy(FGuid Id,int32 Count)
{
	if (auto* Row=Rows.Find(Id)) Row->OccupiedSlots=FMath::Clamp(Count,0,Row->Capacity);
}

void FTownObjectIndex::Remove(FGuid Id)
{
	const auto* Row=Rows.Find(Id);
	if (!Row) return;
	auto Erase=[Id](auto& Map,const auto& Key){
		if (auto* List=Map.Find(Key))
		{
			List->RemoveSingleSwap(Id);
			if (List->IsEmpty()) Map.Remove(Key);
		}
	};
	if (Row->Membership.Town.IsValid()) Erase(LocalGroups,MakeTuple(Row->Tag,Row->Membership.Town));
	if (Row->Membership.Place.IsValid()) Erase(LocalGroups,MakeTuple(Row->Tag,Row->Membership.Place));
	Erase(Groups,MakeTuple(Row->Tag,FGameplayTag()));
	if (Row->Owner.IsValid()) Erase(Groups,MakeTuple(Row->Tag,Row->Owner));
	if (!Row->Address.IsNone()) Erase(Addresses,Row->Address);
	Rows.Remove(Id);
}

FGuid FTownObjectIndex::ByAddress(FName Address,FString& Problem) const
{
	const auto* Match=Addresses.Find(Address);
	if (Match && Match->Num()==1) return (*Match)[0];
	Problem=(Match ? TEXT("绑定冲突 ") : TEXT("目标未登记 "))+Address.ToString();
	return {};
}

const TArray<FGuid>* FTownObjectIndex::Candidates(FGameplayTag Tag,FGameplayTag Owner) const
{
	return Groups.Find({Tag,Owner});
}

FGameplayTag FTownObjectQuery::RoleTag(FName Role)
{
	if (Role.IsNone()) return {};
	const FString Name=Role.ToString();
	if (Name.StartsWith(TEXT("Interact.")) || Name.StartsWith(TEXT("World.")))
		return FGameplayTag::RequestGameplayTag(Role,false);
	if (Name.Contains(TEXT("."))) return {};
	return FGameplayTag::RequestGameplayTag(FName(*(TEXT("Interact.")+Name)),false);
}

bool FTownObjectQuery::BindSlot(const ATownNPCCharacter& NPC,FName Slot,FString& Reason)
{
	const FGuid Id=NPC.BindingIds.FindRef(Slot);
	if (!Id.IsValid()) { Reason=TEXT("Spawner 未绑定 · ")+Slot.ToString(); return false; }
	if (Exact.IsValid() && Exact!=Id) { Reason=TEXT("绑定与当前目标冲突 · ")+Slot.ToString(); return false; }
	Exact=Id;
	return true;
}

bool FTownObjectQuery::Bind(const ATownNPCCharacter& NPC,FName Role,FString& Reason)
{
	const auto Type=RoleTag(Role);
	if (Type.IsValid())
	{
		if (Tag.IsValid() && Tag!=Type) { Reason=TEXT("绑定目标类型不符 ")+Role.ToString(); return false; }
		Tag=Type;
		return true;
	}
	const auto Id=NPC.GetWorld()->GetSubsystem<UTownWorldSubsystem>()->BindingId(NPC,Role,Reason);
	if (!Id.IsValid()) return false;
	if (Exact.IsValid() && Exact!=Id) { Reason=TEXT("日程与能力绑定冲突 ")+Role.ToString(); return false; }
	Exact=Id;
	return true;
}
