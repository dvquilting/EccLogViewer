// EccLogViewer - a Win32 GUI for browsing RAM ECC / WHEA hardware errors
// recorded in the Windows System event log.
//
// It reads Microsoft-Windows-WHEA-Logger events (memory errors are event IDs
// 46/47/48), decodes the CPER record in each event's RawData (memory error
// section + x86/x64 MCA section) and, on AMD Zen systems, decodes the Unified
// Memory Controller (UMC) channel and chip-select so you can see *which*
// channel / DIMM the errors come from.
//
// Build: see build.bat (MSVC) or build-mingw.bat (MinGW-w64).

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <shellapi.h>
#include <commctrl.h>
#include <commdlg.h>
#include <uxtheme.h>
#include <winevt.h>

#include <algorithm>
#include <array>
#include <climits>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

#ifdef _MSC_VER
#pragma comment(lib, "wevtapi.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "uxtheme.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "user32.lib")
#endif

// ---------------------------------------------------------------------------
// Constants / IDs
// ---------------------------------------------------------------------------
enum {
    IDC_REFRESH = 100, IDC_OPEN, IDC_LIVE, IDC_EXPORT, IDC_SHOW, IDC_RANGE,
    IDC_SUMMARY, IDC_CHART, IDC_LIST, IDC_DETAIL, IDC_STATUS, IDC_LBLSHOW, IDC_LBLRANGE
};
#define WM_APP_LOADED   (WM_APP + 1)
#define WM_APP_NEWEVENT (WM_APP + 2)
#define TIMER_RELOAD 1

static const wchar_t* kXPath = L"*[System[Provider[@Name='Microsoft-Windows-WHEA-Logger']]]";
static const ULONGLONG kTicksPerDay = 864000000000ULL;   // 100ns units

static const int kColors = 8;
static const COLORREF kPalette[kColors] = {
    RGB(47, 111, 222), RGB(232, 125, 30), RGB(46, 160, 90), RGB(205, 55, 60),
    RGB(140, 90, 200), RGB(140, 100, 70), RGB(220, 100, 170), RGB(30, 160, 170)
};

// CPER section type GUIDs
static const GUID kMemSection = {0xA5BC1114, 0x6F64, 0x4EDE, {0xB8, 0x63, 0x3E, 0x83, 0xED, 0x7C, 0x83, 0xB1}};
static const GUID kMcaSection = {0x8A1E1D01, 0x42F9, 0x4557, {0x9C, 0x33, 0x56, 0x5E, 0x5C, 0xC3, 0xF7, 0xE8}};

// ---------------------------------------------------------------------------
// Data model
// ---------------------------------------------------------------------------
struct KV { std::wstring name, value; };

struct EccEvent {
    // System properties
    ULONGLONG fileTime = 0;          // UTC, 100ns since 1601
    DWORD eventId = 0;
    BYTE level = 0;
    ULONGLONG recordId = 0;
    std::wstring provider, computer, message;
    std::vector<KV> data;            // EventData name/value pairs
    size_t rawLen = 0;

    // CPER header
    bool hasCper = false;
    DWORD cperSeverity = 0xFFFFFFFF;

    // CPER memory error section
    bool hasMem = false;
    ULONGLONG memValid = 0, memStatus = 0, memPhys = 0, memPhysMask = 0;
    WORD node = 0, card = 0, module = 0, bank = 0, device = 0, row = 0, column = 0, bitPos = 0;
    BYTE memErrType = 0;
    WORD rank = 0;

    // CPER x86/x64 MCA section
    bool hasMca = false;
    DWORD cpuVendor = 0, procNum = 0, mcaBank = 0, apicId = 0;
    ULONGLONG mcgStatus = 0, mcaStatus = 0, mcaAddr = 0, mcaMisc = 0;
    ULONGLONG ipid = 0, synd = 0;    // AMD extended registers

    // Derived
    bool isMemory = false, isFatal = false;
    bool umcValid = false;
    DWORD umcChannel = 0, umcCs = 0;
    bool addrValid = false;
    ULONGLONG addr = 0;
    int localDay = 0;                // days since 1601 in local time
    int color = 0;
    std::wstring timeStr, severity, location, errType, syndrome, addrStr;
};

struct LoadResult {
    std::vector<EccEvent> events;
    std::wstring error;
    std::wstring source;             // empty = live System log
    ULONGLONG oldestRecord = 0;      // time of oldest record in the log
    ULONGLONG totalRecords = 0;
};

struct LocStat {
    std::wstring name;
    int count = 0;
    ULONGLONG first = ~0ULL, last = 0;
    int color = 0;
};

// ---------------------------------------------------------------------------
// Globals
// ---------------------------------------------------------------------------
static HINSTANCE g_hInst;
static HWND g_hMain, g_hBtnRefresh, g_hBtnOpen, g_hBtnLive, g_hBtnExport;
static HWND g_hLblShow, g_hCmbShow, g_hLblRange, g_hCmbRange;
static HWND g_hSummary, g_hChart, g_hList, g_hDetail, g_hStatus;
static HFONT g_hFont, g_hMono, g_hBold;
static HIMAGELIST g_hImages;
static int g_dpi = 96;

static std::vector<EccEvent> g_all;
static std::vector<int> g_candidates;   // after show/range filter
static std::vector<int> g_view;         // after location filter, sorted
static std::vector<LocStat> g_locs;
static std::map<std::wstring, int> g_locColor;
static std::wstring g_locFilter;        // empty = all
static int g_sortCol = 0;
static bool g_sortAsc = false;
static std::wstring g_source;           // empty = live System log
static ULONGLONG g_oldestRecord = 0;
static int g_loadGen = 0;
static bool g_loading = false;
static bool g_suppressSummary = false;
static EVT_HANDLE g_sub = NULL;

struct ChartGeom {
    int left = 0, right = 0, top = 0, bottom = 0;
    int startDay = 0, binDays = 1, nBins = 0;
    std::vector<int> totals;
    int hover = -1;
} g_chart;

static int S(int v) { return MulDiv(v, g_dpi, 96); }

// ---------------------------------------------------------------------------
// String / time helpers
// ---------------------------------------------------------------------------
static std::wstring Fmt(const wchar_t* f, ...) {
    wchar_t b[2048];
    va_list a;
    va_start(a, f);
    int n = _vsnwprintf(b, 2047, f, a);
    va_end(a);
    b[2047] = 0;
    if (n < 0) b[2047] = 0;
    return b;
}

static ULONGLONG FtToU64(const FILETIME& f) { return ((ULONGLONG)f.dwHighDateTime << 32) | f.dwLowDateTime; }
static FILETIME U64ToFt(ULONGLONG v) { FILETIME f; f.dwLowDateTime = (DWORD)v; f.dwHighDateTime = (DWORD)(v >> 32); return f; }

static bool ToLocal(ULONGLONG ft, SYSTEMTIME& l) {
    FILETIME f = U64ToFt(ft);
    SYSTEMTIME u;
    if (!FileTimeToSystemTime(&f, &u)) return false;
    return SystemTimeToTzSpecificLocalTime(NULL, &u, &l) != FALSE;
}

static std::wstring FtToStr(ULONGLONG ft, bool withTime = true) {
    if (!ft) return L"";
    SYSTEMTIME l;
    if (!ToLocal(ft, l)) return L"?";
    if (withTime)
        return Fmt(L"%04u-%02u-%02u %02u:%02u:%02u", l.wYear, l.wMonth, l.wDay, l.wHour, l.wMinute, l.wSecond);
    return Fmt(L"%04u-%02u-%02u", l.wYear, l.wMonth, l.wDay);
}

static int LocalDayOf(ULONGLONG ft) {
    SYSTEMTIME l;
    if (!ToLocal(ft, l)) return (int)(ft / kTicksPerDay);
    l.wHour = l.wMinute = l.wSecond = l.wMilliseconds = 0;
    FILETIME d;
    SystemTimeToFileTime(&l, &d);
    return (int)(FtToU64(d) / kTicksPerDay);
}

static std::wstring DayToStr(int day) {
    FILETIME f = U64ToFt((ULONGLONG)day * kTicksPerDay);
    SYSTEMTIME s;
    FileTimeToSystemTime(&f, &s);
    return Fmt(L"%04u-%02u-%02u", s.wYear, s.wMonth, s.wDay);
}

static ULONGLONG NowUtc() { FILETIME f; GetSystemTimeAsFileTime(&f); return FtToU64(f); }

static std::wstring Unescape(const std::wstring& s) {
    if (s.find(L'&') == std::wstring::npos) return s;
    std::wstring o;
    o.reserve(s.size());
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
                else if (!ent.empty() && ent[0] == L'#') {
                    c = (wchar_t)((ent.size() > 1 && (ent[1] == L'x' || ent[1] == L'X'))
                                      ? wcstoul(ent.c_str() + 2, nullptr, 16)
                                      : wcstoul(ent.c_str() + 1, nullptr, 10));
                }
                if (c) { o += c; i = semi; continue; }
            }
        }
        o += s[i];
    }
    return o;
}

