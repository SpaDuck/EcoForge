#pragma once
class IDetailLayoutBuilder;
class FPropertyEditorModule;
class AActor;
namespace TownPlaceDetails
{
	void Register(FPropertyEditorModule& Editor);
	void Unregister(FPropertyEditorModule& Editor);
	void Customize(IDetailLayoutBuilder& Builder,AActor& Actor);
}
