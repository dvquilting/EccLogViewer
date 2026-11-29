#include "eccevent.h"

#include <QDateTime>
#include <QIODevice>
#include <QStringList>

#include <iterator>
#include <algorithm>
#include <cstring>

// CPER section type GUIDs, in their in-memory (little-endian) byte layout.
static const unsigned char kMemSection[16] = {0x14, 0x11, 0xBC, 0xA5, 0x64, 0x6F, 0xDE, 0x4E,
                                              0xB8, 0x63, 0x3E, 0x83, 0xED, 0x7C, 0x83, 0xB1};
static const unsigned char kMcaSection[16] = {0x01, 0x1D, 0x1E, 0x8A, 0xF9, 0x42, 0x57, 0x45,
                                              0x9C, 0x33, 0x56, 0x5E, 0x5C, 0xC3, 0xF7, 0xE8};

QString hex64(quint64 v) {
    return QStringLiteral("0x") + QString::number(v, 16).toUpper().rightJustified(16, QLatin1Char('0'));
}

QString channelLetter(quint32 ch) {
    return QString(QChar(char16_t(u'A' + std::min<quint32>(ch, 25))));
}

template <class T> static T rd(const QByteArray& b, qsizetype o) {
    T v{};
    if (o >= 0 && o + qsizetype(sizeof(T)) <= b.size()) std::memcpy(&v, b.constData() + o, sizeof(T));
    return v;   // CPER is little-endian, as are all supported targets
}

void decodeCper(EccEvent& e, const QByteArray& b) {
    if (b.size() < 128 || std::memcmp(b.constData(), "CPER", 4) != 0) return;
    e.hasCper = true;
    const quint16 count = rd<quint16>(b, 10);
    e.cperSeverity = rd<quint32>(b, 12);
    for (int i = 0; i < count && i < 64; ++i) {
        const qsizetype d = 128 + 72 * qsizetype(i);
        if (d + 72 > b.size()) break;
        const quint32 off = rd<quint32>(b, d), len = rd<quint32>(b, d + 4);
        if (qsizetype(off) + qsizetype(len) > b.size()) continue;
        const char* type = b.constData() + d + 16;
        if (std::memcmp(type, kMemSection, 16) == 0 && len >= 80) {
            e.hasMem = true;
            e.memValid = rd<quint64>(b, off + 0);
            e.memStatus = rd<quint64>(b, off + 8);
            e.memPhys = rd<quint64>(b, off + 16);
            e.memPhysMask = rd<quint64>(b, off + 24);
            e.node = rd<quint16>(b, off + 32);
            e.card = rd<quint16>(b, off + 34);
            e.module = rd<quint16>(b, off + 36);
            e.bank = rd<quint16>(b, off + 38);
            e.device = rd<quint16>(b, off + 40);
            e.row = rd<quint16>(b, off + 42);
            e.column = rd<quint16>(b, off + 44);
            e.bitPos = rd<quint16>(b, off + 46);
            e.memErrType = rd<quint8>(b, off + 72);
            e.rank = rd<quint16>(b, off + 74);
        } else if (std::memcmp(type, kMcaSection, 16) == 0 && len >= 88) {
            // WHEA_XPF_MCA_SECTION (packed)
            e.hasMca = true;
            e.cpuVendor = rd<quint32>(b, off + 4);
            e.procNum = rd<quint32>(b, off + 16);
            e.mcgStatus = rd<quint64>(b, off + 20);
            e.mcaBank = rd<quint32>(b, off + 36);
            e.mcaStatus = rd<quint64>(b, off + 40);
            e.mcaAddr = rd<quint64>(b, off + 48);
            e.mcaMisc = rd<quint64>(b, off + 56);
            e.apicId = rd<quint32>(b, off + 68);
            e.ipid = rd<quint64>(b, off + 72);   // AMD: MCA_IPID
            e.synd = rd<quint64>(b, off + 80);   // AMD: MCA_SYND
        }
    }
}

static QString memErrTypeName(quint8 t) {
    static const char* names[] = {
        "Unknown", "No error", "Single-bit ECC", "Multi-bit ECC", "Single-symbol ChipKill ECC",
        "Multi-symbol ChipKill ECC", "Master abort", "Target abort", "Parity error",
        "Watchdog timeout", "Invalid address", "Mirror broken", "Memory sparing",
        "Scrub corrected", "Scrub uncorrected", "Physical memory map-out"};
    return QString::fromLatin1(t < std::size(names) ? names[t] : "Other");
}

static bool bit(quint64 v, int b) { return (v >> b) & 1; }

static const char* const kFatalWords[] = {"Uncorrected", "Fatal", "Critical", "Error"};

