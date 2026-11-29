// Linux back end.
//
// Error history, in order of preference:
//   1. rasdaemon's SQLite database (/var/lib/rasdaemon/ras-mc_ctl.db):
//      mc_event rows are memory-controller (EDAC) errors with DIMM labels,
//      mce_record rows are raw machine checks (shown under "all hardware").
//   2. Kernel log lines "EDAC MCn: k CE|UE ... on <label> (...)" read from the
//      systemd journal (all boots), or from a saved text log.
// Plus, always: the kernel's EDAC per-DIMM counters in sysfs (since boot).
#include "source.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QLocale>
#include <QProcess>
#include <QRegularExpression>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QSqlRecord>
#include <QTimeZone>
#include <QTimer>
#include <QVariant>

#include <atomic>

static const char* const kRasDbPaths[] = {"/var/lib/rasdaemon/ras-mc_ctl.db", "/var/lib/ras/ras-mc_ctl.db"};
static const char* kEdacRoot = "/sys/devices/system/edac/mc";

static QString findRasDb() {
    for (const char* p : kRasDbPaths)
        if (QFileInfo::exists(QLatin1String(p))) return QLatin1String(p);
    return QString();
}

static bool looksLikeSqlite(const QString& path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return false;
    return f.read(16) == QByteArray("SQLite format 3\0", 16);
}

// "2026-11-28 10:17:22 +0100" (rasdaemon) or ISO-8601 variants.
static qint64 parseTimestamp(const QString& s) {
    static const QRegularExpression re(
        QStringLiteral(R"(^(\d{4}-\d\d-\d\d)[ T](\d\d:\d\d:\d\d)(?:[.,](\d+))?\s*(Z|[+-]\d\d:?\d\d)?)"));
    const auto m = re.match(s.trimmed());
    if (!m.hasMatch()) return 0;
    const QDate d = QDate::fromString(m.captured(1), Qt::ISODate);
    const QTime t = QTime::fromString(m.captured(2), QStringLiteral("HH:mm:ss"));
    if (!d.isValid() || !t.isValid()) return 0;
    const QString tz = m.captured(4);
    if (tz.isEmpty()) return QDateTime(d, t).toMSecsSinceEpoch();   // no offset: local time
    qint64 ms = QDateTime(d, t, QTimeZone::UTC).toMSecsSinceEpoch();
    if (tz != QLatin1String("Z")) {
        QString digits = tz.mid(1);
        digits.remove(QLatin1Char(':'));
        const int offMin = digits.left(2).toInt() * 60 + digits.mid(2, 2).toInt();
        ms -= qint64(tz[0] == QLatin1Char('-') ? -offMin : offMin) * 60000;
    }
    return ms;
}

// Turns an EDAC label into the same wording the Windows decoder uses where
// possible ("Channel A, CS0"); otherwise keeps the label (often a real slot
// name such as "DIMM_A1" when the BIOS/DMI or ras-mc-ctl provides one).
static QString edacLocation(int mc, const QString& label, int top, int mid, int low) {
    static const QRegularExpression csrowRe(QStringLiteral(R"(^mc#(\d+)csrow#(\d+)channel#(\d+)$)"));
    const auto m = csrowRe.match(label.trimmed());
    if (m.hasMatch()) {
        const int mcN = m.captured(1).toInt();
        QString s = QStringLiteral("Channel %1, CS%2").arg(channelLetter(m.captured(3).toUInt())).arg(m.captured(2));
        return mcN ? QStringLiteral("MC%1 ").arg(mcN) + s : s;
    }
    if (!label.trimmed().isEmpty() && !label.contains(QLatin1String("unknown"), Qt::CaseInsensitive))
        return label.trimmed();
    QStringList layers;
    for (int v : {top, mid, low})
        if (v >= 0) layers << QString::number(v);
    return layers.isEmpty() ? QStringLiteral("MC%1 (unknown DIMM)").arg(mc)
                            : QStringLiteral("MC%1 location %2").arg(mc).arg(layers.join(QLatin1Char('/')));
}

static void addRecordFields(EccEvent& e, const QSqlRecord& rec) {
    for (int i = 0; i < rec.count(); ++i) {
        const QString v = rec.value(i).toString();
        if (!v.isEmpty()) e.data.append({rec.fieldName(i), v});
    }
}

