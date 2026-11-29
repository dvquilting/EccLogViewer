#include "chartwidget.h"

#include <QDate>
#include <QMouseEvent>
#include <QPainter>
#include <QToolTip>

#include <algorithm>
#include <cmath>

QColor ChartWidget::color(int i) {
    static const QColor palette[kColors] = {QColor(47, 111, 222), QColor(232, 125, 30), QColor(46, 160, 90),
                                            QColor(205, 55, 60),  QColor(140, 90, 200), QColor(140, 100, 70),
                                            QColor(220, 100, 170), QColor(30, 160, 170)};
    return palette[((i % kColors) + kColors) % kColors];
}

ChartWidget::ChartWidget(QWidget* parent) : QWidget(parent) {
    setMouseTracking(true);
    setAttribute(Qt::WA_OpaquePaintEvent);
}

static QString dayText(qint64 jd) { return QDate::fromJulianDay(jd).toString(QStringLiteral("yyyy-MM-dd")); }

void ChartWidget::setEmptyText(const QString& text) {
    emptyText_ = text;
    update();
}

void ChartWidget::setData(const QVector<EccEvent>* all, const QVector<int>& rows, qint64 startDay, qint64 endDay) {
    all_ = all;
    rows_ = rows;
    startDay_ = startDay;
    endDay_ = endDay;
    hover_ = -1;
    rebuild();
}

void ChartWidget::resizeEvent(QResizeEvent*) { rebuild(); }

void ChartWidget::rebuild() {
    bins_.clear();
    totals_.clear();
    const QVector<EccEvent>* all = all_;
    const QVector<int>& rows = rows_;
    const qint64 startDay = startDay_, endDay = endDay_;
    if (all && !rows.isEmpty() && endDay >= startDay && startDay > 0) {
        const qint64 nDays = endDay - startDay + 1;
        // Choose a bin size that keeps bars at least ~4px wide on a typical chart.
        const int usable = std::max(200, width() - 70);
        static const int steps[] = {1, 7, 14, 30, 61, 91, 182, 365};
        for (int st : steps) {
            binDays_ = st;
            if (((nDays + st - 1) / st) * 4 <= usable) break;
        }
        const int nBins = int((nDays + binDays_ - 1) / binDays_);
        bins_.resize(nBins);
        for (auto& b : bins_) b.fill(0);
        totals_.fill(0, nBins);
        for (int i : rows) {
            const EccEvent& e = (*all)[i];
            if (!e.day) continue;
            const int b = int((e.day - startDay) / binDays_);
            if (b < 0 || b >= nBins) continue;
            bins_[b][e.color % kColors] += e.count;
            totals_[b] += e.count;
        }
    }
    update();
}

static double niceCeil(double v) {
    if (v <= 1) return 1;
    const double p = std::pow(10.0, std::floor(std::log10(v)));
    for (double m : {1.0, 2.0, 2.5, 5.0, 10.0})
        if (m * p >= v) return m * p;
    return 10 * p;
}

