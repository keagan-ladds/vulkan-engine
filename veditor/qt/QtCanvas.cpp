#include "QtCanvas.hpp"

#include <QFontMetricsF>
#include <QImage>
#include <QPainter>

namespace veditor {

namespace {

QPointF point(glm::vec2 v) { return {double(v.x), double(v.y)}; }
QColor color(uint32_t c) { return QColor(int(c & 255), int(c >> 8 & 255), int(c >> 16 & 255), int(c >> 24)); }

QPolygonF polygon(const std::vector<glm::vec2>& points)
{
    QPolygonF out;
    out.reserve(qsizetype(points.size()));
    for (const glm::vec2& p : points) out << point(p);
    return out;
}

} // namespace

QtCanvas::QtCanvas(QPainter& painter) : m_painter(painter)
{
    painter.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
}

void QtCanvas::rect(glm::vec2 from, glm::vec2 to, uint32_t colour, float rounding)
{
    m_painter.setPen(Qt::NoPen);
    m_painter.setBrush(color(colour));
    m_painter.drawRoundedRect(QRectF(point(from), point(to)), double(rounding), double(rounding));
}

void QtCanvas::line(const std::vector<glm::vec2>& points, uint32_t colour, float thickness, bool closed)
{
    m_painter.setPen(QPen(color(colour), double(thickness), Qt::SolidLine, Qt::FlatCap, Qt::RoundJoin));
    m_painter.setBrush(Qt::NoBrush);
    if (closed) m_painter.drawPolygon(polygon(points));
    else m_painter.drawPolyline(polygon(points));
}

void QtCanvas::fill(const std::vector<glm::vec2>& points, uint32_t colour)
{
    // (Not smoothed: neighbours would show a seam.)
    m_painter.setRenderHint(QPainter::Antialiasing, false);
    m_painter.setPen(Qt::NoPen);
    m_painter.setBrush(color(colour));
    m_painter.drawConvexPolygon(polygon(points));
    m_painter.setRenderHint(QPainter::Antialiasing);
}

void QtCanvas::circle(glm::vec2 centre, float radius, uint32_t colour, float thickness)
{
    if (thickness > 0.0f) {
        m_painter.setPen(QPen(color(colour), double(thickness)));
        m_painter.setBrush(Qt::NoBrush);
    } else {
        m_painter.setPen(Qt::NoPen);
        m_painter.setBrush(color(colour));
    }
    m_painter.drawEllipse(point(centre), double(radius), double(radius));
}

glm::vec2 QtCanvas::textSize(const std::string& text, float wrap)
{
    const QFontMetricsF metrics(m_painter.font());
    const QRectF box = metrics.boundingRect(QRectF(0.0, 0.0, wrap > 0.0f ? double(wrap) : 1e5, 1e5), wrap > 0.0f ? Qt::TextWordWrap : 0, QString::fromStdString(text));
    return {float(box.width()) + 1.0f, float(box.height())};
}

void QtCanvas::text(glm::vec2 at, uint32_t colour, const std::string& text, float wrap)
{
    m_painter.setPen(color(colour));
    m_painter.drawText(QRectF(point(at), QSizeF(wrap > 0.0f ? double(wrap) : 1e5, 1e5)), wrap > 0.0f ? Qt::TextWordWrap : 0, QString::fromStdString(text));
}

void QtCanvas::image(const ve::CanvasImage& image, glm::vec2 from, glm::vec2 to)
{
    const QImage pixels(image.pixels.data(), image.width, image.height, image.width * 4, QImage::Format_RGBA8888);
    m_painter.drawImage(QRectF(point(from), point(to)), pixels);
}

} // namespace veditor