static qint64 recInt(const QSqlRecord& r, const char* name, qint64 def = 0) {
    const int i = r.indexOf(QLatin1String(name));
    if (i < 0 || r.isNull(i)) return def;
    bool ok = false;
    const qint64 v = r.value(i).toLongLong(&ok);
    return ok ? v : def;
}
static QString recStr(const QSqlRecord& r, const char* name) {
    const int i = r.indexOf(QLatin1String(name));
    return i < 0 ? QString() : r.value(i).toString();
}

static bool loadRasdaemon(const QString& path, LoadResult& res) {
    static std::atomic<int> serial{0};
    const QString conn = QStringLiteral("ras-%1").arg(++serial);
    bool ok = false;
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), conn);
        db.setDatabaseName(path);
        db.setConnectOptions(QStringLiteral("QSQLITE_OPEN_READONLY"));
        if (!db.open()) {
            res.notes << QStringLiteral("Could not open %1: %2").arg(path, db.lastError().text());
        } else {
            const QStringList tables = db.tables();
            if (!tables.contains(QLatin1String("mc_event"))) {
                res.notes << QStringLiteral("%1 has no mc_event table - is it a rasdaemon database?").arg(path);
            } else {
                ok = true;
                QSqlQuery qy(db);
                qy.setForwardOnly(true);
                if (qy.exec(QStringLiteral("SELECT * FROM mc_event"))) {
                    while (qy.next()) {
                        const QSqlRecord r = qy.record();
                        EccEvent e;
                        e.source = QStringLiteral("rasdaemon");
                        e.recordId = quint64(recInt(r, "id"));
                        e.utcMs = parseTimestamp(recStr(r, "timestamp"));
                        if (!e.utcMs) e.timeStr = recStr(r, "timestamp");
                        e.count = int(qMax<qint64>(1, recInt(r, "err_count", 1)));
                        e.isMemory = true;
                        const QString type = recStr(r, "err_type");
                        e.severity = type.isEmpty() ? QStringLiteral("Corrected") : type;
                        const bool uc = type.contains(QLatin1String("Uncorrected"), Qt::CaseInsensitive) ||
                                        type.contains(QLatin1String("Fatal"), Qt::CaseInsensitive);
                        const bool deferred = type.contains(QLatin1String("Deferred"), Qt::CaseInsensitive);
                        e.errType = uc ? QStringLiteral("Uncorrectable ECC (DRAM)")
                                       : deferred ? QStringLiteral("Deferred error (DRAM)") : QStringLiteral("Correctable ECC (DRAM)");
                        const QString msg = recStr(r, "err_msg");
                        if (!msg.isEmpty()) e.message = msg;
                        e.location = edacLocation(int(recInt(r, "mc")), recStr(r, "label"), int(recInt(r, "top_layer", -1)),
                                                  int(recInt(r, "middle_layer", -1)), int(recInt(r, "lower_layer", -1)));
                        const qint64 addr = recInt(r, "address");
                        if (addr) { e.addrValid = true; e.addr = quint64(addr); }
                        const qint64 syn = recInt(r, "syndrome");
                        if (syn) e.syndrome = QStringLiteral("0x") + QString::number(quint64(syn), 16).toUpper();
                        addRecordFields(e, r);
                        classify(e);
                        res.events.append(std::move(e));
                    }
                }
                const bool haveMc = !res.events.isEmpty();
                if (tables.contains(QLatin1String("mce_record")) &&
                    qy.exec(QStringLiteral("SELECT * FROM mce_record"))) {
                    while (qy.next()) {
                        const QSqlRecord r = qy.record();
                        EccEvent e;
                        e.source = QStringLiteral("rasdaemon MCE");
                        e.recordId = quint64(recInt(r, "id"));
                        e.utcMs = parseTimestamp(recStr(r, "timestamp"));
                        if (!e.utcMs) e.timeStr = recStr(r, "timestamp");
                        e.hasMca = true;
                        const qint64 vendor = recInt(r, "cpuvendor", -1);   // kernel X86_VENDOR_*
                        e.cpuVendor = vendor == 0 ? 1 : (vendor == 2 || vendor == 9) ? 2 : 0;
                        e.mcaStatus = quint64(recInt(r, "status"));
                        e.mcaAddr = quint64(recInt(r, "addr"));
                        e.mcaMisc = quint64(recInt(r, "misc"));
                        e.mcgStatus = quint64(recInt(r, "mcgstatus"));
                        e.mcaBank = quint32(recInt(r, "bank"));
                        e.procNum = quint32(recInt(r, "cpu"));
                        e.apicId = quint32(recInt(r, "apicid"));
                        e.ipid = quint64(recInt(r, "ipid"));
                        e.synd = quint64(recInt(r, "synd"));
                        QStringList msg;
                        for (const char* f : {"bank_name", "error_msg", "mcistatus_msg", "mcastatus_msg", "user_action"}) {
                            const QString v = recStr(r, f);
                            if (!v.isEmpty()) msg << v;
                        }
                        e.message = msg.join(QLatin1Char('\n'));
                        addRecordFields(e, r);
                        classify(e);
                        // Memory-controller machine checks duplicate the mc_event rows.
                        const bool memCtl = e.umcValid || recStr(r, "bank_name").contains(QLatin1String("memory controller"), Qt::CaseInsensitive);
                        if (memCtl && haveMc) continue;
                        if (memCtl) e.isMemory = true;
                        res.events.append(std::move(e));
                    }
                }
            }
            db.close();
        }
    }
    QSqlDatabase::removeDatabase(conn);
    return ok;
}

