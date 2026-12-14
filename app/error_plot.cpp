#include "error_plot.h"

#include <QPainter>
#include <QPainterPath>
#include <algorithm>

namespace {
constexpr double kWindowSec = 10.0; // Cửa sổ 10s giúp xung bậc thang rộng và dễ quan sát
constexpr double kMaxY = 1.35;      // Khoảng đệm trên +1 và dưới -1
} // namespace

ErrorPlot::ErrorPlot(QWidget *parent) : QWidget(parent) {
    setMinimumSize(360, 260);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}

void ErrorPlot::clear() {
    samples.clear();
    update();
}

void ErrorPlot::append(double timeSec, double errorValue) {
    samples.append({timeSec, std::clamp(errorValue, -1.0, 1.0)});
    while (samples.size() > 2 && samples[1].t < timeSec - kWindowSec) {
        samples.removeFirst();
    }
    update();
}

void ErrorPlot::paintEvent(QPaintEvent *) {
    QPainter p(this);
    p.fillRect(rect(), Qt::white);

    const QRectF area(52, 14, std::max(80, width() - 68), std::max(80, height() - 58));
    const double endTime = samples.isEmpty() ? kWindowSec : std::max(kWindowSec, samples.last().t);
    const double startTime = endTime - kWindowSec;

    auto toX = [&](double t) { return area.left() + ((t - startTime) / kWindowSec) * area.width(); };
    auto toY = [&](double e) { return area.top() + ((kMaxY - e) / (2.0 * kMaxY)) * area.height(); };

    QFont labelFont = font();
    labelFont.setPixelSize(12);
    p.setFont(labelFont);

    // Lưới dọc và nhãn thời gian (chia mỗi 2 giây trên cửa sổ 10 giây)
    for (int i = 0; i <= 5; ++i) {
        double x = area.left() + (i / 5.0) * area.width();
        if (i > 0 && i < 5) {
            p.setPen(QColor("#E2E8F0"));
            p.drawLine(QPointF(x, area.top()), QPointF(x, area.bottom()));
        }
        p.setPen(QColor("#0F2942"));
        p.drawText(QRectF(x - 24, area.bottom() + 4, 48, 18),
                   Qt::AlignCenter, QString::number(startTime + i * 2.0, 'f', 0));
    }

    // Lưới ngang tại +1, -1 và đường tham chiếu nét đứt tại e = 0
    p.setPen(QColor("#E2E8F0"));
    p.drawLine(QPointF(area.left(), toY(1.0)), QPointF(area.right(), toY(1.0)));
    p.drawLine(QPointF(area.left(), toY(-1.0)), QPointF(area.right(), toY(-1.0)));

    QPen zeroPen(QColor("#475569"), 1.4, Qt::DashLine);
    p.setPen(zeroPen);
    p.drawLine(QPointF(area.left(), toY(0.0)), QPointF(area.right(), toY(0.0)));

    // Khung viền và nhãn trục
    p.setPen(QColor("#94A3B8"));
    p.drawRect(area);

    labelFont.setBold(true);
    p.setFont(labelFont);
    p.setPen(QColor("#0F2942"));
    p.drawText(QRectF(16, toY(1.0) - 10, 30, 20), Qt::AlignRight | Qt::AlignVCenter, "+1");
    p.drawText(QRectF(16, toY(0.0) - 10, 30, 20), Qt::AlignRight | Qt::AlignVCenter, "0");
    p.drawText(QRectF(16, toY(-1.0) - 10, 30, 20), Qt::AlignRight | Qt::AlignVCenter, "-1");

    p.save();
    p.translate(14, area.center().y());
    p.rotate(-90);
    p.drawText(QRectF(-60, -10, 120, 20), Qt::AlignCenter, "Sai số e");
    p.restore();
    p.drawText(QRectF(area.left(), area.bottom() + 22, area.width(), 20), Qt::AlignCenter, "Thời gian (s)");

    if (samples.isEmpty()) return;

    // Vẽ đường bậc thang vuông góc (giữ mức ngang rồi nhảy thẳng đứng)
    p.save();
    p.setClipRect(area.adjusted(0, -2, 0, 2));
    QPainterPath path;
    for (int i = 0; i < samples.size(); ++i) {
        double x = toX(samples[i].t);
        double y = toY(samples[i].e);
        if (i == 0) {
            path.moveTo(x, y);
        } else {
            path.lineTo(x, toY(samples[i - 1].e));
            path.lineTo(x, y);
        }
    }
    p.setPen(QPen(QColor("#2563EB"), 2.2, Qt::SolidLine, Qt::FlatCap, Qt::MiterJoin));
    p.drawPath(path);
    p.restore();
}
