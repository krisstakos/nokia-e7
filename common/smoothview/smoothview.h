#ifndef SMOOTHVIEW_H
#define SMOOTHVIEW_H

// View setup shared by the Qt Quick apps: drawn by the GPU, antialiased.
//
// Symbian^3's Qt 4.7 draws through OpenVG on the phone's GPU by default
// (QT_GRAPHICSSYSTEM_OPENVG). Belle's Qt 4.8 uses the "runtime" system, which
// is OpenVG while the app is in the foreground. So the GPU is already used;
// these settings make that path cheap and make the result look smooth.
//
// In the .pro: include(../../common/smoothview/smoothview.pri)
#include <QDeclarativeView>
#include <QPainter>
#ifndef Q_OS_SYMBIAN
#include "simhook.h"
#endif

inline void setupSmoothView(QDeclarativeView &view)
{
#ifndef Q_OS_SYMBIAN
    // Simulator: SIM_HOOK=<dir> starts the screenshot/test driver (simhook.h),
    // SIM_PLAIN=1 keeps Qt's defaults (for before/after screenshots).
    const QByteArray hook = qgetenv("SIM_HOOK");
    if (!hook.isEmpty())
        new SimHook(&view, QString::fromLocal8Bit(hook));
    if (!qgetenv("SIM_PLAIN").isEmpty())
        return;
#endif
    // Antialiased edges and filtered scaling for everything drawn through
    // QPainter: rotated or scaled items, borders, our own painted items. On
    // OpenVG the GPU does this (antialiased paths, bilinear image filter).
    // QML items inherit these hints; `smooth: true` on an item only adds them.
    view.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform
                        | QPainter::TextAntialiasing);

    // Viewport updates stay at QDeclarativeView's default (bounding rect):
    // a spinner or an equaliser then repaints only its own rectangle, and a
    // scroll or a page swipe repaints the whole screen anyway.

    // Every app's root item paints an opaque background, so Qt doesn't need
    // to clear the window before each frame (one full-screen fill less).
    view.setAttribute(Qt::WA_OpaquePaintEvent);
    view.setAttribute(Qt::WA_NoSystemBackground);
    view.viewport()->setAttribute(Qt::WA_OpaquePaintEvent);
    view.viewport()->setAttribute(Qt::WA_NoSystemBackground);
    view.setFrameStyle(0);
}

#endif
