#pragma once

#include "WhiteboardEngine.h"

#include <QPointer>
#include <QQuickPaintedItem>
#include <QTimer>
#include <QtQml/qqmlregistration.h>

class WhiteboardCanvas : public QQuickPaintedItem
{
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(WhiteboardEngine *engine READ engine WRITE setEngine NOTIFY engineChanged)
    Q_PROPERTY(bool darkBoard READ darkBoard WRITE setDarkBoard NOTIFY darkBoardChanged)
    Q_PROPERTY(bool followPdfZoom READ followPdfZoom WRITE setFollowPdfZoom NOTIFY followPdfZoomChanged)

public:
    explicit WhiteboardCanvas(QQuickItem *parent = nullptr);

    WhiteboardEngine *engine() const { return m_engine; }
    void setEngine(WhiteboardEngine *eng);

    bool darkBoard() const { return m_darkBoard; }
    void setDarkBoard(bool dark);

    bool followPdfZoom() const { return m_followPdfZoom; }
    void setFollowPdfZoom(bool follow);

    void paint(QPainter *painter) override;

signals:
    void engineChanged();
    void darkBoardChanged();
    void followPdfZoomChanged();

private:
    void scheduleRepaint(bool immediate = false);

    QPointer<WhiteboardEngine> m_engine;
    QTimer m_repaintTimer;
    bool m_pendingRepaint = false;
    bool m_darkBoard = false;
    bool m_followPdfZoom = true;
};
