#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "GameplayTagContainer.h"
#include "TownArea.generated.h"

class UBoxComponent;
class UTownEventBoxComponent;
class ATownArea;

UENUM(BlueprintType)
enum class ETownEventMode : uint8
{
	Automatic UMETA(DisplayName="自动匹配"),
	Manual UMETA(DisplayName="手动指定"),
	None UMETA(DisplayName="不参与事件")
};

USTRUCT(BlueprintType)
struct ECOFORGE_API FTownEventBinding
{
	GENERATED_BODY()
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town", meta=(DisplayName="归属方式"))
	ETownEventMode Mode = ETownEventMode::Automatic;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Town", meta=(DisplayName="指定场所",EditCondition="Mode == ETownEventMode::Manual"))
	FGuid PlaceId;
};

USTRUCT()
struct ECOFORGE_API FTownMembership
{
	GENERATED_BODY()
	UPROPERTY(VisibleAnywhere, Category="Town") FGuid Town;
	UPROPERTY(VisibleAnywhere, Category="Town") FGuid Place;
	UPROPERTY(VisibleAnywhere, Category="Town") bool bConflict = false;
	FGuid Direct() const { return bConflict ? FGuid() : (Place.IsValid() ? Place : Town); }
};

// Serializable geometry only. The event component and its state stay on the live area.
USTRUCT()
struct ECOFORGE_API FTownAreaRecord
{
	GENERATED_BODY()
	UPROPERTY(VisibleAnywhere, Category="Town") FGuid PlaceId;
	UPROPERTY(VisibleAnywhere, Category="Town") FGuid ParentTownId;
	UPROPERTY(VisibleAnywhere, Category="Town") FString PlaceName;
	UPROPERTY(VisibleAnywhere, Category="Town") FGameplayTagContainer AreaTags;
	UPROPERTY(VisibleAnywhere, Category="Town") FTransform Transform;
	UPROPERTY(VisibleAnywhere, Category="Town") FVector Extent = FVector::ZeroVector;
	UPROPERTY(VisibleAnywhere, Category="Town") bool bEnableEvents = false;
	static FTownAreaRecord Capture(const ATownArea& Area);
	bool Contains(const FVector& Point) const;
	bool IsTown() const;
	bool IsShop() const;
	bool HasEvents() const { return bEnableEvents && (IsTown() || IsShop()); }
};

// The same containment and manual-parent rules apply at authoring time and in play.
struct ECOFORGE_API FTownPlaceLayout
{
	TArray<FTownAreaRecord> Areas;
	const FTownAreaRecord* Find(FGuid Id) const;
	FGuid ParentOf(const FTownAreaRecord& Shop) const;
	FTownMembership Resolve(const FVector& Point,const FTownEventBinding& Binding) const;
	FString Describe(const FTownMembership& M) const;
};

struct ECOFORGE_API FTownPlaces
{
	TArray<TWeakObjectPtr<class ATownArea>> Areas;
	FTownPlaceLayout Layout;
	bool bHasPlaces = false;
	struct FAbsentArea { FTransform Transform; FVector Extent; };
	TMap<FGuid,FAbsentArea> Missing;
	void RememberMissing(const ATownArea& Area);
	FTownMembership Resolve(const FVector& Point,const FTownEventBinding& Binding) const;
	ATownArea* Find(FGuid Id) const;
	FGuid ParentOf(const ATownArea& Shop) const;
	FString Describe(const FTownMembership& M) const;
	uint32 Revision = 0;
	void Add(ATownArea* Area);
	void Collect(UWorld& World);
	FTownMembership At(const FVector& Point) const;
	FString Describe(const FVector& Point) const;
};

// Descriptive areas may overlap. Town and shop memberships must be unambiguous.
UCLASS(Blueprintable, meta=(DisplayName="Town Place / 场所"))
class ECOFORGE_API ATownArea : public AActor
{
	GENERATED_BODY()
public:
	ATownArea();
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Town") TObjectPtr<UBoxComponent> BoundsBox;
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Town", meta=(Categories="Area", ToolTip="区域可重叠，室内空间可同时勾选场所和 Area.Indoor。"))
	FGameplayTagContainer AreaTags;
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Town") FString PlaceName;
	UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category="Town") FGuid PlaceId;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Town") TObjectPtr<UTownEventBoxComponent> Events;
	UPROPERTY(EditInstanceOnly, BlueprintReadWrite, Category="Town|Events", meta=(DisplayName="启用事件盒", ToolTip="小镇接收公共事件，商铺管理内部事件。普通描述区域无须启用。"))
	bool bEnableEvents = false;
	UPROPERTY(EditInstanceOnly, BlueprintReadWrite, Category="Town|Events", meta=(DisplayName="上级小镇", EditCondition="bEnableEvents"))
	FGuid ParentTownId;
	bool HasEvents() const { return bEnableEvents && (IsTown() || IsShop()); }
	bool Contains(const FVector& Location) const;
	bool IsTown() const;
	bool IsShop() const;
	virtual void PostLoad() override;
	virtual void PostActorCreated() override;
#if WITH_EDITOR
	virtual void PostEditImport() override;
#endif

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;
};