void classify(EccEvent& e) {
    if (e.eventId == 46 || e.eventId == 47 || e.eventId == 48 || e.hasMem) e.isMemory = true;

    // Severity
    if (e.severity.isEmpty()) {
        if (e.hasCper) {
            switch (e.cperSeverity) {
            case 0: e.severity = QStringLiteral("Recoverable"); break;
            case 1: e.severity = QStringLiteral("Fatal"); break;
            case 2: e.severity = QStringLiteral("Corrected"); break;
            case 3: e.severity = QStringLiteral("Informational"); break;
            default: e.severity = QStringLiteral("?"); break;
            }
        } else if (e.hasMca) {
            e.severity = bit(e.mcaStatus, 61) ? QStringLiteral("Uncorrected") : QStringLiteral("Corrected");
        } else {
            switch (e.level) {
            case 1: e.severity = QStringLiteral("Critical"); break;
            case 2: e.severity = QStringLiteral("Error"); break;
            case 3: e.severity = QStringLiteral("Corrected"); break;
            default: e.severity = QStringLiteral("Info"); break;
            }
        }
    }
    for (const char* w : kFatalWords)
        if (e.severity.startsWith(QLatin1String(w), Qt::CaseInsensitive)) e.isFatal = true;
    if (e.eventId == 46 || e.eventId == 48 || e.eventId == 18 || e.eventId == 1) e.isFatal = true;

    // AMD Zen: Unified Memory Controller channel and chip select
    if (e.hasMca && e.cpuVendor == 2) {
        const quint32 hwid = quint32((e.ipid >> 32) & 0xFFF);
        const quint32 mcaType = quint32((e.ipid >> 48) & 0xFFFF);
        if (hwid == 0x96 && mcaType == 0) {
            e.umcValid = true;
            e.umcChannel = quint32(e.ipid & 0xFFFFFFFF) >> 20;
            e.umcCs = quint32(e.synd & 0x7);
        }
        if (e.syndrome.isEmpty() && bit(e.mcaStatus, 53)) {   // SyndV
            const unsigned len = unsigned((e.synd >> 18) & 0x3F);
            quint64 syn = e.synd >> 32;
            if (len && len < 32) syn &= ((1ULL << len) - 1);
            e.syndrome = QStringLiteral("0x") + QString::number(syn, 16).toUpper();
        }
    }

    // Location
    if (e.location.isEmpty()) {
        const quint64 locBits = (1ULL << 3) | (1ULL << 4) | (1ULL << 5) | (1ULL << 6) | (1ULL << 7);
        if (e.hasMem && (e.memValid & locBits)) {
            QStringList parts;
            if (bit(e.memValid, 3)) parts << QStringLiteral("Node %1").arg(e.node);
            if (bit(e.memValid, 4)) parts << QStringLiteral("Card %1").arg(e.card);
            if (bit(e.memValid, 5)) parts << QStringLiteral("Module %1").arg(e.module);
            if (bit(e.memValid, 6)) parts << QStringLiteral("Bank %1").arg(e.bank);
            if (bit(e.memValid, 7)) parts << QStringLiteral("Device %1").arg(e.device);
            e.location = parts.join(QLatin1Char(' '));
        } else if (e.umcValid) {
            e.location = QStringLiteral("Channel %1, CS%2").arg(channelLetter(e.umcChannel)).arg(e.umcCs);
        } else if (e.hasMca) {
            e.location = QStringLiteral("MCA bank %1").arg(e.mcaBank);
        } else {
            e.location = e.isMemory ? QStringLiteral("Unknown (memory)") : QStringLiteral("Other hardware");
        }
    }

    // Address
    if (!e.addrValid) {
        if (e.hasMem && bit(e.memValid, 1)) { e.addrValid = true; e.addr = e.memPhys; }
        else if (e.hasMca && bit(e.mcaStatus, 58)) { e.addrValid = true; e.addr = e.mcaAddr; }
        else {
            for (const auto& kv : e.data)
                if (kv.first.compare(QLatin1String("PhysicalAddress"), Qt::CaseInsensitive) == 0) {
                    bool ok = false;
                    const quint64 v = kv.second.toULongLong(&ok, 0);
                    if (ok) { e.addrValid = true; e.addr = v; }
                }
        }
    }
    if (e.addrValid && e.addrStr.isEmpty()) e.addrStr = hex64(e.addr);

    // Error type
    if (e.errType.isEmpty()) {
        if (e.hasMem && bit(e.memValid, 14)) {
            e.errType = memErrTypeName(e.memErrType);
        } else if (e.hasMca) {
            const bool uc = bit(e.mcaStatus, 61);
            if (e.cpuVendor == 2) {
                if (bit(e.mcaStatus, 45)) e.errType = QStringLiteral("Uncorrectable ECC");
                else if (bit(e.mcaStatus, 44)) e.errType = QStringLiteral("Deferred error");
                else if (bit(e.mcaStatus, 46)) e.errType = QStringLiteral("Correctable ECC");
                else e.errType = uc ? QStringLiteral("Uncorrected") : QStringLiteral("Corrected");
                if (e.umcValid) e.errType += QStringLiteral(" (DRAM)");
            } else {
                e.errType = uc ? QStringLiteral("Uncorrected MCA error") : QStringLiteral("Corrected MCA error");
            }
        } else {
            const qsizetype p = e.message.indexOf(QLatin1String("omponent:"));
            if (p >= 0) {
                QString c = e.message.mid(p + 9);
                c = c.left(c.indexOf(QLatin1Char('\n'))).trimmed();
                e.errType = c;
            } else if (e.eventId) {
                e.errType = QStringLiteral("WHEA event %1").arg(e.eventId);
            } else {
                e.errType = e.isMemory ? QStringLiteral("Memory error") : QStringLiteral("Hardware error");
            }
        }
    }

    // Time
    if (e.utcMs) {
        const QDateTime local = QDateTime::fromMSecsSinceEpoch(e.utcMs);   // local time
        if (e.timeStr.isEmpty()) e.timeStr = local.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
        e.day = local.date().toJulianDay();
    }
}

