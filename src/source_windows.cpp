// Windows back end: WHEA-Logger events from the System log or an .evtx file.
#include "source.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winevt.h>

#include <QMetaObject>

#include <map>
#include <string>
#include <vector>

static const wchar_t* kXPath = L"*[System[Provider[@Name='Microsoft-Windows-WHEA-Logger']]]";

static qint64 fileTimeToMs(ULONGLONG ft) {
    // 100ns ticks since 1601 -> ms since 1970
    return ft ? qint64((ft - 116444736000000000ULL) / 10000ULL) : 0;
}

static QString q(const std::wstring& s) { return QString::fromStdWString(s); }

static std::wstring unescapeXml(const std::wstring& s) {
    if (s.find(L'&') == std::wstring::npos) return s;
    std::wstring o;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == L'&') {
            size_t semi = s.find(L';', i);
            if (semi != std::wstring::npos && semi - i <= 10) {
                std::wstring ent = s.substr(i + 1, semi - i - 1);
                wchar_t c = 0;
                if (ent == L"amp") c = L'&';
                else if (ent == L"lt") c = L'<';
                else if (ent == L"gt") c = L'>';
                else if (ent == L"quot") c = L'"';
                else if (ent == L"apos") c = L'\'';
                else if (!ent.empty() && ent[0] == L'#')
                    c = (wchar_t)((ent.size() > 1 && (ent[1] == L'x' || ent[1] == L'X')) ? wcstoul(ent.c_str() + 2, nullptr, 16)
                                                                                     : wcstoul(ent.c_str() + 1, nullptr, 10));
                if (c) { o += c; i = semi; continue; }
            }
        }
        o += s[i];
    }
    return o;
}

static std::wstring renderXml(EVT_HANDLE h) {
    DWORD used = 0, props = 0;
    std::vector<wchar_t> buf(8192);
    if (!EvtRender(NULL, h, EvtRenderEventXml, DWORD(buf.size() * sizeof(wchar_t)), buf.data(), &used, &props)) {
        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER) return L"";
        buf.resize(used / sizeof(wchar_t) + 1);
        if (!EvtRender(NULL, h, EvtRenderEventXml, DWORD(buf.size() * sizeof(wchar_t)), buf.data(), &used, &props))
            return L"";
    }
    return std::wstring(buf.data());
}

static void parseEventData(const std::wstring& xml, EccEvent& e) {
    size_t p = xml.find(L"<EventData");
    if (p == std::wstring::npos) return;
    size_t end = xml.find(L"</EventData>", p);
    if (end == std::wstring::npos) end = xml.size();
    while ((p = xml.find(L"<Data", p)) != std::wstring::npos && p < end) {
        wchar_t c = p + 5 < xml.size() ? xml[p + 5] : 0;
        if (c != L' ' && c != L'>' && c != L'/') { p += 5; continue; }
        size_t gt = xml.find(L'>', p);
        if (gt == std::wstring::npos) break;
        std::wstring tag = xml.substr(p, gt - p), name, val;
        size_t n = tag.find(L"Name=");
        if (n != std::wstring::npos && n + 5 < tag.size()) {
            wchar_t qc = tag[n + 5];
            size_t ee = tag.find(qc, n + 6);
            if (ee != std::wstring::npos) name = tag.substr(n + 6, ee - (n + 6));
        }
        if (xml[gt - 1] == L'/') {
            p = gt + 1;
        } else {
            size_t close = xml.find(L"</Data>", gt);
            if (close == std::wstring::npos) break;
            val = xml.substr(gt + 1, close - gt - 1);
            p = close + 7;
        }
        e.data.append({q(unescapeXml(name)), q(unescapeXml(val))});
    }
}

static QString formatMessage(EVT_HANDLE pub, EVT_HANDLE ev) {
    if (!pub) return QString();
    DWORD used = 0;
    EvtFormatMessage(pub, ev, 0, 0, NULL, EvtFormatMessageEvent, 0, NULL, &used);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || used == 0) return QString();
    std::vector<wchar_t> buf(used + 1);
    if (!EvtFormatMessage(pub, ev, 0, 0, NULL, EvtFormatMessageEvent, DWORD(buf.size()), buf.data(), &used)) {
        DWORD err = GetLastError();
        if (err != ERROR_EVT_UNRESOLVED_VALUE_INSERT && err != ERROR_EVT_UNRESOLVED_PARAMETER_INSERT &&
            err != ERROR_EVT_MAX_INSERTS_REACHED)
            return QString();
    }
    buf.back() = 0;
    QString s = QString::fromWCharArray(buf.data());
    s.remove(QLatin1Char('\r'));
    return s.trimmed();
}

static bool renderSystem(EVT_HANDLE ctx, EVT_HANDLE h, std::vector<BYTE>& buf) {
    DWORD used = 0, cnt = 0;
    if (buf.size() < 4096) buf.resize(4096);
    if (!EvtRender(ctx, h, EvtRenderEventValues, DWORD(buf.size()), buf.data(), &used, &cnt)) {
        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER) return false;
        buf.resize(used);
        if (!EvtRender(ctx, h, EvtRenderEventValues, DWORD(buf.size()), buf.data(), &used, &cnt)) return false;
    }
    return true;
}

