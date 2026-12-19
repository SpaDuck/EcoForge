"""One-time recovery from the versioned mirror. Existing native tables always win."""
import json
from pathlib import Path
import unreal

ROOT = "/Game/EcoForge/DataTown/Definitions"
SRC = Path(unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_dir())) / "Tools/EcoForge_Pipeline/definitions"
STRUCTS = {"DT_AbilityDefinitions": "NPCAbilityDefinitionRow", "DT_StateDefinitions": "TownStateDefinitionRow",
           "DT_NPCVisuals": "NPCVisualRow", "DT_NPCAnimationSets": "NPCAnimationSetRow"}


def main():
    library = unreal.DataTableFunctionLibrary
    assets = unreal.EditorAssetLibrary
    created = []
    for name, struct in STRUCTS.items():
        path = ROOT + "/" + name
        if assets.does_asset_exist(path):
            unreal.log("Keep existing " + path)
            continue
        data = (SRC / (name + ".json")).read_text(encoding="utf-8")
        if name == "DT_AbilityDefinitions":
            defaults = dict(DefaultTargetScope="Inherit", DisplayName="", Description="")
            data = json.dumps([defaults | r for r in json.loads(data)], ensure_ascii=False)
        row = unreal.load_object(None, "/Script/EcoForge." + struct)
        factory = unreal.DataTableFactory()
        factory.set_editor_property("struct", row)
        table = unreal.AssetToolsHelpers.get_asset_tools().create_asset(name, ROOT, unreal.DataTable, factory)
        if not table or not library.fill_data_table_from_json_string(table, data, row):
            raise RuntimeError("Definition import failed " + path)
        names = {str(k) for k in library.get_data_table_row_names(table)}
        if names != {item["Name"] for item in json.loads(data)}:
            raise RuntimeError("Row mismatch " + path)
        created.append((path, table))
    for path, table in created:
        if not assets.save_loaded_asset(table, only_if_is_dirty=False):
            raise RuntimeError("Failed to save " + path)
        unreal.log("NATIVE TABLE " + path)


if __name__ == "__main__":
    main()
