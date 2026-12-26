#pragma once

// Save slot picker drawn inside the game process (own window thread). It needs nothing from the launcher: the slot list is read
// from <game folder>\savedata\slot_N and the answer goes straight back to the dialog HLE.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <xinput.h>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <string>

namespace anyps4::slotpicker {

constexpr int kSlotCount = 5;

namespace detail {

namespace fs = std::filesystem;

constexpr COLORREF kBackground = RGB(15, 15, 22);
constexpr COLORREF kCard = RGB(24, 24, 36);
constexpr COLORREF kCardBorder = RGB(44, 44, 66);
constexpr COLORREF kButton = RGB(38, 38, 58);
constexpr COLORREF kButtonHover = RGB(52, 52, 80);
constexpr COLORREF kText = RGB(234, 234, 246);
constexpr COLORREF kMuted = RGB(144, 146, 174);
constexpr COLORREF kDisabled = RGB(86, 88, 112);
constexpr COLORREF kViolet = RGB(139, 92, 246);
constexpr COLORREF kVioletLight = RGB(176, 148, 255);

constexpr int kClientWidth = 440;
constexpr int kRowTop = 96;
constexpr int kRowHeight = 44;
constexpr int kRowGap = 8;
constexpr int kButtonTop = kRowTop + kSlotCount * (kRowHeight + kRowGap) + 4;
constexpr int kClientHeight = kButtonTop + 36 + 24;
constexpr int kCancelFocus = kSlotCount;
constexpr UINT_PTR kTimerWatch = 1;
constexpr UINT_PTR kTimerPad = 2;
constexpr SHORT kStickThreshold = 16000;
constexpr ULONGLONG kRepeatDelayMilliseconds = 400;
constexpr ULONGLONG kRepeatIntervalMilliseconds = 120;

enum State : int { kIdle = 0, kOpen = 1, kDone = 2 };

struct Strings {
    const wchar_t* windowTitle;
    const wchar_t* title;
    const wchar_t* question;
    const wchar_t* slotFormat;
    const wchar_t* active;
    const wchar_t* cancel;
    const wchar_t* empty;
    const wchar_t* saved;
    const wchar_t* savedFormat;
    const wchar_t* clearData;
    bool japanese;
};

inline const Strings kEnglish = {L"Save Manager", L"Save data", L"Where do you want to save your progress?\nThe other slots stay as they are.", L"Save Slot %d",
                                 L"active", L"Cancel", L"Empty", L"Saved", L"Saved %d/%m/%Y %H:%M", L"CLEAR DATA", false};
inline const Strings kJapanese = {L"セーブマネージャー", L"セーブデータ", L"ここまでの進行状況をどのスロットにセーブしますか？\nほかのスロットはそのまま残ります。",
                                  L"セーブスロット%d", L"使用中", L"キャンセル", L"空き", L"保存済み", L"保存日時：%Y/%m/%d %H:%M", L"クリアデータ", true};

struct Shared {
    std::atomic<int> state{kIdle};
    std::atomic<int> choice{0};  // 1..5 slot, 0 canceled, -1 the picker could not open
    std::atomic<bool> abort{false};
    HANDLE thread = nullptr;
    int active = 1;
    std::wstring saveRoot;
};

inline Shared g_shared;

struct Window {
    HWND window = nullptr;
    HWND previous = nullptr;
    const Strings* text = &kEnglish;
    std::wstring status[kSlotCount];
    bool cleared[kSlotCount] = {};
    int active = 1;
    int focus = 0;
    int result = 0;
    bool done = false;
    bool firstPaintDone = false;
    bool confirmIsB = false;
    bool prevConfirm = false;
    int navDir = 0;
    ULONGLONG navNext = 0;
    int dpi = 96;
    HFONT fontTitle = nullptr;
    HFONT fontSmall = nullptr;
    HFONT fontButton = nullptr;
};

inline Window g_window;

inline int S(int value) {
    return MulDiv(value, g_window.dpi, 96);
}

inline RECT MakeRect(int x, int y, int width, int height) {
    return RECT{S(x), S(y), S(x + width), S(y + height)};
}

// True when the detail text of anyps4.param (UTF-8, offset 0x100) starts with "All Chapters Clear" (any letter case) or "全章クリア".
inline bool IsClearSave(const fs::path& marker) {
    constexpr std::streamoff kDetailOffset = 0x100;
    constexpr char kEnglishMark[] = "all chapters clear";
    constexpr char kJapaneseMark[] = "全章クリア";
    std::ifstream file(marker, std::ios::binary);
    if (!file || !file.seekg(kDetailOffset)) return false;
    char head[32] = {};
    file.read(head, sizeof head);
    if (std::strncmp(head, kJapaneseMark, sizeof kJapaneseMark - 1) == 0) return true;
    for (std::size_t i = 0; i < sizeof kEnglishMark - 1; ++i) {
        const char c = head[i] >= 'A' && head[i] <= 'Z' ? static_cast<char>(head[i] - 'A' + 'a') : head[i];
        if (c != kEnglishMark[i]) return false;
    }
    return true;
}

// Returns the date/time status of the slot's newest save. cleared tells whether that same save is a clear save.
inline std::wstring DescribeSlot(const fs::path& slotDirectory, bool& cleared) {
    cleared = false;
    fs::path newestMarker;
    std::error_code error;
    fs::file_time_type newest{};
    bool found = false;
    for (fs::directory_iterator title(slotDirectory, error), end; !error && title != end; title.increment(error)) {
        std::error_code entryError;
        if (!title->is_directory(entryError)) continue;
        for (fs::directory_iterator save(title->path(), entryError); !entryError && save != end; save.increment(entryError)) {
            std::error_code timeError;
            if (!save->is_directory(timeError)) continue;
            const fs::path marker = save->path() / L"sce_sys" / L"anyps4.param";
            const fs::file_time_type time = fs::exists(marker, timeError) ? fs::last_write_time(marker, timeError) : save->last_write_time(timeError);
            if (timeError) continue;
            if (!found || time > newest) {
                newest = time;
                newestMarker = marker;
                found = true;
            }
        }
    }
    const Strings& text = *g_window.text;
    if (!found) return text.empty;
    cleared = IsClearSave(newestMarker);
    // file_time_type -> system_clock without clock_cast (not available in every standard library).
    const auto systemTime = std::chrono::time_point_cast<std::chrono::system_clock::duration>(newest - fs::file_time_type::clock::now() + std::chrono::system_clock::now());
    const std::time_t stamp = std::chrono::system_clock::to_time_t(systemTime);
    std::tm local{};
    if (localtime_s(&local, &stamp) != 0) return text.saved;
    wchar_t formatted[48];
    wcsftime(formatted, 48, text.savedFormat, &local);
    return formatted;
}

inline RECT RowRect(int index) {
    return MakeRect(24, kRowTop + index * (kRowHeight + kRowGap), kClientWidth - 48, kRowHeight);
}

inline RECT CancelRect() {
    return MakeRect(kClientWidth - 24 - 148, kButtonTop, 148, 36);
}

inline int HitTest(int x, int y) {
    const POINT point{x, y};
    for (int k = 0; k < kSlotCount; ++k) {
        const RECT row = RowRect(k);
        if (PtInRect(&row, point)) return k;
    }
    const RECT cancel = CancelRect();
    return PtInRect(&cancel, point) ? kCancelFocus : -1;
}

inline void FillRound(HDC dc, const RECT& rect, int radius, COLORREF fill, COLORREF border) {
    HPEN pen = CreatePen(PS_SOLID, 1, border);
    HBRUSH brush = CreateSolidBrush(fill);
    HGDIOBJ oldPen = SelectObject(dc, pen);
    HGDIOBJ oldBrush = SelectObject(dc, brush);
    RoundRect(dc, rect.left, rect.top, rect.right, rect.bottom, radius, radius);
    SelectObject(dc, oldPen);
    SelectObject(dc, oldBrush);
    DeleteObject(pen);
    DeleteObject(brush);
}

inline void DrawLine(HDC dc, const std::wstring& text, RECT rect, HFONT font, COLORREF color, UINT flags) {
    HGDIOBJ old = SelectObject(dc, font);
    SetTextColor(dc, color);
    SetBkMode(dc, TRANSPARENT);
    DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &rect, flags);
    SelectObject(dc, old);
}

inline int TextWidth(HDC dc, HFONT font, const std::wstring& text) {
    HGDIOBJ old = SelectObject(dc, font);
    SIZE size{};
    GetTextExtentPoint32W(dc, text.c_str(), static_cast<int>(text.size()), &size);
    SelectObject(dc, old);
    return size.cx;
}

inline std::wstring SlotName(int slot) {
    wchar_t name[48];
    std::swprintf(name, 48, g_window.text->slotFormat, slot);
    return name;
}

inline void Paint(HDC target, const RECT& client) {
    const Strings& text = *g_window.text;
    const int width = client.right - client.left;
    const int height = client.bottom - client.top;
    HDC dc = CreateCompatibleDC(target);
    HBITMAP bitmap = CreateCompatibleBitmap(target, width, height);
    HGDIOBJ previous = SelectObject(dc, bitmap);
    HBRUSH background = CreateSolidBrush(kBackground);
    const RECT whole{0, 0, width, height};
    FillRect(dc, &whole, background);
    DeleteObject(background);
    DrawLine(dc, text.title, MakeRect(24, 14, 392, 42), g_window.fontTitle, kText, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    DrawLine(dc, text.question, MakeRect(24, 51, 392, 40), g_window.fontSmall, kMuted, DT_LEFT | DT_TOP | DT_WORDBREAK);
    for (int k = 0; k < kSlotCount; ++k) {
        const RECT row = RowRect(k);
        const bool focused = g_window.focus == k;
        FillRound(dc, row, S(10), focused ? kButtonHover : kCard, focused ? kViolet : kCardBorder);
        const std::wstring slotName = SlotName(k + 1);
        const int nameWidth = TextWidth(dc, g_window.fontButton, slotName);
        const int statusWidth = TextWidth(dc, g_window.fontSmall, g_window.status[k]);
        RECT name = row;
        name.left += S(16);
        name.right = row.left + S(150);
        DrawLine(dc, slotName, name, g_window.fontButton, kText, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        if (g_window.active == k + 1) {
            // Centered in the gap between the end of the slot name and the start of the status text.
            RECT tag = row;
            tag.left = row.left + S(16) + nameWidth;
            tag.right = row.right - S(16) - statusWidth;
            DrawLine(dc, text.active, tag, g_window.fontSmall, kVioletLight, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
        RECT status = row;
        status.right -= S(16);
        // The "active" tag above is placed using the date/time width; only the text drawn here changes for a clear save.
        const std::wstring shown = g_window.cleared[k] ? std::wstring(text.clearData) : g_window.status[k];
        DrawLine(dc, shown, status, g_window.fontSmall, g_window.status[k] == text.empty ? kDisabled : kMuted, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    }
    const RECT cancel = CancelRect();
    const bool cancelFocused = g_window.focus == kCancelFocus;
    FillRound(dc, cancel, S(8), cancelFocused ? kButtonHover : kButton, cancelFocused ? kViolet : kCardBorder);
    DrawLine(dc, text.cancel, cancel, g_window.fontButton, kText, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    BitBlt(target, client.left, client.top, width, height, dc, 0, 0, SRCCOPY);
    SelectObject(dc, previous);
    DeleteObject(bitmap);
    DeleteDC(dc);
}

inline void Finish(int slot) {
    if (g_window.done) return;
    g_window.result = slot;
    g_window.done = true;
    // Give the focus back to the game window while this window still owns the foreground.
    if (g_window.previous != nullptr && IsWindow(g_window.previous)) {
        DWORD owner = 0;
        GetWindowThreadProcessId(g_window.previous, &owner);
        if (owner == GetCurrentProcessId()) SetForegroundWindow(g_window.previous);
    }
    DestroyWindow(g_window.window);
}

using XInputGetStateFn = DWORD(WINAPI*)(DWORD, XINPUT_STATE*);

// Uses an XInput module the game process already has loaded (newest first). Nothing is loaded here: if none of them is present, XInput
// does not work in the game either, and the picker is then driven by mouse and keyboard only.
inline XInputGetStateFn LoadXInput() {
    static XInputGetStateFn function = nullptr;
    if (function != nullptr) return function;
    for (const wchar_t* name : {L"xinput1_4.dll", L"xinput1_3.dll", L"xinput9_1_0.dll"}) {
        HMODULE module = GetModuleHandleW(name);
        if (module == nullptr) continue;
        function = reinterpret_cast<XInputGetStateFn>(reinterpret_cast<void*>(GetProcAddress(module, "XInputGetState")));
        if (function != nullptr) break;
    }
    return function;
}

struct PadState {
    bool up = false;
    bool down = false;
    bool a = false;
    bool b = false;
};

inline bool ReadPad(PadState& pad) {
    const XInputGetStateFn getState = LoadXInput();
    if (getState == nullptr) return false;
    bool any = false;
    for (DWORD i = 0; i < XUSER_MAX_COUNT; ++i) {
        XINPUT_STATE state{};
        if (getState(i, &state) != ERROR_SUCCESS) continue;
        any = true;
        const WORD buttons = state.Gamepad.wButtons;
        pad.up = pad.up || (buttons & XINPUT_GAMEPAD_DPAD_UP) != 0 || state.Gamepad.sThumbLY > kStickThreshold;
        pad.down = pad.down || (buttons & XINPUT_GAMEPAD_DPAD_DOWN) != 0 || state.Gamepad.sThumbLY < -kStickThreshold;
        pad.a = pad.a || (buttons & XINPUT_GAMEPAD_A) != 0;
        pad.b = pad.b || (buttons & XINPUT_GAMEPAD_B) != 0;
    }
    return any;
}

inline void MoveFocus(int delta) {
    const int count = kSlotCount + 1;
    g_window.focus = ((g_window.focus + delta) % count + count) % count;
    InvalidateRect(g_window.window, nullptr, FALSE);
}

inline void ArmPad() {
    PadState pad;
    ReadPad(pad);
    // A button that is already held when the picker opens must be released before it counts.
    g_window.prevConfirm = g_window.confirmIsB ? pad.b : pad.a;
    g_window.navDir = 0;
}

inline void PollPad() {
    PadState pad;
    if (!ReadPad(pad)) return;
    const bool confirmNow = g_window.confirmIsB ? pad.b : pad.a;
    const bool confirmPressed = confirmNow && !g_window.prevConfirm;
    g_window.prevConfirm = confirmNow;
    const int dir = pad.up == pad.down ? 0 : (pad.up ? -1 : 1);
    const ULONGLONG now = GetTickCount64();
    if (dir != g_window.navDir) {
        g_window.navDir = dir;
        g_window.navNext = now + kRepeatDelayMilliseconds;
        if (dir != 0) MoveFocus(dir);
    } else if (dir != 0 && now >= g_window.navNext) {
        g_window.navNext = now + kRepeatIntervalMilliseconds;
        MoveFocus(dir);
    }
    // Only the confirm button acts (on the focused slot, or on the Cancel button when that has the focus). The other face button
    // (B/Circle, or A/Cross when ENTER_BUTTON_ASSIGN=0) does nothing, so the picker cannot be left by accident without saving.
    if (confirmPressed) Finish(g_window.focus == kCancelFocus ? 0 : g_window.focus + 1);
}

inline LRESULT CALLBACK Procedure(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_ERASEBKGND:
        // Everything is painted double-buffered in WM_PAINT, so normally nothing is erased here (no flicker). Until the first paint
        // has happened, however, fill with the window colour so the very first frame is never the system default (white).
        if (!g_window.firstPaintDone) {
            RECT client{};
            GetClientRect(window, &client);
            HBRUSH background = CreateSolidBrush(kBackground);
            FillRect(reinterpret_cast<HDC>(wParam), &client, background);
            DeleteObject(background);
        }
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(window, &paint);
        RECT client{};
        GetClientRect(window, &client);
        Paint(dc, client);
        EndPaint(window, &paint);
        g_window.firstPaintDone = true;
        return 0;
    }
    case WM_MOUSEMOVE: {
        const int hit = HitTest(static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)));
        if (hit >= 0 && hit != g_window.focus) {
            g_window.focus = hit;
            InvalidateRect(window, nullptr, FALSE);
        }
        return 0;
    }
    case WM_LBUTTONUP: {
        const int hit = HitTest(static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)));
        if (hit >= 0) Finish(hit == kCancelFocus ? 0 : hit + 1);
        return 0;
    }
    case WM_KEYDOWN:
        // Escape is deliberately not handled: leaving without saving is only possible with the Cancel button or the title bar "x".
        if (wParam >= '1' && wParam < '1' + kSlotCount) Finish(static_cast<int>(wParam - '0'));
        else if (wParam >= VK_NUMPAD1 && wParam < VK_NUMPAD1 + kSlotCount) Finish(static_cast<int>(wParam - VK_NUMPAD0));
        else if (wParam == VK_UP || wParam == VK_DOWN) MoveFocus(wParam == VK_DOWN ? 1 : -1);
        else if (wParam == VK_RETURN || wParam == VK_SPACE) Finish(g_window.focus == kCancelFocus ? 0 : g_window.focus + 1);
        return 0;
    case WM_TIMER:
        if (wParam == kTimerPad) {
            if (!g_window.done) PollPad();
        } else if (wParam == kTimerWatch && g_shared.abort.load()) {
            Finish(0);
        }
        return 0;
    case WM_CLOSE:
        Finish(0);
        return 0;
    case WM_DESTROY:
        KillTimer(window, kTimerWatch);
        KillTimer(window, kTimerPad);
        g_window.done = true;
        PostQuitMessage(0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

inline HFONT MakeFont(int pixels, int weight, const wchar_t* face) {
    return CreateFontW(-S(pixels), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                       DEFAULT_PITCH | FF_DONTCARE, face);
}

inline HINSTANCE ThisModule() {
    HMODULE module = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(&Procedure), &module);
    return module;
}

inline bool EnvironmentEquals(const wchar_t* name, const wchar_t* value) {
    wchar_t buffer[16];
    const DWORD length = GetEnvironmentVariableW(name, buffer, 16);
    return length > 0 && length < 16 && std::wcscmp(buffer, value) == 0;
}

// Dark title bar (Windows 10 20H1+) and caption colours (Windows 11); every attribute is ignored where unavailable.
inline void StyleWindow(HWND window) {
    HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
    if (dwm == nullptr) return;
    using SetAttribute = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
    const auto set = reinterpret_cast<SetAttribute>(reinterpret_cast<void*>(GetProcAddress(dwm, "DwmSetWindowAttribute")));
    if (set != nullptr) {
        const BOOL dark = TRUE;
        set(window, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof dark);
        const COLORREF caption = kBackground;
        set(window, 35 /* DWMWA_CAPTION_COLOR */, &caption, sizeof caption);
        const COLORREF captionText = kText;
        set(window, 36 /* DWMWA_TEXT_COLOR */, &captionText, sizeof captionText);
    }
    FreeLibrary(dwm);
}

// A cloaked window is fully created and receives messages and paints, but DWM does not show it yet. The window is shown cloaked, painted
// synchronously, and only then revealed, so the first frame on screen is never the unpainted (white) one.
inline void SetCloaked(HWND window, bool cloaked) {
    HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
    if (dwm == nullptr) return;
    using SetAttribute = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
    if (const auto set = reinterpret_cast<SetAttribute>(reinterpret_cast<void*>(GetProcAddress(dwm, "DwmSetWindowAttribute")))) {
        if (!cloaked) {
            // GDI output is batched and DWM composes asynchronously: make sure the finished frame is what gets revealed.
            GdiFlush();
            using Flush = HRESULT(WINAPI*)();
            if (const auto flush = reinterpret_cast<Flush>(reinterpret_cast<void*>(GetProcAddress(dwm, "DwmFlush")))) flush();
        }
        const BOOL value = cloaked ? TRUE : FALSE;
        set(window, 13 /* DWMWA_CLOAK */, &value, sizeof value);
    }
    FreeLibrary(dwm);
}

inline void RunWindow() {
    HINSTANCE instance = ThisModule();
    g_window = Window{};
    g_window.previous = GetForegroundWindow();
    // PS4 system language 0 is Japanese (the launcher passes its language setting in ORBIS_SYSTEM_PARAM_LANGUAGE).
    g_window.text = EnvironmentEquals(L"ORBIS_SYSTEM_PARAM_LANGUAGE", L"0") ? &kJapanese : &kEnglish;
    // ENTER_BUTTON_ASSIGN=0: B (Circle) confirms and A cancels; anything else: A (Cross) confirms.
    g_window.confirmIsB = EnvironmentEquals(L"ORBIS_SYSTEM_PARAM_ENTER_BUTTON_ASSIGN", L"0");
    g_window.active = g_shared.active >= 1 && g_shared.active <= kSlotCount ? g_shared.active : 1;
    g_window.focus = g_window.active - 1;
    HDC screen = GetDC(nullptr);
    g_window.dpi = screen != nullptr ? GetDeviceCaps(screen, LOGPIXELSX) : 96;
    if (screen != nullptr) ReleaseDC(nullptr, screen);
    for (int k = 0; k < kSlotCount; ++k) g_window.status[k] = DescribeSlot(fs::path(g_shared.saveRoot) / (L"slot_" + std::to_wstring(k + 1)), g_window.cleared[k]);

    static bool registered = false;
    if (!registered) {
        WNDCLASSW windowClass{};
        windowClass.lpfnWndProc = Procedure;
        windowClass.hInstance = instance;
        windowClass.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
        windowClass.hbrBackground = CreateSolidBrush(kBackground);  // never deleted: it belongs to the window class for the life of the process
        windowClass.lpszClassName = L"AnyPS4GameSlotPicker";
        RegisterClassW(&windowClass);
        registered = true;
    }
    const wchar_t* face = g_window.text->japanese ? L"Yu Gothic UI" : L"Segoe UI";
    g_window.fontTitle = MakeFont(22, FW_SEMIBOLD, face);
    g_window.fontSmall = MakeFont(14, FW_NORMAL, face);
    g_window.fontButton = MakeFont(16, FW_SEMIBOLD, face);

    // Loading xinput can take a noticeable moment; do it now so nothing slow happens between showing the window and its first paint.
    LoadXInput();

    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    const DWORD extended = WS_EX_TOPMOST | WS_EX_DLGMODALFRAME;
    RECT frame{0, 0, S(kClientWidth), S(kClientHeight)};
    AdjustWindowRectEx(&frame, style, FALSE, extended);
    const int width = frame.right - frame.left;
    const int height = frame.bottom - frame.top;
    // Center the picker over the game window's client area, rather than over the monitor.
    // The client area excludes the title bar and borders, so the picker is centered over the
    // actual game content. Fall back to the monitor work area if the previous window is gone
    // or its client rectangle cannot be retrieved.
    RECT bounds{};
    bool haveBounds = false;
    if (g_window.previous != nullptr && IsWindow(g_window.previous)) {
        if (GetClientRect(g_window.previous, &bounds)) {
            POINT topLeft{bounds.left, bounds.top};
            POINT bottomRight{bounds.right, bounds.bottom};
            if (ClientToScreen(g_window.previous, &topLeft) && ClientToScreen(g_window.previous, &bottomRight)) {
                bounds = RECT{topLeft.x, topLeft.y, bottomRight.x, bottomRight.y};
                haveBounds = bounds.right > bounds.left && bounds.bottom > bounds.top;
            }
        }
    }
    if (!haveBounds) {
        MONITORINFO monitor{};
        monitor.cbSize = sizeof monitor;
        if (GetMonitorInfoW(MonitorFromWindow(g_window.previous, MONITOR_DEFAULTTOPRIMARY), &monitor)) {
            bounds = monitor.rcWork;
        } else {
            bounds = RECT{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
        }
    }
    const int x = bounds.left + (bounds.right - bounds.left - width) / 2;
    const int y = bounds.top + (bounds.bottom - bounds.top - height) / 2;
    g_window.window = CreateWindowExW(extended, L"AnyPS4GameSlotPicker", g_window.text->windowTitle, style, x, y, width, height,
                                      nullptr, nullptr, instance, nullptr);
    if (g_window.window == nullptr) {
        g_shared.choice.store(-1);
        return;
    }
    StyleWindow(g_window.window);
    // Show the window cloaked, paint it (client area and frame) synchronously, and only then reveal it, so the user never sees the
    // half-painted first frame (white window contents).
    SetCloaked(g_window.window, true);
    ShowWindow(g_window.window, SW_SHOW);
    SetWindowPos(g_window.window, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
    RedrawWindow(g_window.window, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN | RDW_UPDATENOW);
    SetCloaked(g_window.window, false);
    SetForegroundWindow(g_window.window);
    SetFocus(g_window.window);
    SetTimer(g_window.window, kTimerWatch, 50, nullptr);
    ArmPad();
    SetTimer(g_window.window, kTimerPad, 16, nullptr);

    MSG message{};
    while (!g_window.done || IsWindow(g_window.window)) {
        const BOOL got = GetMessageW(&message, nullptr, 0, 0);
        if (got <= 0) break;
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    if (IsWindow(g_window.window)) DestroyWindow(g_window.window);
    DeleteObject(g_window.fontTitle);
    DeleteObject(g_window.fontSmall);
    DeleteObject(g_window.fontButton);
    g_shared.choice.store(g_window.result);
}

inline DWORD WINAPI ThreadMain(LPVOID) {
    RunWindow();
    g_shared.state.store(kDone);
    return 0;
}

}  // namespace detail

// Opens the picker. saveRoot is the "savedata" folder that holds slot_1 ... slot_5. Returns false when it could not start.
inline bool Start(int activeSlot, const std::wstring& saveRoot) {
    if (detail::g_shared.state.load() != detail::kIdle) return false;
    if (detail::g_shared.thread != nullptr) {
        CloseHandle(detail::g_shared.thread);
        detail::g_shared.thread = nullptr;
    }
    detail::g_shared.active = activeSlot;
    detail::g_shared.saveRoot = saveRoot;
    detail::g_shared.choice.store(0);
    detail::g_shared.abort.store(false);
    detail::g_shared.state.store(detail::kOpen);
    detail::g_shared.thread = CreateThread(nullptr, 0, detail::ThreadMain, nullptr, 0, nullptr);
    if (detail::g_shared.thread == nullptr) {
        detail::g_shared.state.store(detail::kIdle);
        return false;
    }
    return true;
}

// True once the user has answered; choice is 1..5 (slot), 0 (canceled) or -1 (the window could not be created).
inline bool Poll(int& choice) {
    if (detail::g_shared.state.load() != detail::kDone) return false;
    choice = detail::g_shared.choice.load();
    detail::g_shared.state.store(detail::kIdle);
    return true;
}

// Closes the picker without an answer (the title closed or terminated the dialog).
inline void Abort() {
    if (detail::g_shared.state.load() == detail::kIdle) return;
    detail::g_shared.abort.store(true);
    if (detail::g_shared.thread != nullptr) WaitForSingleObject(detail::g_shared.thread, 1000);
    detail::g_shared.state.store(detail::kIdle);
}

}  // namespace anyps4::slotpicker
