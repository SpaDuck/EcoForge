"""Extend a saved Twinford map once with -AddFrostford. Default is read-only verification."""
from contextlib import contextmanager
from pathlib import Path
from datetime import datetime
import shutil
import sys

import unreal as u

sys.path.insert(0, str(Path(__file__).resolve().parent))
import ue_build_twinford as tf

V, require = tf.V, tf.require
X = -24800
NAME = "霜岚镇"
INN = "雪松酒馆"
FOLDER = tf.ROOT + "/Twinford/L_Twinford_Frost"
LD, NPC = FOLDER + "LD", FOLDER + "NPC"
editor = u.get_editor_subsystem(u.EditorActorSubsystem)
maps = u.EditorLoadingAndSavingUtils


def package(a):
    return a.get_level().get_outer().get_path_name().split(".")[0]


def create_stream(path):
    s = u.EditorLevelUtils.create_new_streaming_level(u.LevelStreamingDynamic, path, False)
    require(s and s.get_loaded_level(), path)
    s.set_editor_properties(dict(initially_loaded=False, initially_visible=False))
    u.EditorLevelUtils.make_level_current(s)
    return s


class Frost(tf.Twinford):
    @contextmanager
    def group(self, folder, title, x=0, y=0, pivot=(0,0), **palette):
        folder = "06_霜岚镇/" + folder.split("/",1)[-1]
        title = title.replace("松石镇", NAME)
        # Indigo roofs, ochre canvas and pale limestone identify the remote settlement.
        tints = dict(Copper="Indigo", Lagoon="Mustard", Field="Sage", Brick="Cherry",
                     Fern="Pine", Roof="Indigo", Path="Sand")
        tints.update({k:tints.get(v,v) for k,v in palette.items()})
        with super().group(folder,title,x+X,y,pivot,**tints):
            yield

    def island(self):
        p = self.piece
        with self.group("岛岸",NAME+" · 北湾",0,3650):
            p("Sage",0,1960,-115,7240,9360,230,solid=True)
            p("Sand",0,-2560,.3,7160,292,1.6,shadow=False)
            for sign in (-1,1):
                p("Stone",sign*1940,-2690,34,3330,60,74,solid=True)
                p("Pearl",sign*1940,-2690,78,3350,78,16)
                p("Ridge",sign*3575,1960,15,80,9310,170,solid=True)
                for j in range(19):
                    self.tree(sign*self.rng.uniform(3080,3450),-2370+480*j,self.rng.uniform(.95,1.8),True)
                    p("Peak",sign*3650,-2280+j*498,-152,927,1033,self.rng.uniform(790,1750),"Sphere")
                for j in range(9):
                    p("Iron",sign*(380+377*j),-2690,92,60,62,216)
                    p("Lantern",sign*(380+377*j),-2690,209,47,47,48)
                for j in range(10):
                    px = sign*(4170 + self.rng.uniform(0,950))
                    h = self.rng.uniform(2100,4190)
                    py = j*1190-1510
                    p("Peak",px,py,h*.5-345,3100,3530,h,"Cone",shadow=False)
                    p("Cloud",px,py,h*.897-345,680,770,h*.21,"Cone",shadow=False)
            p("Ridge",0,6560,44,7160,160,190,solid=True)
            for j in range(11):
                px = j*939-4680
                h=self.rng.uniform(2050,4260)
                p("Ridge",px,7750,h*.5-325,3550,3480,h,"Cone",shadow=False)
                p("Cloud",px,7750,h*.897-325,763,748,h*.21,"Cone",shadow=False)
            # Low arch frames the new arrival path, leaving the middle walkable.
            for s in (-1,1):
                p("Bark",230*s,-2560,217,53,54,434,solid=True)
                p("Gold",230*s,-2560,320,70,70,14)
                self.standard(s*421,-2375,"Mustard",90)
            p("Wood",0,-2560,434,650,70,57)
            self.roof(0,-2560,475,784,310,"Indigo",False)

    def residents(self):
        stream=create_stream(NPC)
        self.folder=tf.TOWN+"06_霜岚镇/NPC"
        # Reproduce the scout added to the authored Frost roster at the camp.
        self.regions[1].append(("100009","灰雀",X-50,7978,-90,{}))
        for key,title,x,y,yaw,slots in self.regions[1]:
            a=self.spawn(u.TownNPCSpawner,(x,y,14 if key=="100009" else 4),yaw,label=f"{NAME}_{key}_{title}")
            require(a.get_level()==stream.get_loaded_level(),"NPC level")
            a.set_editor_property("NPCId",key)
            if slots:
                a.set_editor_property("BindingIds",slots)
            a.refresh_editor_marker()
        actors=editor.get_all_level_actors()
        places = [a for a in actors if isinstance(a,u.TownArea) and package(a)==LD]
        root=next(a for a in places if "Area.Town" in tf.area_tags(a))
        for a in places:
            a.set_editor_property("enable_events",bool(tf.area_tags(a)&tf.EVENT_TAGS))
        for a in actors:
            if package(a) not in (NPC,LD) or not isinstance(a,(u.TownNPCSpawner,u.TownWorldObject)):
                continue
            if not tf.contains(root,a.get_actor_location()):
                b = u.TownEventBinding()
                b.mode = u.TownEventMode.MANUAL
                b.place_id = root.place_id
                a.set_editor_property("event_binding",b)


