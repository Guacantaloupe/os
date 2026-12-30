"""Minimal PyQt6 surface probe for the OS Krita Qt runtime.

Executed by guest kritarunner:
    kritarunner -s krita_qt_surface_probe -f __main__ -- --mode all --hold-ms 60000

Modes:
  widget   - plain QWidget/raster window
  quick    - QQuickView (Qt Quick / QRhi) window
  glwidget - QWidget containing a QOpenGLWidget

The launcher opts into hardware Qt with QSG_RHI_BACKEND=opengl.  This script
does not change Krita's renderer configuration; it only exercises Qt surfaces.
Markers are prefixed KRITA_QT_PROBE_*.  Client grabs are offscreen/Qt-side
snapshots and are not screen acceptance; the compositor raw/dmabuf diagnostics
remain the authority.
"""

import os
import sys
import tempfile

from PyQt6.QtCore import QTimer, Qt, QUrl
from PyQt6.QtGui import QColor, QGuiApplication, QImage, QPainter, QSurfaceFormat
from PyQt6.QtWidgets import QApplication, QLabel, QVBoxLayout, QWidget

WINDOW_TITLES = {
    "widget": "KRITA_QT_TEST_WIDGET",
    "quick": "KRITA_QT_TEST_QUICK",
    "glwidget": "KRITA_QT_TEST_GLWIDGET",
}


def _parse_args(args):
    mode = "all"
    hold_ms = 60000
    if "--mode" in args:
        index = args.index("--mode")
        if index + 1 < len(args):
            mode = args[index + 1]
    if "--hold-ms" in args:
        index = args.index("--hold-ms")
        if index + 1 < len(args):
            hold_ms = max(100, int(args[index + 1]))
    return mode, hold_ms


def _nonblack(image):
    if image is None or image.isNull():
        return 0, 0
    image = image.convertToFormat(QImage.Format.Format_RGBA8888)
    width, height = image.width(), image.height()
    if width <= 0 or height <= 0:
        return 0, 0
    cols = rows = 16
    sampled = 0
    nonblack = 0
    for row in range(rows):
        y = min(height - 1, int((row + 0.5) * height / rows))
        for col in range(cols):
            x = min(width - 1, int((col + 0.5) * width / cols))
            color = image.pixelColor(x, y)
            sampled += 1
            if color.red() or color.green() or color.blue():
                nonblack += 1
    return nonblack, sampled


def _report_grab(name, image):
    nonblack, sampled = _nonblack(image)
    print("KRITA_QT_PROBE_GRAB %s nonblack=%d/%d" %
          (name, nonblack, sampled), flush=True)


def _make_widget():
    window = QWidget()
    window.setWindowTitle(WINDOW_TITLES["widget"])
    window.resize(480, 320)
    label = QLabel("KRITA_QT_TEST_WIDGET")
    label.setAlignment(Qt.AlignmentFlag.AlignCenter)
    label.setStyleSheet(
        "background-color: rgb(255, 80, 80); color: rgb(255, 255, 255);"
        " font-size: 28px;")
    layout = QVBoxLayout(window)
    layout.setContentsMargins(0, 0, 0, 0)
    layout.addWidget(label)
    window.show()
    return window, lambda: window.grab().toImage()


def _make_quick():
    from PyQt6.QtQuick import QQuickView

    path = os.path.join(tempfile.gettempdir(), "krita_qt_surface_probe.qml")
    with open(path, "w", encoding="utf-8") as handle:
        handle.write(
            "import QtQuick\n"
            "Rectangle {\n"
            "    width: 480; height: 320; color: '#40ff40'\n"
            "    Text { anchors.centerIn: parent; text: 'KRITA_QT_TEST_QUICK';"
            " color: '#000000'; font.pixelSize: 28 }\n"
            "}\n")
    view = QQuickView()
    view.setTitle(WINDOW_TITLES["quick"])
    view.setResizeMode(QQuickView.ResizeMode.SizeRootObjectToView)
    view.setSource(QUrl.fromLocalFile(path))
    errors = view.errors()
    if errors:
        print("KRITA_QT_PROBE_QML_ERRORS", errors, flush=True)
    view.resize(480, 320)
    view.show()
    return view, lambda: view.grabWindow()


