#include "WhiteboardCanvas.h"
#include "WhiteboardRenderer.h"

#include <QPainter>

namespace {
constexpr int kMinRepaintIntervalMs = 33; // ~30 FPS coalescing for smooth laser/pen without 100% CPU
} // namespace

WhiteboardCanvas::WhiteboardCanvas(QQuickItem *parent)
    : QQuickPaintedItem(parent)
{
    setAntialiasing(true);
    setRenderTarget(QQuickPaintedItem::Image);

    m_repaintTimer.setSingleShot(true);
    m_repaintTimer.setInterval(kMinRepaintIntervalMs);
    connect(&m_repaintTimer, &QTimer::timeout, this, [this]() {
        if (m_pendingRepaint) {
            m_pendingRepaint = false;
            update();
        }
    });
}

void WhiteboardCanvas::scheduleRepaint(bool immediate)
{
    if (immediate) {
        m_pendingRepaint = false;
        m_repaintTimer.stop();
        update();
        return;
    }
    if (!m_repaintTimer.isActive()) {
        update();
        m_repaintTimer.start();
    } else {
        m_pendingRepaint = true;
    }
}

void WhiteboardCanvas::setEngine(WhiteboardEngine *eng)
{
    if (m_engine == eng) {
        return;
    }
    if (m_engine) {
        disconnect(m_engine, nullptr, this, nullptr);
    }
    m_engine = eng;
    if (m_engine) {
        connect(m_engine, &WhiteboardEngine::frameChanged, this, [this]() { scheduleRepaint(false); });
        connect(m_engine, &WhiteboardEngine::pdfStateChanged, this, [this]() { scheduleRepaint(true); });
        connect(m_engine, &WhiteboardEngine::contentChanged, this, [this]() { scheduleRepaint(true); });
    }
    emit engineChanged();
    scheduleRepaint(true);
}

void WhiteboardCanvas::setDarkBoard(bool dark)
{
    if (m_darkBoard == dark) {
        return;
    }
    m_darkBoard = dark;
    emit darkBoardChanged();
    scheduleRepaint(true);
}

void WhiteboardCanvas::setFollowPdfZoom(bool follow)
{
    if (m_followPdfZoom == follow) {
        return;
    }
    m_followPdfZoom = follow;
    emit followPdfZoomChanged();
    scheduleRepaint(true);
}

void WhiteboardCanvas::paint(QPainter *painter)
{
    WhiteboardRenderer::paintFrame(painter,
                                   QRectF(0.0, 0.0, width(), height()),
                                   m_engine.data(),
                                   m_darkBoard,
                                   m_followPdfZoom);
}