def make_passage():
    # Keep the original actor and component IDs. Shorten only the west railing, and
    # pull the noncolliding backdrop apart where it formerly closed the river valley.
    changed=0
    for actor in editor.get_all_level_actors():
        label=actor.get_actor_label()
        if "双塔廊灯" not in label and "群山 · 远景" not in label:
            continue
        actor.modify()
        for c in actor.get_components_by_class(u.InstancedStaticMeshComponent):
            c.modify()
            for i in range(c.get_instance_count()):
                tr=c.get_instance_transform(i,True)
                pos=tr.translation
                if "群山" in label and pos.x<-5000 and abs(pos.y)<tr.scale3d.y*50+715:
                    if pos.z>2200:
                        pos.y = -3703
                    else:
                        pos.y=(1 if pos.y>0 else -1)*(tr.scale3d.y*50+715)
                elif "廊灯" in label and abs(pos.x+280)<1 and abs(pos.y)<1:
                    if tr.scale3d.y>16:
                        size=tr.scale3d
                        size.y=6.9
                        tr.scale3d=size
                        pos.y=555
                    else:
                        pos.y=220
                elif "廊灯" in label and abs(pos.x+280)<1 and abs(pos.y)<205:
                    pos.y=240 if pos.y>0 else -240
                else:
                    continue
                tr.translation=pos
                require(c.update_instance_transform(i,tr,True,True,True),"Bridge instance")
                changed+=1
    require(changed>8,"Original bridge or hills missing")
    u.log(f"[Frost] Opened the west bridge, adjusted {changed} scenic pieces")


def approach(t):
    p=t.piece
    with tf.Twinford.group(t,"06_霜岚镇/西栈道","西渡 · 灯廊",0,0,(-12400,0)):
        # Permanent path and landing make the test independent of streaming speed.
        for z,w,h,key in [(60,24,19,"Bark"),(106,29,11,"Oak"),(36,32,75,"Stone")]:
            p(key,-280,-555,z,w,690,h,solid=key=="Stone")
        p("Stone",-12490,0,-62,24380,466,124,solid=True)
        p("Stone",X,0,-64,1030,940,128,solid=True)
        p("Stone",X,720,-62,466,624,124,solid=True)
        for j in range(441):
            x=-330-54.4*j
            p("Wood" if j%5 else "Oak",x,0,1,54,429,4)
        for j in range(17):
            p("Oak",X,-432+j*54,1,925,52,4)
        for s in (-1,1):
            p("Stone",-12300,223*s,44,23960,24,88,solid=True)
            p("Oak",-12300,223*s,94,23960,29,16)
            p("Bark",X+225*s,716,48,28,614,96,solid=True)
            p("Stone",X+379*s,442,45,283,29,90,solid=True)
            p("Bark",X+481*s,-441,101,49,49,202)
            p("Lantern",X+481*s,-441,219,44,44,50)
            for j in range(50):
                x=-380-j*486
                p("Bark",x,s*221,15,42,46,284)
                if j%2==0:
                    p("Lantern",x,s*221,181,39,40,57)
                    p("Iron",x,s*221,218,67,68,37,"Cone")
                if j%4==0:
                    p("Stone",x,s*228,-61,165,128,140,"Cylinder")
                    p("Wake",x,s*339,-89,332,49,2,"Sphere",shadow=False)
        p("Bark",X-487,0,45,30,900,90,solid=True)
        p("Bark",X,-455,45,972,28,90,solid=True)
        for s in (-1,1):
            p("Stone",X+500,s*356,46,28,239,92,solid=True)
        for x in (-1160,-10200,-13300,-16720,-22700):
            for s in (-1,1):
                p("Wood",x,219*s,244,62,56,488,solid=True)
                p("Gold",x,219*s,397,69,68,18)
                p("Lantern",x,s*145,353,36,38,66)
            p("Bark",x,0,455,86,665,52)
            p("Gold",x,0,403,52,149,53)
            p("Indigo",x,0,504,296,749,65)
            p("Gold",x,0,545,241,650,17)
        for j in range(220):
            x=t.rng.uniform(X+1200,-2070)
            y=t.rng.choice((1,-1))*t.rng.uniform(417,900)
            p("Wake" if j%4 else "Shoal",x,y,-88.5,t.rng.uniform(45,196),12,2,"Sphere",shadow=False)


