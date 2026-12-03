"""Scene settings: museum exhibit (engine), map, renderer options, frame settings."""
import bpy
from bpy.props import BoolProperty, EnumProperty, FloatProperty, FloatVectorProperty, IntProperty, PointerProperty, \
    StringProperty

# lists from the host (hello reply) for the pick menus
_cache = {"levels": []}


def set_host_lists(info):
    _cache["levels"] = list(info.get("levels", []))


def _on_change(self, context):
    from . import engine
    engine.on_settings_changed(context)


class HPB_SceneSettings(bpy.types.PropertyGroup):
    profile: EnumProperty(
        name="Engine",
        items=[("hpl1", "HPL1 (Penumbra)", "Penumbra: Overture, 2007: forward renderer, stencil shadows, Cg"),
               ("hpl2-tdd", "HPL2 (Amnesia: TDD)", "Amnesia: The Dark Descent, 2010: deferred renderer, shadow maps, GLSL"),
               ("hpl2-amfp", "HPL2 (Amnesia: AMFP)", "Amnesia: A Machine for Pigs, 2013: the deferred renderer of HPL2, later revision")],
        default="hpl2-tdd", update=_on_change)
    stage: EnumProperty(
        name="Scene",
        items=[("SCENE", "Blender scene", "An empty world with the objects and lights of the Blender scene"),
               ("LEVEL", "Game map", "A map of the game (e.g. maps/00_rainy_hall.map) plus the scene objects")],
        default="SCENE", update=_on_change)
    level: StringProperty(name="Map", description="Map file of the game, e.g. maps/00_rainy_hall.map", update=_on_change)

    # renderer options: shadow quality and parallax are fixed when the renderer starts (changing them restarts the host),
    # the others switch per frame
    ssao: BoolProperty(name="SSAO", description="Screen-space ambient occlusion of HPL2 (on box/ambient lights)",
                       default=True, update=_on_change)
    edge_smooth: BoolProperty(name="Edge smooth", description="HPL2 edge smoothing (its anti-aliasing)",
                              default=True, update=_on_change)
    shadows: BoolProperty(name="Shadows", default=True, update=_on_change)
    shadow_quality: EnumProperty(name="Shadow quality", items=[("0", "Low", ""), ("1", "Medium", ""), ("2", "High", "")],
                                 default="2", update=_on_change)
    material_quality: EnumProperty(name="Shader quality",
                                   description="HPL1 material quality (Penumbra's ShaderQuality option)",
                                   items=[("0", "Very low", ""), ("1", "Low", ""), ("2", "Medium", ""), ("3", "High", ""),
                                          ("4", "Very high", "")],
                                   default="4", update=_on_change)
    parallax: BoolProperty(name="Parallax", description="Parallax mapping of materials with a height map",
                           default=True, update=_on_change)
    bloom: BoolProperty(name="Bloom", description="The game's bloom post effect", default=True, update=_on_change)
    reflection: BoolProperty(name="World reflection", description="Reflections of water and reflective materials",
                             default=True, update=_on_change)
    fog: BoolProperty(name="Fog from Mist", description="World Mist pass start/depth as HPL distance fog",
                      default=False, update=_on_change)

    background_from_world: BoolProperty(name="Background from World", default=True, update=_on_change)
    ambient_from_world: BoolProperty(name="Ambient from World", description="Ambient box light from the World colour",
                                     default=True, update=_on_change)
    ambient: FloatProperty(name="Ambient", description="Ambient amount relative to the World colour",
                           default=0.3, min=0.0, max=4.0, update=_on_change)
    ambient_color: FloatVectorProperty(name="Ambient colour", subtype="COLOR", size=3, default=(0.05, 0.05, 0.06),
                                       min=0.0, max=4.0, update=_on_change)

    viewport_scale: FloatProperty(name="Viewport scale", description="Engine frame resolution relative to the viewport",
                                  default=0.5, min=0.1, max=1.0, subtype="FACTOR", update=_on_change)
    settle_viewport: IntProperty(name="Frames (viewport)", default=1, min=1, max=60)
    settle_final: IntProperty(name="Frames (F12)", description="How many frames to render before the capture",
                              default=8, min=1, max=600)

    def start_options(self):
        """Options passed to the host at start (-hpb_<name> <value>)."""
        if self.profile == "hpl1":
            return {"material_quality": int(self.material_quality), "shadow_quality": int(self.shadow_quality)}
        return {"shadow_quality": int(self.shadow_quality), "parallax": int(self.parallax)}


def register():
    bpy.utils.register_class(HPB_SceneSettings)
    bpy.types.Scene.hpb = PointerProperty(type=HPB_SceneSettings)


def unregister():
    del bpy.types.Scene.hpb
    bpy.utils.unregister_class(HPB_SceneSettings)
