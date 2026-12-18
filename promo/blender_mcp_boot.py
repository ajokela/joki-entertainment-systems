"""Auto-loads BlenderMCP addon and starts the TCP server on localhost:9876."""
import importlib.util
import os
import sys
import bpy

ADDON_CANDIDATES = [
    os.path.expanduser("~/Library/Application Support/Blender/5.2/scripts/addons/blender_mcp_addon.py"),
    os.path.expanduser("~/Library/Application Support/Blender/5.1/scripts/addons/blender_mcp_addon.py"),
]

addon_path = next((p for p in ADDON_CANDIDATES if os.path.exists(p)), None)
if not addon_path:
    raise FileNotFoundError(f"Could not locate blender_mcp_addon.py in {ADDON_CANDIDATES}")

spec = importlib.util.spec_from_file_location("blender_mcp_addon", addon_path)
mod = importlib.util.module_from_spec(spec)
sys.modules["blender_mcp_addon"] = mod
spec.loader.exec_module(mod)

try:
    mod.register()
except Exception as exc:
    print(f"[blender_mcp_boot] register note: {exc}", flush=True)


def _autostart():
    try:
        scene = bpy.context.scene
        if not getattr(scene, "blendermcp_server_running", False):
            if not getattr(bpy.types, "blendermcp_server", None):
                bpy.types.blendermcp_server = mod.BlenderMCPServer(port=9876)
            bpy.types.blendermcp_server.start()
            scene.blendermcp_server_running = True
            print("[blender_mcp_boot] BlenderMCP server auto-started on localhost:9876", flush=True)
    except Exception as exc:
        print(f"[blender_mcp_boot] autostart failed: {exc}", flush=True)
    return None


bpy.app.timers.register(_autostart, first_interval=0.5)
