#pragma once

#include <QColor>
#include <QRectF>
#include <QVector>

class QPainter;
class WhiteboardEngine;

namespace LibreConnect {
struct WbShape;
}

class WhiteboardRenderer
{
public:
    static void paintFrame(QPainter *painter,
                           const QRectF &bounds,
                           const WhiteboardEngine *engine,
                           bool darkBoard,
                           bool followPdfZoom);

    static void paintSlidePage(QPainter *painter,
                               const QRectF &bounds,
                               const WhiteboardEngine *engine,
                               bool darkBoard,
                               bool includeAnnotations);

private:
    static QColor adaptStrokeColor(const QColor &c, bool darkBoard);
    static void drawShapes(QPainter *painter,
                           const QVector<LibreConnect::WbShape> &shapes,
                           const QRectF &pageRect,
                           double logicalW,
                           double logicalH,
                           bool onPdfImage,
                           bool darkBoard);
    static void drawLaserPointer(QPainter *painter,
                                 const QRectF &stageRect,
                                 const WhiteboardEngine *engine);
    static void drawStageFrame(QPainter *painter, const QRectF &stageRect);
};
