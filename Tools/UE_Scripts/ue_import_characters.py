import json
import os
import pathlib
import unreal

PROJECT_DIR = pathlib.Path(__file__).resolve().parents[2]
SRC_DIR = PROJECT_DIR / "Tools/EcoForge_Pipeline/assets_3d/kaykit"
V2_CHAR_DIR = SRC_DIR / "v2_characters"
V2_ANIM_DIR = SRC_DIR / "v2_animations"
DEST_ROOT = "/Game/EcoForge/Models/Characters"
ANIM_DEST_ROOT = f"{DEST_ROOT}/SharedAnimations"
REPORT_PATH = PROJECT_DIR / "Saved/Logs/ue_character_import_report.json"
FORCE_REIMPORT = os.environ.get("ECOFORGE_FORCE_REIMPORT", "0") == "1"


def inspect_dest(dest: str):
    paths = unreal.EditorAssetLibrary.list_assets(dest, recursive=True, include_folder=False)
    sk_meshes = []
    skeletons = []
    anims = []
    for p in paths:
        obj = unreal.load_asset(p)
        if isinstance(obj, unreal.SkeletalMesh):
            sk_meshes.append(obj)
        elif isinstance(obj, unreal.Skeleton):
            skeletons.append(obj)
        elif isinstance(obj, unreal.AnimSequence):
            anims.append(obj)
    return paths, sk_meshes, skeletons, anims


def import_glb(src: pathlib.Path, dest: str, expect_mesh: bool):
    name = src.stem
    existing = unreal.EditorAssetLibrary.list_assets(dest, recursive=True, include_folder=False) if unreal.EditorAssetLibrary.does_directory_exist(dest) else []
    if existing and not FORCE_REIMPORT:
        paths, sk_meshes, skeletons, anims = inspect_dest(dest)
        if (expect_mesh and sk_meshes) or (not expect_mesh and (anims or paths)):
            unreal.log(f"[KayKit] SKIP {name} (already imported: assets={len(paths)}, sk={len(sk_meshes)}, anims={len(anims)})")
            return {
                "name": name,
                "status": "skipped",
                "dest": dest,
                "assets": len(paths),
                "skeletal_mesh": sk_meshes[0].get_path_name() if sk_meshes else "",
                "skeleton": skeletons[0].get_path_name() if skeletons else "",
                "anim_count": len(anims),
            }

    task = unreal.AssetImportTask()
    task.filename = str(src)
    task.destination_path = dest
    task.automated = True
    task.replace_existing = True
    task.save = True
    unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks([task])

    paths, sk_meshes, skeletons, anims = inspect_dest(dest)
    if expect_mesh and not sk_meshes:
        raise RuntimeError(f"No SkeletalMesh imported for {name} (assets={len(paths)})")
    if not expect_mesh and not anims and not paths:
        raise RuntimeError(f"No assets imported for animation pack {name}")

    bounds_info = {}
    if sk_meshes:
        b = sk_meshes[0].get_bounds()
        bounds_info = {
            "origin": [round(b.origin.x, 1), round(b.origin.y, 1), round(b.origin.z, 1)],
            "extent": [round(b.box_extent.x, 1), round(b.box_extent.y, 1), round(b.box_extent.z, 1)],
        }
    unreal.log(
        f"[KayKit] IMPORTED {name}: assets={len(paths)} | SK={len(sk_meshes)} | "
        f"Skel={len(skeletons)} | Anims={len(anims)}"
    )
    return {
        "name": name,
        "status": "imported",
        "dest": dest,
        "assets": len(paths),
        "skeletal_mesh": sk_meshes[0].get_path_name() if sk_meshes else "",
        "skeleton": skeletons[0].get_path_name() if skeletons else "",
        "anim_count": len(anims),
        "bounds": bounds_info,
    }


def main():
    report = {"characters": [], "animations": [], "errors": []}

    v1_glbs = sorted(SRC_DIR.glob("*.glb"))
    v2_glbs = sorted(V2_CHAR_DIR.glob("*.glb")) if V2_CHAR_DIR.exists() else []
    anim_glbs = sorted(V2_ANIM_DIR.glob("*.glb")) if V2_ANIM_DIR.exists() else []

    for src in v1_glbs + v2_glbs:
        try:
            report["characters"].append(import_glb(src, f"{DEST_ROOT}/{src.stem}", expect_mesh=True))
        except Exception as exc:
            unreal.log_error(f"[KayKit] FAILED character {src.name}: {exc}")
            report["errors"].append({"file": str(src), "error": str(exc)})

    for src in anim_glbs:
        rig = "Rig_Large" if src.stem.startswith("Rig_Large") else "Rig_Medium"
        try:
            report["animations"].append(import_glb(src, f"{ANIM_DEST_ROOT}/{rig}/{src.stem}", expect_mesh=False))
        except Exception as exc:
            unreal.log_error(f"[KayKit] FAILED animation {src.name}: {exc}")
            report["errors"].append({"file": str(src), "error": str(exc)})

    # The editor owns skeleton matching and preset registration, including assets imported by hand.
    try:
        catalog = unreal.NPCVisualCatalog
        if unreal.EditorAssetLibrary.does_asset_exist(f"{DEST_ROOT}/Barbarian_Large/Barbarian_Large_Skeleton"):
            if not catalog.prepare_large_animations():
                report["errors"].append({"file": "Rig_Large_Town", "error": "Large animation adaptation failed"})
        report["visuals"] = catalog.sync_visuals()
        if report["visuals"].startswith("ERROR:"):
            raise RuntimeError(report["visuals"])
        unreal.log(f"[KayKit] {report['visuals']}")
    except Exception as exc:
        unreal.log_error(f"[KayKit] Visual catalog: {exc}")
        report["errors"].append({"file": "DT_NPCVisuals", "error": str(exc)})

    REPORT_PATH.parent.mkdir(parents=True, exist_ok=True)
    REPORT_PATH.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
    unreal.log(
        f"[KayKit] DONE: characters={len(report['characters'])}, "
        f"animations={len(report['animations'])}, errors={len(report['errors'])}"
    )


if __name__ == "__main__":
    main()
