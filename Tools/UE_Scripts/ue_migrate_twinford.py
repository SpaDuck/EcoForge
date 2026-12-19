"""Verify Twinford's saved LD/roster pairs in a dedicated UE Python commandlet.

Use -MigrateTwinford -NoTownCatalogAutoBuild once to move the original actors.
The migration backs up the input maps and leaves superseded Logic assets on disk.
Rebuild the per-level catalogs separately. Without -MigrateTwinford this script only
checks the map and its catalogs. Pass -MapOnly to check before catalog export.
"""
from collections import Counter
from datetime import datetime
from pathlib import Path
import shutil
import sys

import unreal as u

sys.path.insert(0, str(Path(__file__).resolve().parent))
import ue_build_twinford as tf
import ue_add_frostford as frost

require = tf.require
editor = u.get_editor_subsystem(u.EditorActorSubsystem)
maps = u.EditorLoadingAndSavingUtils
levels = u.EditorLevelUtils
OLD_LOGIC = tf.ROOT + "/Twinford/L_Twinford_Logic"
OLD_FROST_LOGIC = frost.FOLDER + "Logic"
CATALOG_ROOT = "/Game/EcoForge/DataTown/WorldObjects/"


def package(actor):
    return actor.get_level().get_outer().get_path_name().split(".")[0]


def identity(actors):
    """Ignore only physical ownership and the retired streaming-zone LogicLevel."""
    result = {}
    for a in actors:
        key = a.get_editor_property("actor_guid").export_text()
        require(key not in result, "Duplicate actor GUID " + key)
        data = [a.get_name(), a.get_actor_label(), str(a.get_folder_path()), a.get_actor_transform().export_text()]
        if isinstance(a, (u.TownNPCSpawner, u.TownWorldObject)):
            data.extend([a.instance_id.export_text(), a.event_binding.export_text()])
        if isinstance(a, u.TownNPCSpawner):
            data.extend([str(a.npc_id), {str(k): v.export_text() for k, v in a.get_editor_property("BindingIds").items()},
                         {str(k): str(v) for k, v in a.get_editor_property("BindingKeys").items()}])
        if isinstance(a, u.TownWorldObject):
            data.extend([a.object_tag.export_text(), str(a.binding_key), [p.export_text() for p in a.visual_parts]])
        if isinstance(a, u.TownArea):
            data.extend([a.place_id.export_text(), a.area_tags.export_text(), a.bounds_box.get_unscaled_box_extent().export_text(),
                         a.place_name, a.parent_town_id.export_text(), a.enable_events,
                         a.events.get_editor_property("Weather"), a.events.get_editor_property("bUnderAttack")])
        if isinstance(a, u.TownStreamingZone):
            data.extend(str(a.get_editor_property(field)) for field in
                        ("town_name", "scenery_level", "roster_level", "enter_radius", "leave_radius"))
            data.extend(a.get_editor_property(field).export_text() for field in ("landing", "return_point"))
        data.append(sorted((c.get_name(), c.get_instance_count())
                           for c in a.get_components_by_class(u.InstancedStaticMeshComponent)))
        result[key] = data
    return result


def check_catalog(path, areas, objects):
    """Catalog membership is computed when levels are combined, never read from an individual row."""
    asset = u.EditorAssetLibrary.load_asset(CATALOG_ROOT + path.removeprefix("/Game/"))
    require(asset and str(asset.get_editor_property("SourceLevel")) == path, "Missing catalog for " + path)
    saved = asset.get_editor_property("Areas")
    require(sorted(r.get_editor_property("PlaceId").export_text() for r in saved) ==
            sorted(a.place_id.export_text() for a in areas), "Place catalog mismatch in " + path)
    remaining = {a.instance_id.export_text(): a for a in objects}
    for row in asset.get_editor_property("Records"):
        prop = row.get_editor_property
        obj = remaining.pop(prop("Id").export_text())
        require(str(prop("Level")) == path and str(prop("ActorName")) == obj.get_name() and
                prop("EditorGuid").export_text() == obj.get_editor_property("actor_guid").export_text() and
                prop("EventBinding").export_text() == obj.event_binding.export_text(), str(obj))
    require(not remaining, "Missing catalog records in " + path)