static std::wstring NormalizeNewlines(const std::wstring& s) {
    std::wstring o;
    o.reserve(s.size() + 16);
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == L'\r') continue;
        if (s[i] == L'\n') o += L"\r\n";
        else o += s[i];
    }
    while (!o.empty() && (o.back() == L'\n' || o.back() == L'\r' || o.back() == L' ')) o.pop_back();
    return o;
}

static const std::wstring* FindData(const EccEvent& e, const wchar_t* name) {
    for (auto& kv : e.data) if (_wcsicmp(kv.name.c_str(), name) == 0) return &kv.value;
    return nullptr;
}

// ---------------------------------------------------------------------------
// Event decoding
// ---------------------------------------------------------------------------
template <class T> static T Rd(const std::vector<BYTE>& b, size_t o) {
    T v{};
    if (o + sizeof(T) <= b.size()) memcpy(&v, &b[o], sizeof(T));
    return v;
}

static std::vector<BYTE> HexToBytes(const std::wstring& h) {
    std::vector<BYTE> out;
    out.reserve(h.size() / 2);
    auto nib = [](wchar_t c) -> int {
        if (c >= L'0' && c <= L'9') return c - L'0';
        if (c >= L'a' && c <= L'f') return c - L'a' + 10;
        if (c >= L'A' && c <= L'F') return c - L'A' + 10;
        return -1;
    };
    for (size_t i = 0; i + 1 < h.size(); i += 2) {
        int a = nib(h[i]), b = nib(h[i + 1]);
        if (a < 0 || b < 0) break;
        out.push_back((BYTE)(a * 16 + b));
    }
    return out;
}

static void DecodeCper(EccEvent& e, const std::vector<BYTE>& b) {
    if (b.size() < 128 || memcmp(b.data(), "CPER", 4) != 0) return;
    e.hasCper = true;
    WORD count = Rd<WORD>(b, 10);
    e.cperSeverity = Rd<DWORD>(b, 12);
    for (WORD i = 0; i < count && i < 64; ++i) {
        size_t d = 128 + 72 * (size_t)i;
        if (d + 72 > b.size()) break;
        DWORD off = Rd<DWORD>(b, d), len = Rd<DWORD>(b, d + 4);
        if ((size_t)off + len > b.size()) continue;
        const BYTE* type = &b[d + 16];
        if (memcmp(type, &kMemSection, 16) == 0 && len >= 80) {
            e.hasMem = true;
            e.memValid = Rd<ULONGLONG>(b, off + 0);
            e.memStatus = Rd<ULONGLONG>(b, off + 8);
            e.memPhys = Rd<ULONGLONG>(b, off + 16);
            e.memPhysMask = Rd<ULONGLONG>(b, off + 24);
            e.node = Rd<WORD>(b, off + 32);
            e.card = Rd<WORD>(b, off + 34);
            e.module = Rd<WORD>(b, off + 36);
            e.bank = Rd<WORD>(b, off + 38);
            e.device = Rd<WORD>(b, off + 40);
            e.row = Rd<WORD>(b, off + 42);
            e.column = Rd<WORD>(b, off + 44);
            e.bitPos = Rd<WORD>(b, off + 46);
            e.memErrType = Rd<BYTE>(b, off + 72);
            e.rank = Rd<WORD>(b, off + 74);
        } else if (memcmp(type, &kMcaSection, 16) == 0 && len >= 88) {
            // WHEA_XPF_MCA_SECTION (packed)
            e.hasMca = true;
            e.cpuVendor = Rd<DWORD>(b, off + 4);
            e.procNum = Rd<DWORD>(b, off + 16);
            e.mcgStatus = Rd<ULONGLONG>(b, off + 20);
            e.mcaBank = Rd<DWORD>(b, off + 36);
            e.mcaStatus = Rd<ULONGLONG>(b, off + 40);
            e.mcaAddr = Rd<ULONGLONG>(b, off + 48);
            e.mcaMisc = Rd<ULONGLONG>(b, off + 56);
            e.apicId = Rd<DWORD>(b, off + 68);
            e.ipid = Rd<ULONGLONG>(b, off + 72);   // AMD: MCA_IPID
            e.synd = Rd<ULONGLONG>(b, off + 80);   // AMD: MCA_SYND
        }
    }
}

static const wchar_t* MemErrTypeName(BYTE t) {
    static const wchar_t* names[] = {
        L"Unknown", L"No error", L"Single-bit ECC", L"Multi-bit ECC", L"Single-symbol ChipKill ECC",
        L"Multi-symbol ChipKill ECC", L"Master abort", L"Target abort", L"Parity error",
        L"Watchdog timeout", L"Invalid address", L"Mirror broken", L"Memory sparing",
        L"Scrub corrected", L"Scrub uncorrected", L"Physical memory map-out"};
    return t < _countof(names) ? names[t] : L"Other";
}

static void Classify(EccEvent& e) {
    e.isMemory = e.eventId == 46 || e.eventId == 47 || e.eventId == 48 || e.hasMem;

    if (e.hasCper) {
        switch (e.cperSeverity) {
        case 0: e.severity = L"Recoverable"; break;
        case 1: e.severity = L"Fatal"; e.isFatal = true; break;
        case 2: e.severity = L"Corrected"; break;
        case 3: e.severity = L"Informational"; break;
        default: e.severity = L"?"; break;
        }
    } else {
        switch (e.level) {
        case 1: e.severity = L"Critical"; e.isFatal = true; break;
        case 2: e.severity = L"Error"; e.isFatal = true; break;
        case 3: e.severity = L"Corrected"; break;
        default: e.severity = L"Info"; break;
        }
    }
    if (e.eventId == 46 || e.eventId == 48 || e.eventId == 18 || e.eventId == 1) e.isFatal = true;

    // AMD Zen: decode Unified Memory Controller channel and chip select
    if (e.hasMca && e.cpuVendor == 2) {
        DWORD hwid = (DWORD)((e.ipid >> 32) & 0xFFF);
        DWORD mcaType = (DWORD)((e.ipid >> 48) & 0xFFFF);
        if (hwid == 0x96 && mcaType == 0) {
            e.umcValid = true;
            e.umcChannel = ((DWORD)(e.ipid & 0xFFFFFFFF)) >> 20;
            e.umcCs = (DWORD)(e.synd & 0x7);
        }
        if ((e.mcaStatus >> 53) & 1) {   // SyndV
            unsigned len = (unsigned)((e.synd >> 18) & 0x3F);
            ULONGLONG syn = e.synd >> 32;
            if (len && len < 32) syn &= ((1ULL << len) - 1);
            e.syndrome = Fmt(L"0x%llX", syn);
        }
    }

    // Location
    const ULONGLONG locBits = (1ULL << 3) | (1ULL << 4) | (1ULL << 5) | (1ULL << 6) | (1ULL << 7);
    if (e.hasMem && (e.memValid & locBits)) {
        std::wstring s;
        if (e.memValid & (1ULL << 3)) s += Fmt(L"Node %u ", e.node);
        if (e.memValid & (1ULL << 4)) s += Fmt(L"Card %u ", e.card);
        if (e.memValid & (1ULL << 5)) s += Fmt(L"Module %u ", e.module);
        if (e.memValid & (1ULL << 6)) s += Fmt(L"Bank %u ", e.bank);
        if (e.memValid & (1ULL << 7)) s += Fmt(L"Device %u ", e.device);
        if (!s.empty()) s.pop_back();
        e.location = s;
    } else if (e.umcValid) {
        e.location = Fmt(L"Channel %c, CS%u", (wchar_t)(L'A' + std::min<DWORD>(e.umcChannel, 25)), e.umcCs);
    } else if (e.hasMca) {
        e.location = Fmt(L"MCA bank %u", e.mcaBank);
    } else if (e.isMemory) {
        e.location = L"Unknown (memory)";
    } else {
        e.location = L"Other hardware";
    }

    // Address
    if (e.hasMem && (e.memValid & 2)) { e.addrValid = true; e.addr = e.memPhys; }
    else if (e.hasMca && ((e.mcaStatus >> 58) & 1)) { e.addrValid = true; e.addr = e.mcaAddr; }
    else if (auto* pa = FindData(e, L"PhysicalAddress")) { e.addrValid = true; e.addr = wcstoull(pa->c_str(), nullptr, 0); }
    if (e.addrValid) e.addrStr = Fmt(L"0x%016llX", e.addr);

    // Error type
    if (e.hasMem && (e.memValid & (1ULL << 14))) {
        e.errType = MemErrTypeName(e.memErrType);
    } else if (e.hasMca) {
        bool uc = (e.mcaStatus >> 61) & 1;
        if (e.cpuVendor == 2) {
            if ((e.mcaStatus >> 45) & 1) e.errType = L"Uncorrectable ECC";
            else if ((e.mcaStatus >> 44) & 1) e.errType = L"Deferred error";
            else if ((e.mcaStatus >> 46) & 1) e.errType = L"Correctable ECC";
            else e.errType = uc ? L"Uncorrected" : L"Corrected";
            if (e.umcValid) e.errType += L" (DRAM)";
        } else {
            e.errType = uc ? L"Uncorrected MCA error" : L"Corrected MCA error";
        }
    } else {
        // Pull "Component:" from the formatted message
        size_t p = e.message.find(L"omponent:");
        if (p != std::wstring::npos) {
            size_t s = p + 9, end = e.message.find_first_of(L"\r\n", s);
            std::wstring c = e.message.substr(s, end == std::wstring::npos ? std::wstring::npos : end - s);
            while (!c.empty() && c[0] == L' ') c.erase(0, 1);
            e.errType = c;
        } else {
            e.errType = Fmt(L"WHEA event %u", e.eventId);
        }
    }

    e.timeStr = FtToStr(e.fileTime);
    e.localDay = LocalDayOf(e.fileTime);
}

