#include "WhiteboardRenderer.h"
#include "WhiteboardEngine.h"

#include <QFont>
#include <QFontMetricsF>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QTextDocument>

#include <algorithm>
#include <cmath>

QColor WhiteboardRenderer::adaptStrokeColor(const QColor &c, bool darkBoard)
{
    if (!darkBoard) {
        return c;
    }
    const int lum = qGray(c.rgb());
    if (lum < 45) {
        return QColor(QStringLiteral("#f1f5f9"));
    }
    if (c.red() > 140 && c.green() < 90 && c.blue() < 90) {
        return QColor(QStringLiteral("#f87171"));
    }
    if (c.blue() > 140 && c.red() < 90) {
        return QColor(QStringLiteral("#60a5fa"));
    }
    return c.lighter(135);
}

void WhiteboardRenderer::drawShapes(QPainter *painter,
                                    const QVector<LibreConnect::WbShape> &shapes,
                                    const QRectF &pageRect,
                                    double logicalW,
                                    double logicalH,
                                    bool onPdfImage,
                                    bool darkBoard)
{
    if (shapes.isEmpty() || logicalW <= 1.0 || logicalH <= 1.0) {
        return;
    }

    painter->save();
    painter->translate(pageRect.topLeft());
    painter->scale(pageRect.width() / logicalW, pageRect.height() / logicalH);

    for (const auto &s : shapes) {
        painter->save();
        painter->setOpacity(std::clamp(s.alpha, 0.05, 1.0));

        const QColor strokeCol = onPdfImage ? s.strokeColor : adaptStrokeColor(s.strokeColor, darkBoard);
        QPen pen(strokeCol, std::max(1.2, s.strokeWeight), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        painter->setPen(pen);

        if (s.type == QLatin1String("pencil")) {
            if (s.points.size() == 1) {
                const QPointF p(s.x + s.points[0].x() * s.width, s.y + s.points[0].y() * s.height);
                painter->drawPoint(p);
            } else if (s.points.size() >= 2) {
                QPainterPath path;
                const QPointF first(s.x + s.points[0].x() * s.width, s.y + s.points[0].y() * s.height);
                path.moveTo(first);
                double minX = first.x();
                double maxX = first.x();
                double minY = first.y();
                double maxY = first.y();
                for (qsizetype i = 1; i < s.points.size(); ++i) {
                    const QPointF pt(s.x + s.points[i].x() * s.width, s.y + s.points[i].y() * s.height);
                    path.lineTo(pt);
                    if (pt.x() < minX) minX = pt.x();
                    if (pt.x() > maxX) maxX = pt.x();
                    if (pt.y() < minY) minY = pt.y();
                    if (pt.y() > maxY) maxY = pt.y();
                }
                if ((maxX - minX) + (maxY - minY) < 0.5) {
                    painter->setBrush(strokeCol);
                    painter->drawEllipse(first, std::max(1.5, s.strokeWeight * 0.65), std::max(1.5, s.strokeWeight * 0.65));
                } else {
                    painter->setBrush(Qt::NoBrush);
                    painter->drawPath(path);
                }
            }
        } else if (s.type == QLatin1String("rectangle")) {
            painter->setBrush((s.hasFill && s.fillColor.isValid()) ? QBrush(s.fillColor) : Qt::NoBrush);
            painter->drawRect(QRectF(s.x, s.y, s.width, s.height));
        } else if (s.type == QLatin1String("oval") || s.type == QLatin1String("ellipse")) {
            painter->setBrush((s.hasFill && s.fillColor.isValid()) ? QBrush(s.fillColor) : Qt::NoBrush);
            painter->drawEllipse(QRectF(s.x, s.y, s.width, s.height));
        } else if (s.type == QLatin1String("line")) {
            painter->drawLine(QPointF(s.x, s.y), QPointF(s.x + s.width, s.y + s.height));
        } else if (s.type == QLatin1String("text") && !s.text.isEmpty()) {
            QTextDocument doc;
            doc.setHtml(s.text);
            painter->translate(s.x, s.y);
            doc.drawContents(painter);
        }

        painter->restore();
    }

    painter->restore();
}

void WhiteboardRenderer::drawLaserPointer(QPainter *painter,
                                          const QRectF &stageRect,
                                          const WhiteboardEngine *engine)
{
    if (!engine || !engine->pointerVisible()) {
        return;
    }
    const QPointF pct = engine->pointerPercent();
    if (pct.x() < 0.0 || pct.x() > 100.0 || pct.y() < 0.0 || pct.y() > 100.0) {
        return;
    }
    const QPointF pos(stageRect.left() + (pct.x() / 100.0) * stageRect.width(),
                      stageRect.top() + (pct.y() / 100.0) * stageRect.height());
    painter->setPen(Qt::NoPen);
    painter->setBrush(QColor(239, 68, 68, 65));
    painter->drawEllipse(pos, 13.0, 13.0);
    painter->setBrush(QColor(239, 68, 68, 225));
    painter->drawEllipse(pos, 5.5, 5.5);
    painter->setBrush(QColor(255, 255, 255, 230));
    painter->drawEllipse(pos, 2.0, 2.0);
}

void WhiteboardRenderer::drawStageFrame(QPainter *painter, const QRectF &stageRect)
{
    painter->setClipping(false);
    painter->setBrush(Qt::NoBrush);
    painter->setPen(QPen(QColor(QStringLiteral("#30363d")), 1.2));
    painter->drawRoundedRect(stageRect, 10.0, 10.0);
}

void WhiteboardRenderer::paintFrame(QPainter *painter,
                                    const QRectF &bounds,
                                    const WhiteboardEngine *engine,
                                    bool darkBoard,
                                    bool followPdfZoom)
{
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, true);
    painter->setRenderHint(QPainter::SmoothPixmapTransform, true);

    painter->fillRect(bounds, QColor(QStringLiteral("#0d1117")));

    if (!engine || !engine->hasContent()) {
        painter->restore();
        return;
    }

    const bool isPdf = engine->currentContentIsPdf();
    const auto &pdfSt = engine->currentPdfState();
    const QImage topPdfImg = engine->pdfPageImage(pdfSt.pageNum);
    const bool hasPdfImage = isPdf && !topPdfImg.isNull();

    const double margin = 16.0;
    const double availW = std::max(1.0, bounds.width() - margin * 2.0);
    const double availH = std::max(1.0, bounds.height() - margin * 2.0);

    // MODE A: PDF Viewport Zoom & Scroll Sync
    if (hasPdfImage && followPdfZoom && pdfSt.valid) {
        const double viewAr = (pdfSt.aspectRatio > 0.3 && pdfSt.aspectRatio < 3.5) ? pdfSt.aspectRatio : (4.0 / 3.0);
        double stageW = availW;
        double stageH = stageW / viewAr;
        if (stageH > availH) {
            stageH = availH;
            stageW = stageH * viewAr;
        }
        const QRectF stageRect(bounds.left() + (bounds.width() - stageW) * 0.5,
                               bounds.top() + (bounds.height() - stageH) * 0.5,
                               stageW,
                               stageH);

        QPainterPath cardClip;
        cardClip.addRoundedRect(stageRect, 10.0, 10.0);
        painter->setClipPath(cardClip);
        painter->fillRect(stageRect, QColor(QStringLiteral("#1e2430")));

        constexpr double kPageGapFrac = 0.012;
        const bool multiPage = (pdfSt.bottomPageNum > pdfSt.pageNum);
        double spanFrac = multiPage
                              ? ((1.0 - pdfSt.topPct) + kPageGapFrac + pdfSt.bottomPct)
                              : (pdfSt.bottomPct - pdfSt.topPct);
        spanFrac = std::clamp(spanFrac, 0.15, 2.0);

        const double pageDrawH = stageRect.height() / spanFrac;
        const double imgAr = static_cast<double>(topPdfImg.width()) / std::max(1, topPdfImg.height());
        const double pageDrawW = std::min(stageRect.width(), pageDrawH * imgAr);
        const double pageX = stageRect.left() + (stageRect.width() - pageDrawW) * 0.5;
        const double topPageY = stageRect.top() - pdfSt.topPct * pageDrawH;

        const double logicalW = std::max(100.0, engine->nativeWidth());
        const double logicalH = logicalW / std::max(0.25, imgAr);

        const QRectF topPageRect(pageX, topPageY, pageDrawW, pageDrawH);
        painter->fillRect(topPageRect, Qt::white);
        painter->drawImage(topPageRect, topPdfImg);
        drawShapes(painter, engine->shapesForPage(engine->currentCtId(), pdfSt.pageNum), topPageRect, logicalW, logicalH, true, darkBoard);

        if (multiPage) {
            const QImage botPdfImg = engine->pdfPageImage(pdfSt.bottomPageNum);
            if (!botPdfImg.isNull()) {
                const double botPageY = topPageRect.bottom() + kPageGapFrac * pageDrawH;
                const QRectF botPageRect(pageX, botPageY, pageDrawW, pageDrawH);
                painter->fillRect(botPageRect, Qt::white);
                painter->drawImage(botPageRect, botPdfImg);
                drawShapes(painter, engine->shapesForPage(engine->currentCtId(), pdfSt.bottomPageNum), botPageRect, logicalW, logicalH, true, darkBoard);
            }
        }

        drawLaserPointer(painter, stageRect, engine);
        drawStageFrame(painter, stageRect);
        painter->restore();
        return;
    }

    // MODE B: Full-Page Whiteboard / Full-Page PDF Fit
    const auto &shapes = engine->activeShapes();
    double logicalW = std::max(100.0, engine->nativeWidth());
    double logicalH = std::max(100.0, engine->nativeHeight());
    if (hasPdfImage) {
        const double imgAr = static_cast<double>(topPdfImg.width()) / std::max(1, topPdfImg.height());
        logicalH = logicalW / std::max(0.25, imgAr);
    }
    for (const auto &s : shapes) {
        logicalW = std::max(logicalW, s.x + std::max(0.0, s.width) + 24.0);
        logicalH = std::max(logicalH, s.y + std::max(0.0, s.height) + 24.0);
    }

    const double scale = std::min(availW / logicalW, availH / logicalH);
    const double stageW = logicalW * scale;
    const double stageH = logicalH * scale;
    const QRectF stageRect(bounds.left() + (bounds.width() - stageW) * 0.5,
                           bounds.top() + (bounds.height() - stageH) * 0.5,
                           stageW,
                           stageH);

    QPainterPath cardClip;
    cardClip.addRoundedRect(stageRect, 10.0, 10.0);
    painter->setClipPath(cardClip);

    if (hasPdfImage) {
        painter->fillRect(stageRect, Qt::white);
        painter->drawImage(stageRect, topPdfImg);
    } else {
        const QColor bg = darkBoard ? QColor(QStringLiteral("#131922")) : QColor(QStringLiteral("#f8fafc"));
        painter->fillRect(stageRect, bg);

        const QColor gridCol = darkBoard ? QColor(255, 255, 255, 14) : QColor(15, 23, 42, 18);
        painter->setPen(QPen(gridCol, 1.0));
        const double step = 32.0 * scale;
        if (step >= 10.0) {
            for (double gx = stageRect.left() + step; gx < stageRect.right(); gx += step) {
                painter->drawLine(QPointF(gx, stageRect.top()), QPointF(gx, stageRect.bottom()));
            }
            for (double gy = stageRect.top() + step; gy < stageRect.bottom(); gy += step) {
                painter->drawLine(QPointF(stageRect.left(), gy), QPointF(stageRect.right(), gy));
            }
        }

        // Unattached slide deck indicator: show live slide number + title beneath instructor strokes
        if (isPdf && stageRect.width() >= 220.0 && stageRect.height() >= 120.0) {
            const bool isPpt = engine->currentContentIsPowerPoint();
            const QString slideTitle = engine->currentSlideTitle().trimmed();
            QString headerText = isPpt
                                     ? WhiteboardEngine::tr("Slide %1").arg(engine->currentPdfPage())
                                     : WhiteboardEngine::tr("Page %1").arg(engine->currentPdfPage());
            if (!slideTitle.isEmpty()) {
                headerText += QStringLiteral("  •  ") + slideTitle;
            }

            painter->save();
            QFont badgeFont = painter->font();
            badgeFont.setPixelSize(13);
            badgeFont.setBold(true);
            painter->setFont(badgeFont);

            const QFontMetricsF fm(badgeFont);
            const double maxTextW = std::max(80.0, stageRect.width() - 56.0);
            const QString elided = fm.elidedText(headerText, Qt::ElideRight, maxTextW);
            const double pillW = std::min(stageRect.width() - 24.0, fm.horizontalAdvance(elided) + 28.0);
            const double pillH = 30.0;
            const QRectF pillRect(stageRect.left() + (stageRect.width() - pillW) * 0.5,
                                  stageRect.top() + 14.0,
                                  pillW,
                                  pillH);

            painter->setPen(QPen(darkBoard ? QColor(59, 130, 246, 110) : QColor(37, 99, 235, 90), 1.0));
            painter->setBrush(darkBoard ? QColor(15, 23, 42, 195) : QColor(241, 245, 249, 220));
            painter->drawRoundedRect(pillRect, 8.0, 8.0);

            painter->setPen(darkBoard ? QColor(QStringLiteral("#e2e8f0")) : QColor(QStringLiteral("#1e293b")));
            painter->drawText(pillRect.adjusted(10.0, 0.0, -10.0, 0.0), Qt::AlignCenter, elided);
            painter->restore();
        }
    }

    drawShapes(painter, shapes, stageRect, logicalW, logicalH, hasPdfImage, darkBoard);
    drawLaserPointer(painter, stageRect, engine);
    drawStageFrame(painter, stageRect);

    painter->restore();
}

