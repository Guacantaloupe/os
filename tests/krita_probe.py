"""Krita headless probe executed by kritarunner.

Usage:
    kritarunner -s krita_probe -f __main__ -- [--gl] [--export PATH]

The function receives the remaining command line as a list of strings.
"""


def _gl_probe():
    try:
        from PyQt6.QtGui import QOpenGLContext, QOffscreenSurface, QSurfaceFormat
    except Exception as exc:  # pragma: no cover - depends on Krita build
        print("KRITA_GL_IMPORT_FAIL", repr(exc), flush=True)
        return
    try:
        fmt = QSurfaceFormat()
        fmt.setDepthBufferSize(24)
        fmt.setStencilBufferSize(8)
        context = QOpenGLContext()
        context.setFormat(fmt)
        print("KRITA_GL_CREATE", context.create(), flush=True)
        surface = QOffscreenSurface()
        surface.setFormat(context.format())
        surface.create()
        print("KRITA_GL_SURFACE", surface.isValid(), flush=True)
        if not context.makeCurrent(surface):
            print("KRITA_GL_CURRENT FALSE", flush=True)
            return
        functions = None
        if hasattr(context, "functions"):
            functions = context.functions()
        else:
            try:
                from PyQt6.QtGui import QOpenGLFunctions
                functions = QOpenGLFunctions(context)
            except Exception as exc:  # pragma: no cover
                print("KRITA_GL_FUNCTIONS_FAIL", repr(exc), flush=True)
        values = {
            "VENDOR": 0x1F00,
            "RENDERER": 0x1F01,
            "VERSION": 0x1F02,
            "GLSL": 0x8B8C,
        }
        if functions is not None:
            for name, enum in values.items():
                value = functions.glGetString(enum)
                if isinstance(value, bytes):
                    value = value.decode("utf-8", "replace")
                print("KRITA_GL_%s %s" % (name, value), flush=True)
        else:
            import ctypes
            print("KRITA_GL_FUNCTIONS_NONE", flush=True)
            try:
                egl = ctypes.CDLL("libEGL.so.1")
                egl.eglGetProcAddress.restype = ctypes.c_void_p
                egl.eglGetProcAddress.argtypes = [ctypes.c_char_p]
                address = egl.eglGetProcAddress(b"glGetString")
                if not address:
                    raise RuntimeError("no glGetString via eglGetProcAddress")
                gl_get_string = ctypes.CFUNCTYPE(ctypes.c_char_p, ctypes.c_uint)(address)
                for name, enum in values.items():
                    value = gl_get_string(enum)
                    if isinstance(value, bytes):
                        value = value.decode("utf-8", "replace")
                    print("KRITA_GL_%s %s" % (name, value), flush=True)
            except Exception as exc:  # pragma: no cover
                print("KRITA_GL_CTYPES_FAIL", repr(exc), flush=True)
        context.doneCurrent()
    except Exception as exc:  # pragma: no cover - depends on Krita/Qt
        print("KRITA_GL_ERROR", repr(exc), flush=True)


def _export_probe(path):
    try:
        from krita import InfoObject, Krita
    except Exception as exc:  # pragma: no cover
        print("KRITA_EXPORT_IMPORT_FAIL", repr(exc), flush=True)
        return
    try:
        app = Krita.instance()
        print("KRITA_EXPORT_CREATE", flush=True)
        document = app.createDocument(640, 480, "Krita Probe", "RGBA",
                                      "U8", "", 72.0)
        if document is None:
            print("KRITA_EXPORT_CREATE_FAIL", flush=True)
            return
        print("KRITA_EXPORT_DOCUMENT", flush=True)
        document.setBatchmode(True)
        document.refreshProjection()
        print("KRITA_EXPORT_REFRESHED", flush=True)
        info = InfoObject()
        info.setProperty("alpha", True)
        info.setProperty("compression", 6)
        print("KRITA_EXPORT_START", path, flush=True)
        ok = document.exportImage(path, info)
        print("KRITA_EXPORT", bool(ok), path, flush=True)
        document.close()
    except Exception as exc:  # pragma: no cover
        print("KRITA_EXPORT_ERROR", repr(exc), flush=True)


def __main__(args):
    try:
        from krita import Krita
        app = Krita.instance()
        print("KRITA_PROBE_VERSION", app.version(), flush=True)
    except Exception as exc:  # pragma: no cover
        print("KRITA_PROBE_IMPORT_FAIL", repr(exc), flush=True)
        return
    if "--gl" in args:
        _gl_probe()
    if "--export" in args:
        index = args.index("--export")
        if index + 1 < len(args):
            _export_probe(args[index + 1])
        else:
            print("KRITA_EXPORT_ERROR missing path", flush=True)
    print("KRITA_PROBE_DONE", flush=True)
