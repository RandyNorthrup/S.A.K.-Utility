// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/win32mcp/win32_mcp_watch.h"

#include "sak/win32mcp/win32_mcp_capture.h"
#include "sak/win32mcp/win32_mcp_fingerprint.h"
#include "sak/win32mcp/win32_mcp_json_clamp.h"

#include <QHash>
#include <QJsonDocument>
#include <QVector>

#include <algorithm>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace sak::win32mcp {

namespace {

// Downscale each capture to a small edge before fingerprinting so a huge window is cheap to sample.
// The grid/tolerance/changed-ratio parameters and the fingerprint math itself live in the pure,
// unit-tested win32_mcp_fingerprint seam.
constexpr int kFpMaxEdge = 64;

// Upper bound for a poll's total wait. Driving real apps means waiting out long operations --
// an antivirus scan runs for minutes to hours -- so the cap is generous; the default stays short
// (10s) and only a caller that explicitly asks for a long timeout_ms gets one.
constexpr qint64 kMaxWaitMs = 7'200'000;  // 2 hours

// -- result + schema helpers (module-local, mirroring win32_mcp_tools) -------

ToolResult jsonResult(const QJsonObject& object) {
    return {
        .text = QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Compact)),
        .is_error = false,
        .image_base64 = {},
        .image_mime = {},
    };
}

ToolResult errorResult(const QString& message) {
    return {
        .text = QJsonDocument(QJsonObject{{QStringLiteral("error"), message}})
                    .toJson(QJsonDocument::Compact),
        .is_error = true,
        .image_base64 = {},
        .image_mime = {},
    };
}

QJsonObject stringProperty(const QString& description) {
    return QJsonObject{
        {QStringLiteral("type"), QStringLiteral("string")},
        {QStringLiteral("description"), description},
    };
}

QJsonObject intProperty(const QString& description) {
    return QJsonObject{
        {QStringLiteral("type"), QStringLiteral("integer")},
        {QStringLiteral("description"), description},
    };
}

QJsonObject toolSchema(const QJsonObject& properties, const QJsonArray& required) {
    return QJsonObject{
        {QStringLiteral("type"), QStringLiteral("object")},
        {QStringLiteral("properties"), properties},
        {QStringLiteral("required"), required},
        {QStringLiteral("additionalProperties"), false},
    };
}

QJsonObject toolEntry(const QString& name, const QString& description, const QJsonObject& schema) {
    return QJsonObject{
        {QStringLiteral("name"), name},
        {QStringLiteral("description"), description},
        {QStringLiteral("inputSchema"), schema},
    };
}

// -- fingerprints ------------------------------------------------------------

// A stored screenshot baseline: the fingerprint plus the exact window it was taken from. The HWND
// and on-screen size are kept so compare_screenshots can tell that the title now resolves to a
// DIFFERENT window (the handle changed) or that the same window was resized -- either of which
// makes a raw fingerprint diff misleading (a cross-window compare, or a resize the downscaled
// fingerprint can miss).
struct WindowBaseline {
    QByteArray fp;
    void* hwnd = nullptr;  // exact HWND captured (WindowRect uses void* to stay windows.h-free)
    int width = 0;         // on-screen width at capture time
    int height = 0;        // on-screen height at capture time
};

// Capture the window (matched by title) and reduce it to a fingerprint plus the resolved window's
// handle and on-screen size. Returns an error string on lookup/capture failure, empty on success.
QString captureFingerprint(const QString& title, WindowBaseline& out) {
    WindowRect wr;
    QString err;
    if (!windowRectByTitle(title.toLower(), wr, err)) {
        return err;
    }
    CaptureBits bits;
    const CaptureRequest req{
        .hwnd = wr.hwnd,
        .left = wr.left,
        .top = wr.top,
        .right = wr.right,
        .bottom = wr.bottom,
        .max_edge = kFpMaxEdge,
    };
    if (!captureBgra(req, bits, err)) {
        return err;
    }
    out.fp = fingerprint(bits.bgra, bits.width, bits.height);
    out.hwnd = wr.hwnd;
    out.width = static_cast<int>(wr.right - wr.left);
    out.height = static_cast<int>(wr.bottom - wr.top);
    return {};
}

// Baselines from get_window_snapshot, keyed by lower-cased title, compared by
// compare_screenshots. The native server is single-threaded, so a plain map is safe.
QHash<QString, WindowBaseline> g_baselines;

// -- window existence --------------------------------------------------------

struct ExistState {
    QString m_needle_lower;
    bool m_found{};
};

