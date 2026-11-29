#pragma once

#include "eccevent.h"

#include <QAbstractTableModel>

// Table of the currently visible events (indices into the full event list).
class EventModel : public QAbstractTableModel {
    Q_OBJECT
public:
    enum Column { Time, Severity, Location, Count, ErrType, Address, Syndrome, Bank, EventId, Record, ColumnCount };

    explicit EventModel(QObject* parent = nullptr);

    void setRows(const QVector<EccEvent>* all, QVector<int> rows);
    const QVector<int>& rows() const { return rows_; }
    int eventIndex(int row) const { return row >= 0 && row < rows_.size() ? rows_[row] : -1; }
    int rowForKey(const QString& key) const;

    int rowCount(const QModelIndex& parent = {}) const override;
    int columnCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    QVariant headerData(int section, Qt::Orientation o, int role = Qt::DisplayRole) const override;
    void sort(int column, Qt::SortOrder order = Qt::AscendingOrder) override;

private:
    void sortRows();
    const QVector<EccEvent>* all_ = nullptr;
    QVector<int> rows_;
    int sortCol_ = Time;
    Qt::SortOrder sortOrder_ = Qt::DescendingOrder;
};
