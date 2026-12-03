"""The "HPL" panel in the Render tab and the host operators."""
import math
import os

import bpy

from . import engine, i18n, prefs, props
from .session import EXHIBITS, Session


def local_maps(context):
    """Maps of the game folder (when the host is not running): maps/**/*.map."""
    root = prefs.get(context).game_for(context.scene.hpb.profile)
    out = []
    base = os.path.join(root, "maps") if root else ""
    if base and os.path.isdir(base):
        for d, _, files in os.walk(base):
            for f in files:
                if f.lower().endswith(".map"):
                    out.append(os.path.relpath(os.path.join(d, f), root).replace("\\", "/"))
    return sorted(out)


class HPB_OT_start(bpy.types.Operator):
    bl_idname = "hpb.start"
    bl_label = "Start host"
    bl_description = "Start the engine of the selected exhibit and load the map"

    def execute(self, context):
        try:
            engine.session(context)
        except Exception as e:      # noqa: BLE001
            self.report({"ERROR"}, i18n.err(e))
            return {"CANCELLED"}
        return {"FINISHED"}


class HPB_OT_stop(bpy.types.Operator):
    bl_idname = "hpb.stop"
    bl_label = "Stop"
    bl_description = "Close the engine host"

    def execute(self, context):
        engine.stop_session()
        return {"FINISHED"}


class HPB_OT_restart(bpy.types.Operator):
    bl_idname = "hpb.restart"
    bl_label = "Restart"
    bl_description = "Restart the engine host"

    def execute(self, context):
        engine.stop_session()
        try:
            engine.session(context)
        except Exception as e:      # noqa: BLE001
            self.report({"ERROR"}, i18n.err(e))
            return {"CANCELLED"}
        return {"FINISHED"}


class HPB_OT_color_standard(bpy.types.Operator):
    bl_idname = "hpb.color_standard"
    bl_label = "Game colors"
    bl_description = "View Transform Standard, Look None, exposure 0, gamma 1: the screen shows exactly the engine's pixels"

    def execute(self, context):
        vs = context.scene.view_settings
        vs.view_transform = "Standard"
        vs.look = "None"
        vs.exposure = 0.0
        vs.gamma = 1.0
        return {"FINISHED"}


class HPB_OT_camera_to_level(bpy.types.Operator):
    bl_idname = "hpb.camera_to_level"
    bl_label = "Camera above map"
    bl_description = "Place the scene camera above the middle of the loaded map, looking down at 35°"

    def execute(self, context):
        sess = engine.current_session()
        if sess is None or sess.state != Session.READY:
            self.report({"ERROR"}, i18n.tr("Host not ready: press Start host and wait for the map to load"))
            return {"CANCELLED"}
        try:
            b = sess.call("status").get("bbox")
        except Exception as e:      # noqa: BLE001
            self.report({"ERROR"}, i18n.err(e))
            return {"CANCELLED"}
        if not b:
            self.report({"ERROR"}, i18n.tr("The host did not send the map bounds"))
            return {"CANCELLED"}
        # HPL (x, y up, z) -> Blender (x, -z, y up)
        cx, cy = (b[0] + b[3]) / 2, -(b[2] + b[5]) / 2
        top = b[4]
        scene = context.scene
        cam = scene.camera
        if cam is None:
            data = bpy.data.cameras.new("HPL Camera")
            cam = bpy.data.objects.new("HPL Camera", data)
            scene.collection.objects.link(cam)
            scene.camera = cam
        size = max(b[3] - b[0], b[5] - b[2], 1.0)
        cam.location = (cx, cy - size * 0.8, top + size * 0.3)
        cam.rotation_mode = "XYZ"
        cam.rotation_euler = (math.radians(55.0), 0.0, 0.0)
        cam.data.clip_start = 0.05
        cam.data.clip_end = max(200.0, size * 3)
        self.report({"INFO"}, i18n.tr("Map: X %.0f…%.0f, Y %.0f…%.0f, height %.0f…%.0f",
                                      b[0], b[3], -b[5], -b[2], b[1], b[4]))
        return {"FINISHED"}


class HPB_OT_pick(bpy.types.Operator):
    """Pick a map from the list sent by the host"""
    bl_idname = "hpb.pick"
    bl_label = "Pick"
    bl_property = "item"

    def _items(self, context):
        names = props._cache["levels"] or local_maps(context)
        return [(n, n, "") for n in names] or [("", "(host not running, no maps found)", "")]

    item: bpy.props.EnumProperty(items=_items)

    def execute(self, context):
        if self.item:
            context.scene.hpb.level = self.item
        return {"FINISHED"}

    def invoke(self, context, event):
        context.window_manager.invoke_search_popup(self)
        return {"RUNNING_MODAL"}