// ---------------------------------------------------------------------------
// Event log reading
// ---------------------------------------------------------------------------
static std::wstring RenderXml(EVT_HANDLE h) {
    DWORD used = 0, props = 0;
    std::vector<wchar_t> buf(8192);
    if (!EvtRender(NULL, h, EvtRenderEventXml, (DWORD)(buf.size() * sizeof(wchar_t)), buf.data(), &used, &props)) {
        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER) return L"";
        buf.resize(used / sizeof(wchar_t) + 1);
        if (!EvtRender(NULL, h, EvtRenderEventXml, (DWORD)(buf.size() * sizeof(wchar_t)), buf.data(), &used, &props))
            return L"";
    }
    return std::wstring(buf.data());
}

static void ParseEventData(const std::wstring& xml, std::vector<KV>& out) {
    size_t p = xml.find(L"<EventData");
    if (p == std::wstring::npos) return;
    size_t end = xml.find(L"</EventData>", p);
    if (end == std::wstring::npos) end = xml.size();
    while ((p = xml.find(L"<Data", p)) != std::wstring::npos && p < end) {
        wchar_t c = p + 5 < xml.size() ? xml[p + 5] : 0;
        if (c != L' ' && c != L'>' && c != L'/') { p += 5; continue; }
        size_t gt = xml.find(L'>', p);
        if (gt == std::wstring::npos) break;
        std::wstring tag = xml.substr(p, gt - p);
        std::wstring name, val;
        size_t n = tag.find(L"Name=");
        if (n != std::wstring::npos && n + 5 < tag.size()) {
            wchar_t q = tag[n + 5];
            size_t e = tag.find(q, n + 6);
            if (e != std::wstring::npos) name = tag.substr(n + 6, e - (n + 6));
        }
        if (xml[gt - 1] == L'/') {
            p = gt + 1;
        } else {
            size_t close = xml.find(L"</Data>", gt);
            if (close == std::wstring::npos) break;
            val = xml.substr(gt + 1, close - gt - 1);
            p = close + 7;
        }
        out.push_back({Unescape(name), Unescape(val)});
    }
}

static std::wstring FormatEventMessage(EVT_HANDLE pub, EVT_HANDLE ev) {
    if (!pub) return L"";
    DWORD used = 0;
    EvtFormatMessage(pub, ev, 0, 0, NULL, EvtFormatMessageEvent, 0, NULL, &used);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || used == 0) return L"";
    std::vector<wchar_t> buf(used + 1);
    if (!EvtFormatMessage(pub, ev, 0, 0, NULL, EvtFormatMessageEvent, (DWORD)buf.size(), buf.data(), &used)) {
        DWORD err = GetLastError();
        // Unresolved inserts still produce usable text.
        if (err != ERROR_EVT_UNRESOLVED_VALUE_INSERT && err != ERROR_EVT_UNRESOLVED_PARAMETER_INSERT &&
            err != ERROR_EVT_MAX_INSERTS_REACHED)
            return L"";
    }
    buf.back() = 0;
    return NormalizeNewlines(buf.data());
}

static bool RenderSystem(EVT_HANDLE ctx, EVT_HANDLE h, std::vector<BYTE>& buf) {
    DWORD used = 0, cnt = 0;
    if (buf.size() < 4096) buf.resize(4096);
    if (!EvtRender(ctx, h, EvtRenderEventValues, (DWORD)buf.size(), buf.data(), &used, &cnt)) {
        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER) return false;
        buf.resize(used);
        if (!EvtRender(ctx, h, EvtRenderEventValues, (DWORD)buf.size(), buf.data(), &used, &cnt)) return false;
    }
    return true;
}

static bool ReadEvent(EVT_HANDLE h, EVT_HANDLE ctx, std::map<std::wstring, EVT_HANDLE>& pubs, EccEvent& e) {
    std::vector<BYTE> buf;
    if (!RenderSystem(ctx, h, buf)) return false;
    PEVT_VARIANT v = (PEVT_VARIANT)buf.data();
    if (v[EvtSystemProviderName].Type == EvtVarTypeString && v[EvtSystemProviderName].StringVal)
        e.provider = v[EvtSystemProviderName].StringVal;
    if (v[EvtSystemEventID].Type != EvtVarTypeNull) e.eventId = v[EvtSystemEventID].UInt16Val;
    if (v[EvtSystemLevel].Type != EvtVarTypeNull) e.level = v[EvtSystemLevel].ByteVal;
    if (v[EvtSystemTimeCreated].Type != EvtVarTypeNull) e.fileTime = v[EvtSystemTimeCreated].FileTimeVal;
    if (v[EvtSystemEventRecordId].Type != EvtVarTypeNull) e.recordId = v[EvtSystemEventRecordId].UInt64Val;
    if (v[EvtSystemComputer].Type == EvtVarTypeString && v[EvtSystemComputer].StringVal)
        e.computer = v[EvtSystemComputer].StringVal;

    ParseEventData(RenderXml(h), e.data);

    auto it = pubs.find(e.provider);
    if (it == pubs.end())
        it = pubs.emplace(e.provider, EvtOpenPublisherMetadata(NULL, e.provider.c_str(), NULL, 0, 0)).first;
    e.message = FormatEventMessage(it->second, h);

    if (auto* raw = FindData(e, L"RawData")) {
        std::vector<BYTE> bytes = HexToBytes(*raw);
        e.rawLen = bytes.size();
        DecodeCper(e, bytes);
    }
    Classify(e);
    return true;
}

static ULONGLONG OldestRecordTime(const std::wstring& file) {
    DWORD flags = (file.empty() ? EvtQueryChannelPath : EvtQueryFilePath) | EvtQueryForwardDirection;
    EVT_HANDLE q = EvtQuery(NULL, file.empty() ? L"System" : file.c_str(), L"*", flags);
    if (!q) return 0;
    ULONGLONG t = 0;
    EVT_HANDLE ev = NULL;
    DWORD got = 0;
    if (EvtNext(q, 1, &ev, INFINITE, 0, &got) && got == 1) {
        EVT_HANDLE ctx = EvtCreateRenderContext(0, NULL, EvtRenderContextSystem);
        std::vector<BYTE> buf;
        if (ctx && RenderSystem(ctx, ev, buf)) {
            PEVT_VARIANT v = (PEVT_VARIANT)buf.data();
            if (v[EvtSystemTimeCreated].Type != EvtVarTypeNull) t = v[EvtSystemTimeCreated].FileTimeVal;
        }
        if (ctx) EvtClose(ctx);
        EvtClose(ev);
    }
    EvtClose(q);
    return t;
}

static LoadResult* LoadEvents(const std::wstring& file) {
    auto* res = new LoadResult;
    res->source = file;
    DWORD flags = (file.empty() ? EvtQueryChannelPath : EvtQueryFilePath) | EvtQueryReverseDirection;
    EVT_HANDLE q = EvtQuery(NULL, file.empty() ? L"System" : file.c_str(), kXPath, flags);
    if (!q) {
        res->error = Fmt(L"Could not query the event log (error %lu).", GetLastError());
        return res;
    }
    EVT_HANDLE ctx = EvtCreateRenderContext(0, NULL, EvtRenderContextSystem);
    std::map<std::wstring, EVT_HANDLE> pubs;
    EVT_HANDLE batch[64];
    DWORD got = 0;
    while (EvtNext(q, 64, batch, INFINITE, 0, &got)) {
        for (DWORD i = 0; i < got; ++i) {
            EccEvent e;
            if (ReadEvent(batch[i], ctx, pubs, e)) res->events.push_back(std::move(e));
            EvtClose(batch[i]);
        }
    }
    DWORD err = GetLastError();
    if (err != ERROR_NO_MORE_ITEMS && err != ERROR_SUCCESS)
        res->error = Fmt(L"Reading stopped early (error %lu).", err);
    for (auto& p : pubs) if (p.second) EvtClose(p.second);
    if (ctx) EvtClose(ctx);
    EvtClose(q);
    res->oldestRecord = OldestRecordTime(file);
    return res;
}

