"""UE 5.5 editor script. Run after ue_import_town.py. +X north, +Y east, centimetres."""
import math
import runpy
from contextlib import contextmanager
from pathlib import Path

import unreal

PROJECT = Path(r"D:\EcoForge")
CAMP = "/Game/EcoForge"
SHOWCASE = CAMP + "/Maps/L_EcoForge_Showcase"
BP = CAMP + "/Blueprints/"
MATERIALS = CAMP + "/Generated/Town"
ASSETS = unreal.EditorAssetLibrary
V = unreal.Vector
ROT = unreal.Rotator
START = (-1080, -635)
GATE = (0, 2500)
CAMP_POINT = (0, 3900)
PATROL = [(450, -1050), (730, 0), (600, 1230), (0, 2210), (-520, 800), (-600, -850)]
WALK = [(420, -380), (410, 390), (-400, 390), (-400, -390)]
DOOR_STAND_OFFSET = 130  # ATownWorldObject::DoorStandOffset, local +X
TAVERN_SEATS = [(1160, -377), (1360, -377), (1160, 377), (1360, 377)]
PALETTE = {
    "GrassGround": (.235, .366, .117), "CampDirt": (.61, .39, .158),
    "Wood": (.29, .126, .042), "Stone": (.105, .121, .124),
    "Foliage": (.046, .295, .088), "Pine": (.023, .147, .075),
    "Leaf": (.17, .425, .094), "Bark": (.116, .047, .018),
    "Roof": (.34, .081, .032), "Oak": (.54, .287, .093),
    "Iron": (.048, .057, .074), "Berry": (.68, .022, .077),
    "Ember": (.85, .24, .04), "Lantern": (.88, .56, .16),
    "Plaster": (.84, .59, .32), "Slate": (.14,.22,.24), "Paver": (.52,.46,.37), "Indigo": (.034, .165, .237),
}


def require(ok, message):
    if not ok:
        raise RuntimeError(message)


def asset(path, cls):
    obj = ASSETS.load_asset(path)
    require(isinstance(obj, cls), f"Missing {cls.__name__}: {path}")
    return obj


def material(key, rgb):
    name = "M_Town" + key
    package = MATERIALS + "/" + name
    exists = ASSETS.does_asset_exist(package)
    if exists and key not in ("Ember", "Lantern"):
        return asset(package, unreal.Material)
    mat = asset(package, unreal.Material) if exists else unreal.AssetToolsHelpers.get_asset_tools().create_asset(
        name, MATERIALS, unreal.Material, unreal.MaterialFactoryNew())
    require(mat, f"Cannot create {package}")
    lib = unreal.MaterialEditingLibrary
    mat.modify()
    if exists and hasattr(lib, "delete_all_material_expressions"):
        lib.delete_all_material_expressions(mat)
    color = lib.create_material_expression(mat, unreal.MaterialExpressionVectorParameter, -380, -80)
    color.set_editor_property("parameter_name", "Color")
    color.set_editor_property("default_value", unreal.LinearColor(*rgb, 1.))
    rough = lib.create_material_expression(mat, unreal.MaterialExpressionConstant, -380, 130)
    rough.set_editor_property("r", .38 if key == "Iron" else .83)
    links = [(color, unreal.MaterialProperty.MP_BASE_COLOR),
             (rough, unreal.MaterialProperty.MP_ROUGHNESS)]
    if key in ("Ember", "Lantern"):
        if hasattr(unreal, "MaterialExpressionMultiply"):
            mult = lib.create_material_expression(mat, unreal.MaterialExpressionMultiply, -180, 20)
            mult.set_editor_property("const_b", 0.45 if key == "Ember" else 0.25)
            lib.connect_material_expressions(color, "", mult, "A")
            links.append((mult, unreal.MaterialProperty.MP_EMISSIVE_COLOR))
        else:
            links.append((color, unreal.MaterialProperty.MP_EMISSIVE_COLOR))
    for node, prop in links:
        require(lib.connect_material_property(node, "", prop), f"Cannot connect {name} {prop}")
    lib.recompile_material(mat)
    require(ASSETS.save_loaded_asset(mat, only_if_is_dirty=False), f"Cannot save {name}")
    return mat


def open_level():
    levels = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
    editor = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)
    world = editor.get_editor_world()
    if not world or world.get_path_name().split(".")[0] != SHOWCASE:
        if ASSETS.does_asset_exist(SHOWCASE):
            ok = levels.load_level(SHOWCASE)
        else:
            ok = levels.new_level_from_template(SHOWCASE, "/Game/ThirdPerson/Maps/ThirdPersonMap")
        world = editor.get_editor_world()
        require(ok and world and world.get_path_name().split(".")[0] == SHOWCASE,
                f"Failed to open {SHOWCASE}")
    return levels, world


def blueprint(name):
    bp = asset(BP + name, unreal.Blueprint)
    require(bp.generated_class(), f"No generated class: {name}")
    return bp.generated_class()