class HPB_PT_render(bpy.types.Panel):
    bl_label = "HPL"
    bl_space_type = "PROPERTIES"
    bl_region_type = "WINDOW"
    bl_context = "render"
    COMPAT_ENGINES = {engine.ENGINE_ID}

    @classmethod
    def poll(cls, context):
        return context.engine in cls.COMPAT_ENGINES

    def draw(self, context):
        s = context.scene.hpb
        lay = self.layout
        lay.use_property_split = True
        lay.use_property_decorate = False

        col = lay.column()
        col.prop(s, "profile")
        col.prop(s, "stage")
        if s.stage == "LEVEL":
            row = col.row(align=True)
            row.prop(s, "level")
            row.operator("hpb.pick", text="", icon="VIEWZOOM")

        hpl2 = EXHIBITS[s.profile]["family"] == "hpl2"
        col = lay.column(heading="Renderer")
        col.prop(s, "shadows")
        if hpl2:
            col.prop(s, "shadow_quality")
            col.prop(s, "ssao")
            col.prop(s, "edge_smooth")
            col.prop(s, "reflection")
            col.prop(s, "parallax")
        else:
            col.prop(s, "material_quality")
        col.prop(s, "bloom")
        col.prop(s, "fog")

        col = lay.column(heading="World")
        col.prop(s, "background_from_world")
        col.prop(s, "ambient_from_world")
        if s.ambient_from_world:
            col.prop(s, "ambient")
        else:
            col.prop(s, "ambient_color")

        col = lay.column(heading="Frame")
        col.prop(s, "viewport_scale")
        col.prop(s, "settle_viewport")
        col.prop(s, "settle_final")
        vs = context.scene.view_settings
        if vs.view_transform != "Standard" or vs.look != "None" or vs.exposure != 0.0 or vs.gamma != 1.0:
            box = col.box()
            box.label(text="Colors differ from the game: the view transform is not Standard", icon="INFO")
            box.operator("hpb.color_standard", icon="COLOR")

        box = lay.box()
        box.label(text=i18n.tr("add-on %s", engine.ADDON_VERSION), translate=False)
        sess = engine.current_session()
        if sess is None:
            box.label(text="Host not running", icon="RADIOBUT_OFF")
            box.operator("hpb.start", icon="PLAY")
        else:
            icon = {"ready": "CHECKMARK", "error": "ERROR"}.get(sess.state, "TIME")
            box.label(text=i18n.session_text(sess), icon=icon, translate=False)
            if sess.info:
                box.label(text=i18n.tr("engine %s, renderer %s, map %s", sess.info.get("engine", "?"),
                                       sess.info.get("renderer", "?"), sess.loaded_level or "—"), translate=False)
            if s.stage == "LEVEL":
                box.operator("hpb.camera_to_level", icon="CAMERA_DATA")
            row = box.row(align=True)
            row.operator("hpb.restart", icon="FILE_REFRESH")
            row.operator("hpb.stop", icon="CANCEL")


class HPB_PT_material(bpy.types.Panel):
    bl_label = "HPL"
    bl_space_type = "PROPERTIES"
    bl_region_type = "WINDOW"
    bl_context = "material"
    COMPAT_ENGINES = {engine.ENGINE_ID}

    @classmethod
    def poll(cls, context):
        return context.engine in cls.COMPAT_ENGINES and context.material is not None

    def draw(self, context):
        mat = context.material
        lay = self.layout
        if "hpl_material" in mat:
            lay.prop(mat, '["hpl_material"]', text="Game material")
        else:
            lay.label(text="Made from Base Color and Normal of the Principled BSDF", icon="INFO")
            lay.operator("hpb.material_use_game", icon="ADD")


class HPB_OT_material_use_game(bpy.types.Operator):
    bl_idname = "hpb.material_use_game"
    bl_label = "Use a game material"
    bl_description = "Render this material with a .mat file of the game (custom property hpl_material)"

    def execute(self, context):
        context.material["hpl_material"] = "name.mat"
        return {"FINISHED"}


classes = (HPB_OT_start, HPB_OT_stop, HPB_OT_restart, HPB_OT_color_standard, HPB_OT_camera_to_level, HPB_OT_pick,
           HPB_OT_material_use_game, HPB_PT_render, HPB_PT_material)


def register():
    for c in classes:
        bpy.utils.register_class(c)


def unregister():
    for c in reversed(classes):
        bpy.utils.unregister_class(c)
