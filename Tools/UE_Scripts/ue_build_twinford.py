"""Create Twinford from an empty non-partitioned map in a dedicated UE Python commandlet.
Existing maps are never cleared. Each town owns an LD layer (including Places) and a roster.
"""
from collections import defaultdict
from contextlib import contextmanager
import math
from pathlib import Path
import random
import sys

import unreal as u

sys.path.insert(0, str(Path(__file__).resolve().parent))
import ue_build_town_level as base

V, R = u.Vector, u.Rotator
require = base.require
ROOT = "/Game/EcoForge/Maps"
MAP = ROOT + "/L_EcoForge_Twinford"
LEVELS = [ROOT + "/Twinford/L_Twinford_" + k + "NPC" for k in ("Amber", "Jade")]
LD = ROOT + "/Twinford/L_Twinford_LD"
JADE_LD = ROOT + "/Twinford/L_Twinford_JadeLD"
EVENT_TAGS = {"Area.Town", "Area.Town.Smithy", "Area.Town.Tavern"}
MATS = "/Game/EcoForge/Generated/Twinford"
NAMES = ("琥珀镇", "松石镇")
CENTRE = 3800
START = (-390, -3800, 103)
# Linear values. Warm harvest colours in the west, cooler lakeside tones in the east.
COLORS = dict(base.PALETTE,
    Brick=(.64,.13,.067), Scarlet=(.69,.059,.025), Gold=(.93,.48,.083),
    Mustard=(.76,.306,.038), Moss=(.28,.44,.078), Field=(.38,.54,.128),
    Fern=(.093,.312,.184), Sage=(.15,.42,.25), Copper=(.028,.264,.26),
    Lagoon=(.019,.136,.174), Ink=(.048,.089,.13), Cloud=(.93,.84,.61),
    Linen=(.84,.71,.48), River=(.035,.322,.39), Wake=(.21,.736,.74),
    Shoal=(.08,.465,.45), Sand=(.70,.48,.253), Pewter=(.33,.39,.406),
    Path=(.58,.348,.17), Clay=(.44,.206,.085), Pearl=(.72,.64,.50),
    Chestnut=(.214,.076,.035), Cherry=(.63,.038,.054), Bloom=(.93,.55,.37),
    Shadow=(.08,.115,.137), Ridge=(.09,.21,.204), Peak=(.17,.285,.302))
TOWN = "Twinford/"


def create_layer(path):
    stream = u.EditorLevelUtils.create_new_streaming_level(u.LevelStreamingAlwaysLoaded, path, False)
    require(stream and stream.get_loaded_level(), "No physical level " + path)
    u.EditorLevelUtils.make_level_current(stream)
    return stream


def select_root():
    levels = u.get_editor_subsystem(u.LevelEditorSubsystem)
    require(levels.set_current_level_by_name(MAP.rsplit("/", 1)[1]), "Root selection failed")
    return levels


def area_tags(area):
    return {str(tag.get_editor_property("TagName"))
            for tag in area.area_tags.get_editor_property("gameplay_tags")}


def contains(area, point):
    box = area.bounds_box
    local = box.get_world_transform().inverse_transform_location(point)
    half = box.get_unscaled_box_extent()
    return abs(local.x) <= half.x and abs(local.y) <= half.y and abs(local.z) <= half.z


def configure_events(actors):
    towns = {}
    for area in (a for a in actors if isinstance(a, u.TownArea)):
        tags = area_tags(area)
        area.set_editor_property("enable_events", bool(tags & EVENT_TAGS))
        if "Area.Town" in tags:
            towns[area.get_actor_location().y < 0] = area
    require(len(towns) == 2, "Missing Twinford town boundaries")
    for actor in actors:
        if isinstance(actor, (u.TownNPCSpawner, u.TownWorldObject)):
            point = actor.get_actor_location()
            town = towns[point.y < 0]
            binding = u.TownEventBinding()
            # The camps on both banks belong to the corresponding town, outside its bounds.
            if not contains(town, point):
                binding.mode = u.TownEventMode.MANUAL
                binding.place_id = town.place_id
            actor.set_editor_property("event_binding", binding)


def save_twinford():
    levels = select_root()
    configure_events(u.get_editor_subsystem(u.EditorActorSubsystem).get_all_level_actors())
    require(levels.save_all_dirty_levels(), "Level save failed")
    require(u.TownCatalogBuilder.rebuild_object_catalog(), "Catalog write failed")