static QString statusBits(const EccEvent& e) {
    const quint64 s = e.mcaStatus;
    QStringList o;
    auto add = [&](int b, const char* n) { if (bit(s, b)) o << QLatin1String(n); };
    add(63, "VAL"); add(62, "OVER"); add(61, "UC"); add(60, "EN"); add(59, "MISCV"); add(58, "ADDRV"); add(57, "PCC");
    if (e.cpuVendor == 2) {
        add(55, "TCC"); add(53, "SYNDV"); add(46, "CECC"); add(45, "UECC"); add(44, "DEFERRED"); add(43, "POISON");
    } else {
        add(56, "S"); add(55, "AR");
    }
    return o.join(QLatin1Char(' ')) + QStringLiteral("  error code 0x%1, ext 0x%2")
                                          .arg(quint32(s & 0xFFFF), 4, 16, QLatin1Char('0'))
                                          .arg(quint32((s >> 16) & 0x3F), 2, 16, QLatin1Char('0'));
}

QString buildDetails(const EccEvent& e) {
    QString t;
    const QString indent = QString(20, QLatin1Char(' '));
    auto line = [&](const QString& k, const QString& v) {
        t += k.leftJustified(18) + QStringLiteral(": ") + v + QLatin1Char('\n');
    };

    line(QStringLiteral("Time (local)"), e.timeStr.isEmpty() ? QStringLiteral("(unknown)") : e.timeStr);
    line(QStringLiteral("Source"), e.source + QStringLiteral(", record #%1").arg(e.recordId));
    if (e.eventId) line(QStringLiteral("Event"), QStringLiteral("ID %1, level %2").arg(e.eventId).arg(e.level));
    if (!e.provider.isEmpty()) line(QStringLiteral("Provider"), e.provider);
    if (!e.computer.isEmpty()) line(QStringLiteral("Computer"), e.computer);
    line(QStringLiteral("Severity"), e.severity);
    if (e.count != 1) line(QStringLiteral("Error count"), QString::number(e.count));
    line(QStringLiteral("Error type"), e.errType);
    line(QStringLiteral("Location"), e.location);
    if (e.umcValid) {
        t += indent + QStringLiteral("AMD Unified Memory Controller UMC%1 = channel %2.\n").arg(e.umcChannel).arg(channelLetter(e.umcChannel));
        t += indent + QStringLiteral("Chip select CS0/CS1 = DIMM 0 of that channel (rank 0/1), CS2/CS3 = DIMM 1.\n");
        t += indent + QStringLiteral("Which physical slot is \"DIMM 0\" depends on the motherboard - see its manual.\n");
    }
    if (e.addrValid) {
        line(QStringLiteral("Address"), e.addrStr);
        if (e.umcValid && e.hasCper)
            t += indent + QStringLiteral("UMC normalized DRAM address 0x%1 (address LSB %2) - not a system physical address.\n")
                              .arg(QString::number(e.addr & 0x00FFFFFFFFFFFFFFULL, 16).toUpper())
                              .arg(quint32((e.addr >> 56) & 0x3F));
    }
    if (!e.syndrome.isEmpty()) line(QStringLiteral("Syndrome"), e.syndrome);

    if (e.hasMca) {
        t += QStringLiteral("\n--- Machine-check (MCA) registers ---\n");
        line(QStringLiteral("CPU vendor"), e.cpuVendor == 1 ? QStringLiteral("Intel") : e.cpuVendor == 2 ? QStringLiteral("AMD") : QStringLiteral("Other"));
        line(QStringLiteral("MCA bank"), QString::number(e.mcaBank));
        line(QStringLiteral("Processor / APIC"), QStringLiteral("%1 / %2").arg(e.procNum).arg(e.apicId));
        line(QStringLiteral("MCi_STATUS"), hex64(e.mcaStatus) + QStringLiteral("  [") + statusBits(e) + QLatin1Char(']'));
        line(QStringLiteral("MCi_ADDR"), hex64(e.mcaAddr));
        line(QStringLiteral("MCi_MISC"), hex64(e.mcaMisc));
        if (e.cpuVendor == 2 && (e.ipid || e.synd)) {
            line(QStringLiteral("MCA_IPID"), hex64(e.ipid) + QStringLiteral("  (HWID 0x%1, McaType 0x%2, instance 0x%3)")
                                                 .arg(quint32((e.ipid >> 32) & 0xFFF), 3, 16, QLatin1Char('0'))
                                                 .arg(quint32((e.ipid >> 48) & 0xFFFF), 0, 16)
                                                 .arg(quint32(e.ipid & 0xFFFFFFFF), 8, 16, QLatin1Char('0')));
            line(QStringLiteral("MCA_SYND"), hex64(e.synd));
        }
    }

    if (e.hasMem) {
        t += QStringLiteral("\n--- CPER memory error section ---\n");
        line(QStringLiteral("Valid bits"), QStringLiteral("0x") + QString::number(e.memValid, 16).toUpper());
        auto fld = [&](int b, const char* name, quint64 val, bool hex) {
            line(QLatin1String(name), (hex ? QStringLiteral("0x") + QString::number(val, 16).toUpper() : QString::number(val)) +
                                          (bit(e.memValid, b) ? QString() : QStringLiteral("  (not reported)")));
        };
        fld(1, "Physical address", e.memPhys, true);
        fld(3, "Node", e.node, false);
        fld(4, "Card", e.card, false);
        fld(5, "Module", e.module, false);
        fld(6, "Bank", e.bank, false);
        fld(7, "Device", e.device, false);
        fld(8, "Row", e.row, false);
        fld(9, "Column", e.column, false);
        fld(10, "Bit position", e.bitPos, false);
        fld(15, "Rank", e.rank, false);
        line(QStringLiteral("Memory error type"), bit(e.memValid, 14) ? memErrTypeName(e.memErrType) : QStringLiteral("(not reported)"));
    }

    if (!e.message.isEmpty()) {
        t += QStringLiteral("\n--- Message ---\n");
        t += e.message.trimmed() + QLatin1Char('\n');
    }

    if (!e.data.isEmpty()) {
        t += QStringLiteral("\n--- Raw fields ---\n");
        for (const auto& kv : e.data) {
            if (kv.first == QLatin1String("RawData"))
                line(kv.first, QStringLiteral("%1 bytes (CPER record%2)").arg(e.rawLen).arg(e.hasCper ? QString() : QStringLiteral(" - not decoded")));
            else
                line(kv.first, kv.second);
        }
    }
    return t;
}