def bounds(scene,name,x,y,w,d):
    volume=scene.spawn(u.NavMeshBoundsVolume,(x,y,130),label=name)
    size=volume.get_actor_bounds(False)[1]
    require(min(size.x,size.y,size.z)>0,"Missing navigation brush")
    volume.set_actor_scale3d(V(w*.5/size.x,d*.5/size.y,433/size.z))


def add():
    for path in (LD,NPC):
        require(not u.EditorAssetLibrary.does_asset_exist(path),"Already created "+path)
    backup=Path(u.Paths.project_saved_dir())/"Frost"/datetime.now().strftime("%Y%m%d_%H%M%S")
    backup.mkdir(parents=True)
    for path in (tf.MAP,tf.LD,tf.JADE_LD,*tf.LEVELS):
        source=Path(u.Paths.project_content_dir())/path.removeprefix("/Game/")
        shutil.copy2(source.with_suffix(".umap"),backup)
    u.log("[Frost] backup "+str(backup.resolve()))
    w=maps.load_map(tf.MAP)
    tf.select_root()
    require(not any(isinstance(a,u.TownStreamingZone) for a in editor.get_all_level_actors()),"Zone exists")
    t=Frost(w)
    t.rng.seed(1787)
    make_passage()
    approach(t)
    t.folder=tf.TOWN+"06_霜岚镇/流送"
    zone=t.spawn(u.TownStreamingZone,(X,tf.CENTRE,0),label="霜岚镇_距离流送")
    require(package(zone)==tf.MAP,"Zone must remain in persistent level")
    zone.set_editor_properties(dict(town_name=NAME,logic_level="None",scenery_level=LD,roster_level=NPC,
        enter_radius=11000,leave_radius=14500,landing=V(X,0,115),return_point=V(*tf.START)))
    cam=t.spawn(u.CameraActor,(X-3630,-430,3940),48,"09_霜岚镇",pitch=-35)
    cam.get_component_by_class(u.CameraComponent).set_field_of_view(82)
    require(u.TownScenery.set_view_bookmark(cam,9),"Bookmark 9")
    bounds(t,"导航_西渡灯廊",-12400,0,25500,1290)
    bounds(t,"导航_霜岚镇",X,4970,7530,11160)
    t.ld=create_stream(LD)
    t.island()
    t.town(1,NAME,INN)
    t.residents()
    levels=tf.select_root()
    u.log(f"[Frost] {t.instances} pieces, {len(t.objects)} objects, {len(t.regions[1])} spawners")
    require(u.TownScenery.build_paths(w),"Nav build")
    check_paths(t)
    require(levels.save_all_dirty_levels(),"Saving levels")
    require(u.TownCatalogBuilder.rebuild_object_catalog(),"Saving index")


def check_paths(t):
    t.route("Amber",tf.START[:2],"Frost", (X,tf.CENTRE))
    for a in t.objects:
        pos=a.get_actor_location()
        if a in t.doors:
            pos.x+=tf.base.DOOR_STAND_OFFSET
        t.route("Frost dock",(X,0),a.get_actor_label(),(pos.x,pos.y))
    u.log(f"[Frost] Whole crossing and {len(t.objects)} paths OK")


def verify():
    from ue_migrate_twinford import check_world
    w=maps.load_map(tf.MAP)
    check_world(w, catalogs="-maponly" not in u.SystemLibrary.get_command_line().lower().split())
    t=object.__new__(Frost)
    t.world=w
    t.objects=[a for a in editor.get_all_level_actors() if isinstance(a,u.TownWorldObject) and package(a)==LD]
    require(t.objects, "Frost LD is not loaded")
    t.doors=[a for a in t.objects if a.is_door]
    check_paths(t)


if __name__=="__main__":
    flags=u.SystemLibrary.get_command_line().lower().split()
    require("-run=pythonscript" in flags,"Use a dedicated commandlet")
    if "-addfrostford" in flags:
        add()
    verify()