def check_world(world, catalogs=True):
    actors = editor.get_all_level_actors()
    pairs = {tf.LD: tf.LEVELS[0], tf.JADE_LD: tf.LEVELS[1]}
    zones = [a for a in actors if isinstance(a, u.TownStreamingZone)]
    if zones:
        require(len(zones) == 1 and package(zones[0]) == tf.MAP, "Expected one persistent streaming zone")
        zone = zones[0].get_editor_property
        require(str(zone("logic_level")) == "None" and str(zone("scenery_level")) == frost.LD and
                str(zone("roster_level")) == frost.NPC, "Expected only Frost LD and NPC streams")
        pairs[frost.LD] = frost.NPC
    require(len(levels.get_levels(world)) == 1 + 2 * len(pairs), "Unexpected level count")
    for retired in (OLD_LOGIC, OLD_FROST_LOGIC):
        require(not u.GameplayStatics.get_streaming_level(world, retired), "Still referenced " + retired)
    require(not any(isinstance(a, u.TownEventBox) for a in actors), "Unexpected standalone box")
    counts = Counter(package(a) for a in actors)
    require(counts[tf.MAP] == (8 if zones else 3), str(counts))
    seen, private = set(), set()
    manual, seats = Counter(), Counter()
    for ld, npc in pairs.items():
        for path in (ld, npc):
            stream = u.GameplayStatics.get_streaming_level(world, path)
            require(stream and stream.get_loaded_level(), path)
            if ld == frost.LD:
                require(isinstance(stream, u.LevelStreamingDynamic) and not stream.get_editor_property("initially_loaded")
                        and not stream.get_editor_property("initially_visible"), path)
            else:
                require(isinstance(stream, u.LevelStreamingAlwaysLoaded), path)
        scenery = [a for a in actors if package(a) == ld]
        roster = [a for a in actors if package(a) == npc]
        areas = [a for a in scenery if isinstance(a, u.TownArea)]
        objects = [a for a in scenery if isinstance(a, u.TownWorldObject)]
        expected = {tf.LD: (88, 9, 37, 11), tf.JADE_LD: (58, 7, 28, 8), frost.LD: (57, 7, 28, 8)}[ld]
        require((len(scenery), len(areas), len(objects)) == expected[:3] and len(roster) >= expected[3], str(counts))
        require(all(isinstance(a, u.TownNPCSpawner) for a in roster) and
                not any(isinstance(a, u.TownNPCSpawner) for a in scenery), "Roster mismatch in " + ld)
        towns = [a for a in areas if "Area.Town" in tf.area_tags(a)]
        require(len(towns) == 1 and sum(a.enable_events for a in areas) == (4 if ld == tf.LD else 3), ld)
        town = towns[0]
        for area in areas:
            require(area.enable_events == bool(tf.area_tags(area) & tf.EVENT_TAGS), area.place_name)
        ids = {a.instance_id.export_text() for a in objects}
        for a in areas + objects + roster:
            key = (a.place_id if isinstance(a, u.TownArea) else a.instance_id).export_text()
            require(key != u.Guid().export_text() and key not in seen, "Invalid or duplicate ID " + key)
            seen.add(key)
        for a in roster + objects:
            point = a.get_actor_location()
            if tf.contains(town, point):
                require(a.event_binding.mode == u.TownEventMode.AUTOMATIC, str(a))
            else:
                manual[a.get_class().get_name()] += 1
                require(a.event_binding.mode == u.TownEventMode.MANUAL and
                        a.event_binding.place_id.export_text() == town.place_id.export_text(), str(a))
            if isinstance(a, u.TownNPCSpawner):
                for slot, target in a.get_editor_property("BindingIds").items():
                    key = target.export_text()
                    if str(slot) == "NoonPlaza":
                        require(any(o.instance_id.export_text() == key and
                                    str(o.object_tag.get_editor_property("TagName")) == "World.RaidTarget.Town"
                                    for o in objects), "Crier must point to the local plaza")
                        continue
                    require(key in ids and key not in private, "Repeated or cross-town private target " + key)
                    private.add(key)
            elif str(a.object_tag.get_editor_property("TagName")) == "Interact.TavernSeat":
                inns = [i for i in areas if "Area.Town.Tavern" in tf.area_tags(i) and tf.contains(i, point)]
                require(len(inns) == 1, "Ambiguous tavern " + str(a))
                seats[inns[0].place_name] += 1
        if catalogs:
            check_catalog(ld, areas, objects)
    require(len(private) == (21 if zones else 15), "Missing private bindings")
    require(sorted(seats.values()) == [4] * (4 if zones else 3), str(seats))
    u.log(f"[Twinford] {counts}, distinct IDs {len(seen)}, private {len(private)}, manual {manual}, seats {seats}")