def materials():
    assets, lib = u.EditorAssetLibrary, u.MaterialEditingLibrary
    tools = u.AssetToolsHelpers.get_asset_tools()
    package = MATS + "/M_RiverPaint"
    if not assets.does_asset_exist(package):
        master = tools.create_asset("M_RiverPaint", MATS, u.Material, u.MaterialFactoryNew())
        color = lib.create_material_expression(master, u.MaterialExpressionVectorParameter, -440, -200)
        color.set_editor_properties(dict(parameter_name="Tint", default_value=u.LinearColor(1,1,1,1)))
        glow = lib.create_material_expression(master, u.MaterialExpressionScalarParameter, -440, 0)
        glow.set_editor_properties(dict(parameter_name="Glow", default_value=.028))
        mul = lib.create_material_expression(master, u.MaterialExpressionMultiply, -190, -10)
        lib.connect_material_expressions(color, "", mul, "A")
        lib.connect_material_expressions(glow, "", mul, "B")
        rough = lib.create_material_expression(master, u.MaterialExpressionScalarParameter, -320, 200)
        rough.set_editor_properties(dict(parameter_name="Roughness", default_value=.82))
        for n, prop in [(color,"BASE_COLOR"),(rough,"ROUGHNESS"),(mul,"EMISSIVE_COLOR")]:
            require(lib.connect_material_property(n, "", getattr(u.MaterialProperty,"MP_"+prop)), prop)
        lib.set_material_usage(master,u.MaterialUsage.MATUSAGE_INSTANCED_STATIC_MESHES)
        lib.recompile_material(master)
        require(assets.save_loaded_asset(master,False), package)
    master = base.asset(package,u.Material)
    result = {}
    for key, rgb in COLORS.items():
        name = "MI_River_" + key
        p = MATS + "/" + name
        if not assets.does_asset_exist(p):
            m = tools.create_asset(name,MATS,u.MaterialInstanceConstant,u.MaterialInstanceConstantFactoryNew())
            lib.set_material_instance_parent(m,master)
            lib.set_material_instance_vector_parameter_value(m,"Tint",u.LinearColor(*rgb,1))
            require(abs(lib.get_material_instance_vector_parameter_value(m,"Tint").r-rgb[0])<.001,p)
            lib.set_material_instance_scalar_parameter_value(m,"Glow",dict(Ember=1.8,Lantern=1.1,Wake=.28).get(key,.032))
            lib.set_material_instance_scalar_parameter_value(m,"Roughness",.33 if key in ("River","Wake","Shoal","Iron") else .84)
            lib.update_material_instance(m)
            require(assets.save_loaded_asset(m,False),p)
        result[key] = base.asset(p,u.MaterialInstanceConstant)
    return result


