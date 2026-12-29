"""Optional Krita GUI probe injected as Python's sitecustomize module.

Krita initializes its embedded Python interpreter and therefore imports this
module when it is present on PYTHONPATH.  It does nothing unless
KRITA_GUI_PROBE=1.  When enabled, a polling Qt timer reports visible top-level
windows and the Krita active window's QWindow.  It keeps the window alive for
two minutes after it first becomes active so the host can capture QMP
screenshots, then requests a clean quit.
"""

import os

if os.environ.get("KRITA_GUI_PROBE") == "1":
    try:
        with open("/proc/self/maps", "r", encoding="utf-8",
                  errors="replace") as maps:
            for line in maps:
                line = line.strip()
                if ".so" in line or "krita" in line:
                    print("KRITA_GUI_MAP", line, flush=True)
    except Exception as exc:  # pragma: no cover
        print("KRITA_GUI_MAP_ERROR", repr(exc), flush=True)
    try:
        import time

        from PyQt6.QtCore import QTimer
        from PyQt6.QtWidgets import QApplication

        state = {"last_signature": None, "last_report": 0.0,
                 "active_since": None, "quit_requested": False}

        def _snapshot():
            app = QApplication.instance()
            visible = []
            lines = []
            if app is not None:
                visible = [w for w in app.topLevelWidgets()
                           if w.isVisible()]
            lines.append("KRITA_GUI_QAPP %s" % bool(app))
            lines.append("KRITA_GUI_VISIBLE_COUNT %d" % len(visible))
            for widget in visible[:20]:
                lines.append("KRITA_GUI_VISIBLE %s %r %d %d" % (
                    widget.objectName(), widget.windowTitle(),
                    widget.width(), widget.height()))
            active = False
            try:
                from krita import Krita
                interface = Krita.instance()
                lines.append("KRITA_GUI_VERSION %s" % interface.version())
                window = interface.activeWindow()
                active = window is not None
                lines.append("KRITA_GUI_ACTIVE %s" % active)
                if window is not None:
                    view = window.activeView()
                    lines.append("KRITA_GUI_VIEW %s" % bool(view))
                    if view is not None and view.document() is not None:
                        document = view.document()
                        lines.append("KRITA_GUI_DOCUMENT %r %d %d" % (
                            document.name(), document.width(),
                            document.height()))
                    qwindow = window.qwindow()
                    if qwindow is not None:
                        if hasattr(qwindow, "title"):
                            title = qwindow.title()
                        elif hasattr(qwindow, "windowTitle"):
                            title = qwindow.windowTitle()
                        else:
                            title = ""
                        lines.append("KRITA_GUI_MAINWINDOW %s %r %d %d %s" % (
                            type(qwindow).__name__, title, qwindow.width(),
                            qwindow.height(), qwindow.isVisible()))
            except Exception as exc:  # pragma: no cover
                lines.append("KRITA_GUI_KRITA_ERROR %r" % exc)
            return lines, len(visible) > 0, active

        def _report():
            try:
                lines, visible, active = _snapshot()
                signature = "\n".join(lines)
                now = time.monotonic()
                changed = signature != state["last_signature"]
                if changed or now - state["last_report"] >= 60.0:
                    for line in lines:
                        print(line, flush=True)
                    state["last_signature"] = signature
                    state["last_report"] = now
                if active:
                    if state["active_since"] is None:
                        state["active_since"] = now
                        print("KRITA_GUI_WINDOW_SEEN", flush=True)
                    if (not state["quit_requested"] and
                            now - state["active_since"] >= 120.0):
                        state["quit_requested"] = True
                        print("KRITA_GUI_CLEAN_QUIT_REQUEST", flush=True)
                        QTimer.singleShot(1500, QApplication.quit)
                        return
            except Exception as exc:  # pragma: no cover
                print("KRITA_GUI_REPORT_ERROR", repr(exc), flush=True)
            if not state["quit_requested"]:
                QTimer.singleShot(5000, _report)

        QTimer.singleShot(5000, _report)
        print("KRITA_GUI_SITECUSTOMIZE armed", flush=True)
    except Exception as exc:  # pragma: no cover
        print("KRITA_GUI_SITECUSTOMIZE_ERROR", repr(exc), flush=True)