static bool readEvent(EVT_HANDLE h, EVT_HANDLE ctx, std::map<std::wstring, EVT_HANDLE>& pubs, EccEvent& e) {
    std::vector<BYTE> buf;
    if (!renderSystem(ctx, h, buf)) return false;
    PEVT_VARIANT v = PEVT_VARIANT(buf.data());
    std::wstring provider;
    if (v[EvtSystemProviderName].Type == EvtVarTypeString && v[EvtSystemProviderName].StringVal)
        provider = v[EvtSystemProviderName].StringVal;
    e.provider = q(provider);
    e.source = QStringLiteral("Windows event log");
    if (v[EvtSystemEventID].Type != EvtVarTypeNull) e.eventId = v[EvtSystemEventID].UInt16Val;
    if (v[EvtSystemLevel].Type != EvtVarTypeNull) e.level = v[EvtSystemLevel].ByteVal;
    if (v[EvtSystemTimeCreated].Type != EvtVarTypeNull) e.utcMs = fileTimeToMs(v[EvtSystemTimeCreated].FileTimeVal);
    if (v[EvtSystemEventRecordId].Type != EvtVarTypeNull) e.recordId = v[EvtSystemEventRecordId].UInt64Val;
    if (v[EvtSystemComputer].Type == EvtVarTypeString && v[EvtSystemComputer].StringVal)
        e.computer = QString::fromWCharArray(v[EvtSystemComputer].StringVal);

    parseEventData(renderXml(h), e);

    auto it = pubs.find(provider);
    if (it == pubs.end()) it = pubs.emplace(provider, EvtOpenPublisherMetadata(NULL, provider.c_str(), NULL, 0, 0)).first;
    e.message = formatMessage(it->second, h);

    for (const auto& kv : e.data)
        if (kv.first == QLatin1String("RawData")) {
            const QByteArray bytes = QByteArray::fromHex(kv.second.toLatin1());
            e.rawLen = int(bytes.size());
            decodeCper(e, bytes);
        }
    classify(e);
    return true;
}

static qint64 oldestRecordMs(const std::wstring& path, DWORD pathFlag) {
    EVT_HANDLE qh = EvtQuery(NULL, path.c_str(), L"*", pathFlag | EvtQueryForwardDirection);
    if (!qh) return 0;
    qint64 t = 0;
    EVT_HANDLE ev = NULL;
    DWORD got = 0;
    if (EvtNext(qh, 1, &ev, INFINITE, 0, &got) && got == 1) {
        EVT_HANDLE ctx = EvtCreateRenderContext(0, NULL, EvtRenderContextSystem);
        std::vector<BYTE> buf;
        if (ctx && renderSystem(ctx, ev, buf)) {
            PEVT_VARIANT v = PEVT_VARIANT(buf.data());
            if (v[EvtSystemTimeCreated].Type != EvtVarTypeNull) t = fileTimeToMs(v[EvtSystemTimeCreated].FileTimeVal);
        }
        if (ctx) EvtClose(ctx);
        EvtClose(ev);
    }
    EvtClose(qh);
    return t;
}

LoadResult loadEvents(const QString& file) {
    LoadResult res;
    const std::wstring path = file.isEmpty() ? std::wstring(L"System") : file.toStdWString();
    const DWORD pathFlag = file.isEmpty() ? EvtQueryChannelPath : EvtQueryFilePath;
    res.sourceName = file.isEmpty() ? QStringLiteral("System log (this PC, live)") : file;

    EVT_HANDLE qh = EvtQuery(NULL, path.c_str(), kXPath, pathFlag | EvtQueryReverseDirection);
    if (!qh) {
        res.error = QStringLiteral("Could not query the event log (error %1).").arg(GetLastError());
        return res;
    }
    EVT_HANDLE ctx = EvtCreateRenderContext(0, NULL, EvtRenderContextSystem);
    std::map<std::wstring, EVT_HANDLE> pubs;
    EVT_HANDLE batch[64];
    DWORD got = 0;
    while (EvtNext(qh, 64, batch, INFINITE, 0, &got)) {
        for (DWORD i = 0; i < got; ++i) {
            EccEvent e;
            if (readEvent(batch[i], ctx, pubs, e)) res.events.append(std::move(e));
            EvtClose(batch[i]);
        }
    }
    const DWORD err = GetLastError();
    if (err != ERROR_NO_MORE_ITEMS && err != ERROR_SUCCESS)
        res.error = QStringLiteral("Reading stopped early (error %1).").arg(err);
    for (auto& p : pubs)
        if (p.second) EvtClose(p.second);
    if (ctx) EvtClose(ctx);
    EvtClose(qh);
    res.oldestMs = oldestRecordMs(path, pathFlag);
    return res;
}

QString liveSourceLabel() { return QStringLiteral("System log"); }
QString openFileFilter() { return QStringLiteral("Event log files (*.evtx);;All files (*)"); }

// --- Live notifications via EvtSubscribe -----------------------------------
struct LiveWatcher::Impl {
    EVT_HANDLE sub = NULL;
};

static DWORD WINAPI subscriptionCallback(EVT_SUBSCRIBE_NOTIFY_ACTION action, PVOID ctx, EVT_HANDLE) {
    if (action == EvtSubscribeActionDeliver) {
        auto* w = static_cast<LiveWatcher*>(ctx);
        QMetaObject::invokeMethod(w, [w] { emit w->changed(); }, Qt::QueuedConnection);
    }
    return ERROR_SUCCESS;
}

LiveWatcher::LiveWatcher(QObject* parent) : QObject(parent), d(new Impl) {}

LiveWatcher::~LiveWatcher() {
    setEnabled(false);
    delete d;
}

void LiveWatcher::setEnabled(bool on) {
    if (d->sub) { EvtClose(d->sub); d->sub = NULL; }   // waits for in-flight callbacks
    if (on)
        d->sub = EvtSubscribe(NULL, NULL, L"System", kXPath, NULL, this, subscriptionCallback, EvtSubscribeToFutureEvents);
}