def skin(component, mat):
    for slot in range(max(1, component.get_num_materials())):
        component.set_material(slot, mat)


def decorative(component):
    if hasattr(component, "set_collision_profile_name"):
        component.set_collision_profile_name("NoCollision")
    component.set_collision_enabled(unreal.CollisionEnabled.NO_COLLISION)
    component.set_editor_property("generate_overlap_events", False)
    if hasattr(component, "set_can_ever_affect_navigation"):
        component.set_can_ever_affect_navigation(False)
    try:
        component.set_editor_property("can_ever_affect_navigation", False)
    except Exception:
        pass



def gameplay_tag(name):
    value = unreal.GameplayTag()
    require(value.import_text(f'(TagName="{name}")'), f"Cannot import gameplay tag {name}")
    require(str(value.get_editor_property("TagName")) == name, f"Unregistered tag {name}")
    return value


def stand_points(x, y, slots):
    # Mirror ATownWorldObject::GetStandLocation with zero yaw.
    if slots > 1:
        radius = max(100, 60 / math.sin(math.pi / slots))
        for i in range(slots):
            a = math.tau * i / slots
            yield x + radius * math.cos(a), y + radius * math.sin(a)


class Town:
    def __init__(self, world):
        self.world = world
        self.actors = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
        self.existing = list(self.actors.get_all_level_actors())
        self.nav = [a for a in self.existing if isinstance(a, unreal.NavMeshBoundsVolume)]
        self.mode = blueprint("BP_EcoForgeGameMode")
        mode = unreal.get_default_object(self.mode)
        require(mode.get_editor_property("ActiveTownMasterTable") and mode.get_editor_property("DefaultNPCClass"),
                "Run ue_import_town.py before building the town")
        self.targets = {}
        self.stops = {"PlayerStart": START, "EastGate": GATE}
        self.stands = {}
        self.shapes = {k: asset("/Engine/BasicShapes/" + k, unreal.StaticMesh)
                       for k in ("Cube", "Sphere", "Cylinder", "Cone")}
        self.mats = {k: material(k, rgb) for k, rgb in PALETTE.items()}
        self.count = 0
        self.section = "Ground"

    def spawn(self, cls, xyz, yaw=0, label=None, pitch=0, roll=0):
        self.count += 1
        label = label or f"Town_{self.section}_{self.count:03d}"
        rotation = ROT(yaw=yaw, pitch=pitch, roll=roll)
        obj = self.actors.spawn_actor_from_class(cls, V(*xyz), rotation)
        require(obj, f"Could not spawn {label}")
        obj.set_actor_label(label)
        obj.set_folder_path("EcoForge/Town/" + self.section)
        return obj

    def piece(self, key, x, y, z, w, d, h, shape="Cube", yaw=0, pitch=0, roll=0, solid=False):
        """Inputs are centre and full dimensions in cm. Engine basic shapes are 100 cm."""
        actor = self.spawn(unreal.StaticMeshActor, (x, y, z), yaw, pitch=pitch, roll=roll)
        mesh = actor.get_editor_property("static_mesh_component")
        mesh.set_static_mesh(self.shapes[shape])
        if solid:
            mesh.set_collision_profile_name("BlockAll")
            mesh.set_collision_enabled(unreal.CollisionEnabled.QUERY_AND_PHYSICS)
            mesh.set_editor_property("generate_overlap_events", False)
        else:
            decorative(mesh)
        actor.set_actor_scale3d(V(w/100, d/100, h/100))
        skin(mesh, self.mats[key])
        return actor

    @contextmanager
    def visuals(self, actor):
        """Batch the layout's world-space measurements into one zero-yaw anchor's local space."""
        origin = actor.get_actor_location()
        parts = []

        def part(key, x, y, z, w, d, h, shape="Cube", yaw=0, pitch=0, roll=0, solid=False, shadow=True):
            spec = unreal.TownObjectVisualPart()
            spec.set_editor_properties(dict(
                Mesh=self.shapes[shape], Material=self.mats[key],
                RelativeLocation=V(x-origin.x, y-origin.y, z-origin.z),
                RelativeRotation=ROT(yaw=yaw, pitch=pitch, roll=roll),
                RelativeScale=V(w/100, d/100, h/100),
                bSolidCollision=solid, bCastShadow=shadow))
            parts.append(spec)

        yield part
        actor.set_editor_property("VisualParts", parts)
        actor.sync_visual_parts()
        meshes = [c for c in actor.get_components_by_class(unreal.StaticMeshComponent)
                  if c.get_editor_property("static_mesh")]
        require(len(meshes) == len(parts) and all(c.get_attach_parent() == actor.get_editor_property("Root")
                                                  for c in meshes), f"Detached visuals on {actor.get_actor_label()}")

    def clear(self):
        require(any(isinstance(a, unreal.DirectionalLight) for a in self.existing),
                "Load the complete Showcase level including external actors")
        old = []
        for actor in self.existing:
            if actor in self.nav:
                continue
            cls = actor.get_class().get_name()
            if isinstance(actor, unreal.StaticMeshActor):
                mesh = actor.get_editor_property("static_mesh_component").get_editor_property("static_mesh")
                if not mesh or mesh.get_path_name().startswith(("/Engine/BasicShapes/", "/Game/LevelPrototyping/",
                                                               "/Game/EcoForge/Models/", "/Game/ThirdPerson/")):
                    old.append(actor)
                    continue
            if (isinstance(actor, (unreal.PlayerStart, unreal.TownWorldObject,
                                   unreal.TownNPCSpawner, unreal.TownNPCCharacter))
                    or actor.get_actor_label().startswith(("EcoDemo_", "Town_", "EcoForge_"))
                    or cls.startswith(("EcoLocation", "EcoVegetation", "EcoShelter", "EcoAgent",
                                       "BP_Eco", "BP_ThirdPersonCharacter", "BP_JumpPad", "BP_Ramp"))):
                old.append(actor)
        require(not old or self.actors.destroy_actors(old), "Failed to clear old actors")

    def anchor(self, tag, title, x, y, owner="", slots=1, index=0):
        require(title not in self.stops, title)
        actor = self.spawn(unreal.TownWorldObject, (x, y, 3), label="Town_" + title)
        door = tag == "Interact.TavernDoor"
        actor.set_editor_properties(dict(ObjectTag=gameplay_tag(tag), DisplayName=title, MaxSlots=slots,
                                         SequenceIndex=index, bIsDoor=door))
        if owner:
            actor.set_editor_property("OwnerTag", gameplay_tag(owner))
        self.targets[title] = actor
        self.stops[title] = (x + DOOR_STAND_OFFSET, y) if door else (x, y)
        if not door:
            for i, xy in enumerate(stand_points(x, y, slots)):
                self.stands[f"{title}/{i}"] = xy
        if door:
            # Hinge on the east jamb. Positive yaw swings the leaf into the hall.
            pivot = actor.get_editor_property("DoorPivot")
            mesh = actor.get_editor_property("VisualMesh")
            self.tavern_door = actor
            require(mesh.get_attach_parent() == pivot, "Door leaf is detached")
            pivot.set_editor_property("relative_location", V(0, 168, 0))
            mesh.set_static_mesh(self.shapes["Cube"])
            mesh.set_editor_property("relative_scale3d", V(.24, 3.34, 2.65))
            mesh.set_editor_property("relative_location", V(0, -168, 132.5))
            skin(mesh, self.mats["Bark"])
            mesh.set_collision_enabled(unreal.CollisionEnabled.QUERY_AND_PHYSICS)
            if hasattr(mesh, "set_collision_profile_name"):
                mesh.set_collision_profile_name("BlockAll")
            if hasattr(mesh, "set_can_ever_affect_navigation"):
                mesh.set_can_ever_affect_navigation(False)
        return actor

    def ground(self):
        self.piece("GrassGround", 0, 900, -50, 7000, 9200, 100, solid=True)
        # Roads overlap at different heights. Only the continuous grass base contributes nav.
        routes = [((0, -1580), CAMP_POINT), ((0, 0), (920, 0)),
                  ((-760, -1420), (-760, 1440)), ((0, 0), (-1130, 0)),
                  ((-760, -1420), (-1060, -1420)), ((-760, 1440), (-1000, 1440))]
        for i, ((x, y), (u, v)) in enumerate(routes):
            self.piece("CampDirt", (x+u)/2, (y+v)/2, -.7+i*.1, math.hypot(u-x, v-y)+40,
                       340 if i == 0 else 260, 2, yaw=math.degrees(math.atan2(v-y, u-x)))
            for side in (-1, 1):
                for k in range(1, int(math.hypot(u-x, v-y)/155)):
                    t = k*155/math.hypot(u-x, v-y)
                    edge = side*(156 if not i else 115)
                    self.piece("Paver", x+t*(u-x)+(edge if x == u else 0),
                               y+t*(v-y)+(edge if y == v else 0), 1, 28, 32, 3, "Sphere", yaw=k*31)
        self.piece("Slate", 0, 0, 0, 1100, 1100, 3)
        for a in range(-4, 5):
            for b in range(-4, 5):
                self.piece("Paver" if max(abs(a), abs(b)) != 4 else "Oak",
                           a*122, b*122, 1.2, 120, 120, 2)
        self.section = "Palisade"
        for x, y, length, yaw in [(0, -2500, 4600, 0), (2300, 0, 5000, 90),
                                   (-2300, 0, 5000, 90), (1275, 2500, 2050, 0),
                                   (-1275, 2500, 2050, 0)]:
            for z in (40, 98):
                self.piece("Wood", x, y, z, length, 16, 28, yaw=yaw, solid=True)
            n = math.ceil(length/215)
            for i in range(n+1):
                d = (i/n-.5)*(length-24)
                self.piece("Bark", x+(0 if yaw else d), y+(d if yaw else 0), 70, 24, 24, 140)
        for side in (-1, 1):
            self.piece("Wood", side*285, 2500, 200, 70, 86, 400, solid=True)
            for z in (50, 325):
                self.piece("Iron", side*285, 2500, z, 76, 92, 23)
            self.lamp(side*285, 2420, 265)
        self.piece("Bark", 0, 2500, 390, 735, 110, 50)
        self.roof(0, 2500, 420, 780, 230, posts=False)
        self.piece("Oak", 0, 2440, 372, 230, 18, 66)

    def roof(self, x, y, z, w, depth, color="Roof", posts=True):
        rise = depth * .19
        if posts:
            for dx in (-1, 1):
                for dy in (-1, 1):
                    self.piece("Wood", x + dx*(w/2-24), y + dy*(depth/2-24), z/2, 23, 23, z, solid=True)
                self.piece("Bark", x+dx*(w/2-24), y, z-8, 19, depth-10, 18)
        for side in (-1, 1):
            self.piece(color, x, y + side*depth/4, z + rise/2, w,
                       math.hypot(depth/2, rise)+8, 16, roll=side*20.8)
            self.piece("Bark", x, y + side*depth/2, z, w+6, 13, 17)
        self.piece("Oak", x, y, z+rise+4, w+14, 20, 17)

    def fire(self, actor, part, x, y, z, forge=False):
        if not forge:
            for i in range(10):
                a = i * math.tau / 10
                part("Stone", x+62*math.cos(a), y+62*math.sin(a), 14,
                           29, 35, 27, "Sphere", yaw=i*36)
            for angle, height in ((30, 11), (-30, 28)):
                part("Bark", x, y, height, 93, 16, 18, yaw=angle)
        for dx, dy, h, key in [(-16, 5, 56, "Ember"), (14, 6, 71, "Ember"), (0, -9, 42, "Lantern")]:
            part(key, x+dx, y+dy, z+h/2, 32, 29, h, "Cone", roll=dx*.45)
        part("Ember", x, y, z, 66, 47, 9, "Sphere", shadow=False)
        light = self.light(x, y-32, z+60, 26.0, 480, .38 if forge else .50)
        keep = unreal.AttachmentRule.KEEP_WORLD
        require(light.attach_to_actor(actor, "None", keep, keep, keep, False), "Detached fire light")

    def lamp(self, x, y, z, intensity=14.0, radius=450):
        self.piece("Lantern", x, y, z, 32, 32, 56, "Cylinder")
        for dz in (-31, 31):
            self.piece("Iron", x, y, z+dz, 46, 46, 10, "Cylinder")
        self.light(x, y, z, intensity, radius)

    def light(self, x, y, z, intensity, radius, green=.64):
        light = self.spawn(unreal.PointLight, (x, y, z))
        comp = light.get_component_by_class(unreal.PointLightComponent)
        comp.set_mobility(unreal.ComponentMobility.MOVABLE)
        if hasattr(comp, "set_intensity_units") and hasattr(unreal, "LightUnits"):
            comp.set_intensity_units(unreal.LightUnits.CANDELAS)
        comp.set_light_color(unreal.LinearColor(1, green, .28, 1))
        comp.set_intensity(intensity)
        comp.set_attenuation_radius(radius)
        comp.set_cast_shadows(False)
        return light

    def hall(self, front, y, depth, width, color, tavern=False):
        sign = 1 if tavern else -1
        x = front + sign*depth/2
        back = front + sign*depth
        h = 560 if tavern else 315
        gap = 340 if tavern else 260
        panel = (width-gap)/2
        self.roof(x, y, h, depth+106, width+110, color, posts=False)
        self.piece("Plaster", back, y, h/2, 26, width, h, solid=True)
        self.piece("Wood", x, y, 1, depth, width, 3)
        for side in (-1, 1):
            edge = y + side*width/2
            self.piece("Plaster", x, edge, h/2, depth, 26, h, solid=True)
            self.piece("Plaster", front, y+side*(gap+panel)/2, h/2, 26, panel, h, solid=True)
            for post in (edge, y+side*(gap/2+14)):
                self.piece("Wood", front, post, h/2, 42, 28, h)
            for z in ([150, 425] if tavern else [145]):
                for i in range(2 if tavern else 1):
                    wy = y+side*(gap/2+panel*((i+.5)/2 if tavern else .5))
                    self.piece("Bark", front-sign*16, wy, z, 12, 126, 140)
                    self.piece("Lantern", front-sign*24, wy, z, 6, 102, 113)
                    self.piece("Wood", front-sign*30, wy, z, 8, 10, 120)
                    self.piece("Wood", front-sign*30, wy, z, 8, 118, 10)
                    self.piece("Oak", front-sign*36, wy, z-71, 46, 150, 15)
            self.piece("Wood", x, edge, h-18, depth+25, 44, 32)
        self.piece("Plaster", front, y, (h+270)/2, 26, gap, h-270)
        for z in (283, h-8):
            self.piece("Bark", front, y, z, 56, width+48, 28)
        # Fill both gables up to the roof ridge in overlapping timber courses.
        for end in (front, back):
            for i in range(10):
                rise = (width+110)*.019
                self.piece("Wood" if i % 2 else "Oak", end, y, h+(i+.5)*rise,
                           29, (width+110)*(1-i/10), rise+1)
        if tavern:
            self.piece("Wood", front-75, y, 299, 166, width+64, 22)
            self.piece("Oak", front-150, y, 383, 19, width+64, 15)
            for dy in range(-700, 701, 100):
                self.piece("Bark", front-150, y+dy, 342, 13, 13, 85)
            self.piece("Indigo", front-178, y, 337, 18, 186, 106)
            # Brass tankard sign and handle.
            self.piece("Lantern", front-192, y, 337, 14, 48, 74)
            self.piece("Lantern", front-192, y+35, 337, 12, 32, 39)
            self.piece("Plaster", front-197, y, 372, 18, 60, 15)

    def bed(self, owner, title, x, y, side=-1):
        bed = self.anchor("Interact.Bed", title, x, y, owner)
        with self.visuals(bed) as part:
            part("Bark", x, y+side*128, 24, 215, 110, 48, solid=True)
            part("Plaster", x, y+side*128, 56, 208, 104, 20)
            part("Indigo", x+33, y+side*128, 68, 142, 106, 12)
            part("Paver", x-72, y+side*128, 72, 48, 83, 19, "Sphere")

    def homes(self):
        self.section = "Homes"
        for y, front, roof, owner, name in [
            (-1420, -1030, "Roof", "Owner.ResidentA", "居民屋A·老陈家"),
            (0, -1110, "Slate", "Owner.ResidentB", "居民屋B·阿花家"),
            (1440, -960, "Wood", "Owner.Apprentice", "学徒屋·小安床铺"),
        ]:
            self.hall(front, y, 740, 1050, roof)
            self.bed(owner, name, front-455, y-150)
            self.lamp(front+55, y+171, 211)
            self.light(front-340, y, 240, 32.0, 680, .72)
            self.piece("Stone", front-540, y+345, 280, 98, 84, 560)
            if owner == "Owner.Apprentice":
                self.bed("Owner.Guest", "小镇客房·新居民床位", front-455, y+250, side=1)

    def smithy(self):
        self.section = "Smithy"
        self.roof(220, -1710, 350, 1260, 1070, "Slate")
        self.piece("Wood", 220, -2170, 166, 1170, 26, 332, solid=True)
        self.piece("Wood", 360, -1970, 147, 26, 390, 294, solid=True)
        self.piece("Plaster", 788, -1810, 160, 22, 720, 320, solid=True)
        self.bed("Owner.Blacksmith", "铁匠铺·床铺", 576, -1810)
        forge = self.anchor("Interact.Forge", "铁匠铺·锻造炉", 135, -1540, "Owner.Blacksmith")
        stand = self.anchor("Interact.BlacksmithStand", "铁匠铺·学徒工位", -223, -1470, "Owner.Apprentice")
        with self.visuals(stand) as part:
            part("Oak", -226, -1600, 87, 192, 80, 14, solid=True)
            for dx in (-72, 72):
                part("Wood", -226+dx, -1600, 42, 20, 64, 84)
            for i in range(4):
                part("Iron", -273+i*31, -1600, 104, 26, 48, 17)
            # Quenching tub, iron bands and a rack behind the tools.
            part("Wood", -71, -1680, 37, 81, 81, 74, "Cylinder", solid=True)
            for z in (13, 65):
                part("Iron", -71, -1680, z, 84, 84, 7, "Cylinder")
            part("Indigo", -71, -1680, 74, 73, 73, 3, "Cylinder")
            for x in (-307, -145):
                part("Wood", x, -1633, 130, 10, 10, 72)
            part("Bark", -226, -1634, 158, 182, 12, 16)
            for x in (-275, -226, -177):
                part("Oak", x, -1622, 137, 7, 7, 44)
                part("Iron", x, -1622, 158, 27, 11, 12)
        with self.visuals(forge) as part:
            part("Stone", 130, -1885, 29, 260, 230, 58, solid=True)
            for i in range(5):
                part("Slate", 130, -1980, 77+i*38, 260, 54, 37, solid=True)
                for dx in (-102, 102):
                    part("Stone", 130+dx, -1860, 77+i*38, 55, 186, 37, solid=True)
            part("Iron", 130, -1880, 260, 280, 260, 30)
            part("Stone", 130, -1920, 452, 137, 138, 370)
            part("Slate", 130, -1920, 642, 162, 160, 24)
            self.fire(forge, part, 130, -1790, 60, True)
            part("Wood", -15, -1545, 36, 94, 94, 72, "Cylinder", solid=True)
            for z, w, h in [(78, 90, 12), (96, 48, 24), (118, 122, 20)]:
                part("Iron", -15, -1545, z, w, 52, h)

    def tavern(self):
        self.section = "Tavern"
        self.hall(900, 0, 1130, 1520, "Roof", True)
        self.anchor("Interact.TavernDoor", "酒馆大门", 900, 0, slots=2)
        counter = self.anchor("Interact.TavernCounter", "酒馆·柜台", 1680, -150, "Owner.TavernKeeper")
        with self.visuals(counter) as part:
            part("Wood", 1805, -150, 52, 76, 493, 104, solid=True)
            part("Oak", 1805, -150, 111, 101, 512, 16)
            for y in (-340, -275, 14):
                part("Indigo", 1805, y, 138, 20, 20, 38, "Cylinder")
                part("Indigo", 1805, y, 164, 9, 9, 14, "Cylinder")
                part("Oak", 1805, y, 172, 8, 8, 3, "Cylinder")
            for y in (-215, -180, -145):
                part("Paver", 1780, y, 130, 17, 17, 22, "Cylinder")
                part("Iron", 1780, y, 139, 19, 19, 3, "Cylinder")
            part("Bark", 1910, -325, 53, 95, 95, 106, "Cylinder", solid=True)
            for z in (15, 87):
                part("Iron", 1910, -325, z, 99, 99, 9, "Cylinder")
        self.piece("Plaster", 1800, 269, 163, 460, 22, 326, solid=True)
        self.bed("Owner.TavernKeeper", "酒馆·老板床铺", 1790, 535, side=1)
        for i, (x, y) in enumerate(TAVERN_SEATS, 1):
            chair = self.anchor("Interact.TavernSeat", f"酒馆座位{i}", x, y, index=i-1)
            side = 1 if y > 0 else -1
            self.piece("Bark", x, y+side*133, 37, 38, 38, 74, "Cylinder", solid=True)
            self.piece("Oak", x, y+side*133, 79, 126, 126, 13, "Cylinder")
            self.piece("Lantern", x, y+side*133, 96, 17, 17, 23, "Cylinder")
            with self.visuals(chair) as part:
                # The table is separate. The complete chair is traversable by the seated capsule.
                part("Wood", x, y+side*18, 44, 57, 50, 8)
                part("Bark", x, y-side*11, 63, 56, 8, 68)
                for dx in (-22, 22):
                    for dy in (-19, 19):
                        part("Oak", x+dx, y+side*18+dy, 21, 7, 7, 38)
        for y in (-270, 270):
            self.piece("Iron", 1390, y, 470, 7, 7, 310)
            self.lamp(1390, y, 300, intensity=38.0, radius=760)
        self.light(1430, 0, 390, 85.0, 1150, .74)
        self.light(1680, -150, 250, 34.0, 650, .74)

    def outskirts(self):
        self.section = "EastCamp"
        camp = self.anchor("World.Camp.Bandit", "镇外强盗营地", *CAMP_POINT, slots=6)
        self.piece("CampDirt", 0, 3950, -.1, 1430, 1230, 2.4, "Cylinder")
        with self.visuals(camp) as part:
            self.fire(camp, part, 0, 4200, 23)
            part("Bark", 135, 4210, 127, 11, 11, 254, "Cylinder")
            part("Berry", 185, 4210, 202, 90, 5, 71)
            part("Iron", 135, 4210, 264, 18, 18, 22, "Cone")
        for side in (-1, 1):
            for slope in (-1, 1):
                self.piece("Indigo", side*450, 3890+slope*96, 118, 432, 314, 14, roll=49*slope)
                for tip in (-1, 1):
                    self.piece("Bark", side*450+tip*213, 3890+slope*96, 118, 16, 323, 20, roll=49*slope)
            self.piece("Wood", side*450, 3890, 239, 470, 20, 18, solid=False)
            self.piece("Bark", side*720, 4240, 180, 43, 40, 360, "Cylinder", pitch=side*9)
            self.piece("Wood", side*750, 4240, 259, 176, 22, 26, pitch=side*28)
            for i in range(7):
                self.piece("Slate" if i%2 else "Stone", side*(625+85*math.sin(i)), 3410+183*i,
                           46, 164, 118, 128+i*9, "Sphere", yaw=i*67, roll=23)
        self.section = "Avenues"
        for tag, name, points in [("World.PatrolPoint.Town", "环镇巡逻", PATROL),
                                  ("World.WalkPoint.Town", "黄昏散步", WALK)]:
            for i, (x, y) in enumerate(points):
                self.anchor(tag, f"{name}{i+1}", x, y, slots=4, index=i)
        self.anchor("World.RaidTarget.Town", "小镇中心广场", 0, 0, slots=6)
        for x in (-570, 576):
            for y in (-575, 575):
                self.piece("Stone", x, y, 22, 150, 150, 44, "Cylinder", solid=True)
                for i in range(8):
                    dx, dy = 48*math.sin(i*.785), 48*math.cos(i*.785)
                    self.piece("Leaf", x+dx, y+dy, 50, 50, 47, 48, "Sphere")
                    self.piece("Berry" if i%2 else "Lantern", x+dx, y+dy, 72, 25, 25, 22, "Sphere")
        for x, y in [(-300, -960), (335, -860), (278, 970), (-260, 1630), (290, 3030), (-785, 450)]:
            self.piece("Bark", x, y, 121, 22, 22, 242, "Cylinder")
            self.lamp(x, y, 265)
        for i, (x, y) in enumerate([(x, y) for x in (-2560, 2560) for y in range(-2350, 2550, 420)]
                                    + [(x, -2750) for x in range(-2000, 2400, 420)]
                                    + [(1650, 1560), (940, -1910), (1450, -1560), (-256, 2050)]):
            s = .86 + (i*17 % 7)/10
            self.piece("Bark", x, y, 146*s, 44*s, 44*s, 292*s, "Cylinder")
            for j, color in enumerate(("Pine", "Foliage", "Leaf")):
                w = s*(330-54*j)
                self.piece(color, x, y, s*(252+95*j), w, w, 268*s, "Cone")

    def finish(self):
        self.section = "Gameplay"
        settings = self.world.get_world_settings()
        settings.modify()
        settings.set_editor_property("default_game_mode", self.mode)
        require(settings.get_editor_property("default_game_mode") == self.mode, "GameMode override failed")
        spawners = [
            ("100001", "NPCSpawner_100001_老铁匠_雷恩", 135, -1540, 90),
            ("100002", "NPCSpawner_100002_铁匠学徒_小安", -223, -1470, 90),
            ("100003", "NPCSpawner_100003_居民_老陈", -920, -1420, 0),
            ("100004", "NPCSpawner_100004_居民_阿花", -980, 0, 0),
            ("100005", "NPCSpawner_100005_镇卫士兵_铁柱", 260, -180, 90),
            ("100006", "NPCSpawner_100006_酒馆老板_老周", 1680, -150, 180),
            ("100007", "NPCSpawner_100007_强盗头目_疤脸", CAMP_POINT[0] - 110, CAMP_POINT[1], -90),
            ("100008", "NPCSpawner_100008_强盗喽啰_黑牙", CAMP_POINT[0] + 110, CAMP_POINT[1], -90),
        ]
        # Scene choices belong to the marker. Never derive ownership from tags at runtime.
        homes = {"100001": "铁匠铺·床铺", "100002": "学徒屋·小安床铺", "100003": "居民屋A·老陈家",
                 "100004": "居民屋B·阿花家", "100006": "酒馆·老板床铺"}
        for npc_id, label, sx, sy, syaw in spawners:
            sp = self.spawn(unreal.TownNPCSpawner, (sx, sy, 4), yaw=syaw, label=label)
            sp.set_editor_property("NPCId", npc_id)
            if npc_id in homes:
                bindings = {"HomeBed": self.targets[homes[npc_id]].get_editor_property("InstanceId")}
                if npc_id == "100001":
                    bindings["WorkForge"] = self.targets["铁匠铺·锻造炉"].get_editor_property("InstanceId")
                sp.set_editor_property("BindingIds", bindings)
            sp.refresh_editor_marker()
        self.spawn(unreal.PlayerStart, (*START, 104), yaw=31, pitch=-10, label="Town_PlayerStart")
        if hasattr(unreal, "PostProcessVolume"):
            ppv = self.spawn(unreal.PostProcessVolume, (0, 0, 200), label="Town_ExposureVolume")
            ppv.set_editor_property("unbound", True)
            pps = ppv.get_editor_property("settings")
            pps.set_editor_property("override_auto_exposure_min_brightness", True)
            pps.set_editor_property("auto_exposure_min_brightness", 0.45)
            pps.set_editor_property("override_auto_exposure_max_brightness", True)
            pps.set_editor_property("auto_exposure_max_brightness", 1.8)
            pps.set_editor_property("override_auto_exposure_bias", True)
            pps.set_editor_property("auto_exposure_bias", 0.0)
            pps.set_editor_property("override_bloom_intensity", True)
            pps.set_editor_property("bloom_intensity", 0.15)
            ppv.set_editor_property("settings", pps)
        require(sum(isinstance(a, unreal.TownNPCSpawner) for a in self.actors.get_all_level_actors()) == len(spawners),
                f"Expected {len(spawners)} dedicated spawners")
        if not self.nav:
            self.nav.append(self.spawn(unreal.NavMeshBoundsVolume, (0, 900, 100), label="EcoForge_Nav"))
        volume = max(self.nav, key=lambda v: v.get_actor_bounds(False)[1].x)
        volume.modify()
        volume.set_actor_location_and_rotation(V(0, 900, 100), ROT(), False, True)
        center, extent = volume.get_actor_bounds(False)
        require(min(extent.x, extent.y, extent.z) > 0, "Navigation volume has no brush")
        scale = volume.get_actor_scale3d()
        volume.set_actor_scale3d(V(scale.x*3300/extent.x, scale.y*4300/extent.y, scale.z*490/extent.z))
        center, extent = volume.get_actor_bounds(False)
        require(extent.x-abs(center.x) >= 3000 and extent.y-abs(center.y-900) >= 4100
                and extent.z-abs(center.z) >= 250, "Navigation bounds incomplete")
        for act in self.actors.get_all_level_actors():
            if act.get_class().get_name() == "RecastNavMesh":
                act.modify()
                # UE resets per-instance size overrides from SupportedAgents on reload.
                unreal.log(f"[Town] Recast radius={act.get_editor_property('agent_radius')} "
                           f"height={act.get_editor_property('agent_height')}")
                if hasattr(unreal, "RuntimeGenerationType"):
                    act.set_editor_property("runtime_generation", unreal.RuntimeGenerationType.DYNAMIC_MODIFIERS_ONLY)
        unreal.SystemLibrary.execute_console_command(self.world, "BuildPaths")
        self.verify_tavern()
        # Isolate the new VisualParts blockers on all Recast routes. Ordinary walls and
        # furniture stay enabled for the full-size stand and tavern checks.
        self.route_ignore = [self.tavern_door] + [
            actor for actor in self.actors.get_all_level_actors() if isinstance(actor, unreal.StaticMeshActor)]
        self.checked_segments = set()
        for name, xy in {**self.stops, **self.stands}.items():
            require(not self.swept(xy, (xy[0], xy[1]+.1), []), f"Blocked stand: {name}")
        require(len(self.stops) == 28, f"Missing town anchors: {self.stops}")
        for a, xy in self.stops.items():
            for b, uv in self.stops.items():
                if a != b:
                    self.verify_route(a, xy, b, uv)
        for b, uv in self.stands.items():
            self.verify_route("PlayerStart", START, b, uv)
        unreal.log(f"[Town] Verified {len(self.stops)} destinations and {len(self.stands)} stand points")

    def swept(self, a, b, ignore):
        return unreal.SystemLibrary.capsule_trace_single(
            self.world, V(*a, 96), V(*b, 96), 40., 93., unreal.TraceTypeQuery.TRACE_TYPE_QUERY1,
            False, ignore, unreal.DrawDebugTrace.NONE, True) is not None

    def verify_tavern(self):
        # The Recast agent can be smaller than BP_TownNPC. Check the physical corridor too.
        counter = self.stops["酒馆·柜台"]
        inside = self.stops["酒馆大门"]
        outside = (700, 0)
        require(not self.swept(counter, inside, []), "Keeper blocked between counter and indoor door stand")
        require(self.swept(outside, inside, []), "Closed tavern door has no blocker")
        # Runtime disables only the leaf during opening and while open.
        for i, seat in enumerate(TAVERN_SEATS, 1):
            points = self.route("门外", outside, f"酒馆座位{i}", seat)
            for a, b in zip(points, points[1:]):
                require(not self.swept((a.x, a.y), (b.x, b.y), [self.tavern_door]),
                        f"NPC capsule blocked on route to seat {i}: {a} -> {b}")

    def verify_route(self, a, xy, b, uv):
        points = self.route(a, xy, b, uv)
        path = [xy, *((p.x, p.y) for p in points), uv]
        for start, end in zip(path, path[1:]):
            segment = tuple(sorted((start, end)))
            if start != end and segment not in self.checked_segments:
                require(not self.swept(start, end, self.route_ignore),
                        f"VisualParts blocked {a} -> {b}: {start} -> {end}")
                self.checked_segments.add(segment)

    def route(self, a, xy, b, uv):
        route = unreal.NavigationSystemV1.find_path_to_location_synchronously(
            self.world, V(*xy, 6), V(*uv, 6))
        require(route and route.is_valid() and not route.is_partial(), f"No complete route: {a} -> {b}")
        points = route.get_editor_property("path_points")
        require(points and math.hypot(points[-1].x-uv[0], points[-1].y-uv[1]) < 45,
                f"Unreachable endpoint: {b}")
        return points


def main():
    levels, world = open_level()
    scene = Town(world)
    with unreal.ScopedEditorTransaction("EcoForge Town v4"):
        scene.clear()
        scene.ground()
        scene.smithy()
        scene.tavern()
        scene.homes()
        scene.outskirts()
        scene.finish()
    require(levels.save_current_level(), f"Could not save {SHOWCASE}")
    require(unreal.TownCatalogBuilder.rebuild_object_catalog(), "Cannot save town object catalog")
    importer = runpy.run_path(str(PROJECT / "Tools/UE_Scripts/ue_import_town.py"))
    cleanup = importer["cleanup_legacy"]()
    unreal.log(f"[Town] Saved {SHOWCASE}, {scene.count} actors. Legacy cleanup: {cleanup}")


if __name__ == "__main__":
    main()