struct LoadRequest { int gen; std::wstring file; HWND notify; };

static DWORD WINAPI LoaderThread(LPVOID param) {
    std::unique_ptr<LoadRequest> req((LoadRequest*)param);
    LoadResult* res = LoadEvents(req->file);
    if (!PostMessage(req->notify, WM_APP_LOADED, (WPARAM)req->gen, (LPARAM)res)) delete res;
    return 0;
}

// ---------------------------------------------------------------------------
// Details text
// ---------------------------------------------------------------------------
static std::wstring StatusBits(const EccEvent& e) {
    ULONGLONG s = e.mcaStatus;
    std::wstring o;
    auto bit = [&](int b, const wchar_t* n) { if ((s >> b) & 1) { o += n; o += L' '; } };
    bit(63, L"VAL"); bit(62, L"OVER"); bit(61, L"UC"); bit(60, L"EN"); bit(59, L"MISCV");
    bit(58, L"ADDRV"); bit(57, L"PCC");
    if (e.cpuVendor == 2) {
        bit(55, L"TCC"); bit(53, L"SYNDV"); bit(46, L"CECC"); bit(45, L"UECC"); bit(44, L"DEFERRED"); bit(43, L"POISON");
    } else {
        bit(56, L"S"); bit(55, L"AR");
    }
    if (!o.empty()) o.pop_back();
    o += Fmt(L"  error code 0x%04X, ext 0x%02X", (unsigned)(s & 0xFFFF), (unsigned)((s >> 16) & 0x3F));
    return o;
}

static std::wstring BuildDetails(const EccEvent& e) {
    std::wstring t;
    auto line = [&](const wchar_t* k, const std::wstring& v) { t += Fmt(L"%-18s: ", k); t += v; t += L"\r\n"; };

    line(L"Time (local)", e.timeStr);
    line(L"Event", Fmt(L"ID %u, record #%llu, level %u", e.eventId, e.recordId, e.level));
    line(L"Provider", e.provider);
    line(L"Computer", e.computer);
    line(L"Severity", e.severity);
    line(L"Error type", e.errType);
    line(L"Location", e.location);
    if (e.umcValid) {
        t += Fmt(L"%-18s  AMD Unified Memory Controller UMC%u = channel %c.\r\n", L"", e.umcChannel,
                 (wchar_t)(L'A' + std::min<DWORD>(e.umcChannel, 25)));
        t += Fmt(L"%-18s  Chip select CS0/CS1 = DIMM 0 of that channel (rank 0/1), CS2/CS3 = DIMM 1.\r\n", L"");
        t += Fmt(L"%-18s  Which physical slot is \"DIMM 0\" depends on the motherboard - see its manual.\r\n", L"");
    }
    if (e.addrValid) {
        line(L"Address", e.addrStr);
        if (e.umcValid)
            t += Fmt(L"%-18s  UMC normalized DRAM address 0x%llX (address LSB %u) - not a system physical address.\r\n",
                     L"", e.addr & 0x00FFFFFFFFFFFFFFULL, (unsigned)((e.addr >> 56) & 0x3F));
    }

    if (e.hasMca) {
        t += L"\r\n--- Machine-check (MCA) registers ---\r\n";
        line(L"CPU vendor", e.cpuVendor == 1 ? L"Intel" : e.cpuVendor == 2 ? L"AMD" : L"Other");
        line(L"MCA bank", Fmt(L"%u", e.mcaBank));
        line(L"Processor / APIC", Fmt(L"%u / %u", e.procNum, e.apicId));
        line(L"MCi_STATUS", Fmt(L"0x%016llX  [", e.mcaStatus) + StatusBits(e) + L"]");
        line(L"MCi_ADDR", Fmt(L"0x%016llX", e.mcaAddr));
        line(L"MCi_MISC", Fmt(L"0x%016llX", e.mcaMisc));
        if (e.cpuVendor == 2) {
            line(L"MCA_IPID", Fmt(L"0x%016llX  (HWID 0x%03X, McaType 0x%X, instance 0x%08X)", e.ipid,
                                  (unsigned)((e.ipid >> 32) & 0xFFF), (unsigned)((e.ipid >> 48) & 0xFFFF),
                                  (unsigned)(e.ipid & 0xFFFFFFFF)));
            line(L"MCA_SYND", Fmt(L"0x%016llX", e.synd) +
                                  (e.syndrome.empty() ? L"" : L"  (ECC syndrome " + e.syndrome + L")"));
        }
    }

    if (e.hasMem) {
        t += L"\r\n--- CPER memory error section ---\r\n";
        line(L"Valid bits", Fmt(L"0x%llX", e.memValid));
        auto fld = [&](int bitN, const wchar_t* name, ULONGLONG val, bool hex) {
            bool valid = (e.memValid >> bitN) & 1;
            line(name, (hex ? Fmt(L"0x%llX", val) : Fmt(L"%llu", val)) + (valid ? L"" : L"  (not reported)"));
        };
        fld(1, L"Physical address", e.memPhys, true);
        fld(3, L"Node", e.node, false);
        fld(4, L"Card", e.card, false);
        fld(5, L"Module", e.module, false);
        fld(6, L"Bank", e.bank, false);
        fld(7, L"Device", e.device, false);
        fld(8, L"Row", e.row, false);
        fld(9, L"Column", e.column, false);
        fld(10, L"Bit position", e.bitPos, false);
        fld(15, L"Rank", e.rank, false);
        line(L"Memory error type", ((e.memValid >> 14) & 1) ? MemErrTypeName(e.memErrType) : L"(not reported)");
    }

    if (!e.message.empty()) {
        t += L"\r\n--- Event message ---\r\n";
        t += e.message;
        t += L"\r\n";
    }

    t += L"\r\n--- Event data ---\r\n";
    for (auto& kv : e.data) {
        if (kv.name == L"RawData") line(L"RawData", Fmt(L"%zu bytes (CPER record%s)", e.rawLen, e.hasCper ? L"" : L" - not decoded"));
        else line(kv.name.c_str(), kv.value);
    }
    return t;
}

// ---------------------------------------------------------------------------
// Filtering / sorting
// ---------------------------------------------------------------------------
static int CurrentRangeDays() {
    static const int days[] = {0, 1, 7, 30, 90, 365};
    int i = (int)SendMessage(g_hCmbRange, CB_GETCURSEL, 0, 0);
    return (i >= 0 && i < (int)_countof(days)) ? days[i] : 0;
}
static bool ShowMemoryOnly() { return SendMessage(g_hCmbShow, CB_GETCURSEL, 0, 0) == 0; }

static int CompareEvents(const EccEvent& a, const EccEvent& b, int col) {
    auto cmp = [](auto x, auto y) { return x < y ? -1 : (y < x ? 1 : 0); };
    switch (col) {
    case 0: return cmp(a.fileTime, b.fileTime);
    case 1: return cmp(a.eventId, b.eventId);
    case 2: return cmp(a.severity, b.severity);
    case 3: return cmp(a.location, b.location);
    case 4: return cmp(a.hasMca ? (long long)a.mcaBank : -1LL, b.hasMca ? (long long)b.mcaBank : -1LL);
    case 5: return cmp(a.addrValid ? a.addr : 0, b.addrValid ? b.addr : 0);
    case 6: return cmp(a.syndrome, b.syndrome);
    case 7: return cmp(a.errType, b.errType);
    case 8: return cmp(a.recordId, b.recordId);
    }
    return 0;
}

static void SortView() {
    std::stable_sort(g_view.begin(), g_view.end(), [](int x, int y) {
        int c = CompareEvents(g_all[x], g_all[y], g_sortCol);
        if (c == 0) c = CompareEvents(g_all[x], g_all[y], 0);
        return g_sortAsc ? c < 0 : c > 0;
    });
    HWND hdr = ListView_GetHeader(g_hList);
    int n = Header_GetItemCount(hdr);
    for (int i = 0; i < n; ++i) {
        HDITEMW hi = {};
        hi.mask = HDI_FORMAT;
        Header_GetItem(hdr, i, &hi);
        hi.fmt &= ~(HDF_SORTUP | HDF_SORTDOWN);
        if (i == g_sortCol) hi.fmt |= g_sortAsc ? HDF_SORTUP : HDF_SORTDOWN;
        Header_SetItem(hdr, i, &hi);
    }
}