def _make_glwidget():
    from PyQt6.QtOpenGLWidgets import QOpenGLWidget

    class ProbeGLWidget(QOpenGLWidget):
        def __init__(self):
            super().__init__()
            fmt = QSurfaceFormat()
            fmt.setVersion(3, 3)
            fmt.setProfile(QSurfaceFormat.OpenGLContextProfile.CompatibilityProfile)
            fmt.setDepthBufferSize(24)
            self.setFormat(fmt)
            self._requested = "3.3/CompatibilityProfile"
            self._painted = False

        def initializeGL(self):
            context = self.context()
            fmt = context.format() if context is not None else self.format()
            print("KRITA_QT_PROBE_GL_INIT requested=%s actual=%d.%d/%s" %
                  (self._requested, fmt.majorVersion(), fmt.minorVersion(),
                   fmt.profile()), flush=True)

        def paintGL(self):
            painter = QPainter(self)
            painter.fillRect(self.rect(), QColor(64, 64, 255))
            painter.end()
            if not self._painted:
                print("KRITA_QT_PROBE_GL_PAINT", flush=True)
                self._painted = True

    window = QWidget()
    window.setWindowTitle(WINDOW_TITLES["glwidget"])
    window.resize(480, 320)
    glwidget = ProbeGLWidget()
    layout = QVBoxLayout(window)
    layout.setContentsMargins(0, 0, 0, 0)
    layout.addWidget(glwidget)
    window.show()
    return window, lambda: glwidget.grabFramebuffer()


FACTORIES = {
    "widget": _make_widget,
    "quick": _make_quick,
    "glwidget": _make_glwidget,
}


def __main__(args):
    mode, hold_ms = _parse_args(args)
    modes = ["widget", "quick", "glwidget"] if mode == "all" else [mode]
    for name in modes:
        if name not in FACTORIES:
            print("KRITA_QT_PROBE_BAD_MODE", name, flush=True)
            print("KRITA_QT_PROBE_DONE", flush=True)
            os._exit(2)

    app = QApplication.instance()
    if app is None:
        app = QApplication(sys.argv)
    print("KRITA_QT_PROBE_APP", type(app).__name__,
          QGuiApplication.platformName(), flush=True)
    print("KRITA_QT_PROBE_OPT", "QSG_RHI_BACKEND=%s" %
          os.environ.get("QSG_RHI_BACKEND", ""),
          "QT_QUICK_BACKEND=%s" % os.environ.get("QT_QUICK_BACKEND", ""),
          "QT_OPENGL=%s" % os.environ.get("QT_OPENGL", ""), flush=True)
    print("KRITA_QT_PROBE_MODES", ",".join(modes), "hold_ms=%d" % hold_ms,
          flush=True)

    state = {"index": -1, "current": None, "grab": None, "name": None}

    def advance():
        if state["current"] is not None:
            name = state["name"]
            try:
                _report_grab(name, state["grab"]())
            except Exception as exc:
                print("KRITA_QT_PROBE_GRAB_ERROR %s %r" % (name, exc),
                      flush=True)
            try:
                state["current"].close()
            except Exception as exc:
                print("KRITA_QT_PROBE_CLOSE_ERROR %s %r" % (name, exc),
                      flush=True)
            state["current"].deleteLater()
            state["current"] = None
            state["grab"] = None
            state["name"] = None

        state["index"] += 1
        if state["index"] >= len(modes):
            print("KRITA_QT_PROBE_DONE", flush=True)
            app.quit()
            return

        name = modes[state["index"]]
        print("KRITA_QT_PROBE_MODE_START", name,
              "title=" + WINDOW_TITLES[name], flush=True)
        try:
            current, grab = FACTORIES[name]()
        except Exception as exc:
            print("KRITA_QT_PROBE_MODE_ERROR %s %r" % (name, exc), flush=True)
            QTimer.singleShot(100, advance)
            return
        state["current"] = current
        state["grab"] = grab
        state["name"] = name
        print("KRITA_QT_PROBE_WINDOW", name,
              "title=" + WINDOW_TITLES[name], flush=True)
        QTimer.singleShot(hold_ms, advance)

    advance()
    result = app.exec()
    print("KRITA_QT_PROBE_EVENT_LOOP_DONE", result, flush=True)
    os._exit(0)