void ChartWidget::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), palette().base());
    p.setPen(palette().mid().color());
    p.drawRect(rect().adjusted(0, 0, -1, -1));

    if (bins_.isEmpty()) {
        p.setPen(palette().text().color());
        p.drawText(rect(), Qt::AlignCenter, emptyText_.isEmpty() ? tr("No errors in the selected range.") : emptyText_);
        return;
    }

    const QFontMetrics fm(font());
    const int left = fm.horizontalAdvance(QStringLiteral("00000")) + 12;
    const int top = fm.height() + 14, bottom = height() - fm.height() - 10, right = width() - 12;
    plot_ = QRect(QPoint(left, top), QPoint(right, bottom));
    if (plot_.width() < 40 || plot_.height() < 20) return;

    const int maxTotal = *std::max_element(totals_.begin(), totals_.end());
    // Whole-number gridlines: up to 4 steps, each an integer.
    double yMax = niceCeil(maxTotal);
    const int ticks = yMax < 4 ? std::max(1, int(yMax)) : 4;
    if (ticks == 4 && std::fmod(yMax, 4.0) != 0) yMax = std::ceil(yMax / 4.0) * 4.0;

    // Title
    QFont bold = font();
    bold.setBold(true);
    p.setFont(bold);
    p.setPen(palette().text().color());
    const QString unit = binDays_ == 1 ? tr("day") : binDays_ == 7 ? tr("week") : tr("%1 days").arg(binDays_);
    p.drawText(QRect(left, 4, right - left, top - 4), Qt::AlignLeft | Qt::AlignVCenter, tr("Errors per %1").arg(unit));
    p.setFont(font());

    // Grid and y labels
    QColor grid = palette().text().color();
    grid.setAlpha(28);
    QColor axisText = palette().text().color();
    axisText.setAlpha(150);
    for (int k = 0; k <= ticks; ++k) {
        const int y = bottom - int(plot_.height() * double(k) / ticks);
        if (k > 0) { p.setPen(grid); p.drawLine(left, y, right, y); }
        p.setPen(axisText);
        p.drawText(QRect(0, y - fm.height() / 2, left - 6, fm.height()), Qt::AlignRight | Qt::AlignVCenter,
                   QString::number(qint64(std::llround(yMax * k / ticks))));
    }

    // Bars
    const int n = int(bins_.size());
    const double bw = double(plot_.width()) / n;
    const int gap = bw >= 6 ? 1 : 0;
    for (int b = 0; b < n; ++b) {
        const int x0 = left + int(b * bw), x1 = std::max(x0 + 1, left + int((b + 1) * bw) - gap);
        if (b == hover_) {
            QColor h = palette().highlight().color();
            h.setAlpha(40);
            p.fillRect(QRect(QPoint(x0, top), QPoint(x1 - 1, bottom)), h);
        }
        double acc = 0;
        for (int c = 0; c < kColors; ++c) {
            if (!bins_[b][c]) continue;
            int yTop = bottom - int((acc + bins_[b][c]) * plot_.height() / yMax);
            const int yBot = bottom - int(acc * plot_.height() / yMax);
            if (yBot - yTop < 1) yTop = yBot - 1;
            p.fillRect(QRect(x0, yTop, x1 - x0, yBot - yTop), color(c));
            acc += bins_[b][c];
        }
    }
    p.setPen(axisText);
    p.drawLine(left, bottom, right, bottom);

    // X labels
    const QRect xl(left, bottom + 4, right - left, fm.height());
    p.drawText(xl, Qt::AlignLeft, dayText(startDay_));
    p.drawText(xl, Qt::AlignRight, dayText(endDay_));
    if (plot_.width() > fm.horizontalAdvance(QStringLiteral("0000-00-00")) * 4)
        p.drawText(xl, Qt::AlignHCenter, dayText(startDay_ + (endDay_ - startDay_) / 2));
}

int ChartWidget::binAt(int x) const {
    if (bins_.isEmpty() || x < plot_.left() || x > plot_.right()) return -1;
    return std::clamp(int(qint64(x - plot_.left()) * bins_.size() / std::max(1, plot_.width())), 0, int(bins_.size()) - 1);
}

void ChartWidget::mouseMoveEvent(QMouseEvent* ev) {
    const int b = binAt(int(ev->position().x()));
    if (b != hover_) {
        hover_ = b;
        update();
    }
    if (b < 0) { QToolTip::hideText(); return; }
    const qint64 d0 = startDay_ + qint64(b) * binDays_;
    const qint64 d1 = std::min(endDay_, d0 + binDays_ - 1);
    const QString range = binDays_ == 1 ? dayText(d0) : dayText(d0) + tr(" to ") + dayText(d1);
    const int n = totals_[b];
    QToolTip::showText(ev->globalPosition().toPoint(),
                       QStringLiteral("%1\n%2 error%3").arg(range).arg(n).arg(n == 1 ? QString() : QStringLiteral("s")), this);
}

void ChartWidget::leaveEvent(QEvent*) {
    hover_ = -1;
    update();
}