static ULONGLONG SelectedRecordId() {
    int sel = ListView_GetNextItem(g_hList, -1, LVNI_SELECTED);
    return (sel >= 0 && sel < (int)g_view.size()) ? g_all[g_view[sel]].recordId : 0;
}

static void UpdateDetail() {
    int sel = ListView_GetNextItem(g_hList, -1, LVNI_SELECTED);
    if (sel >= 0 && sel < (int)g_view.size()) SetWindowTextW(g_hDetail, BuildDetails(g_all[g_view[sel]]).c_str());
    else SetWindowTextW(g_hDetail, g_view.empty() ? L"" : L"Select an event to see its decoded details.");
}

static void UpdateStatus() {
    std::wstring src = g_source.empty() ? L"Source: System log (this PC, live)" : L"Source: " + g_source;
    if (g_loading) src += L"  -  loading...";
    else if (g_oldestRecord) src += L"  -  log covers since " + FtToStr(g_oldestRecord, false);
    SendMessageW(g_hStatus, SB_SETTEXTW, 0, (LPARAM)src.c_str());

    int corrected = 0, fatal = 0;
    for (int i : g_view) (g_all[i].isFatal ? fatal : corrected)++;
    std::wstring c = Fmt(L"%d shown  (%d corrected, %d fatal)", (int)g_view.size(), corrected, fatal);
    SendMessageW(g_hStatus, SB_SETTEXTW, 1, (LPARAM)c.c_str());
}

static void RebuildView(ULONGLONG keepRecord) {
    g_view.clear();
    for (int i : g_candidates)
        if (g_locFilter.empty() || g_all[i].location == g_locFilter) g_view.push_back(i);
    SortView();
    ListView_SetItemCountEx(g_hList, (int)g_view.size(), LVSICF_NOSCROLL);
    int newSel = -1;
    if (keepRecord)
        for (size_t i = 0; i < g_view.size(); ++i)
            if (g_all[g_view[i]].recordId == keepRecord) { newSel = (int)i; break; }
    ListView_SetItemState(g_hList, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
    if (newSel < 0 && !g_view.empty()) newSel = 0;
    if (newSel >= 0) {
        ListView_SetItemState(g_hList, newSel, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        ListView_EnsureVisible(g_hList, newSel, FALSE);
    }
    InvalidateRect(g_hList, NULL, FALSE);
    UpdateDetail();
    g_chart.hover = -1;
    InvalidateRect(g_hChart, NULL, FALSE);
    UpdateStatus();
}

static void FillSummary() {
    g_suppressSummary = true;
    ListView_DeleteAllItems(g_hSummary);
    auto add = [](int row, const std::wstring& name, int count, ULONGLONG first, ULONGLONG last, int image) {
        LVITEMW it = {};
        it.mask = LVIF_TEXT | LVIF_IMAGE;
        it.iItem = row;
        it.iImage = image;
        it.pszText = (LPWSTR)name.c_str();
        ListView_InsertItem(g_hSummary, &it);
        std::wstring c = Fmt(L"%d", count), f = FtToStr(first, false), l = FtToStr(last, false);
        ListView_SetItemText(g_hSummary, row, 1, (LPWSTR)c.c_str());
        ListView_SetItemText(g_hSummary, row, 2, (LPWSTR)f.c_str());
        ListView_SetItemText(g_hSummary, row, 3, (LPWSTR)l.c_str());
    };
    ULONGLONG first = ~0ULL, last = 0;
    int total = 0;
    for (auto& s : g_locs) { total += s.count; first = std::min(first, s.first); last = std::max(last, s.last); }
    add(0, L"All locations", total, total ? first : 0, last, kColors);
    int selRow = 0;
    for (size_t i = 0; i < g_locs.size(); ++i) {
        add((int)i + 1, g_locs[i].name, g_locs[i].count, g_locs[i].first, g_locs[i].last, g_locs[i].color % kColors);
        if (g_locs[i].name == g_locFilter) selRow = (int)i + 1;
    }
    if (selRow == 0) g_locFilter.clear();
    ListView_SetItemState(g_hSummary, selRow, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    g_suppressSummary = false;
}

static void ApplyFilters() {
    ULONGLONG keep = SelectedRecordId();
    bool memOnly = ShowMemoryOnly();
    int days = CurrentRangeDays();
    ULONGLONG cutoff = days ? NowUtc() - (ULONGLONG)days * kTicksPerDay : 0;

    g_candidates.clear();
    std::map<std::wstring, LocStat> stats;
    for (int i = 0; i < (int)g_all.size(); ++i) {
        const EccEvent& e = g_all[i];
        if (memOnly && !e.isMemory) continue;
        if (e.fileTime < cutoff) continue;
        g_candidates.push_back(i);
        LocStat& s = stats[e.location];
        s.name = e.location;
        s.count++;
        s.first = std::min(s.first, e.fileTime);
        s.last = std::max(s.last, e.fileTime);
        s.color = e.color;
    }
    g_locs.clear();
    for (auto& kv : stats) g_locs.push_back(kv.second);
    std::sort(g_locs.begin(), g_locs.end(), [](const LocStat& a, const LocStat& b) {
        return a.count != b.count ? a.count > b.count : a.name < b.name;
    });
    FillSummary();
    RebuildView(keep);
}

static void AssignColors() {
    std::vector<std::wstring> names;
    for (auto& e : g_all) names.push_back(e.location);
    std::sort(names.begin(), names.end());
    names.erase(std::unique(names.begin(), names.end()), names.end());
    // Keep colors stable across reloads where possible
    int next = (int)g_locColor.size();
    for (auto& n : names)
        if (!g_locColor.count(n)) g_locColor[n] = next++;
    for (auto& e : g_all) e.color = g_locColor[e.location];
}

// ---------------------------------------------------------------------------
// Loading orchestration
// ---------------------------------------------------------------------------
static void StartLoad() {
    LoadRequest* req = new LoadRequest{++g_loadGen, g_source, g_hMain};
    g_loading = true;
    EnableWindow(g_hBtnRefresh, FALSE);
    UpdateStatus();
    HANDLE th = CreateThread(NULL, 0, LoaderThread, req, 0, NULL);
    if (th) CloseHandle(th);
    else { delete req; g_loading = false; EnableWindow(g_hBtnRefresh, TRUE); UpdateStatus(); }
}

static DWORD WINAPI SubscriptionCallback(EVT_SUBSCRIBE_NOTIFY_ACTION action, PVOID, EVT_HANDLE) {
    if (action == EvtSubscribeActionDeliver) PostMessage(g_hMain, WM_APP_NEWEVENT, 0, 0);
    return ERROR_SUCCESS;
}

static void UpdateSubscription() {
    if (g_sub) { EvtClose(g_sub); g_sub = NULL; }
    if (g_source.empty())
        g_sub = EvtSubscribe(NULL, NULL, L"System", kXPath, NULL, NULL, SubscriptionCallback, EvtSubscribeToFutureEvents);
}

// ---------------------------------------------------------------------------
// CSV export
// ---------------------------------------------------------------------------
static std::wstring CsvField(const std::wstring& s) {
    if (s.find_first_of(L",\"\r\n") == std::wstring::npos) return s;
    std::wstring o = L"\"";
    for (wchar_t c : s) { if (c == L'"') o += L'"'; o += c; }
    return o + L"\"";
}

static bool WriteCsv(const std::wstring& path, const std::vector<int>& rows) {
    std::wstring s = L"Time,RecordId,EventId,Severity,Location,ErrorType,McaBank,Address,MciStatus,Ipid,Synd,Syndrome,UmcChannel,ChipSelect\r\n";
    for (int i : rows) {
        const EccEvent& e = g_all[i];
        s += CsvField(e.timeStr) + L"," + Fmt(L"%llu,%u,", e.recordId, e.eventId) + CsvField(e.severity) + L"," +
             CsvField(e.location) + L"," + CsvField(e.errType) + L"," +
             (e.hasMca ? Fmt(L"%u", e.mcaBank) : L"") + L"," + e.addrStr + L"," +
             (e.hasMca ? Fmt(L"0x%016llX,0x%016llX,0x%016llX", e.mcaStatus, e.ipid, e.synd) : L",,") + L"," +
             e.syndrome + L"," + (e.umcValid ? Fmt(L"%u,%u", e.umcChannel, e.umcCs) : L",") + L"\r\n";
    }
    int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), NULL, 0, NULL, NULL);
    std::string u8(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), &u8[0], n, NULL, NULL);
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD w;
    BOOL ok = WriteFile(f, "\xEF\xBB\xBF", 3, &w, NULL) && WriteFile(f, u8.data(), (DWORD)u8.size(), &w, NULL);
    CloseHandle(f);
    return ok != FALSE;
}

