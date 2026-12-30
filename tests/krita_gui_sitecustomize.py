"""Optional Krita GUI probe injected as Python's sitecustomize module.

Krita initializes its embedded Python interpreter and therefore imports this
module when it is present on PYTHONPATH.  It does nothing unless
KRITA_GUI_PROBE=1.  When enabled, a polling Qt timer reports visible top-level
windows and the Krita active window's QWindow.

The probe keeps the window alive for KRITA_GUI_HOLD_SECONDS (default 900)
after the Krita main window first becomes visible or active.  The earlier
120-second hold closed Krita while its GUI thread was still busy starting the
application (the window was mapped but its client area was still black).  This
version installs event filters on the Krita QMainWindow and its native QWindow
(resolved via QWidget.windowHandle(); Krita's window.qwindow() returns the
QMainWindow wrapper, not the QWindow) to count Paint/UpdateRequest/Expose
events.  QWidget.grab() is an offscreen widget-tree render and is reported only
as a content-tree check, never as screen acceptance.  The host compares it with
QMP frames and the native QWindow/exposure state.  The hold is
KRITA_GUI_HOLD_SECONDS (default 900); the host can stop the VM once a real
screen frame is confirmed, otherwise the probe requests a clean quit at the
hold deadline.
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

        from PyQt6.QtCore import (QEvent, QLoggingCategory, QObject, QTimer)
        from PyQt6.QtGui import QImage
        from PyQt6.QtWidgets import QApplication

        try:
            QLoggingCategory.setFilterRules(
                "qt.qpa.wayland=true\n"
                "qt.qpa.backingstore=true\n"
                "qt.rhi.general=true\n"
                "krita.opengl=true")
            print("KRITA_GUI_QT_LOGGING_ON", flush=True)
        except Exception as exc:  # pragma: no cover
            print("KRITA_GUI_QT_LOGGING_ERROR %r" % exc, flush=True)

        try:
            hold_seconds = float(
                os.environ.get("KRITA_GUI_HOLD_SECONDS", "900"))
        except (TypeError, ValueError):
            hold_seconds = 900.0
        if hold_seconds < 60.0:
            hold_seconds = 60.0

        state = {
            "last_signature": None,
            "last_report": 0.0,
            "active_since": None,
            "quit_requested": False,
            "hold_seconds": hold_seconds,
            "counts": {
                "widget": {"paint": 0, "update": 0,
                           "expose": 0, "show": 0},
                "window": {"paint": 0, "update": 0,
                           "expose": 0, "show": 0},
            },
            "filters": [],
            "main_widget": None,
            "main_qwindow": None,
            "widget_filter_installed": False,
            "window_filter_installed": False,
            "paint_seen": False,
            "update_seen": False,
            "expose_seen": False,
            "content_seen": False,
            "content_since": None,
            "last_diag": 0.0,
            "last_grab": 0.0,
            "last_max_ratio": 0.0,
            "grab_scope_printed": False,
        }

        class _EventCounter(QObject):
            def __init__(self, state, kind):
                super().__init__()
                self._state = state
                self._kind = kind

            def eventFilter(self, obj, event):
                try:
                    event_type = event.type()
                    counts = self._state["counts"][self._kind]
                    if event_type == QEvent.Type.Paint:
                        counts["paint"] += 1
                    elif event_type == QEvent.Type.UpdateRequest:
                        counts["update"] += 1
                    elif event_type == QEvent.Type.Expose:
                        counts["expose"] += 1
                    elif event_type == QEvent.Type.Show:
                        counts["show"] += 1
                except Exception:
                    pass
                return False

        def _install_filters(main_widget, qwindow):
            if main_widget is not None and \
                    not state["widget_filter_installed"]:
                filt = _EventCounter(state, "widget")
                main_widget.installEventFilter(filt)
                state["filters"].append(filt)
                state["main_widget"] = main_widget
                state["widget_filter_installed"] = True
                print("KRITA_GUI_FILTER widget", flush=True)
            if qwindow is not None and \
                    not state["window_filter_installed"]:
                filt = _EventCounter(state, "window")
                qwindow.installEventFilter(filt)
                state["filters"].append(filt)
                state["main_qwindow"] = qwindow
                state["window_filter_installed"] = True
                print("KRITA_GUI_FILTER window", flush=True)

        def _grab_metrics(widget):
            pixmap = widget.grab()
            image = pixmap.toImage().convertToFormat(
                QImage.Format.Format_ARGB32)
            if image.isNull():
                return None
            width = image.width()
            height = image.height()
            if width <= 0 or height <= 0:
                return None
            step_x = max(1, width // 64)
            step_y = max(1, height // 64)
            sampled = 0
            nonblack = 0
            max_sum = 0
            for y in range(0, height, step_y):
                for x in range(0, width, step_x):
                    pixel = image.pixel(x, y)
                    r = (pixel >> 16) & 0xFF
                    g = (pixel >> 8) & 0xFF
                    b = pixel & 0xFF
                    channel_sum = r + g + b
                    sampled += 1
                    if channel_sum > 24:
                        nonblack += 1
                    if channel_sum > max_sum:
                        max_sum = channel_sum
            if not sampled:
                return None
            return nonblack, sampled, max_sum, pixmap

        def _snapshot():
            app = QApplication.instance()
            visible = []
            lines = []
            main_widget = None
            krita_window = None
            qwindow = None
            if app is not None:
                visible = [w for w in app.topLevelWidgets()
                           if w.isVisible()]
            main_visible = any(
                widget.objectName().startswith("MainWindow")
                for widget in visible)
            for widget in visible:
                if widget.objectName().startswith("MainWindow"):
                    main_widget = widget
                    break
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
                    krita_window = window.qwindow()
                    if krita_window is not None:
                        if hasattr(krita_window, "title"):
                            title = krita_window.title()
                        elif hasattr(krita_window, "windowTitle"):
                            title = krita_window.windowTitle()
                        else:
                            title = ""
                        lines.append("KRITA_GUI_MAINWINDOW %s %r %d %d %s" % (
                            type(krita_window).__name__, title,
                            krita_window.width(), krita_window.height(),
                            krita_window.isVisible()))
                        # Krita's qwindow() returns the QMainWindow wrapper, not
                        # the native QWindow.  Only use it for the native
                        # window filter when it really is a QWindow.
                        if hasattr(krita_window, "isExposed"):
                            qwindow = krita_window
            except Exception as exc:  # pragma: no cover
                lines.append("KRITA_GUI_KRITA_ERROR %r" % exc)
            if qwindow is None and main_widget is not None:
                try:
                    qwindow = main_widget.windowHandle()
                except Exception:
                    qwindow = None
            if qwindow is not None:
                try:
                    native_title = qwindow.title()
                except Exception:
                    native_title = ""
                try:
                    exposed = qwindow.isExposed()
                except Exception as exc:  # pragma: no cover
                    exposed = None
                    lines.append("KRITA_GUI_QWINDOW_EXPOSED_ERROR %r" % exc)
                lines.append("KRITA_GUI_NATIVE_WINDOW %s %r %d %d %s "
                             "exposed=%s" % (
                                 type(qwindow).__name__, native_title,
                                 qwindow.width(), qwindow.height(),
                                 qwindow.isVisible(), exposed))
                if exposed is not None:
                    lines.append("KRITA_GUI_QWINDOW_EXPOSED %s" % exposed)
            return (lines, len(visible) > 0, active, main_visible,
                    main_widget, qwindow)

        def _report():
            try:
                (lines, visible, active, main_visible,
                 main_widget, qwindow) = _snapshot()
                _install_filters(main_widget, qwindow)
                signature = "\n".join(lines)
                now = time.monotonic()
                changed = signature != state["last_signature"]
                if changed or now - state["last_report"] >= 60.0:
                    for line in lines:
                        print(line, flush=True)
                    state["last_signature"] = signature
                    state["last_report"] = now
                if active or main_visible:
                    if state["active_since"] is None:
                        state["active_since"] = now
                        print("KRITA_GUI_WINDOW_SEEN", flush=True)
                    widget_counts = state["counts"]["widget"]
                    window_counts = state["counts"]["window"]
                    if not state["paint_seen"] and \
                            widget_counts["paint"] > 0:
                        state["paint_seen"] = True
                        print("KRITA_GUI_MAINWINDOW_PAINT", flush=True)
                    if not state["update_seen"] and \
                            widget_counts["update"] > 0:
                        state["update_seen"] = True
                        print("KRITA_GUI_MAINWINDOW_UPDATE", flush=True)
                    if not state["expose_seen"] and \
                            window_counts["expose"] > 0:
                        state["expose_seen"] = True
                        print("KRITA_GUI_MAINWINDOW_EXPOSE", flush=True)
                    if state["filters"] and \
                            now - state["last_diag"] >= 60.0:
                        print(
                            "KRITA_GUI_EVENTS widget_paint=%d "
                            "widget_update=%d widget_expose=%d "
                            "widget_show=%d window_paint=%d "
                            "window_update=%d window_expose=%d "
                            "window_show=%d" % (
                                widget_counts["paint"],
                                widget_counts["update"],
                                widget_counts["expose"],
                                widget_counts["show"],
                                window_counts["paint"],
                                window_counts["update"],
                                window_counts["expose"],
                                window_counts["show"]),
                            flush=True)
                        state["last_diag"] = now
                    if (not state["content_seen"] and
                            state["main_widget"] is not None and
                            now - state["last_grab"] >= 60.0 and
                            now - state["active_since"] >= 15.0):
                        state["last_grab"] = now
                        try:
                            metrics = _grab_metrics(state["main_widget"])
                        except Exception as exc:  # pragma: no cover
                            print("KRITA_GUI_GRAB_ERROR %r" % exc,
                                  flush=True)
                            metrics = None
                        if metrics is not None:
                            nonblack, sampled, max_sum, pixmap = metrics
                            ratio = (nonblack / sampled) if sampled else 0.0
                            if ratio > state["last_max_ratio"]:
                                state["last_max_ratio"] = ratio
                            if not state["grab_scope_printed"]:
                                print("KRITA_GUI_GRAB_SCOPE "
                                      "offscreen-QWidget-render-not-screen",
                                      flush=True)
                                state["grab_scope_printed"] = True
                            print("KRITA_GUI_GRAB nonblack=%d sampled=%d "
                                  "ratio=%.4f max_sum=%d" % (
                                      nonblack, sampled, ratio, max_sum),
                                  flush=True)
                            if (nonblack >= max(1, sampled // 100) and
                                    max_sum >= 32):
                                state["content_seen"] = True
                                state["content_since"] = now
                                print(
                                    "KRITA_GUI_CONTENT_SEEN nonblack=%d "
                                    "sampled=%d ratio=%.4f max_sum=%d" % (
                                        nonblack, sampled, ratio, max_sum),
                                    flush=True)
                                try:
                                    grab_path = \
                                        "/data/krita/probes/offscreen-grab.png"
                                    if pixmap.save(grab_path, "PNG"):
                                        print(
                                            "KRITA_GUI_OFFSCREEN_GRAB_SAVED %s"
                                            % grab_path, flush=True)
                                    else:
                                        print(
                                            "KRITA_GUI_OFFSCREEN_GRAB_SAVE_ERROR "
                                            "save returned false", flush=True)
                                except Exception as exc:  # pragma: no cover
                                    print(
                                        "KRITA_GUI_OFFSCREEN_GRAB_SAVE_ERROR "
                                        "%r" % exc, flush=True)
                    if (not state["quit_requested"] and
                            now - state["active_since"] >=
                            state["hold_seconds"]):
                        state["quit_requested"] = True
                        print("KRITA_GUI_HOLD_EXPIRED", flush=True)
                        print("KRITA_GUI_CLEAN_QUIT_REQUEST", flush=True)
                        QTimer.singleShot(1500, QApplication.quit)
                        return
            except Exception as exc:  # pragma: no cover
                print("KRITA_GUI_REPORT_ERROR %r" % exc, flush=True)
            if not state["quit_requested"]:
                QTimer.singleShot(5000, _report)

        print("KRITA_GUI_HOLD_SECONDS %.1f" % state["hold_seconds"],
              flush=True)
        QTimer.singleShot(5000, _report)
        print("KRITA_GUI_SITECUSTOMIZE armed", flush=True)
    except Exception as exc:  # pragma: no cover
        print("KRITA_GUI_SITECUSTOMIZE_ERROR", repr(exc), flush=True)
