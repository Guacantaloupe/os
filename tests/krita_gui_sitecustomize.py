"""Optional Krita GUI probe injected as Python's sitecustomize module.

Krita initializes its embedded Python interpreter and therefore imports this
module when it is present on PYTHONPATH.  It does nothing unless
KRITA_GUI_PROBE=1.  When enabled, a delayed Qt timer reports visible top-level
windows and the Krita active window's QWindow, then requests a clean quit.
"""

import os

if os.environ.get("KRITA_GUI_PROBE") == "1":
    try:
        from PyQt6.QtCore import QTimer
        from PyQt6.QtWidgets import QApplication

        def _report():
            try:
                app = QApplication.instance()
                print("KRITA_GUI_QAPP", bool(app), flush=True)
                if app is not None:
                    visible = [w for w in app.topLevelWidgets()
                               if w.isVisible()]
                    print("KRITA_GUI_VISIBLE_COUNT", len(visible), flush=True)
                    for widget in visible[:20]:
                        print("KRITA_GUI_VISIBLE",
                              widget.objectName(),
                              repr(widget.windowTitle()),
                              widget.width(), widget.height(), flush=True)
                try:
                    from krita import Krita
                    interface = Krita.instance()
                    print("KRITA_GUI_VERSION", interface.version(), flush=True)
                    window = interface.activeWindow()
                    print("KRITA_GUI_ACTIVE", bool(window), flush=True)
                    if window is not None:
                        view = window.activeView()
                        print("KRITA_GUI_VIEW", bool(view), flush=True)
                        if view is not None and view.document() is not None:
                            document = view.document()
                            print("KRITA_GUI_DOCUMENT",
                                  repr(document.name()),
                                  document.width(), document.height(), flush=True)
                        qwindow = window.qwindow()
                        if qwindow is not None:
                            if hasattr(qwindow, "title"):
                                title = qwindow.title()
                            elif hasattr(qwindow, "windowTitle"):
                                title = qwindow.windowTitle()
                            else:
                                title = ""
                            print("KRITA_GUI_MAINWINDOW",
                                  type(qwindow).__name__, repr(title),
                                  qwindow.width(), qwindow.height(),
                                  qwindow.isVisible(), flush=True)
                except Exception as exc:  # pragma: no cover
                    print("KRITA_GUI_KRITA_ERROR", repr(exc), flush=True)
            except Exception as exc:  # pragma: no cover
                print("KRITA_GUI_REPORT_ERROR", repr(exc), flush=True)
            QTimer.singleShot(1500, QApplication.quit)

        QTimer.singleShot(10000, _report)
        print("KRITA_GUI_SITECUSTOMIZE armed", flush=True)
    except Exception as exc:  # pragma: no cover
        print("KRITA_GUI_SITECUSTOMIZE_ERROR", repr(exc), flush=True)
