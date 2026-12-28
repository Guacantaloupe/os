import bpy
import gpu


def finish():
    try:
        gpu.init()
    except Exception as exc:
        print("BLENDER_GUI_GPU_INIT_ERROR", exc)
    print("BLENDER_GUI_BACKGROUND", bpy.app.background)
    print("BLENDER_GUI_WINDOWS", len(bpy.context.window_manager.windows))
    window = bpy.context.window
    if window is not None:
        print("BLENDER_GUI_WINDOW_SIZE", window.width, window.height)
        print("BLENDER_GUI_WORKSPACE", window.workspace.name)
    print("BLENDER_GPU_BACKEND", gpu.platform.backend_type_get())
    print("BLENDER_GPU_RENDERER", gpu.platform.renderer_get())
    print("BLENDER_GPU_VENDOR", gpu.platform.vendor_get())
    print("BLENDER_GPU_VERSION", gpu.platform.version_get())
    print("BLENDER_GPU_DEVICES", gpu.platform.devices_get())
    print("BLENDER_GUI_PROBE PASS")
    bpy.ops.wm.quit_blender()
    return None


print("BLENDER_GUI_PROBE start")
bpy.app.timers.register(finish, first_interval=1.0)