// --- Kernel log -------------------------------------------------------------
static EccEvent* parseEdacLine(const QString& text, LoadResult& res) {
    static const QRegularExpression re(
        QStringLiteral(R"(EDAC MC(\d+): (\d+) (CE|UE) (.*?)\s*on (.+?) \(([^)]*)\))"));
    const auto m = re.match(text);
    if (!m.hasMatch()) return nullptr;
    EccEvent e;
    e.source = QStringLiteral("kernel log");
    e.isMemory = true;
    e.count = qMax(1, m.captured(2).toInt());
    const bool uc = m.captured(3) == QLatin1String("UE");
    e.severity = uc ? QStringLiteral("Uncorrected") : QStringLiteral("Corrected");
    e.errType = uc ? QStringLiteral("Uncorrectable ECC (DRAM)") : QStringLiteral("Correctable ECC (DRAM)");
    e.message = text.mid(m.capturedStart(0)).trimmed();
    const QString detail = m.captured(4).trimmed();
    if (!detail.isEmpty()) e.data.append({QStringLiteral("detail"), detail});
    e.data.append({QStringLiteral("label"), m.captured(5)});

    quint64 page = 0, offset = 0;
    int csrow = -1, channel = -1;
    for (const QString& kv : m.captured(6).split(QLatin1Char(' '), Qt::SkipEmptyParts)) {
        const int c = kv.indexOf(QLatin1Char(':'));
        if (c <= 0) continue;
        const QString k = kv.left(c), v = kv.mid(c + 1);
        e.data.append({k, v});
        if (k == QLatin1String("page")) page = v.toULongLong(nullptr, 0);
        else if (k == QLatin1String("offset")) offset = v.toULongLong(nullptr, 0);
        else if (k == QLatin1String("syndrome")) { const quint64 s = v.toULongLong(nullptr, 0); if (s) e.syndrome = QStringLiteral("0x") + QString::number(s, 16).toUpper(); }
        else if (k == QLatin1String("csrow")) csrow = v.toInt();
        else if (k == QLatin1String("channel")) channel = v.toInt();
    }
    if (page || offset) { e.addrValid = true; e.addr = (page << 12) + offset; }
    e.location = edacLocation(m.captured(1).toInt(), m.captured(5), csrow, channel, -1);
    res.events.append(std::move(e));
    return &res.events.last();
}

