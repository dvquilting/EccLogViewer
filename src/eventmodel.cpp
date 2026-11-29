#include "eventmodel.h"

#include <QBrush>
#include <QColor>

#include <algorithm>

EventModel::EventModel(QObject* parent) : QAbstractTableModel(parent) {}

void EventModel::setRows(const QVector<EccEvent>* all, QVector<int> rows) {
    beginResetModel();
    all_ = all;
    rows_ = std::move(rows);
    sortRows();
    endResetModel();
}

int EventModel::rowForKey(const QString& key) const {
    if (!all_ || key.isEmpty()) return -1;
    for (int i = 0; i < rows_.size(); ++i)
        if ((*all_)[rows_[i]].key() == key) return i;
    return -1;
}

int EventModel::rowCount(const QModelIndex& parent) const { return parent.isValid() ? 0 : int(rows_.size()); }
int EventModel::columnCount(const QModelIndex& parent) const { return parent.isValid() ? 0 : ColumnCount; }

QVariant EventModel::data(const QModelIndex& index, int role) const {
    if (!all_ || !index.isValid() || index.row() >= rows_.size()) return {};
    const EccEvent& e = (*all_)[rows_[index.row()]];
    if (role == Qt::DisplayRole) {
        switch (index.column()) {
        case Time: return e.timeStr;
        case Severity: return e.severity;
        case Location: return e.location;
        case Count: return e.count;
        case ErrType: return e.errType;
        case Address: return e.addrStr;
        case Syndrome: return e.syndrome;
        case Bank: return e.hasMca ? QVariant(e.mcaBank) : QVariant();
        case EventId: return e.eventId ? QVariant(e.eventId) : QVariant();
        case Record: return QVariant::fromValue(e.recordId);
        }
    } else if (role == Qt::TextAlignmentRole) {
        switch (index.column()) {
        case Count: case Bank: case EventId: case Record:
            return QVariant(Qt::AlignRight | Qt::AlignVCenter);
        }
        return QVariant(Qt::AlignLeft | Qt::AlignVCenter);
    } else if (role == Qt::ForegroundRole && e.isFatal) {
        return QBrush(QColor(200, 30, 30));
    }
    return {};
}

QVariant EventModel::headerData(int section, Qt::Orientation o, int role) const {
    if (o != Qt::Horizontal || role != Qt::DisplayRole) return {};
    static const char* names[] = {"Time", "Severity", "Location", "Count", "Error type",
                                  "Address", "Syndrome", "MCA bank", "Event ID", "Record #"};
    return section >= 0 && section < ColumnCount ? QString::fromLatin1(names[section]) : QVariant();
}

void EventModel::sort(int column, Qt::SortOrder order) {
    emit layoutAboutToBeChanged();
    sortCol_ = column;
    sortOrder_ = order;
    const QModelIndexList before = persistentIndexList();
    QVector<int> beforeEvents;
    for (const QModelIndex& i : before) beforeEvents << eventIndex(i.row());
    sortRows();
    QModelIndexList after;
    for (int k = 0; k < before.size(); ++k) {
        const int row = int(rows_.indexOf(beforeEvents[k]));
        after << (row >= 0 ? index(row, before[k].column()) : QModelIndex());
    }
    changePersistentIndexList(before, after);
    emit layoutChanged();
}

void EventModel::sortRows() {
    if (!all_) return;
    const QVector<EccEvent>& all = *all_;
    auto cmp = [&](const EccEvent& a, const EccEvent& b, int col) -> int {
        auto c = [](auto x, auto y) { return x < y ? -1 : (y < x ? 1 : 0); };
        switch (col) {
        case Time: return c(a.utcMs, b.utcMs);
        case Severity: return c(a.severity, b.severity);
        case Location: return c(a.location, b.location);
        case Count: return c(a.count, b.count);
        case ErrType: return c(a.errType, b.errType);
        case Address: return c(a.addrValid ? a.addr : 0, b.addrValid ? b.addr : 0);
        case Syndrome: return c(a.syndrome, b.syndrome);
        case Bank: return c(a.hasMca ? qint64(a.mcaBank) : -1, b.hasMca ? qint64(b.mcaBank) : -1);
        case EventId: return c(a.eventId, b.eventId);
        case Record: return c(a.recordId, b.recordId);
        }
        return 0;
    };
    const int col = sortCol_;
    const bool asc = sortOrder_ == Qt::AscendingOrder;
    std::stable_sort(rows_.begin(), rows_.end(), [&](int x, int y) {
        int r = cmp(all[x], all[y], col);
        if (r == 0) r = cmp(all[x], all[y], Time);
        return asc ? r < 0 : r > 0;
    });
}