void WhiteboardRenderer::paintSlidePage(QPainter *painter,
                                        const QRectF &bounds,
                                        const WhiteboardEngine *engine,
                                        bool darkBoard,
                                        bool includeAnnotations)
{
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, true);
    painter->setRenderHint(QPainter::SmoothPixmapTransform, true);

    const QColor pageBg = darkBoard ? QColor(QStringLiteral("#131922")) : QColor(Qt::white);
    painter->fillRect(bounds, pageBg);

    if (!engine || !engine->hasContent()) {
        painter->restore();
        return;
    }

    const bool isPdf = engine->currentContentIsPdf();
    const auto &pdfSt = engine->currentPdfState();
    const QImage topPdfImg = engine->pdfPageImage(pdfSt.pageNum);
    const bool hasPdfImage = isPdf && !topPdfImg.isNull();
    const bool shouldDrawShapes = includeAnnotations || !isPdf;

    const double margin = std::max(8.0, std::min(bounds.width(), bounds.height()) * 0.015);
    const double availW = std::max(1.0, bounds.width() - margin * 2.0);
    const double availH = std::max(1.0, bounds.height() - margin * 2.0);

    const auto &shapes = engine->activeShapes();
    double logicalW = std::max(100.0, engine->nativeWidth());
    double logicalH = std::max(100.0, engine->nativeHeight());
    if (hasPdfImage) {
        const double imgAr = static_cast<double>(topPdfImg.width()) / std::max(1, topPdfImg.height());
        logicalH = logicalW / std::max(0.25, imgAr);
    }
    if (shouldDrawShapes) {
        for (const auto &s : shapes) {
            logicalW = std::max(logicalW, s.x + std::max(0.0, s.width) + 24.0);
            logicalH = std::max(logicalH, s.y + std::max(0.0, s.height) + 24.0);
        }
    }

    const double scale = std::min(availW / logicalW, availH / logicalH);
    const double stageW = logicalW * scale;
    const double stageH = logicalH * scale;
    const QRectF stageRect(bounds.left() + (bounds.width() - stageW) * 0.5,
                           bounds.top() + (bounds.height() - stageH) * 0.5,
                           stageW,
                           stageH);

    painter->setClipRect(stageRect);

    if (hasPdfImage) {
        painter->fillRect(stageRect, Qt::white);
        painter->drawImage(stageRect, topPdfImg);
    } else {
        const QColor boardBg = darkBoard ? QColor(QStringLiteral("#131922")) : QColor(QStringLiteral("#ffffff"));
        painter->fillRect(stageRect, boardBg);

        if (!isPdf) {
            const QColor gridCol = darkBoard ? QColor(255, 255, 255, 14) : QColor(15, 23, 42, 16);
            painter->setPen(QPen(gridCol, 1.0));
            const double step = 32.0 * scale;
            if (step >= 10.0) {
                for (double gx = stageRect.left() + step; gx < stageRect.right(); gx += step) {
                    painter->drawLine(QPointF(gx, stageRect.top()), QPointF(gx, stageRect.bottom()));
                }
                for (double gy = stageRect.top() + step; gy < stageRect.bottom(); gy += step) {
                    painter->drawLine(QPointF(stageRect.left(), gy), QPointF(stageRect.right(), gy));
                }
            }
        } else if (stageRect.width() >= 220.0 && stageRect.height() >= 120.0) {
            const bool isPpt = engine->currentContentIsPowerPoint();
            const QString slideTitle = engine->currentSlideTitle().trimmed();
            QString headerText = isPpt
                                     ? WhiteboardEngine::tr("Slide %1").arg(engine->currentPdfPage())
                                     : WhiteboardEngine::tr("Page %1").arg(engine->currentPdfPage());
            if (!slideTitle.isEmpty()) {
                headerText += QStringLiteral("  •  ") + slideTitle;
            }

            painter->save();
            QFont badgeFont = painter->font();
            badgeFont.setPixelSize(std::max(12, static_cast<int>(std::round(stageRect.height() * 0.025))));
            badgeFont.setBold(true);
            painter->setFont(badgeFont);

            const QFontMetricsF fm(badgeFont);
            const double maxTextW = std::max(80.0, stageRect.width() - 56.0);
            const QString elided = fm.elidedText(headerText, Qt::ElideRight, maxTextW);
            const double pillW = std::min(stageRect.width() - 24.0, fm.horizontalAdvance(elided) + 28.0);
            const double pillH = std::max(28.0, fm.height() + 12.0);
            const QRectF pillRect(stageRect.left() + (stageRect.width() - pillW) * 0.5,
                                  stageRect.top() + 14.0,
                                  pillW,
                                  pillH);

            painter->setPen(QPen(darkBoard ? QColor(59, 130, 246, 110) : QColor(37, 99, 235, 90), 1.0));
            painter->setBrush(darkBoard ? QColor(15, 23, 42, 195) : QColor(241, 245, 249, 220));
            painter->drawRoundedRect(pillRect, 8.0, 8.0);

            painter->setPen(darkBoard ? QColor(QStringLiteral("#e2e8f0")) : QColor(QStringLiteral("#1e293b")));
            painter->drawText(pillRect.adjusted(10.0, 0.0, -10.0, 0.0), Qt::AlignCenter, elided);
            painter->restore();
        }
    }

    if (shouldDrawShapes) {
        drawShapes(painter, shapes, stageRect, logicalW, logicalH, hasPdfImage, darkBoard);
    }

    painter->restore();
}