BOOL CALLBACK existProc(HWND hwnd, LPARAM param) {
    auto* state = reinterpret_cast<ExistState*>(param);
    if (IsWindowVisible(hwnd) == FALSE) {
        return TRUE;
    }
    const int length = GetWindowTextLengthW(hwnd);
    if (length <= 0) {
        return TRUE;
    }
    QVector<wchar_t> buffer(length + 1, L'\0');
    const int copied = GetWindowTextW(hwnd, buffer.data(), length + 1);
    if (QString::fromWCharArray(buffer.data(), copied).toLower().contains(state->m_needle_lower)) {
        state->m_found = true;
        return FALSE;
    }
    return TRUE;
}

// Report whether a visible window matches, distinguishing a real enumeration failure from "no
// match" via enum_ok: EnumWindows returns FALSE both when a callback stops it (our found-and-stop)
// and on a genuine failure, so a FALSE return is only an error when nothing was found.
bool windowVisibleExists(const QString& needle_lower, bool& enum_ok) {
    ExistState state{.m_needle_lower = needle_lower, .m_found = false};
    const BOOL enum_ret = EnumWindows(existProc, reinterpret_cast<LPARAM>(&state));
    enum_ok = state.m_found || enum_ret != FALSE;
    return state.m_found;
}

// -- tools -------------------------------------------------------------------

// Pack 8-bit R/G/B channels into a single 24-bit value and format it as a fixed-width "#RRGGBB"
// hexadecimal string.
constexpr unsigned int kRedShiftBits = 16;
constexpr unsigned int kGreenShiftBits = 8;
constexpr int kHexColorDigits = 6;
constexpr int kHexBase = 16;

QString hexColor(unsigned int r, unsigned int g, unsigned int b) {
    return QStringLiteral("#%1").arg((r << kRedShiftBits) | (g << kGreenShiftBits) | b,
                                     kHexColorDigits,
                                     kHexBase,
                                     QLatin1Char('0'));
}

ToolResult toolGetPixelColor(const QJsonObject& args) {
    if (!args.contains(QStringLiteral("x")) || !args.contains(QStringLiteral("y"))) {
        return errorResult(QStringLiteral("x and y are required (virtual-screen coordinates)"));
    }
    const int x = args.value(QStringLiteral("x")).toInt();
    const int y = args.value(QStringLiteral("y")).toInt();
    HDC screen = GetDC(nullptr);
    const COLORREF color = GetPixel(screen, x, y);
    ReleaseDC(nullptr, screen);
    if (color == CLR_INVALID) {
        return errorResult(QStringLiteral("Could not read that pixel (is it off-screen?)."));
    }
    const int r = GetRValue(color);
    const int g = GetGValue(color);
    const int b = GetBValue(color);
    return jsonResult(QJsonObject{
        {QStringLiteral("x"), x},
        {QStringLiteral("y"), y},
        {QStringLiteral("r"), r},
        {QStringLiteral("g"), g},
        {QStringLiteral("b"), b},
        {QStringLiteral("hex"), hexColor(GetRValue(color), GetGValue(color), GetBValue(color))},
    });
}

ToolResult toolGetWindowSnapshot(const QJsonObject& args) {
    const QString title = args.value(QStringLiteral("window_title")).toString().trimmed();
    if (title.isEmpty()) {
        return errorResult(QStringLiteral("window_title is required"));
    }
    WindowBaseline base;
    const QString err = captureFingerprint(title, base);
    if (!err.isEmpty()) {
        return errorResult(err);
    }
    g_baselines.insert(title.toLower(), base);
    return jsonResult(QJsonObject{
        {QStringLiteral("window"), title},
        {QStringLiteral("width"), base.width},
        {QStringLiteral("height"), base.height},
        {QStringLiteral("baseline_stored"), true},
    });
}

ToolResult toolCompareScreenshots(const QJsonObject& args) {
    const QString title = args.value(QStringLiteral("window_title")).toString().trimmed();
    if (title.isEmpty()) {
        return errorResult(QStringLiteral("window_title is required"));
    }
    if (!g_baselines.contains(title.toLower())) {
        return errorResult(
            QStringLiteral("No baseline for that window; call get_window_snapshot first."));
    }
    const WindowBaseline baseline = g_baselines.value(title.toLower());
    WindowBaseline current;
    const QString err = captureFingerprint(title, current);
    if (!err.isEmpty()) {
        return errorResult(err);
    }
    // Identity + size guard: the baseline is keyed by a title SUBSTRING, so the title can now
    // resolve to a different window, or the same window may have been resized. Either makes a raw
    // fingerprint diff meaningless -- a cross-window compare, or a resize the 64px-downscaled
    // fingerprint can read as changed:false. Treat either as a definite change and say why, rather
    // than reporting a smaller-than-real (or absent) diff against the wrong reference.
    const bool window_replaced = current.hwnd != baseline.hwnd;
    const bool size_changed = current.width != baseline.width || current.height != baseline.height;
    const double ratio = fingerprintDiff(baseline.fp, current.fp);
    QJsonObject out{
        {QStringLiteral("window"), title},
        {
            QStringLiteral("changed"),
            window_replaced || size_changed || fingerprintChanged(baseline.fp, current.fp),
        },
        {QStringLiteral("diff_ratio"), ratio},
    };
    if (window_replaced) {
        out.insert(QStringLiteral("window_replaced"), true);
    }
    if (size_changed) {
        out.insert(QStringLiteral("size_changed"), true);
        out.insert(QStringLiteral("width"), current.width);
        out.insert(QStringLiteral("height"), current.height);
    }
    return jsonResult(out);
}

