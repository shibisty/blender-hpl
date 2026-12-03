"""HPL Bridge: the Blender viewport and render through the original renderers of Frictional Games' HPL engine
(a museum of versions).

Exhibits: HPL1 (Penumbra: Overture), HPL2 (Amnesia: The Dark Descent, Amnesia: A Machine for Pigs).
Protocol - doc/protocol.md, hosts - hosts/hpl1, hosts/hpl2.
"""
import bpy

from . import engine, i18n, prefs, props, ui


def register():
    i18n.register()
    bpy.utils.register_class(prefs.HPB_Preferences)
    props.register()
    engine.register()
    ui.register()


def unregister():
    ui.unregister()
    engine.unregister()
    props.unregister()
    bpy.utils.unregister_class(prefs.HPB_Preferences)
    i18n.unregister()