class Twinford(base.Town):
    def __init__(self,w):
        self.world=w
        self.actors=u.get_editor_subsystem(u.EditorActorSubsystem)
        self.shapes={key:base.asset("/Engine/BasicShapes/"+key,u.StaticMesh)
                     for key in ("Cube","Cone","Sphere","Cylinder")}
        self.mats=materials()
        self.mode=base.blueprint("BP_EcoForgeGameMode")
        self.world.get_world_settings().set_editor_property("default_game_mode",self.mode)
        self.regions=[[],[]]
        self.objects=[]
        self.doors=[]
        self.groups=self.instances=self.count=0
        self.rng=random.Random(3847)
        self.offset=(0,0)
        self.folder=TOWN+"00_环境"
        self.title=""
        self.remap={}
        self.stands={}
        self.stops={}
        self.targets={}

    def spawn(self,cls,xyz,yaw=0,label=None,pitch=0,roll=0):
        x,y,z=xyz
        self.count+=1
        a=self.actors.spawn_actor_from_class(cls,V(x+self.offset[0],y+self.offset[1],z),R(yaw=yaw,pitch=pitch,roll=roll))
        require(a,"Spawn "+str(cls))
        a.set_actor_label(label or self.title+"_"+str(self.count))
        a.set_folder_path(self.folder)
        return a

    @contextmanager
    def group(self,folder,title,x=0,y=0,pivot=(0,0),**palette):
        self.offset=(x,y)
        self.folder=TOWN+folder
        self.remap=palette
        self.title=title
        self.targets,self.stops,self.stands={},{},{}
        self.parts=defaultdict(list)
        yield
        if self.parts:
            host=u.TownScenery.create_group(self.world,title,self.folder,V(x+pivot[0],y+pivot[1],0))
            for (shape,mat,solid,shadow),data in self.parts.items():
                require(u.TownScenery.add_pieces(host,self.shapes[shape],self.mats[mat],data,solid,shadow),title+mat)
                self.instances+=len(data)
            self.groups+=1
        self.offset=(0,0)
        self.remap={}

    def piece(self,key,x,y,z,w,d,h,shape="Cube",yaw=0,pitch=0,roll=0,solid=False,shadow=True):
        tf=u.Transform(location=V(x+self.offset[0],y+self.offset[1],z),rotation=R(yaw=yaw,pitch=pitch,roll=roll),
                       scale=V(w/100,d/100,h/100))
        self.parts[shape,self.remap.get(key,key),solid,shadow].append(tf)

    @contextmanager
    def visuals(self,actor):
        with super().visuals(actor) as attach:
            def part(key,x,y,*args,**kw):
                attach(self.remap.get(key,key),x+self.offset[0],y+self.offset[1],*args,**kw)
            yield part

    def anchor(self,tag,title,x,y,owner="",slots=1,index=0):
        a=super().anchor(tag,title,x,y,owner,slots,index)
        label=self.title+" · "+title.replace("酒馆·","").replace("铁匠铺·","").replace("酒馆座位","座位").replace("酒馆大门","大门")
        a.set_actor_label(label)
        a.set_editor_property("DisplayName",label)
        self.objects.append(a)
        if tag=="Interact.TavernDoor":
            self.doors.append(a)
        return a

    def area(self,name,tag,x,y,w,d):
        actor=self.spawn(u.TownArea,(x,y,155),label="范围_"+name)
        require(actor.get_level()==self.ld.get_loaded_level(),"Wrong place level")
        tags=u.GameplayTagContainer()
        require(tags.import_text(f'(GameplayTags=((TagName="{tag}")))'),tag)
        actor.set_editor_properties(dict(AreaTags=tags,PlaceName=name))
        actor.get_editor_property("BoundsBox").set_box_extent(V(w/2,d/2,600))
        return actor

    def marker(self,key,title,x,y,yaw=0,bed=None,forge=None):
        bindings={}
        for slot,target in (("HomeBed",bed),("WorkForge",forge)):
            if target:
                bindings[slot]=target.get_editor_property("InstanceId")
        self.regions[self.side].append((str(100000+key),title,x+self.offset[0],y+self.offset[1],yaw,bindings))

    def light_setup(self):
        sun=self.spawn(u.DirectionalLight,(0,-500,1800),yaw=-35,pitch=-52,label="日照")
        sc=sun.get_component_by_class(u.DirectionalLightComponent)
        sc.set_mobility(u.ComponentMobility.MOVABLE)
        sc.set_intensity(4.45)
        sc.set_light_color(u.LinearColor(1,.90,.73))
        sc.set_editor_properties(dict(atmosphere_sun_light=True,light_source_angle=2.5))
        sky=self.spawn(u.SkyLight,(0,0,1700),label="天光")
        c=sky.get_component_by_class(u.SkyLightComponent)
        c.set_mobility(u.ComponentMobility.MOVABLE)
        c.set_intensity(1.32)
        c.set_editor_property("real_time_capture",True)
        self.spawn(u.SkyAtmosphere,(0,0,0),label="天空")
        fog=self.spawn(u.ExponentialHeightFog,(0,0,0),label="远山薄雾")
        fc=fog.get_component_by_class(u.ExponentialHeightFogComponent)
        fc.set_editor_property("fog_density",.012)
        fc.set_editor_property("start_distance",4800)
        pp=self.spawn(u.PostProcessVolume,(0,0,-200),label="色调")
        pp.set_editor_property("unbound",True)
        ps=pp.get_editor_property("settings")
        for opt,value in dict(auto_exposure_min_brightness=.15,auto_exposure_max_brightness=1.65,
                              auto_exposure_bias=.05,bloom_intensity=.23,vignette_intensity=.19,
                              motion_blur_amount=0.0).items():
            ps.set_editor_property("override_"+opt,True)
            ps.set_editor_property(opt,value)
        pp.set_editor_property("settings",ps)
        for title,loc,pitch,yaw in [
            ("01_双渡河全景",(-9070,-510,9580),-46,3),
            ("02_琥珀镇双馆",(-1790,-4270,1710),-27,10),
            ("03_松石镇广场",(-1240,2630,850),-14,24),
            ("04_渡桥",(-1950,-1220,1020),-22,35),
            ("05_琥珀山寨",(-1090,-7050,840),-23,-48),
            ("06_广场街景",(-885,-3800,242),-4,0),
            ("07_铁匠铺",(-1720,-3035,203),-9,-88),
            ("08_红枫酒馆内",(1730,-5430,334),-22,127)]:
            if loc[1] > 0:
                u.EditorLevelUtils.make_level_current(self.jade)
            cam=self.spawn(u.CameraActor,loc,yaw,title,pitch)
            cam.get_component_by_class(u.CameraComponent).set_field_of_view(86 if title.startswith("06") else 78)
            require(u.TownScenery.set_view_bookmark(cam,int(title[:2])),title)
            if loc[1] > 0:
                u.EditorLevelUtils.make_level_current(self.ld)


    def tree(self,x,y,size,pine=False):
        p=self.piece
        p("Bark",x,y,118*size,35*size,34*size,238*size,'Cylinder',solid=True)
        if pine:
            for j,k in enumerate(("Pine","Fern","Sage")):
                dia=size*(308-65*j)
                p(k,x,y,(228+95*j)*size,dia,dia,274*size,"Cone")
        else:
            hues=("Gold","Scarlet","Mustard") if self.side==0 else ("Leaf","Moss","Sage")
            key=self.rng.choice(hues)
            for i,(dx,dy,dz,rad) in enumerate([(0,0,315,210),(68,35,244,158),(-67,19,251,176),(2,-66,236,179)]):
                p(key if i!=3 else hues[-1],x+dx*size,y+dy*size,dz*size,rad*size,rad*size,rad*1.07*size,"Sphere")
        for j in range(3):
            p("Fern" if pine else "Field",x+40*math.cos(j*2),y+50*math.sin(j*2),25,92,76,81,"Sphere")

    def standard(self,x,y,color,yaw=0):
        p=self.piece
        p("Stone",x,y,32,67,67,64,"Cylinder",solid=True)
        p("Wood",x,y,229,14,14,446,"Cylinder")
        p("Gold",x,y,465,32,32,47,"Cone")
        p("Oak",x,y,407,18,145,14,yaw=yaw)
        p(color,x,y,311,8,106,175,yaw=yaw)
        p("Gold",x,y,217,8,106,14,yaw=yaw)
        p("Cloud",x,y,315,12,48,48,roll=45,yaw=yaw)
        p(color,x,y,315,14,26,26,roll=45,yaw=yaw)

    def bridge_and_valley(self):
        p=self.piece
        with self.group("01_双渡河","水道 · 碧波"):
            p("River",0,0,-104,65000,65000,28,shadow=False)
            for i in range(300):
                x,y=self.rng.uniform(-7500,7800),self.rng.uniform(-870,870)
                p("Wake" if i%5==0 else "Shoal",x,y,-88.4,self.rng.uniform(16,124),self.rng.uniform(4,13),1.5,
                  "Sphere",yaw=self.rng.uniform(-4,4),shadow=False)
            for sign in (-1,1):
                for j in range(23):
                    p("Shoal",(j-11)*314,sign*(908+55*math.cos(j*2)),-89.4,690,364,4,"Sphere",shadow=False)
                for x in range(-3400,3501,145):
                    if abs(x)<340: continue
                    p("Stone" if x%3 else "Pewter",x,sign*(906+self.rng.uniform(-38,40)),-82,
                      self.rng.uniform(146,272),163,self.rng.uniform(78,161),"Sphere",yaw=x%61)
        with self.group("01_双渡河","渡桥 · 双塔廊灯"):
            p("Stone",0,0,-58,608,1930,116,solid=True)
            for j in range(-17,18):
                p("Oak" if j%4 else "Wood",0,j*54,1,551,52,4)
                for sign in (-1,1):
                    p("Iron",226*sign,j*54,4,8,8,2,"Cylinder")
            for sign in (-1,1):
                p("Bark",sign*280,0,60,24,1900,19)
                p("Oak",sign*280,0,106,29,1900,11)
                p("Stone",sign*280,0,36,32,1900,75,solid=True)
                for y in range(-900,901,180):
                    p("Bark",sign*280,y,56,40,40,126)
                    p("Gold",sign*280,y,119,46,46,12)
                    if y%450==0:
                        p("Lantern",sign*280,y,157,36,36,60)
                        p("Iron",sign*280,y,198,69,69,39,"Cone")
            for sign,hue in [(-1,"Scarlet"),(1,"Copper")]:
                y=sign*962
                for x in (-328,328):
                    p("Wood",x,y,205,54,59,421,solid=True)
                    p("Stone",x,y,56,81,79,110)
                    for z in (116,324):
                        p("Gold",x,y,z,61,69,14)
                p("Bark",0,y,373,751,75,49)
                p(hue,0,y,367,211,89,94)
                p("Lantern",0,y,368,48,94,48,pitch=45)
                self.roof(0,y,426,825,265,hue,False)
        for i,sign in enumerate((-1,1)):
            self.side=i
            if i:
                u.EditorLevelUtils.make_level_current(self.jade)
            with self.group("01_双渡河",NAMES[i]+" · 河岸",0,sign*5620):
                p("Field" if i==0 else "Sage",0,0,-115,7330,9360,230,solid=True)
                p("Sand",0,-sign*4520,.4,7300,310,1.6,shadow=False)
                for x in (-1,1):
                    p("Stone",x*1995,-sign*4658,29,3325,49,66,solid=True)
                    p("Pewter",x*1995,-sign*4658,66,3325,67,15)
                    for t in range(360,3500,262):
                        p("Slate",x*t,-sign*4658,74,64,66,149)
                        p("Pewter",x*t,-sign*4658,149,83,85,13)
                        if t%2==0 and t%3==0: p("Lantern",x*t,-sign*4658,173,28,28,41)
                for j in range(55):
                    x=self.rng.choice((-1,1))*self.rng.uniform(3100,3550)
                    y=self.rng.uniform(-4130,4390)
                    self.tree(x,y,self.rng.uniform(.75,1.75),i==1 or j%3==1)
                for x in range(-2800,2890,274):
                    self.tree(x,sign*(4270+self.rng.uniform(-90,90)),self.rng.uniform(.88,1.65),True)
                for x in (-1,1):
                    p("Ridge",x*3600,0,32,105,9230,176,solid=True)
                    for t in range(-4250,4400,418):
                        p("Ridge" if t%3 else "Peak",x*3630,t,-80,777,823,self.rng.uniform(454,1276),"Sphere")
                p("Ridge",0,sign*4520,71,7110,167,176,solid=True)
        u.EditorLevelUtils.make_level_current(self.ld)
        with self.group("01_双渡河","群山 · 远景"):
            # Keep distant hills outside the playable banks and the two bandit camps.
            for s in (-1,1):
                for b in (-1,1):
                    for j in range(16):
                        x=s*(4600+245*math.sin(j*1.36))
                        y=b*(1940+560*j)
                        p("Ridge" if j%3 else "Pine",x,y,-207,1940,2050,1125+496*math.cos(j*2),"Sphere",shadow=False)
                    for j in range(62):
                        x=s*(3880+201*math.sin(j*2.346))
                        y=b*(1280+141*j)
                        p(("Pine","Fern","Sage")[j%3],x,y,205,469,468,956+258*math.cos(j*1.42),"Cone",shadow=False)
            for j in range(55):
                a=j*math.tau/55
                x=math.cos(a)*self.rng.uniform(10900,14800)
                y=math.sin(a)*self.rng.uniform(17000,18200)
                h=self.rng.uniform(1900,4650)
                size=self.rng.uniform(3700,6100)
                p("Peak" if j%3 else "Ridge",x,y,h*.5-420,size,size,h,"Cone",shadow=False)
                if h>3400:
                    p("Cloud",x,y,h*.897-420,size*.213,size*.213,h*.207,"Cone",shadow=False)
                p("Ridge",x*.8,y*.82,-150,size*.89,size*.89,2000,"Sphere",shadow=False)
        with self.group("01_双渡河","渡口 · 帆船",1610,-253):
            p("Bark",0,0,-49,520,170,119,"Sphere")
            p("Oak",0,0,-23,465,138,91,"Sphere")
            p("Wood",0,0,180,14,14,390,"Cylinder")
            p("Oak",0,0,318,321,13,13)
            for j in range(13):
                p("Linen" if j%4 else "Scarlet",0,32*math.sin(j*math.pi/12),304-j*18,272-j*7,9,20)
            p("Gold",58,0,361,120,5,50)

    def windmill(self,folder,cx,cy,color):
        p=self.piece
        with self.group(folder,"风车 · "+NAMES[self.side],cx,cy):
            p("Stone",0,0,80,505,505,160,"Cylinder",solid=True)
            p("Plaster",0,0,413,429,429,588,"Cylinder",solid=True)
            p(color,0,0,834,585,585,321,"Cone")
            for z in (170,699):
                p("Wood",0,0,z,492,492,32,"Cylinder")
            p("Bark",-224,0,130,28,149,252)
            p("Gold",-240,0,131,6,112,192)
            p("Iron",-237,0,575,96,96,108,"Cylinder",pitch=90)
            p("Gold",-309,0,575,74,74,29,"Cylinder",pitch=90)
            for j in range(4):
                a=j*90+23
                c,s=math.cos(math.radians(a)),math.sin(math.radians(a))
                p("Wood",-292,211*c,575-211*s,19,422,19,roll=a)
                p("Linen",-292,267*c+46*s,575-267*s+46*c,10,281,82,roll=a)
                for n in range(132,421,46):
                    p("Oak",-302,n*c+45*s,575-n*s+45*c,11,9,94,roll=a)


    def inn(self,folder,y,name,color):
        p=self.piece
        with self.group(folder+"/"+name,name,0,y,(1465,0),Roof=color,Indigo=color,Plaster="Cloud",Wood="Chestnut"):
            self.tavern()
            self.area(name+"室内","Area.Indoor",1465,0,1130,1520)
            self.area(name,"Area.Town.Tavern",1450,0,1240,1590)
            self.marker(6,name+"·老周",1680,-150,180,self.targets["酒馆·老板床铺"])
            for side in (-1,1):
                p("Bark",1430,side*762,270,46,50,542)
                for z in (271,483):
                    p("Oak",1495,side*748,z,992,28,29)
                p("Chestnut",905,side*730,280,57,66,570)
                p("Chestnut",875,side*187,418,35,32,277)
                p("Oak",862,side*477,425,35,52,63)
                p("Wood",873,side*96,426,29,192,16,roll=side*44)
                # Striped canvas awnings and flower boxes over each ground-floor window.
                for j in range(10):
                    p(color if j%2==0 else "Linen",798,side*(209+j*56),255,192,56,11,pitch=13)
                    p(color if j%2==0 else "Linen",705,side*(209+j*56),221,12,55,29)
                for k in (320,612):
                    p("Wood",816,side*k,56,86,212,110,solid=True)
                    p("Fern",808,side*k,112,81,201,48,"Sphere")
                    for b in range(7):
                        p(("Cherry","Gold","Cloud")[b%3],795,side*(k-83+b*26),130+b%2*9,23,23,25,"Sphere")
                for dz in (326,587):
                    p("Wood",1440,side*769,dz-30,1161,23,32)
                p("Wood",871,side*395,703,35,888,26,roll=side*20.8)
            for q in range(7):
                p("Oak",869,-270+q*90,617,28,20,116)
            p("Gold",859,0,701,29,103,103,roll=45)
            p(color,842,0,701,21,62,62,roll=45)
            p("Stone",1760,572,805,133,142,359)
            p("Bark",1760,572,993,164,164,36)
            p("Stone",1760,572,1021,115,116,28)
            for side in (-1,1):
                for dx in (-291,34,373):
                    p("Wood",1450+dx,side*782,279,29,36,550)
                    p("Wood",1450+dx-168,side*782,423,378,31,27,pitch=34 if dx!=34 else -34)
                p("Lantern",741,side*165,285,38,34,59,"Cylinder")
                p("Bark",741,side*165,314,48,49,12)
                p("Bark",741,side*165,256,43,43,8)
            for i in range(12):
                p("Bark",872,(-1 if i<6 else 1)*(221+(i%6)*90),302,42,24,47)
            # Stock the wall shelves without adding collision along the service path.
            for i in range(3):
                p("Oak",1983,-179,166+i*89,62,532,12)
                for n in range(8):
                    dy=-391+n*59
                    p(("Moss","Brick","Gold","Copper")[(n+i)%4],1976,dy,194+i*89,27,29,46,"Cylinder")
                    p("Bark",1976,dy,223+i*89,14,14,15,"Cylinder")
            for j in range(6):
                for n in range(2):
                    px=1060+j*87
                    p("Oak",px,735,258+n*118,84,42,11)
                    p(("Copper","Brick","Moss")[(j+n)%3],px,719,293+n*118,32,28,58,"Cylinder")
                    p("Oak",px,719,329+n*118,17,17,17,"Cylinder")

    def town(self,which,name=None,inn_name=None):
        self.side=which
        sign=which*2-1
        yc=sign*CENTRE
        name=name or NAMES[which]
        folder=f"0{which+2}_"+name
        shade="Copper" if which else "Scarlet"
        p=self.piece
        with self.group(folder+"/广场",name,0,yc):
            self.area(name,"Area.Town",0,0,6010,5530)
            p("Path",0,sign*896,1,463,7516,2.2,shadow=False)
            p("Path",-1030,0,.2,2210,400,3,shadow=False)
            p("Path",-872,0,.9,363,3540,2.6,shadow=False)
            # Offset the radial inlays by millimetres to avoid coplanar surfaces.
            for i,(dia,key) in enumerate(((1290,"Slate"),(1244,"Sand"),(1202,"Paver"),(842,"Pearl"),
                                         (733,shade),(692,"Sand"),(625,"Slate"),(588,"Pearl"),(226,shade))):
                p(key,0,0,1.4+i*.18,dia,dia,2.6,"Cylinder",shadow=False)
            for j in range(8):
                angle=j*45
                a=math.radians(angle)
                p("Gold",139*math.cos(a),139*math.sin(a),4,253 if not j%2 else 158,19,1.6,yaw=angle)
                p("Cloud",379*math.cos(a),379*math.sin(a),4,51,51,1.8,yaw=angle+45)
            for dy in range(-2550,2821,119):
                for x in (-215,215):
                    if abs(dy)>610:
                        p("Paver" if dy%3 else "Sand",x,dy,2,38,111,5,yaw=self.rng.uniform(-3,3))
            self.anchor("World.RaidTarget.Town","集结广场",0,0,slots=6)
            self.marker(5,"铁柱",240,-150,90)
            for idx,(x,y) in enumerate(((390,-427),(409,428),(-443,423),(-437,-412))):
                self.anchor("World.WalkPoint.Town",f"散步点{idx+1}",x,y,index=idx)
            for idx,(x,y) in enumerate(((377,-1650),(530,-615),(510,640),(340,1570),(0,2260),
                                         (-710,1500),(-708,0),(-683,-1480),(0,-2240))):
                self.anchor("World.PatrolPoint.Town",f"巡逻点{idx+1}",x,y,index=idx)
            for side in (-1,1):
                p("Path",-1012,side*1420,.45,624,309,3.0)
                self.standard(side*326,sign*2430,shade,90)
                p("Bark",side*1610,sign*2545,74,2570,38,139,solid=True)
                for q in range(15):
                    p("Oak",side*(457+q*172),sign*2544,106,45,52,211)
                    p(shade,side*(457+q*172),sign*2544,216,53,54,38,"Cone")
            p("Oak",0,sign*2430,458,735,58,41)
            p("Bark",0,sign*2430,491,802,89,22)
            p("Gold",0,sign*2430,436,188,70,42)
            for j in range(11):
                p("Paver",0,sign*(2800+j*156),1,228,65,3.7,yaw=(j%2-.5)*13)
            for d in ((0,) if which else (-965,965)):
                p("Path",558,d,.43,675,307,3.15)
                for k in range(6):
                    p("Pearl",364+90*k,d,2.8,77,234,3.2)
        if which:
            self.inn(folder,yc,inn_name or "松针酒馆","Copper")
            self.windmill(folder+"/风车",1640,yc-1555,"Lagoon")
        else:
            self.inn(folder,yc-965,"红枫酒馆","Brick")
            self.inn(folder,yc+965,"金穗酒馆","Mustard")
        with self.group(folder+"/铁匠铺",name+"铁匠铺",-1715,yc+1710,(220,-1710),Slate="Ink"):
            self.smithy()
            self.area(name+"铁匠铺","Area.Town.Smithy",65,-1710,1910,1230)
            self.marker(1,"雷恩",135,-1540,90,self.targets["铁匠铺·床铺"],self.targets["铁匠铺·锻造炉"])
            self.bed("Owner.Apprentice","学徒铺位",-696,-1720)
            self.marker(2,"小安",-223,-1470,90,self.targets["学徒铺位"])
            self.roof(-633,-1800,306,420,791,"Slate",False)
            p("Wood",-819,-1800,145,25,700,290,solid=True)
            p("Oak",-764,-1420,147,36,36,293,solid=True)
            self.lamp(740,-1395,240,31)
            self.light(-12,-1224,238,33,607,.76)
        for j,dy in enumerate((-1450,1450)):
            tint=("Lagoon","Copper")[j] if which else ("Brick","Mustard")[j]
            title=name+("南舍" if not j else "北舍")
            with self.group(folder+"/民居",title,0,yc+dy,(-1680,0),Indigo=tint,Plaster="Linen"):
                self.hall(-1240,0,810,1080,tint)
                self.area(title+"室内","Area.Indoor",-1645,0,810,1080)
                p("Stone",-1725,376,324,93,105,604)
                p("Ink",-1725,376,636,114,123,37)
                self.lamp(-1190,187,211,13)
                self.light(-1560,0,239,39,680,.68)
                for n in range(1 if which else 2):
                    k=3+(n+j)%2
                    who="老陈" if k==3 else "阿花"
                    self.bed("Owner.ResidentA" if k==3 else "Owner.ResidentB",who+"床铺",-1710,n*392-192,side=2*n-1)
                    self.marker(k,title+"·"+who,-1090,n*275-132,0,self.targets[who+"床铺"])
                for side in (-1,1):
                    p("Oak",-1209,side*130,423,22,37,216)
                    p("Wood",-1218,side*244,462,20,550,32,roll=-side*21)
                    p("Fern",-1167,side*343,53,115,257,107,"Sphere")
                    for n in range(8):
                        p("Bloom" if n%3 else "Gold",-1141,side*(238+n*27),88+8*(n%2),29,27,32,"Sphere")
        outer=sign*4520
        with self.group("04_营地",name+"山寨",0,yc+outer,Indigo="Ink"):
            self.area(name+"营地","Area.BanditCamp",0,0,2200,1900)
            camp=self.anchor("World.Camp.Bandit","营火",0,0,slots=6)
            p("CampDirt",0,0,.2,2010,1600,3.5,"Cylinder")
            with self.visuals(camp) as part:
                self.fire(camp,part,0,sign*320,22)
            for s in (-1,1):
                self.marker(7 if s<0 else 8,"疤脸" if s<0 else "黑牙",s*145,0,-sign*90)
                for slope in (-1,1):
                    p("Indigo",s*520,slope*104,117,530,333,19,roll=49*slope)
                    p("Oak",s*520-245,slope*104,117,36,341,31,roll=49*slope)
                p("Wood",s*520,0,248,576,26,22)
                self.standard(s*310,sign*483,"Cherry")
                for t in range(8):
                    p("Slate" if t%3 else "Stone",s*(902+self.rng.uniform(-40,40)),(t-3)*157,44,249,185,209,"Sphere")
        with self.group(folder+"/园林",name+" · 林地",0,yc):
            for x,y in [(-730,-2205),(-846,2108),(-2419,-1304),(-2220,1465),
                        (940,2040),(1420,2140),(2304,-1823),(2265,1194),(2210,1590),(2390,-1260),
                        (2480,360),(2540,-420),(-2592,-1887),(-2567,50)]:
                self.tree(x,y,self.rng.uniform(.95,1.65),bool(which))
            for side in (-1,1):
                for j in range(8):
                    self.tree(side*self.rng.uniform(1425,2450),sign*self.rng.uniform(2980,5600),self.rng.uniform(1,1.73),True)
                for j in range(8):
                    self.tree(side*(593+294*j),-sign*self.rng.uniform(2340,2610),self.rng.uniform(.8,1.25),bool(which))
            for s in (-1,1):
                for j in range(7):
                    self.tree(s*(650+265*j),sign*(5300+198*math.sin(j*4.6)),1.2+.2*math.cos(j),True)
                for dy in (-1860,1850):
                    for j in range(9):
                        x=s*(333+j*51)
                        p("Moss" if which else "Fern",x,dy,24,91,74,74,"Sphere")
                        for b in range(4):
                            p(("Gold","Bloom","Cloud")[b%3],x+b*10-14,dy+26*math.sin(b*3+j),55+4*(b%2),20,21,21,"Sphere")
            for j in range(136):
                x=self.rng.choice((-1,1))*self.rng.uniform(2430,2900)
                y=self.rng.uniform(-2240,2230)
                p("Fern" if j%2 else "Moss",x,y,20,154,162,99,"Sphere")
                for b in range(5):
                    p(("Gold","Bloom","Cloud")[b%3],x+self.rng.uniform(-66,66),y+self.rng.uniform(-56,56),
                      self.rng.uniform(52,73),19,22,24,"Sphere")
        if not which:
            self.windmill(folder+"/风车",2575,yc,"Brick")
        else:
            self.market(folder,1470,yc+1480)

    def market(self,folder,x,y):
        p=self.piece
        with self.group(folder+"/集市","湖畔果市",x,y):
            for j in range(3):
                dy=(j-1)*403
                for dx in (-100,100):
                    for side in (-1,1):
                        p("Wood",dx,dy+side*163,121,17,17,242,solid=True)
                for i in range(8):
                    hue="Cloud" if i%2 else ("Gold","Copper","Cherry")[j]
                    p(hue,0,dy+(i-3.5)*46,246,316,46,12,pitch=10)
                    p(hue,-153,dy+(i-3.5)*46,201,14,46,47)
                p("Oak",-45,dy,47,137,337,94,solid=True)
                for t in range(3):
                    p("Bark",-45,dy+100*(t-1),99,112,93,22)
                    for k in range(12):
                        p(("Cherry","Gold","Moss")[t],-79+k%4*22,dy+(t-1)*100+(k//4-1)*22,120,26,26,29,"Sphere")


    def nav(self):
        self.folder=TOWN+"00_环境"
        volume=self.spawn(u.NavMeshBoundsVolume,(0,0,124),label="导航_双镇与渡桥")
        size=volume.get_actor_bounds(False)[1]
        require(min(size.x,size.y,size.z)>0,"Missing navigation brush")
        volume.set_actor_scale3d(V(3690/size.x,10390/size.y,418/size.z))
        require(u.TownScenery.build_paths(self.world),"No navigation mesh")
        for a in self.actors.get_all_level_actors():
            if isinstance(a,u.RecastNavMesh):
                u.log("[Twinford] Recast "+str(a))
        for obj in self.objects:
            pos=obj.get_actor_location()
            if obj in self.doors: pos.x+=base.DOOR_STAND_OFFSET
            self.route("出生点",START[:2],obj.get_actor_label(),(pos.x,pos.y))
        u.log(f"[Twinford] checked {len(self.objects)} routes")

    def populations(self):
        for i,path in enumerate(LEVELS):
            stream=create_layer(path)
            self.folder=TOWN+"05_NPC/"+NAMES[i]
            for key,title,x,y,yaw,slots in self.regions[i]:
                a=self.spawn(u.TownNPCSpawner,(x,y,4),yaw,label=f"{NAMES[i]}_{key}_{title}")
                require(a.get_level()==stream.get_loaded_level(),"Wrong NPC level")
                a.set_editor_property("NPCId",key)
                if slots:
                    a.set_editor_property("BindingIds",slots)
                a.refresh_editor_marker()
            u.log(f"[Twinford] {path} with {len(self.regions[i])} NPCs")


def main():
    require("-run=pythonscript" in u.SystemLibrary.get_command_line().lower(),
            "Run in a fresh Python commandlet, outside the interactive editor.")
    for name in [MAP, LD, JADE_LD, *LEVELS]:
        require(not u.EditorAssetLibrary.does_asset_exist(name),"Existing level, refusing to replace "+name)
    w=u.EditorLoadingAndSavingUtils.new_blank_map(False)
    require(w,"No editor world")
    scene=Twinford(w)
    scene.spawn(u.PlayerStart,START,label="出生点_琥珀双馆",pitch=-8)
    require(u.EditorLoadingAndSavingUtils.save_map(w,MAP),"Main map creation failed")
    scene.jade=create_layer(JADE_LD)
    scene.ld=create_layer(LD)
    scene.light_setup()
    scene.bridge_and_valley()
    scene.town(0)
    scene.ld=scene.jade
    u.EditorLevelUtils.make_level_current(scene.ld)
    scene.town(1)
    u.log(f"[Twinford] {scene.groups} groups, {scene.instances} instances, {len(scene.objects)} interactive targets")
    select_root()
    scene.nav()
    scene.populations()
    save_twinford()
    u.log("[Twinford] DONE "+MAP)


if __name__ == "__main__":
    main()

