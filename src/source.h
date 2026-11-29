// Platform back ends: where the error records come from.
//   Windows: System event log (WHEA-Logger) or a saved .evtx file.
//   Linux:   rasdaemon's SQLite database, else the kernel log (journal),
//            plus the kernel's EDAC per-DIMM counters.
#pragma once

#include "eccevent.h"

#include <QObject>
#include <QStringList>

struct EdacCounter {
    QString name;
    qint64 ce = 0, ue = 0;
};

struct LoadResult {
    QVector<EccEvent> events;
    QVector<EdacCounter> counters;   // Linux only: running totals since boot
    QString sourceName;              // short description of what was read
    QString error;                   // fatal problem reading the source
    QStringList notes;               // non-fatal hints for the user
    qint64 oldestMs = 0;             // oldest record the source still holds
};

// Reads everything from the live system (file empty) or from a saved file.
// Safe to call from a worker thread.
LoadResult loadEvents(const QString& file);

QString liveSourceLabel();   // button text for "read this computer"
QString openFileFilter();    // QFileDialog filter for saved logs

// Emits changed() when the live source records something new.
class LiveWatcher : public QObject {
    Q_OBJECT
public:
    explicit LiveWatcher(QObject* parent = nullptr);
    ~LiveWatcher() override;
    void setEnabled(bool on);
signals:
    void changed();
private:
    struct Impl;
    Impl* d;
};
