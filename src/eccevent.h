// Platform-neutral model of one logged hardware/ECC error, plus the shared
// decoding helpers used by both the Windows and Linux back ends.
#pragma once

#include <QByteArray>
#include <QPair>
#include <QString>
#include <QVector>

class QIODevice;

struct EccEvent {
    // When / where it was recorded
    qint64 utcMs = 0;          // ms since Unix epoch (UTC); 0 = unknown
    qint64 day = 0;            // local Julian day (derived), 0 = unknown
    QString timeStr;           // local time text (derived unless set by the source)
    QString source;            // "Windows event log", "rasdaemon", "kernel log", ...
    quint32 eventId = 0;       // Windows event ID (0 elsewhere)
    quint8 level = 0;          // Windows event level
    quint64 recordId = 0;      // record number within the source
    int count = 1;             // number of errors this record stands for
    QString provider, computer, message;
    QVector<QPair<QString, QString>> data;   // raw name/value fields
    int rawLen = 0;

    // CPER header (Windows WHEA records)
    bool hasCper = false;
    quint32 cperSeverity = 0xFFFFFFFF;

    // CPER memory error section
    bool hasMem = false;
    quint64 memValid = 0, memStatus = 0, memPhys = 0, memPhysMask = 0;
    quint16 node = 0, card = 0, module = 0, bank = 0, device = 0, row = 0, column = 0, bitPos = 0, rank = 0;
    quint8 memErrType = 0;

    // x86 machine-check registers
    bool hasMca = false;
    quint32 cpuVendor = 0;     // 1 = Intel, 2 = AMD, 0 = other/unknown
    quint32 procNum = 0, mcaBank = 0, apicId = 0;
    quint64 mcgStatus = 0, mcaStatus = 0, mcaAddr = 0, mcaMisc = 0;
    quint64 ipid = 0, synd = 0;   // AMD SMCA extended registers

    // Derived (sources may pre-fill any of these; classify() fills the rest)
    bool isMemory = false, isFatal = false;
    bool umcValid = false;
    quint32 umcChannel = 0, umcCs = 0;
    bool addrValid = false;
    quint64 addr = 0;
    int color = 0;
    QString severity, location, errType, syndrome, addrStr;

    QString key() const { return source + QLatin1Char('#') + QString::number(recordId); }
};

QString hex64(quint64 v);
QString channelLetter(quint32 ch);

// Parses a CPER error record (Windows WHEA RawData) into the event.
void decodeCper(EccEvent& e, const QByteArray& record);

// Fills every derived field the source did not set itself.
void classify(EccEvent& e);

// Multi-line, human-readable description used by the details pane.
QString buildDetails(const EccEvent& e);

// Writes the given rows as UTF-8 CSV (with BOM). Returns false on I/O error.
bool writeCsv(QIODevice& out, const QVector<EccEvent>& all, const QVector<int>& rows);