static void DoExport() {
    if (g_view.empty()) { MessageBoxW(g_hMain, L"There are no events to export.", L"Export", MB_ICONINFORMATION); return; }
    wchar_t file[MAX_PATH] = L"ecc-errors.csv";
    OPENFILENAMEW ofn = {sizeof(ofn)};
    ofn.hwndOwner = g_hMain;
    ofn.lpstrFilter = L"CSV files (*.csv)\0*.csv\0All files\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrDefExt = L"csv";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
    if (!GetSaveFileNameW(&ofn)) return;
    if (!WriteCsv(file, g_view)) MessageBoxW(g_hMain, L"Could not write the file.", L"Export", MB_ICONERROR);
}

static void DoOpenFile() {
    wchar_t file[MAX_PATH] = L"";
    OPENFILENAMEW ofn = {sizeof(ofn)};
    ofn.hwndOwner = g_hMain;
    ofn.lpstrFilter = L"Event log files (*.evtx)\0*.evtx\0All files\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    if (!GetOpenFileNameW(&ofn)) return;
    g_source = file;
    g_locFilter.clear();
    UpdateSubscription();
    StartLoad();
}

// ---------------------------------------------------------------------------
// Chart
// ---------------------------------------------------------------------------
static double NiceCeil(double v) {
    if (v <= 1) return 1;
    double p = pow(10.0, floor(log10(v)));
    for (double m : {1.0, 2.0, 5.0, 10.0}) if (m * p >= v) return m * p;
    return 10 * p;
}

static int TodayLocalDay() { return LocalDayOf(NowUtc()); }