ToolResult toolWaitForWindow(const QJsonObject& args) {
    const QString title = args.value(QStringLiteral("window_title")).toString().trimmed();
    if (title.isEmpty()) {
        return errorResult(QStringLiteral("window_title is required"));
    }
    const QString state_arg = args.value(QStringLiteral("state")).toString().trimmed().toLower();
    // Reject a malformed state rather than silently treating a typo ('abset') as 'present' and
    // waiting for the opposite condition.
    if (!state_arg.isEmpty() && state_arg != QLatin1String("present") &&
        state_arg != QLatin1String("absent")) {
        return errorResult(QStringLiteral("state must be 'present' or 'absent'"));
    }
    const bool want_present = state_arg != QLatin1String("absent");
    const qint64 timeout_ms = clampMs(args, QStringLiteral("timeout_ms"), 10'000, 200, kMaxWaitMs);
    const qint64 poll_ms = clampMs(args, QStringLiteral("poll_ms"), 300, 100, 5000);
    const ULONGLONG start = GetTickCount64();
    for (;;) {
        bool enum_ok = true;
        const bool exists = windowVisibleExists(title.toLower(), enum_ok);
        if (!enum_ok) {
            return errorResult(QStringLiteral("Could not enumerate windows."));
        }
        const auto waited = static_cast<qint64>(GetTickCount64() - start);
        if (exists == want_present || waited >= timeout_ms) {
            return jsonResult(QJsonObject{
                {QStringLiteral("satisfied"), exists == want_present},
                {QStringLiteral("present"), exists},
                {QStringLiteral("waited_ms"), waited},
            });
        }
        Sleep(static_cast<DWORD>(poll_ms));
    }
}

ToolResult toolWaitForIdle(const QJsonObject& args) {
    const QString title = args.value(QStringLiteral("window_title")).toString().trimmed();
    if (title.isEmpty()) {
        return errorResult(QStringLiteral("window_title is required"));
    }
    const qint64 timeout_ms = clampMs(args, QStringLiteral("timeout_ms"), 10'000, 200, kMaxWaitMs);
    const qint64 idle_ms = clampMs(args, QStringLiteral("idle_ms"), 600, 150, 30'000);
    const qint64 poll_ms = clampMs(args, QStringLiteral("poll_ms"), 200, 100, 2000);
    const ULONGLONG start = GetTickCount64();
    QByteArray previous;
    ULONGLONG stable_since = start;
    for (;;) {
        WindowBaseline sample;
        const QString err = captureFingerprint(title, sample);
        if (!err.isEmpty()) {
            return errorResult(err);
        }
        const QByteArray& fp = sample.fp;
        const ULONGLONG now = GetTickCount64();
        if (previous.isEmpty() || fingerprintChanged(previous, fp)) {
            previous = fp;
            stable_since = now;  // the view moved; restart the stability window
        }
        const auto stable = static_cast<qint64>(now - stable_since);
        const auto waited = static_cast<qint64>(now - start);
        if (stable >= idle_ms || waited >= timeout_ms) {
            return jsonResult(QJsonObject{
                {QStringLiteral("idle"), stable >= idle_ms},
                {QStringLiteral("waited_ms"), waited},
            });
        }
        Sleep(static_cast<DWORD>(poll_ms));
    }
}

// -- catalog + dispatch ------------------------------------------------------

QJsonObject windowTitleSchema() {
    return toolSchema(
        QJsonObject{
            {
                QStringLiteral("window_title"),
                stringProperty(QStringLiteral("Title substring to match.")),
            },
        },
        QJsonArray{QStringLiteral("window_title")});
}

void appendPixelTools(QJsonArray& tools) {
    tools.append(toolEntry(QStringLiteral("get_pixel_color"),
                           QStringLiteral(
                               "Read the RGB color of one pixel at virtual-screen (x, y). Returns "
                               "r/g/b and a #rrggbb hex string."),
                           toolSchema(
                               QJsonObject{
                                   {QStringLiteral("x"), intProperty(QStringLiteral("Screen X."))},
                                   {QStringLiteral("y"), intProperty(QStringLiteral("Screen Y."))},
                               },
                               QJsonArray{QStringLiteral("x"), QStringLiteral("y")})));
    tools.append(toolEntry(
        QStringLiteral("get_window_snapshot"),
        QStringLiteral("Record a lightweight visual fingerprint of a window as the baseline for "
                       "compare_screenshots (use it to detect whether the window changed later)."),
        windowTitleSchema()));
    tools.append(toolEntry(QStringLiteral("compare_screenshots"),
                           QStringLiteral(
                               "Re-capture a window and compare it to the last get_window_snapshot "
                               "baseline. Returns changed=true/false and a 0..1 diff_ratio; also "
                               "flags window_replaced=true if the title now matches a different "
                               "window and size_changed=true if it was resized."),
                           windowTitleSchema()));
}

void appendWaitTools(QJsonArray& tools) {
    tools.append(toolEntry(
        QStringLiteral("wait_for_window"),
        QStringLiteral("Poll until a visible window matching the title appears (default) or is "
                       "gone (state=absent), or the timeout elapses. Returns satisfied + present "
                       "+ waited_ms."),
        toolSchema(
            QJsonObject{
                {
                    QStringLiteral("window_title"),
                    stringProperty(QStringLiteral("Title substring to match.")),
                },
                {
                    QStringLiteral("state"),
                    stringProperty(QStringLiteral("'present' (default) or 'absent'.")),
                },
                {
                    QStringLiteral("timeout_ms"),
                    intProperty(
                        QStringLiteral("Max wait in ms (default 10000; up to 7200000 = 2h).")),
                },
                {
                    QStringLiteral("poll_ms"),
                    intProperty(
                        QStringLiteral("Poll interval in ms (default 300, min 100, max 5000).")),
                },
            },
            QJsonArray{QStringLiteral("window_title")})));
    tools.append(toolEntry(
        QStringLiteral("wait_for_idle"),
        QStringLiteral("Poll a window's visual fingerprint until it stops changing for idle_ms "
                       "(the UI has settled) or the timeout elapses. Returns idle + waited_ms. For "
                       "a long operation (a scan) raise timeout_ms and idle_ms so a brief pause is "
                       "not mistaken for the end."),
        toolSchema(
            QJsonObject{
                {
                    QStringLiteral("window_title"),
                    stringProperty(QStringLiteral("Title substring to match.")),
                },
                {
                    QStringLiteral("idle_ms"),
                    intProperty(
                        QStringLiteral("Quiet time required (default 600, min 150, max 30000).")),
                },
                {
                    QStringLiteral("timeout_ms"),
                    intProperty(
                        QStringLiteral("Max wait in ms (default 10000; up to 7200000 = 2h).")),
                },
                {
                    QStringLiteral("poll_ms"),
                    intProperty(
                        QStringLiteral("Poll interval in ms (default 200, min 100, max 2000).")),
                },
            },
            QJsonArray{QStringLiteral("window_title")})));
}

struct WatchHandler {
    QLatin1String m_name;
    ToolResult (*m_fn)(const QJsonObject&) = nullptr;
};

const WatchHandler kWatchHandlers[] = {
    {.m_name = QLatin1String("get_pixel_color"), .m_fn = toolGetPixelColor},
    {.m_name = QLatin1String("get_window_snapshot"), .m_fn = toolGetWindowSnapshot},
    {.m_name = QLatin1String("compare_screenshots"), .m_fn = toolCompareScreenshots},
    {.m_name = QLatin1String("wait_for_window"), .m_fn = toolWaitForWindow},
    {.m_name = QLatin1String("wait_for_idle"), .m_fn = toolWaitForIdle},
};

}  // namespace

QJsonArray watchToolCatalog() {
    QJsonArray tools;
    appendPixelTools(tools);
    appendWaitTools(tools);
    return tools;
}

bool watchHandles(const QString& name) {
    return std::ranges::any_of(kWatchHandlers,
                               [&name](const auto& entry) { return name == entry.m_name; });
}

ToolResult invokeWatchTool(const QString& name, const QJsonObject& args) {
    for (const auto& entry : kWatchHandlers) {
        if (name == entry.m_name) {
            return entry.m_fn(args);
        }
    }
    return errorResult(QStringLiteral("Unknown watch tool: %1").arg(name));
}

}  // namespace sak::win32mcp