def relocate(actor, level):
    # AActor::Rename changes both levels' Actors arrays and re-registers components.
    # A clipboard move would instead call PostEditImport and generate new gameplay IDs.
    label = actor.get_path_name()
    level.modify()
    actor.modify()
    require(actor.rename(actor.get_name(), level) and actor.get_level() == level, "Failed to move " + label)


def migrate():
    require(not u.EditorAssetLibrary.does_asset_exist(tf.JADE_LD), "Refusing to replace " + tf.JADE_LD)
    world = maps.load_map(tf.MAP)
    actors = editor.get_all_level_actors()
    zones = [a for a in actors if isinstance(a, u.TownStreamingZone)]
    legacy = not u.GameplayStatics.get_streaming_level(world, tf.LD)
    paths = [tf.MAP, *tf.LEVELS]
    if legacy:
        require(not zones and len(actors) == 170, "Unexpected original Twinford map")
    else:
        paths.extend([tf.LD, OLD_LOGIC])
    if zones:
        paths.extend([frost.LD, OLD_FROST_LOGIC, frost.NPC])
    require(len(levels.get_levels(world)) == len(paths), "Missing source layers")
    backup = Path(u.Paths.project_saved_dir()) / "TwinfordMigration" / datetime.now().strftime("%Y%m%d_%H%M%S")
    backup.mkdir(parents=True)
    for path in paths:
        source = Path(u.Paths.project_content_dir()) / path.removeprefix("/Game/")
        shutil.copy2(source.with_suffix(".umap"), backup)
    u.log("[Twinford] Backup " + str(backup.resolve()))
    if legacy:
        boxes = [a for a in actors if isinstance(a, u.TownEventBox)]
        require(len(boxes) == 2 and editor.destroy_actors(boxes), "Missing old event boxes")
        actors = editor.get_all_level_actors()
        tf.configure_events(actors)
        tf.create_layer(tf.LD)
    before = identity(actors)
    tf.create_layer(tf.JADE_LD)
    tf.select_root()
    destinations = [tf.LD, tf.JADE_LD]
    retired = [] if legacy else [OLD_LOGIC]
    if zones:
        destinations.append(frost.LD)
        retired.append(OLD_FROST_LOGIC)
        zones[0].set_editor_property("logic_level", "None")
    streams = {path: u.GameplayStatics.get_streaming_level(world, path) for path in destinations}
    for actor in actors:
        source = package(actor)
        if source in retired:
            require(isinstance(actor, u.TownArea), "Unexpected content in retired level " + str(actor))
        if source == OLD_FROST_LOGIC:
            target = frost.LD
        elif source in (OLD_LOGIC, tf.LD) or (legacy and source == tf.MAP and
                                              not isinstance(actor, (u.PlayerStart, u.NavMeshBoundsVolume, u.RecastNavMesh))):
            # Both original towns lie on opposite banks. Shared river and sky remain with Amber.
            target = tf.JADE_LD if actor.get_actor_location().y > 0 else tf.LD
        else:
            continue
        if source != target:
            relocate(actor, streams[target].get_loaded_level())
    for path in retired:
        old = u.GameplayStatics.get_streaming_level(world, path)
        require(levels.remove_level_from_world(old.get_loaded_level()), "Failed to detach " + path)
    check_world(world, catalogs=False)
    require(before == identity(editor.get_all_level_actors()), "Actor or binding changed before save")
    for path in [*destinations, *(tf.LEVELS if legacy else [])]:
        levels.make_level_current(u.GameplayStatics.get_streaming_level(world, path))
        require(maps.save_current_level(), "Could not save " + path)
    tf.select_root()
    require(maps.save_current_level(), "Could not save " + tf.MAP)
    return before


if __name__ == "__main__":
    command = u.SystemLibrary.get_command_line().lower().split()
    require("-run=pythonscript" in command, "Use a dedicated UE Python commandlet")
    original = None
    if "-migratetwinford" in command:
        require("-notowncatalogautobuild" in command, "Disable automatic catalog writes during migration")
        original = migrate()
    reloaded = maps.load_map(tf.MAP)
    check_world(reloaded, catalogs=original is None and "-maponly" not in command)
    if original is not None:
        require(original == identity(editor.get_all_level_actors()), "Actor or binding changed after reload")
        u.log("[Twinford] Preserved actors and bindings. Export the per-level catalogs separately.")
    u.log("[Twinford] Verified " + tf.MAP)
