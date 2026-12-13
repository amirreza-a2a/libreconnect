#include "WhiteboardCanvas.h"
#include "WhiteboardRenderer.h"

#include <QPainter>

WhiteboardCanvas::WhiteboardCanvas(QQuickItem *parent)
    : QQuickPaintedItem(parent)
{
    setAntialiasing(true);
    setRenderTarget(QQuickPaintedItem::FramebufferObject);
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
        connect(m_engine, &WhiteboardEngine::frameChanged, this, [this]() { update(); });
        connect(m_engine, &WhiteboardEngine::pdfStateChanged, this, [this]() { update(); });
        connect(m_engine, &WhiteboardEngine::contentChanged, this, [this]() { update(); });
    }
    emit engineChanged();
    update();
}

void WhiteboardCanvas::setDarkBoard(bool dark)
{
    if (m_darkBoard == dark) {
        return;
    }
    m_darkBoard = dark;
    emit darkBoardChanged();
    update();
}

void WhiteboardCanvas::setFollowPdfZoom(bool follow)
{
    if (m_followPdfZoom == follow) {
        return;
    }
    m_followPdfZoom = follow;
    emit followPdfZoomChanged();
    update();
}

void WhiteboardCanvas::paint(QPainter *painter)
{
    WhiteboardRenderer::paintFrame(painter,
                                   QRectF(0.0, 0.0, width(), height()),
                                   m_engine.data(),
                                   m_darkBoard,
                                   m_followPdfZoom);
}