// Accepts journalctl short-unix / short-iso output, "dmesg -T", and classic
// syslog ("Nov 28 10:17:22 host kernel: ...") lines.
static qint64 parseLineTime(const QString& line, QString* rest) {
    static const QRegularExpression unixRe(QStringLiteral(R"(^(\d{9,11})(?:\.(\d{1,6}))?\s)"));
    static const QRegularExpression isoRe(QStringLiteral(R"(^(\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d(?:[.,]\d+)?(?:Z|[+-]\d\d:?\d\d)?)\s)"));
    static const QRegularExpression dmesgTRe(QStringLiteral(R"(^\[(\w{3} \w{3} +\d+ \d\d:\d\d:\d\d \d{4})\]\s)"));
    static const QRegularExpression syslogRe(QStringLiteral(R"(^(\w{3}) +(\d+) (\d\d:\d\d:\d\d)\s)"));
    QRegularExpressionMatch m;
    if ((m = unixRe.match(line)).hasMatch()) {
        *rest = line.mid(m.capturedEnd(0));
        return m.captured(1).toLongLong() * 1000 + m.captured(2).leftJustified(3, QLatin1Char('0')).left(3).toInt();
    }
    if ((m = isoRe.match(line)).hasMatch()) {
        *rest = line.mid(m.capturedEnd(0));
        return parseTimestamp(m.captured(1));
    }
    if ((m = dmesgTRe.match(line)).hasMatch()) {
        *rest = line.mid(m.capturedEnd(0));
        QString s = m.captured(1).simplified();
        const QDateTime dt = QLocale::c().toDateTime(s, QStringLiteral("ddd MMM d HH:mm:ss yyyy"));
        return dt.isValid() ? dt.toMSecsSinceEpoch() : 0;
    }
    if ((m = syslogRe.match(line)).hasMatch()) {
        *rest = line.mid(m.capturedEnd(0));
        const QDate today = QDate::currentDate();
        QDateTime dt = QLocale::c().toDateTime(
            QStringLiteral("%1 %2 %3 %4").arg(m.captured(1)).arg(m.captured(2)).arg(today.year()).arg(m.captured(3)),
            QStringLiteral("MMM d yyyy HH:mm:ss"));
        if (dt.isValid() && dt.date() > today) dt = dt.addYears(-1);   // syslog omits the year
        return dt.isValid() ? dt.toMSecsSinceEpoch() : 0;
    }
    *rest = line;
    return 0;
}

static int parseKernelLog(const QByteArray& text, LoadResult& res) {
    int found = 0;
    quint64 n = 0;
    for (const QByteArray& raw : text.split('\n')) {
        ++n;
        if (!raw.contains("EDAC")) continue;
        const QString line = QString::fromUtf8(raw).trimmed();
        QString rest;
        const qint64 ms = parseLineTime(line, &rest);
        if (EccEvent* e = parseEdacLine(rest, res)) {
            e->utcMs = ms;
            e->recordId = n;
            classify(*e);
            ++found;
        }
    }
    return found;
}

static bool loadJournal(LoadResult& res) {
    auto run = [](const QStringList& args, QByteArray* out, QString* err) {
        QProcess p;
        p.start(QStringLiteral("journalctl"), args);
        if (!p.waitForStarted(5000)) { *err = QStringLiteral("journalctl is not available"); return false; }
        p.closeWriteChannel();
        p.waitForFinished(120000);
        *out = p.readAllStandardOutput();
        *err = QString::fromLocal8Bit(p.readAllStandardError()).trimmed();
        return p.exitStatus() == QProcess::NormalExit && (p.exitCode() == 0 || p.exitCode() == 1);
    };
    const QStringList base = {QStringLiteral("_TRANSPORT=kernel"), QStringLiteral("-o"), QStringLiteral("short-unix"),
                              QStringLiteral("--no-pager"), QStringLiteral("-q")};
    QByteArray out;
    QString err;
    // --grep needs a PCRE-enabled journalctl; fall back to filtering ourselves.
    if (!run(base + QStringList{QStringLiteral("--grep"), QStringLiteral("EDAC MC")}, &out, &err) || err.contains(QLatin1String("grep")))
        if (!run(base, &out, &err)) {
            res.notes << QStringLiteral("Could not read the kernel journal: %1").arg(err.isEmpty() ? QStringLiteral("unknown error") : err);
            return false;
        }
    parseKernelLog(out, res);
    if (!err.isEmpty() && err.contains(QLatin1String("not seeing messages"), Qt::CaseInsensitive))
        res.notes << QStringLiteral("journalctl can't show all kernel messages to this user - add yourself to the "
                                    "'systemd-journal' or 'adm' group, or run as root.");
    return true;
}

// --- EDAC sysfs counters ----------------------------------------------------
static QString readSys(const QString& path) {
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()).trimmed() : QString();
}