static void PaintChart(HWND hwnd, HDC hdc) {
    RECT rc;
    GetClientRect(hwnd, &rc);
    HBRUSH bg = CreateSolidBrush(GetSysColor(COLOR_WINDOW));
    FillRect(hdc, &rc, bg);
    DeleteObject(bg);
    HBRUSH border = CreateSolidBrush(RGB(200, 200, 200));
    FrameRect(hdc, &rc, border);
    DeleteObject(border);
    SetBkMode(hdc, TRANSPARENT);
    HGDIOBJ oldFont = SelectObject(hdc, g_hFont);
    SetTextColor(hdc, GetSysColor(COLOR_WINDOWTEXT));
    g_chart.nBins = 0;
    g_chart.totals.clear();

    if (g_view.empty()) {
        const wchar_t* msg = g_loading ? L"Loading..." : L"No errors in the selected range.";
        DrawTextW(hdc, msg, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        SelectObject(hdc, oldFont);
        return;
    }

    int minDay = INT_MAX, maxDay = INT_MIN;
    for (int i : g_view) { minDay = std::min(minDay, g_all[i].localDay); maxDay = std::max(maxDay, g_all[i].localDay); }
    int endDay = maxDay, startDay = minDay;
    if (g_source.empty()) endDay = std::max(endDay, TodayLocalDay());
    int range = CurrentRangeDays();
    if (range > 1) startDay = endDay - range + 1;
    else if (range == 1) startDay = endDay - 1;

    int left = S(46), right = rc.right - S(12), top = S(28), bottom = rc.bottom - S(24);
    int plotW = right - left, plotH = bottom - top;
    if (plotW < 40 || plotH < 20) { SelectObject(hdc, oldFont); return; }

    int nDays = endDay - startDay + 1;
    int binDays = 1;
    const int minBar = S(4);
    static const int steps[] = {1, 7, 14, 30, 61, 91, 182, 365};
    for (int st : steps) { binDays = st; if (((nDays + st - 1) / st) * minBar <= plotW) break; }
    int nBins = (nDays + binDays - 1) / binDays;

    std::vector<std::array<int, kColors>> counts(nBins);
    for (auto& c : counts) c.fill(0);
    for (int i : g_view) {
        int b = (g_all[i].localDay - startDay) / binDays;
        if (b >= 0 && b < nBins) counts[b][g_all[i].color % kColors]++;
    }
    std::vector<int> totals(nBins, 0);
    int maxTotal = 0;
    for (int b = 0; b < nBins; ++b) {
        for (int c = 0; c < kColors; ++c) totals[b] += counts[b][c];
        maxTotal = std::max(maxTotal, totals[b]);
    }
    double yMax = NiceCeil(maxTotal);

    // Title
    SelectObject(hdc, g_hBold);
    const wchar_t* unit = binDays == 1 ? L"day" : binDays == 7 ? L"week" : binDays == 30 ? L"30 days" : L"bin";
    std::wstring title = binDays <= 7 || binDays == 30 ? Fmt(L"Errors per %s", unit) : Fmt(L"Errors per %d days", binDays);
    RECT tr = {left, S(6), right, top};
    DrawTextW(hdc, title.c_str(), -1, &tr, DT_LEFT | DT_SINGLELINE);
    SelectObject(hdc, g_hFont);

    // Grid + y labels
    HPEN grid = CreatePen(PS_SOLID, 1, RGB(230, 230, 230));
    HPEN axis = CreatePen(PS_SOLID, 1, RGB(160, 160, 160));
    HGDIOBJ oldPen = SelectObject(hdc, grid);
    SetTextColor(hdc, RGB(110, 110, 110));
    for (int k = 0; k <= 4; ++k) {
        int y = bottom - (int)(plotH * k / 4.0);
        if (k > 0) { MoveToEx(hdc, left, y, NULL); LineTo(hdc, right, y); }
        double val = yMax * k / 4.0;
        std::wstring lbl = (val == floor(val)) ? Fmt(L"%.0f", val) : Fmt(L"%.1f", val);
        RECT lr = {0, y - S(8), left - S(6), y + S(8)};
        DrawTextW(hdc, lbl.c_str(), -1, &lr, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    }

    // Bars
    double bw = (double)plotW / nBins;
    int gap = bw >= 6 ? std::max(1, S(1)) : 0;
    for (int b = 0; b < nBins; ++b) {
        int x0 = left + (int)(b * bw), x1 = left + (int)((b + 1) * bw) - gap;
        if (x1 <= x0) x1 = x0 + 1;
        if (b == g_chart.hover) {
            RECT hr = {x0, top, x1, bottom};
            HBRUSH hb = CreateSolidBrush(RGB(238, 242, 250));
            FillRect(hdc, &hr, hb);
            DeleteObject(hb);
        }
        double acc = 0;
        for (int c = 0; c < kColors; ++c) {
            if (!counts[b][c]) continue;
            int yTop = bottom - (int)((acc + counts[b][c]) * plotH / yMax);
            int yBot = bottom - (int)(acc * plotH / yMax);
            if (yBot - yTop < 1) yTop = yBot - 1;
            RECT br = {x0, yTop, x1, yBot};
            HBRUSH hb = CreateSolidBrush(kPalette[c]);
            FillRect(hdc, &br, hb);
            DeleteObject(hb);
            acc += counts[b][c];
        }
    }

    SelectObject(hdc, axis);
    MoveToEx(hdc, left, bottom, NULL);
    LineTo(hdc, right, bottom);

    // X labels
    RECT xl = {left, bottom + S(4), right, rc.bottom};
    DrawTextW(hdc, DayToStr(startDay).c_str(), -1, &xl, DT_LEFT | DT_SINGLELINE);
    DrawTextW(hdc, DayToStr(endDay).c_str(), -1, &xl, DT_RIGHT | DT_SINGLELINE);
    if (plotW > S(360)) DrawTextW(hdc, DayToStr(startDay + nDays / 2).c_str(), -1, &xl, DT_CENTER | DT_SINGLELINE);

    SelectObject(hdc, oldPen);
    DeleteObject(grid);
    DeleteObject(axis);
    SelectObject(hdc, oldFont);

    g_chart.left = left; g_chart.right = right; g_chart.top = top; g_chart.bottom = bottom;
    g_chart.startDay = startDay; g_chart.binDays = binDays; g_chart.nBins = nBins;
    g_chart.totals = totals;
}

static LRESULT CALLBACK ChartProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        HDC mem = CreateCompatibleDC(hdc);
        HBITMAP bmp = CreateCompatibleBitmap(hdc, rc.right, rc.bottom);
        HGDIOBJ old = SelectObject(mem, bmp);
        PaintChart(hwnd, mem);
        BitBlt(hdc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
        SelectObject(mem, old);
        DeleteObject(bmp);
        DeleteDC(mem);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_MOUSEMOVE: {
        TRACKMOUSEEVENT tme = {sizeof(tme), TME_LEAVE, hwnd, 0};
        TrackMouseEvent(&tme);
        int x = (short)LOWORD(lp);
        int bin = -1;
        if (g_chart.nBins > 0 && x >= g_chart.left && x < g_chart.right)
            bin = (int)((long long)(x - g_chart.left) * g_chart.nBins / (g_chart.right - g_chart.left));
        if (bin != g_chart.hover) {
            g_chart.hover = bin;
            std::wstring t;
            if (bin >= 0 && bin < (int)g_chart.totals.size()) {
                int d0 = g_chart.startDay + bin * g_chart.binDays;
                int d1 = d0 + g_chart.binDays - 1;
                t = g_chart.binDays == 1 ? DayToStr(d0) : DayToStr(d0) + L" to " + DayToStr(d1);
                t += Fmt(L":  %d error%s", g_chart.totals[bin], g_chart.totals[bin] == 1 ? L"" : L"s");
            }
            SendMessageW(g_hStatus, SB_SETTEXTW, 2, (LPARAM)t.c_str());
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        g_chart.hover = -1;
        SendMessageW(g_hStatus, SB_SETTEXTW, 2, (LPARAM)L"");
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// ---------------------------------------------------------------------------
// Main window
// ---------------------------------------------------------------------------
static HWND MakeChild(DWORD ex, const wchar_t* cls, const wchar_t* text, DWORD style, int id) {
    HWND h = CreateWindowExW(ex, cls, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, g_hMain,
                             (HMENU)(INT_PTR)id, g_hInst, NULL);
    SendMessageW(h, WM_SETFONT, (WPARAM)g_hFont, TRUE);
    return h;
}

static void AddColumn(HWND lv, int idx, const wchar_t* text, int width, bool right = false) {
    LVCOLUMNW c = {};
    c.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT;
    c.fmt = right ? LVCFMT_RIGHT : LVCFMT_LEFT;
    c.cx = S(width);
    c.pszText = (LPWSTR)text;
    ListView_InsertColumn(lv, idx, &c);
}

static HIMAGELIST MakeSwatches() {
    int sz = S(12);
    HIMAGELIST il = ImageList_Create(sz, sz, ILC_COLOR24, kColors + 1, 0);
    HDC screen = GetDC(NULL);
    for (int i = 0; i <= kColors; ++i) {
        HDC dc = CreateCompatibleDC(screen);
        HBITMAP bmp = CreateCompatibleBitmap(screen, sz, sz);
        HGDIOBJ old = SelectObject(dc, bmp);
        RECT r = {0, 0, sz, sz};
        HBRUSH w = CreateSolidBrush(GetSysColor(COLOR_WINDOW));
        FillRect(dc, &r, w);
        DeleteObject(w);
        RECT in = {S(1), S(1), sz - S(1), sz - S(1)};
        HBRUSH b = CreateSolidBrush(i < kColors ? kPalette[i] : RGB(150, 150, 150));
        FillRect(dc, &in, b);
        DeleteObject(b);
        SelectObject(dc, old);
        DeleteDC(dc);
        ImageList_Add(il, bmp, NULL);
        DeleteObject(bmp);
    }
    ReleaseDC(NULL, screen);
    return il;
}

static void CreateControls(HWND hwnd) {
    g_hMain = hwnd;
    HDC dc = GetDC(hwnd);
    g_dpi = GetDeviceCaps(dc, LOGPIXELSY);
    ReleaseDC(hwnd, dc);

    NONCLIENTMETRICSW ncm = {sizeof(ncm)};
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0);
    g_hFont = CreateFontIndirectW(&ncm.lfMessageFont);
    LOGFONTW bold = ncm.lfMessageFont;
    bold.lfWeight = FW_SEMIBOLD;
    g_hBold = CreateFontIndirectW(&bold);
    g_hMono = CreateFontW(-MulDiv(10, g_dpi, 72), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0,
                          CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, L"Consolas");

    g_hBtnRefresh = MakeChild(0, L"BUTTON", L"&Refresh (F5)", WS_TABSTOP | BS_PUSHBUTTON, IDC_REFRESH);
    g_hBtnLive = MakeChild(0, L"BUTTON", L"&System log", WS_TABSTOP | BS_PUSHBUTTON, IDC_LIVE);
    g_hBtnOpen = MakeChild(0, L"BUTTON", L"&Open .evtx...", WS_TABSTOP | BS_PUSHBUTTON, IDC_OPEN);
    g_hBtnExport = MakeChild(0, L"BUTTON", L"&Export CSV...", WS_TABSTOP | BS_PUSHBUTTON, IDC_EXPORT);
    g_hLblShow = MakeChild(0, L"STATIC", L"Show:", SS_RIGHT | SS_CENTERIMAGE, IDC_LBLSHOW);
    g_hCmbShow = MakeChild(0, L"COMBOBOX", L"", WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, IDC_SHOW);
    g_hLblRange = MakeChild(0, L"STATIC", L"Range:", SS_RIGHT | SS_CENTERIMAGE, IDC_LBLRANGE);
    g_hCmbRange = MakeChild(0, L"COMBOBOX", L"", WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, IDC_RANGE);

    SendMessageW(g_hCmbShow, CB_ADDSTRING, 0, (LPARAM)L"Memory errors");
    SendMessageW(g_hCmbShow, CB_ADDSTRING, 0, (LPARAM)L"All WHEA hardware errors");
    SendMessageW(g_hCmbShow, CB_SETCURSEL, 0, 0);
    for (const wchar_t* r : {L"All time", L"Last 24 hours", L"Last 7 days", L"Last 30 days", L"Last 90 days", L"Last 365 days"})
        SendMessageW(g_hCmbRange, CB_ADDSTRING, 0, (LPARAM)r);
    SendMessageW(g_hCmbRange, CB_SETCURSEL, 0, 0);

    g_hSummary = MakeChild(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
                           WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS, IDC_SUMMARY);
    ListView_SetExtendedListViewStyle(g_hSummary, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    SetWindowTheme(g_hSummary, L"Explorer", NULL);
    g_hImages = MakeSwatches();
    ListView_SetImageList(g_hSummary, g_hImages, LVSIL_SMALL);
    AddColumn(g_hSummary, 0, L"Location", 150);
    AddColumn(g_hSummary, 1, L"Count", 60, true);
    AddColumn(g_hSummary, 2, L"First seen", 85);
    AddColumn(g_hSummary, 3, L"Last seen", 85);

    g_hChart = MakeChild(0, L"EccChartWnd", L"", 0, IDC_CHART);

    g_hList = MakeChild(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
                        WS_TABSTOP | LVS_REPORT | LVS_OWNERDATA | LVS_SINGLESEL | LVS_SHOWSELALWAYS, IDC_LIST);
    ListView_SetExtendedListViewStyle(g_hList, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_HEADERDRAGDROP);
    SetWindowTheme(g_hList, L"Explorer", NULL);
    AddColumn(g_hList, 0, L"Time", 140);
    AddColumn(g_hList, 1, L"ID", 40, true);
    AddColumn(g_hList, 2, L"Severity", 80);
    AddColumn(g_hList, 3, L"Location", 130);
    AddColumn(g_hList, 4, L"MCA bank", 70, true);
    AddColumn(g_hList, 5, L"Address", 145);
    AddColumn(g_hList, 6, L"Syndrome", 90);
    AddColumn(g_hList, 7, L"Error type", 170);
    AddColumn(g_hList, 8, L"Record #", 80, true);

    g_hDetail = MakeChild(WS_EX_CLIENTEDGE, L"EDIT", L"",
                          WS_TABSTOP | WS_VSCROLL | WS_HSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | ES_AUTOHSCROLL,
                          IDC_DETAIL);
    SendMessageW(g_hDetail, WM_SETFONT, (WPARAM)g_hMono, TRUE);

    g_hStatus = MakeChild(0, STATUSCLASSNAMEW, L"", SBARS_SIZEGRIP, IDC_STATUS);
}

static void LayoutControls(HWND hwnd) {
    RECT rc;
    GetClientRect(hwnd, &rc);
    SendMessage(g_hStatus, WM_SIZE, 0, 0);
    RECT sr;
    GetWindowRect(g_hStatus, &sr);
    int statusH = sr.bottom - sr.top;
    int parts[3] = {rc.right / 2, rc.right * 3 / 4, -1};
    SendMessage(g_hStatus, SB_SETPARTS, 3, (LPARAM)parts);

    int pad = S(8), bh = S(26), x = pad, y = pad;
    HDWP d = BeginDeferWindowPos(12);
    auto place = [&](HWND h, int px, int py, int w, int hgt) {
        d = DeferWindowPos(d, h, NULL, px, py, std::max(0, w), std::max(0, hgt), SWP_NOZORDER | SWP_NOACTIVATE);
    };
    place(g_hBtnRefresh, x, y, S(100), bh); x += S(100) + S(6);
    place(g_hBtnLive, x, y, S(90), bh); x += S(90) + S(6);
    place(g_hBtnOpen, x, y, S(100), bh); x += S(100) + S(6);
    place(g_hBtnExport, x, y, S(100), bh); x += S(100) + S(18);
    place(g_hLblShow, x, y, S(40), bh); x += S(40) + S(6);
    place(g_hCmbShow, x, y + S(1), S(190), S(200)); x += S(190) + S(12);
    place(g_hLblRange, x, y, S(46), bh); x += S(46) + S(6);
    place(g_hCmbRange, x, y + S(1), S(130), S(200));

    y += bh + pad;
    int topH = S(190);
    int sumW = S(400);
    place(g_hSummary, pad, y, sumW, topH);
    place(g_hChart, pad + sumW + pad, y, rc.right - sumW - 3 * pad, topH);
    y += topH + pad;

    int remain = rc.bottom - statusH - y - pad;
    int listH = remain * 55 / 100;
    place(g_hList, pad, y, rc.right - 2 * pad, listH);
    y += listH + S(6);
    place(g_hDetail, pad, y, rc.right - 2 * pad, rc.bottom - statusH - pad - y);
    EndDeferWindowPos(d);
}

static LRESULT OnNotify(NMHDR* nm) {
    if (nm->hwndFrom == g_hList) {
        switch (nm->code) {
        case LVN_GETDISPINFOW: {
            auto* di = (NMLVDISPINFOW*)nm;
            if (!(di->item.mask & LVIF_TEXT) || di->item.iItem < 0 || di->item.iItem >= (int)g_view.size()) break;
            const EccEvent& e = g_all[g_view[di->item.iItem]];
            static std::wstring s;
            switch (di->item.iSubItem) {
            case 0: s = e.timeStr; break;
            case 1: s = Fmt(L"%u", e.eventId); break;
            case 2: s = e.severity; break;
            case 3: s = e.location; break;
            case 4: s = e.hasMca ? Fmt(L"%u", e.mcaBank) : L""; break;
            case 5: s = e.addrStr; break;
            case 6: s = e.syndrome; break;
            case 7: s = e.errType; break;
            case 8: s = Fmt(L"%llu", e.recordId); break;
            default: s.clear();
            }
            lstrcpynW(di->item.pszText, s.c_str(), di->item.cchTextMax);
            break;
        }
        case LVN_COLUMNCLICK: {
            auto* lv = (NMLISTVIEW*)nm;
            if (lv->iSubItem == g_sortCol) g_sortAsc = !g_sortAsc;
            else { g_sortCol = lv->iSubItem; g_sortAsc = lv->iSubItem != 0; }
            RebuildView(SelectedRecordId());
            break;
        }
        case LVN_ITEMCHANGED:
            UpdateDetail();
            break;
        case NM_CUSTOMDRAW: {
            auto* cd = (NMLVCUSTOMDRAW*)nm;
            if (cd->nmcd.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
            if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) {
                int i = (int)cd->nmcd.dwItemSpec;
                if (i >= 0 && i < (int)g_view.size() && g_all[g_view[i]].isFatal) cd->clrText = RGB(190, 0, 0);
                return CDRF_DODEFAULT;
            }
            break;
        }
        }
    } else if (nm->hwndFrom == g_hSummary && nm->code == LVN_ITEMCHANGED && !g_suppressSummary) {
        auto* lv = (NMLISTVIEW*)nm;
        if ((lv->uChanged & LVIF_STATE) && (lv->uNewState & LVIS_SELECTED) && !(lv->uOldState & LVIS_SELECTED)) {
            g_locFilter = lv->iItem <= 0 ? L"" : g_locs[lv->iItem - 1].name;
            RebuildView(SelectedRecordId());
        }
    }
    return 0;
}

static LRESULT CALLBACK MainProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE:
        CreateControls(hwnd);
        UpdateSubscription();
        StartLoad();
        return 0;
    case WM_SIZE:
        LayoutControls(hwnd);
        return 0;
    case WM_GETMINMAXINFO: {
        auto* mm = (MINMAXINFO*)lp;
        mm->ptMinTrackSize.x = S(900);
        mm->ptMinTrackSize.y = S(560);
        return 0;
    }
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case IDC_REFRESH: if (!g_loading) StartLoad(); break;
        case IDC_LIVE: g_source.clear(); g_locFilter.clear(); UpdateSubscription(); StartLoad(); break;
        case IDC_OPEN: DoOpenFile(); break;
        case IDC_EXPORT: DoExport(); break;
        case IDC_SHOW:
        case IDC_RANGE:
            if (HIWORD(wp) == CBN_SELCHANGE) ApplyFilters();
            break;
        }
        return 0;
    case WM_NOTIFY:
        return OnNotify((NMHDR*)lp);
    case WM_CTLCOLORSTATIC:
        if ((HWND)lp == g_hDetail) {   // read-only edit: keep a normal white background
            SetBkColor((HDC)wp, GetSysColor(COLOR_WINDOW));
            SetTextColor((HDC)wp, GetSysColor(COLOR_WINDOWTEXT));
            return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
        }
        break;
    case WM_APP_LOADED: {
        std::unique_ptr<LoadResult> res((LoadResult*)lp);
        if ((int)wp != g_loadGen) return 0;   // stale
        g_loading = false;
        EnableWindow(g_hBtnRefresh, TRUE);
        g_all = std::move(res->events);
        g_oldestRecord = res->oldestRecord;
        AssignColors();
        ApplyFilters();
        if (!res->error.empty()) MessageBoxW(hwnd, res->error.c_str(), L"ECC Log Viewer", MB_ICONWARNING);
        return 0;
    }
    case WM_APP_NEWEVENT:
        SetTimer(hwnd, TIMER_RELOAD, 3000, NULL);   // debounce bursts
        return 0;
    case WM_TIMER:
        if (wp == TIMER_RELOAD) {
            KillTimer(hwnd, TIMER_RELOAD);
            if (g_loading) SetTimer(hwnd, TIMER_RELOAD, 3000, NULL);
            else if (g_source.empty()) StartLoad();
        }
        return 0;
    case WM_DESTROY:
        if (g_sub) EvtClose(g_sub);
        g_sub = NULL;
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// ---------------------------------------------------------------------------
// Entry point
// ---------------------------------------------------------------------------
// Command line (optional, for scripting):
//   EccLogViewer.exe --csv out.csv [--all] [--evtx file.evtx]
// writes the memory errors (or all WHEA errors with --all) to CSV and exits.
static int RunHeadless(int argc, wchar_t** argv) {
    std::wstring out, file;
    bool all = false;
    for (int i = 1; i < argc; ++i) {
        if (!_wcsicmp(argv[i], L"--csv") && i + 1 < argc) out = argv[++i];
        else if (!_wcsicmp(argv[i], L"--evtx") && i + 1 < argc) file = argv[++i];
        else if (!_wcsicmp(argv[i], L"--all")) all = true;
    }
    std::unique_ptr<LoadResult> res(LoadEvents(file));
    g_all = std::move(res->events);
    std::vector<int> rows;
    for (int i = 0; i < (int)g_all.size(); ++i)
        if (all || g_all[i].isMemory) rows.push_back(i);
    if (!WriteCsv(out, rows)) return -1;
    return (int)rows.size();
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int nShow) {
    g_hInst = hInst;
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    for (int i = 1; argv && i < argc; ++i)
        if (!_wcsicmp(argv[i], L"--csv")) { int r = RunHeadless(argc, argv); LocalFree(argv); return r; }
    if (argv) LocalFree(argv);

    INITCOMMONCONTROLSEX icc = {sizeof(icc), ICC_LISTVIEW_CLASSES | ICC_BAR_CLASSES | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);

    WNDCLASSEXW wc = {sizeof(wc)};
    wc.lpfnWndProc = ChartProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.lpszClassName = L"EccChartWnd";
    RegisterClassExW(&wc);

    wc.lpfnWndProc = MainProc;
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"EccLogViewerMain";
    wc.hIcon = LoadIcon(hInst, MAKEINTRESOURCE(1));
    if (!wc.hIcon) wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    wc.hIconSm = wc.hIcon;
    RegisterClassExW(&wc);

    HDC dc = GetDC(NULL);
    int dpi = GetDeviceCaps(dc, LOGPIXELSY);
    ReleaseDC(NULL, dc);
    HWND hwnd = CreateWindowExW(0, L"EccLogViewerMain", L"ECC Memory Error Log Viewer", WS_OVERLAPPEDWINDOW,
                                CW_USEDEFAULT, CW_USEDEFAULT, MulDiv(1200, dpi, 96), MulDiv(820, dpi, 96),
                                NULL, NULL, hInst, NULL);
    if (!hwnd) return 1;
    ShowWindow(hwnd, nShow);
    UpdateWindow(hwnd);

    MSG m;
    while (GetMessageW(&m, NULL, 0, 0)) {
        if (m.message == WM_KEYDOWN && m.wParam == VK_F5) { SendMessage(hwnd, WM_COMMAND, IDC_REFRESH, 0); continue; }
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    return (int)m.wParam;
}