static QString csv(const QString& s) {
    if (!s.contains(QLatin1Char(',')) && !s.contains(QLatin1Char('"')) && !s.contains(QLatin1Char('\n')) && !s.contains(QLatin1Char('\r')))
        return s;
    QString o = s;
    o.replace(QLatin1Char('"'), QStringLiteral("\"\""));
    return QLatin1Char('"') + o + QLatin1Char('"');
}

bool writeCsv(QIODevice& out, const QVector<EccEvent>& all, const QVector<int>& rows) {
    QString s = QStringLiteral(
        "Time,Source,RecordId,EventId,Count,Severity,Location,ErrorType,McaBank,Address,MciStatus,Ipid,Synd,Syndrome,UmcChannel,ChipSelect\r\n");
    for (int i : rows) {
        const EccEvent& e = all[i];
        QStringList f;
        f << csv(e.timeStr) << csv(e.source) << QString::number(e.recordId)
          << (e.eventId ? QString::number(e.eventId) : QString()) << QString::number(e.count) << csv(e.severity)
          << csv(e.location) << csv(e.errType) << (e.hasMca ? QString::number(e.mcaBank) : QString()) << e.addrStr
          << (e.hasMca ? hex64(e.mcaStatus) : QString()) << (e.hasMca ? hex64(e.ipid) : QString())
          << (e.hasMca ? hex64(e.synd) : QString()) << e.syndrome
          << (e.umcValid ? QString::number(e.umcChannel) : QString()) << (e.umcValid ? QString::number(e.umcCs) : QString());
        s += f.join(QLatin1Char(',')) + QStringLiteral("\r\n");
    }
    const QByteArray bytes = QByteArray("\xEF\xBB\xBF") + s.toUtf8();
    return out.write(bytes) == bytes.size();
}
