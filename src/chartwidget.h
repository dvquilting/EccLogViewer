#pragma once

#include "eccevent.h"

#include <QColor>
#include <QWidget>

#include <array>

// Stacked bar chart of error counts per day/week/..., coloured by location.
class ChartWidget : public QWidget {
    Q_OBJECT
public:
    static constexpr int kColors = 8;
    static QColor color(int i);

    explicit ChartWidget(QWidget* parent = nullptr);

    // startDay/endDay are local Julian days; events with day == 0 are skipped.
    void setData(const QVector<EccEvent>* all, const QVector<int>& rows, qint64 startDay, qint64 endDay);
    void setEmptyText(const QString& text);

    QSize sizeHint() const override { return {700, 200}; }
    QSize minimumSizeHint() const override { return {300, 140}; }

protected:
    void paintEvent(QPaintEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void leaveEvent(QEvent*) override;
    void resizeEvent(QResizeEvent*) override;

private:
    int binAt(int x) const;
    void rebuild();

    const QVector<EccEvent>* all_ = nullptr;
    QVector<int> rows_;

    QVector<std::array<int, kColors>> bins_;
    QVector<int> totals_;
    qint64 startDay_ = 0, endDay_ = 0;
    int binDays_ = 1;
    int hover_ = -1;
    QRect plot_;
    QString emptyText_;
};