static void readEdacCounters(LoadResult& res) {
    const QDir root{QString::fromLatin1(kEdacRoot)};
    if (!root.exists()) {
        res.notes << QStringLiteral("No EDAC memory controller driver is loaded (%1 is missing), so the kernel is not "
                                    "reporting ECC errors. ECC may be unsupported or disabled, or the driver "
                                    "(e.g. amd64_edac, ie31200_edac, skx_edac) is not loaded.")
                         .arg(QLatin1String(kEdacRoot));
        return;
    }
    const QStringList mcs = root.entryList({QStringLiteral("mc*")}, QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QString& mc : mcs) {
        QDir mcDir(root.filePath(mc));
        QStringList dimms = mcDir.entryList({QStringLiteral("dimm*"), QStringLiteral("rank*")}, QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
        bool any = false;
        for (const QString& dm : dimms) {
            const QString p = mcDir.filePath(dm) + QLatin1Char('/');
            const QString label = readSys(p + QStringLiteral("dimm_label"));
            const QString loc = readSys(p + QStringLiteral("dimm_location"));
            if (readSys(p + QStringLiteral("size")) == QLatin1String("0")) continue;   // empty slot
            EdacCounter c;
            c.name = mc.toUpper() + QLatin1Char(' ') +
                     (label.isEmpty() ? loc : (loc.isEmpty() ? label : label + QStringLiteral(" (") + loc + QLatin1Char(')')));
            c.ce = readSys(p + QStringLiteral("dimm_ce_count")).toLongLong();
            c.ue = readSys(p + QStringLiteral("dimm_ue_count")).toLongLong();
            res.counters.append(c);
            any = true;
        }
        if (!any) {
            EdacCounter c;
            c.name = mc.toUpper() + QStringLiteral(" (whole controller)");
            c.ce = readSys(mcDir.filePath(QStringLiteral("ce_count"))).toLongLong();
            c.ue = readSys(mcDir.filePath(QStringLiteral("ue_count"))).toLongLong();
            res.counters.append(c);
        }
    }
}

LoadResult loadEvents(const QString& file) {
    LoadResult res;
    if (!file.isEmpty()) {
        res.sourceName = file;
        if (looksLikeSqlite(file)) {
            if (!loadRasdaemon(file, res)) res.error = res.notes.isEmpty() ? QStringLiteral("Could not read %1").arg(file) : res.notes.takeLast();
        } else {
            QFile f(file);
            if (!f.open(QIODevice::ReadOnly)) res.error = QStringLiteral("Could not open %1: %2").arg(file, f.errorString());
            else if (parseKernelLog(f.readAll(), res) == 0)
                res.notes << QStringLiteral("No \"EDAC MCn: ... CE/UE ...\" lines were found in this file.");
        }
    } else {
        const QString db = findRasDb();
        if (!db.isEmpty() && loadRasdaemon(db, res)) {
            res.sourceName = QStringLiteral("rasdaemon (%1)").arg(db);
        } else {
            if (db.isEmpty())
                res.notes << QStringLiteral("rasdaemon is not installed or not running. Install and enable it "
                                            "(e.g. \"sudo apt install rasdaemon\" or \"sudo dnf install rasdaemon\", then "
                                            "\"sudo systemctl enable --now rasdaemon\") to keep a permanent error history "
                                            "with DIMM labels.");
            loadJournal(res);
            res.sourceName = QStringLiteral("Kernel log (journal)");
        }
        readEdacCounters(res);
    }
    return res;
}

QString liveSourceLabel() { return QStringLiteral("This computer"); }
QString openFileFilter() {
    return QStringLiteral("rasdaemon database (*.db);;Kernel log text (*.log *.txt);;All files (*)");
}

// --- Live notifications: watch the rasdaemon database, poll otherwise --------
struct LiveWatcher::Impl {
    QFileSystemWatcher* fs = nullptr;
    QTimer* timer = nullptr;
};

LiveWatcher::LiveWatcher(QObject* parent) : QObject(parent), d(new Impl) {
    d->fs = new QFileSystemWatcher(this);
    d->timer = new QTimer(this);
    d->timer->setInterval(120000);
    connect(d->fs, &QFileSystemWatcher::fileChanged, this, [this](const QString& path) {
        if (!d->fs->files().contains(path) && QFileInfo::exists(path)) d->fs->addPath(path);   // re-arm after replace
        emit changed();
    });
    connect(d->timer, &QTimer::timeout, this, &LiveWatcher::changed);
}

LiveWatcher::~LiveWatcher() { delete d; }

void LiveWatcher::setEnabled(bool on) {
    if (!d->fs->files().isEmpty()) d->fs->removePaths(d->fs->files());
    d->timer->stop();
    if (!on) return;
    const QString db = findRasDb();
    if (!db.isEmpty()) d->fs->addPath(db);
    d->timer->start();   // EDAC counters and the journal have no change notification
}
