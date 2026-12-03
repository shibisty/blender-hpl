"""Add-on preferences: where the built hosts are (runtime folder of build.bat) and the game of each exhibit."""
import os

import bpy
from bpy.props import BoolProperty, EnumProperty, IntProperty, StringProperty

from . import i18n

ADDON_ID = __package__

GAME_PROPS = {"hpl1": "game_hpl1", "hpl2-tdd": "game_tdd", "hpl2-amfp": "game_amfp"}


class HPB_Preferences(bpy.types.AddonPreferences):
    bl_idname = ADDON_ID

    runtime_dir: StringProperty(
        name="Runtime folder",
        description="The runtime folder made by build.bat: <exhibit>\\bin\\hplBridge.exe and game_path.txt for each exhibit",
        subtype="DIR_PATH")
    game_hpl1: StringProperty(
        name="Penumbra: Overture",
        description="Game folder (with resources.cfg). Empty: the folder given to build.bat (game_path.txt of the exhibit)",
        subtype="DIR_PATH")
    game_tdd: StringProperty(
        name="Amnesia: The Dark Descent",
        description="Game folder (with resources.cfg). Empty: the folder given to build.bat (game_path.txt of the exhibit)",
        subtype="DIR_PATH")
    game_amfp: StringProperty(
        name="Amnesia: A Machine for Pigs",
        description="Game folder (with resources.cfg). Empty: the folder given to build.bat (game_path.txt of the exhibit)",
        subtype="DIR_PATH")
    mode: EnumProperty(
        name="Host",
        items=[("launch", "Launch", "The add-on starts and closes the host itself"),
               ("attach", "Attach", "The host is already running (debugging, tools/fake_host.py)")],
        default="launch")
    port: IntProperty(name="Port", default=47011, min=1024, max=65535)
    screen_w: IntProperty(name="Max frame width", description="Host window: the renderer's buffers are made at this size; "
                          "larger F12 renders restart the host bigger", default=1920, min=320, max=8192)
    screen_h: IntProperty(name="Max frame height", default=1080, min=240, max=8192)
    show_window: BoolProperty(name="Show engine window", description="The -hpb_show switch, for debugging", default=False)
    extra_args: StringProperty(name="Extra arguments", description="Additional host command-line switches")

    def exhibit_dir(self, profile):
        rt = bpy.path.abspath(self.runtime_dir) if self.runtime_dir else ""
        return os.path.normpath(os.path.join(rt, profile)) if rt else ""

    def exe_for(self, profile):
        d = self.exhibit_dir(profile)
        return os.path.join(d, "bin", "hplBridge.exe") if d else ""

    def data_dir(self, profile):
        d = self.exhibit_dir(profile)
        return os.path.join(d, "hpb_scene") if d else ""

    def game_for(self, profile):
        own = getattr(self, GAME_PROPS.get(profile, ""), "")
        if own:
            path = os.path.normpath(bpy.path.abspath(own))
            # Steam keeps Penumbra itself in <install folder>\redist
            redist = os.path.join(path, "redist")
            if not os.path.isfile(os.path.join(path, "resources.cfg")) and os.path.isfile(os.path.join(redist, "resources.cfg")):
                return redist
            return path
        d = self.exhibit_dir(profile)
        if d:
            try:
                with open(os.path.join(d, "game_path.txt"), encoding="utf-8-sig") as f:
                    return f.read().strip()
            except OSError:
                pass
        return ""

    def draw(self, context):
        col = self.layout.column()
        col.prop(self, "runtime_dir")
        box = col.box()
        box.label(text="Games")
        for profile, prop in GAME_PROPS.items():
            box.prop(self, prop)
            if not getattr(self, prop):
                box.label(text=i18n.tr("Current: %s", self.game_for(profile) or "—"), translate=False)
        col.prop(self, "mode")
        col.prop(self, "port")
        row = col.row(align=True)
        row.prop(self, "screen_w")
        row.prop(self, "screen_h")
        col.prop(self, "show_window")
        col.prop(self, "extra_args")


def get(context=None):
    context = context or bpy.context
    return context.preferences.addons[ADDON_ID].preferences
