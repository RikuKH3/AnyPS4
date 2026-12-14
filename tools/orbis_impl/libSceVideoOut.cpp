#include <common/OrbisHle.hpp>
#include <windows.h>
#include <xinput.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;
using s32 = std::int32_t;
using s64 = std::int64_t;

constexpr s32 kHandle = 1;
constexpr s32 kErrorInvalidHandle = static_cast<s32>(0x80290001);
constexpr s32 kErrorInvalidAddress = static_cast<s32>(0x80290002);
constexpr s32 kErrorInvalidIndex = static_cast<s32>(0x80290004);
constexpr s32 kErrorInvalidValue = static_cast<s32>(0x80290006);
constexpr s32 kErrorResourceBusy = static_cast<s32>(0x80290010);
constexpr u32 kPixelFormatArgb = 0x80000000u;
constexpr u32 kPixelFormatAbgr = 0x80002200u;
constexpr std::size_t kMaxBuffers = 16;
constexpr std::size_t kMaxGroups = 4;

struct BufferAttribute {
    u32 pixelFormat;
    s32 tilingMode;
    s32 aspectRatio;
    u32 width;
    u32 height;
    u32 pitchInPixel;
    u32 option;
    u32 reserved0;
    u64 reserved1;
};

struct FlipStatus {
    u64 count;
    u64 processTime;
    u64 tsc;
    s64 flipArg;
    u64 submitTsc;
    u64 reserved0;
    s32 gcQueueNum;
    s32 flipPendingNum;
    s32 currentBuffer;
    u32 reserved1;
};

struct ResolutionStatus {
    s32 fullWidth;
    s32 fullHeight;
    s32 paneWidth;
    s32 paneHeight;
    u64 refreshRate;
    float screenSizeInInch;
    u16 flags;
    u16 reserved0;
    u32 reserved1[3];
};

struct VblankStatus {
    u64 count;
    u64 processTime;
    u64 tsc;
    u64 reserved;
    u8 flags;
    u8 pad[7];
};

struct Buffer {
    const void* address = nullptr;
    s32 group = -1;
};

struct State {
    std::mutex lock;
    bool open = false;
    std::array<Buffer, kMaxBuffers> buffers{};
    std::array<BufferAttribute, kMaxGroups> groups{};
    std::array<bool, kMaxGroups> groupUsed{};
    FlipStatus flip{};
    u64 vblanks = 0;
    std::atomic<s32> pending{0};
    u32 flipRate = 0;
    std::chrono::steady_clock::time_point lastPresent{};
    std::chrono::steady_clock::time_point fpsWindow{};
    u32 fpsFrames = 0;
    double fps = 0.0;
    HWND window = nullptr;
    bool windowStarted = false;
    u32 windowWidth = 0;
    u32 windowHeight = 0;
    std::vector<u32> staging;
    u32 stagingWidth = 0;
    u32 stagingHeight = 0;
    bool stagingValid = false;
    bool warnedTiled = false;
    bool directPresentation = false;
    std::wstring pendingTitle;
};

constexpr UINT kTitleMessage = WM_APP + 1;

// Without ORBIS_LOG nothing is logged, so the console window of a console-subsystem executable has nothing to show: detach from it.
// (A GUI-subsystem executable, relinker --windows-gui, never gets one, which also avoids the brief flash while the process starts.)
bool HideConsoleWhenQuiet() {
    if (!OrbisLogEnabled()) FreeConsole();
    return true;
}
[[maybe_unused]] const bool consoleHandled = HideConsoleWhenQuiet();

State& Global() {
    static auto* state = new State();
    return *state;
}

void Trace(const char* function, const char* nid) {
    static std::uint64_t calls = 0;
    OrbisHleTrace("libSceVideoOut.prx", function, nid, ++calls, __builtin_return_address(0));
}

void Log(const char* text) {
    ORBIS_LOG_STDERR("[VideoOut] %s\n", text);
}

u64 ProcessTimeMicroseconds() {
    return static_cast<u64>(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

void PaintLast(HWND window) {
    auto& state = Global();
    PAINTSTRUCT paint{};
    HDC dc = BeginPaint(window, &paint);
    RECT client{};
    GetClientRect(window, &client);
    std::lock_guard guard(state.lock);
    if (state.directPresentation) {
    } else if (state.stagingValid) {
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = static_cast<LONG>(state.stagingWidth);
        info.bmiHeader.biHeight = -static_cast<LONG>(state.stagingHeight);
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        SetStretchBltMode(dc, HALFTONE);
        StretchDIBits(dc, 0, 0, client.right, client.bottom, 0, 0, static_cast<int>(state.stagingWidth), static_cast<int>(state.stagingHeight),
                      state.staging.data(), &info, DIB_RGB_COLORS, SRCCOPY);
    } else {
        FillRect(dc, &client, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
    }
    EndPaint(window, &paint);
}

// Japanese UI is used only when ORBIS_SYSTEM_PARAM_LANGUAGE=0; any other value or an unset variable gives English.
bool UseJapanese() {
    wchar_t langBuf[16]{};
    const DWORD len = GetEnvironmentVariableW(L"ORBIS_SYSTEM_PARAM_LANGUAGE", langBuf, 16);
    return len > 0 && len < 16 && std::wstring(langBuf) == L"0";
}

// Exit confirmation dialog. It is drawn the same way as the save slot picker (SaveSlotPicker.hpp): owner-drawn, double-buffered,
// dark title bar, cloaked until the first frame is painted, rounded buttons with a violet focus border, and XInput support.
namespace confirm_ui {

constexpr COLORREF kBackground = RGB(15, 15, 22);
constexpr COLORREF kCardBorder = RGB(44, 44, 66);
constexpr COLORREF kButton = RGB(38, 38, 58);
constexpr COLORREF kButtonHover = RGB(52, 52, 80);
constexpr COLORREF kText = RGB(234, 234, 246);
constexpr COLORREF kMuted = RGB(144, 146, 174);
constexpr COLORREF kViolet = RGB(139, 92, 246);

constexpr int kClientWidth = 440;
constexpr int kButtonTop = 112;
constexpr int kButtonWidth = 148;
constexpr int kButtonHeight = 36;
constexpr int kButtonGap = 12;
constexpr int kClientHeight = kButtonTop + kButtonHeight + 24;
constexpr int kFocusYes = 0;
constexpr int kFocusNo = 1;
constexpr UINT_PTR kTimerPad = 1;
constexpr SHORT kStickThreshold = 16000;

struct Dialog {
    const wchar_t* windowTitle = L"";
    const wchar_t* title = L"";
    const wchar_t* question = L"";
    const wchar_t* yesLabel = L"";
    const wchar_t* noLabel = L"";
    bool japanese = false;
    HWND window = nullptr;
    int focus = kFocusNo;  // "No" is the default so a stray Enter / confirm button press does not quit the game
    bool done = false;
    bool yes = false;
    bool firstPaintDone = false;
    bool confirmIsB = false;
    bool prevConfirm = false;
    bool prevCancel = false;
    int navDir = 0;
    int dpi = 96;
    HFONT fontTitle = nullptr;
    HFONT fontSmall = nullptr;
    HFONT fontButton = nullptr;
};

int S(const Dialog& dialog, int value) {
    return MulDiv(value, dialog.dpi, 96);
}

RECT MakeRect(const Dialog& dialog, int x, int y, int width, int height) {
    return RECT{S(dialog, x), S(dialog, y), S(dialog, x + width), S(dialog, y + height)};
}

RECT NoRect(const Dialog& dialog) {
    return MakeRect(dialog, kClientWidth - 24 - kButtonWidth, kButtonTop, kButtonWidth, kButtonHeight);
}

RECT YesRect(const Dialog& dialog) {
    return MakeRect(dialog, kClientWidth - 24 - kButtonWidth * 2 - kButtonGap, kButtonTop, kButtonWidth, kButtonHeight);
}

int HitTest(const Dialog& dialog, int x, int y) {
    const POINT point{x, y};
    const RECT yes = YesRect(dialog);
    if (PtInRect(&yes, point)) return kFocusYes;
    const RECT no = NoRect(dialog);
    return PtInRect(&no, point) ? kFocusNo : -1;
}

bool EnvironmentEquals(const wchar_t* name, const wchar_t* value) {
    wchar_t buffer[16];
    const DWORD length = GetEnvironmentVariableW(name, buffer, 16);
    return length > 0 && length < 16 && std::wcscmp(buffer, value) == 0;
}

void FillRound(HDC dc, const RECT& rect, int radius, COLORREF fill, COLORREF border) {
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

void DrawLine(HDC dc, const wchar_t* text, RECT rect, HFONT font, COLORREF color, UINT flags) {
    HGDIOBJ old = SelectObject(dc, font);
    SetTextColor(dc, color);
    SetBkMode(dc, TRANSPARENT);
    DrawTextW(dc, text, -1, &rect, flags | DT_NOPREFIX);
    SelectObject(dc, old);
}

void Paint(const Dialog& dialog, HDC target, const RECT& client) {
    const int width = client.right - client.left;
    const int height = client.bottom - client.top;
    HDC dc = CreateCompatibleDC(target);
    HBITMAP bitmap = CreateCompatibleBitmap(target, width, height);
    HGDIOBJ previous = SelectObject(dc, bitmap);
    HBRUSH background = CreateSolidBrush(kBackground);
    const RECT whole{0, 0, width, height};
    FillRect(dc, &whole, background);
    DeleteObject(background);
    DrawLine(dc, dialog.title, MakeRect(dialog, 24, 14, 392, 42), dialog.fontTitle, kText, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    DrawLine(dc, dialog.question, MakeRect(dialog, 24, 56, 392, 40), dialog.fontSmall, kMuted, DT_LEFT | DT_TOP | DT_WORDBREAK);
    const RECT yes = YesRect(dialog);
    const bool yesFocused = dialog.focus == kFocusYes;
    FillRound(dc, yes, S(dialog, 8), yesFocused ? kButtonHover : kButton, yesFocused ? kViolet : kCardBorder);
    DrawLine(dc, dialog.yesLabel, yes, dialog.fontButton, kText, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    const RECT no = NoRect(dialog);
    const bool noFocused = dialog.focus == kFocusNo;
    FillRound(dc, no, S(dialog, 8), noFocused ? kButtonHover : kButton, noFocused ? kViolet : kCardBorder);
    DrawLine(dc, dialog.noLabel, no, dialog.fontButton, kText, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    BitBlt(target, client.left, client.top, width, height, dc, 0, 0, SRCCOPY);
    SelectObject(dc, previous);
    DeleteObject(bitmap);
    DeleteDC(dc);
}

void Finish(Dialog& dialog, bool yes) {
    if (dialog.done) return;
    dialog.yes = yes;
    dialog.done = true;
}

void MoveFocus(Dialog& dialog, int delta) {
    dialog.focus = ((dialog.focus + delta) % 2 + 2) % 2;
    InvalidateRect(dialog.window, nullptr, FALSE);
}

using XInputGetStateFn = DWORD(WINAPI*)(DWORD, XINPUT_STATE*);

// Uses an XInput module the game process already has loaded (newest first). Nothing is loaded here: if none of them is present, XInput
// does not work in the game either, and the dialog is then driven by mouse and keyboard only.
XInputGetStateFn LoadXInput() {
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
    bool previous = false;  // D-pad left, left stick left
    bool next = false;      // D-pad right, left stick right
    bool a = false;
    bool b = false;
};

bool ReadPad(PadState& pad) {
    const XInputGetStateFn getState = LoadXInput();
    if (getState == nullptr) return false;
    bool any = false;
    for (DWORD i = 0; i < XUSER_MAX_COUNT; ++i) {
        XINPUT_STATE state{};
        if (getState(i, &state) != ERROR_SUCCESS) continue;
        any = true;
        const WORD buttons = state.Gamepad.wButtons;
        pad.previous = pad.previous || (buttons & XINPUT_GAMEPAD_DPAD_LEFT) != 0 || state.Gamepad.sThumbLX < -kStickThreshold;
        pad.next = pad.next || (buttons & XINPUT_GAMEPAD_DPAD_RIGHT) != 0 || state.Gamepad.sThumbLX > kStickThreshold;
        pad.a = pad.a || (buttons & XINPUT_GAMEPAD_A) != 0;
        pad.b = pad.b || (buttons & XINPUT_GAMEPAD_B) != 0;
    }
    return any;
}

void ArmPad(Dialog& dialog) {
    PadState pad;
    ReadPad(pad);
    // A button that is already held when the dialog opens must be released before it counts.
    dialog.prevConfirm = dialog.confirmIsB ? pad.b : pad.a;
    dialog.prevCancel = dialog.confirmIsB ? pad.a : pad.b;
    dialog.navDir = pad.previous == pad.next ? 0 : (pad.previous ? -1 : 1);
}

void PollPad(Dialog& dialog) {
    PadState pad;
    if (!ReadPad(pad)) return;
    // ENTER_BUTTON_ASSIGN=0: B (Circle) confirms and A cancels; anything else: A (Cross) confirms and B cancels.
    const bool confirmNow = dialog.confirmIsB ? pad.b : pad.a;
    const bool cancelNow = dialog.confirmIsB ? pad.a : pad.b;
    const bool confirmPressed = confirmNow && !dialog.prevConfirm;
    const bool cancelPressed = cancelNow && !dialog.prevCancel;
    dialog.prevConfirm = confirmNow;
    dialog.prevCancel = cancelNow;
    const int dir = pad.previous == pad.next ? 0 : (pad.previous ? -1 : 1);
    if (dir != dialog.navDir) {
        dialog.navDir = dir;
        if (dir != 0) MoveFocus(dialog, dir);
    }
    // Confirm acts on the focused button; cancel always means "No", so the game keeps running.
    if (confirmPressed) {
        Finish(dialog, dialog.focus == kFocusYes);
    } else if (cancelPressed) {
        Finish(dialog, false);
    }
}

LRESULT CALLBACK Procedure(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
        return DefWindowProcW(window, message, wParam, lParam);
    }
    auto* dialog = reinterpret_cast<Dialog*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (dialog == nullptr) return DefWindowProcW(window, message, wParam, lParam);
    switch (message) {
    case WM_ERASEBKGND:
        // Everything is painted double-buffered in WM_PAINT, so normally nothing is erased here (no flicker). Until the first paint
        // has happened, however, fill with the window colour so the very first frame is never the system default (white).
        if (!dialog->firstPaintDone) {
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
        Paint(*dialog, dc, client);
        EndPaint(window, &paint);
        dialog->firstPaintDone = true;
        return 0;
    }
    case WM_MOUSEMOVE: {
        const int hit = HitTest(*dialog, static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)));
        if (hit >= 0 && hit != dialog->focus) {
            dialog->focus = hit;
            InvalidateRect(window, nullptr, FALSE);
        }
        return 0;
    }
    case WM_LBUTTONUP: {
        const int hit = HitTest(*dialog, static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)));
        if (hit >= 0) Finish(*dialog, hit == kFocusYes);
        return 0;
    }
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) {  // close the dialog, keep the game running
            Finish(*dialog, false);
        } else if (wParam == VK_LEFT) {
            MoveFocus(*dialog, -1);
        } else if (wParam == VK_RIGHT || wParam == VK_TAB) {
            MoveFocus(*dialog, 1);
        } else if (wParam == VK_RETURN || wParam == VK_SPACE) {
            Finish(*dialog, dialog->focus == kFocusYes);
        }
        return 0;
    case WM_TIMER:
        if (wParam == kTimerPad && !dialog->done) PollPad(*dialog);
        return 0;
    case WM_CLOSE:  // the X button and Alt+F4 on the dialog act like "No"
        Finish(*dialog, false);
        return 0;
    case WM_DESTROY:
        KillTimer(window, kTimerPad);
        return 0;
    default:
        return DefWindowProcW(window, message, wParam, lParam);
    }
}

HFONT MakeFont(const Dialog& dialog, int pixels, int weight, const wchar_t* face) {
    return CreateFontW(-S(dialog, pixels), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                       DEFAULT_PITCH | FF_DONTCARE, face);
}

// Dark title bar (Windows 10 20H1+) and caption colours (Windows 11); every attribute is ignored where unavailable.
void StyleWindow(HWND window) {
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
void SetCloaked(HWND window, bool cloaked) {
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

// True while the gamepad quit combo is held: LT + RT + LB + RB + Back + Start. Only slot 0 is read (the slot the game's pad uses): polling the
// empty slots can be slow, and this runs on the window thread. When no gamepad answers (or no XInput module is loaded), nothing is queried
// for kRecheckMs, so a keyboard-only session costs one tick-count comparison per call.
bool ExitComboHeld() {
    constexpr ULONGLONG kRecheckMs = 2000;
    static ULONGLONG nextCheck = 0;
    const ULONGLONG now = GetTickCount64();
    if (now < nextCheck) return false;
    const XInputGetStateFn getState = LoadXInput();
    XINPUT_STATE state{};
    if (getState == nullptr || getState(0, &state) != ERROR_SUCCESS) {
        nextCheck = now + kRecheckMs;
        return false;
    }
    constexpr WORD kCombo = XINPUT_GAMEPAD_LEFT_SHOULDER | XINPUT_GAMEPAD_RIGHT_SHOULDER | XINPUT_GAMEPAD_BACK | XINPUT_GAMEPAD_START;
    return (state.Gamepad.wButtons & kCombo) == kCombo && state.Gamepad.bLeftTrigger > XINPUT_GAMEPAD_TRIGGER_THRESHOLD &&
           state.Gamepad.bRightTrigger > XINPUT_GAMEPAD_TRIGGER_THRESHOLD;
}

}  // namespace confirm_ui

// A small modal Yes/No dialog drawn like the save slot picker. Its captions come from the caller (so they follow the game language
// instead of the Windows display language). Esc, the "x" button and the cancel gamepad button all close it as "No".
bool ShowConfirmDialog(HWND owner, confirm_ui::Dialog& dialog) {
    using namespace confirm_ui;
    const HINSTANCE instance = GetModuleHandleW(nullptr);
    static const wchar_t* const kClassName = L"AnyPS4ConfirmExit";
    static bool registered = false;
    if (!registered) {
        WNDCLASSW windowClass{};
        windowClass.lpfnWndProc = Procedure;
        windowClass.hInstance = instance;
        windowClass.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
        windowClass.hbrBackground = CreateSolidBrush(kBackground);  // never deleted: it belongs to the window class for the life of the process
        windowClass.lpszClassName = kClassName;
        RegisterClassW(&windowClass);
        registered = true;
    }

    // ENTER_BUTTON_ASSIGN=0: B (Circle) confirms and A cancels; anything else (or unset): A (Cross) confirms and B cancels.
    dialog.confirmIsB = EnvironmentEquals(L"ORBIS_SYSTEM_PARAM_ENTER_BUTTON_ASSIGN", L"0");
    HDC screen = GetDC(nullptr);
    dialog.dpi = screen != nullptr ? GetDeviceCaps(screen, LOGPIXELSX) : 96;
    if (screen != nullptr) ReleaseDC(nullptr, screen);
    const wchar_t* face = dialog.japanese ? L"Yu Gothic UI" : L"Segoe UI";
    dialog.fontTitle = MakeFont(dialog, 22, FW_SEMIBOLD, face);
    dialog.fontSmall = MakeFont(dialog, 14, FW_NORMAL, face);
    dialog.fontButton = MakeFont(dialog, 16, FW_SEMIBOLD, face);

    // Loading xinput can take a noticeable moment; do it now so nothing slow happens between showing the window and its first paint.
    LoadXInput();

    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    const DWORD exStyle = WS_EX_TOPMOST | WS_EX_DLGMODALFRAME;
    RECT frame{0, 0, S(dialog, kClientWidth), S(dialog, kClientHeight)};
    AdjustWindowRectEx(&frame, style, FALSE, exStyle);
    const int width = frame.right - frame.left;
    const int height = frame.bottom - frame.top;

    // Centered over the game window, or on the work area if that window is minimized.
    RECT area{};
    if (owner == nullptr || IsIconic(owner) || !GetWindowRect(owner, &area)) {
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &area, 0);
    }
    const int x = area.left + (area.right - area.left - width) / 2;
    const int y = area.top + (area.bottom - area.top - height) / 2;

    dialog.window = CreateWindowExW(exStyle, kClassName, dialog.windowTitle, style, x, y, width, height, owner, nullptr, instance, &dialog);
    if (dialog.window == nullptr) {
        DeleteObject(dialog.fontTitle);
        DeleteObject(dialog.fontSmall);
        DeleteObject(dialog.fontButton);
        return false;
    }
    StyleWindow(dialog.window);

    if (owner != nullptr) EnableWindow(owner, FALSE);
    // Show the window cloaked, paint it (client area and frame) synchronously, and only then reveal it, so the user never sees the
    // half-painted first frame (white window contents).
    SetCloaked(dialog.window, true);
    ShowWindow(dialog.window, SW_SHOW);
    RedrawWindow(dialog.window, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN | RDW_UPDATENOW);
    SetCloaked(dialog.window, false);
    SetForegroundWindow(dialog.window);
    SetFocus(dialog.window);
    ArmPad(dialog);
    SetTimer(dialog.window, kTimerPad, 16, nullptr);

    MSG message;
    while (!dialog.done) {
        const BOOL got = GetMessageW(&message, nullptr, 0, 0);
        if (got == 0) {  // WM_QUIT: pass it on and leave
            PostQuitMessage(static_cast<int>(message.wParam));
            break;
        }
        if (got < 0) break;
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }

    if (owner != nullptr) EnableWindow(owner, TRUE);  // before DestroyWindow, so activation returns to the game window
    DestroyWindow(dialog.window);
    DeleteObject(dialog.fontTitle);
    DeleteObject(dialog.fontSmall);
    DeleteObject(dialog.fontButton);
    return dialog.yes;
}

// Closes the save-slot picker before showing the exit confirmation. The picker is
// owned by libSceSaveData, so communicate with its window instead of relying on
// header-level state that may be duplicated across DLLs.
bool CloseSaveSlotPicker() {
    HWND picker = FindWindowW(L"AnyPS4GameSlotPicker", nullptr);
    if (picker == nullptr || !IsWindow(picker) || !IsWindowVisible(picker)) return true;

    DWORD processId = 0;
    GetWindowThreadProcessId(picker, &processId);
    if (processId != GetCurrentProcessId()) return true;

    // The picker handles WM_CLOSE by cancelling the selection and destroying
    // its window. Send synchronously so it is gone before the exit dialog opens.
    DWORD_PTR messageResult = 0;
    if (SendMessageTimeoutW(picker, WM_CLOSE, 0, 0,
                            SMTO_ABORTIFHUNG | SMTO_BLOCK, 5000, &messageResult) == 0 &&
        IsWindow(picker)) {
        Log("could not close the save-slot picker; exit confirmation was cancelled");
        return false;
    }

    return !IsWindow(picker);
}

// Read by libScePad.prx (through OrbisVideoOutExitDialogFlag) so the game does not react to the buttons used to drive the exit dialog.
// 0: no dialog. 1: the dialog is on screen, the pad reports nothing pressed. 2: the dialog is closed, but the pad keeps reporting nothing
// pressed until every button has been released (the one that closed the dialog is usually still held); the pad then resets it to 0.
volatile LONG exitDialogOpen = 0;

// Asks the user to confirm quitting. Returns true only when the user chose "Yes".
bool ConfirmExit(HWND window) {
    static bool asking = false;  // WM_CLOSE can arrive again while the dialog is open
    if (asking) return false;
    asking = true;

    if (!CloseSaveSlotPicker()) {
        asking = false;
        return false;
    }

    confirm_ui::Dialog dialog;
    dialog.japanese = UseJapanese();
    if (dialog.japanese) {
        dialog.windowTitle = L"\u7D42\u4E86\u306E\u78BA\u8A8D";
        dialog.title = L"\u30B2\u30FC\u30E0\u3092\u7D42\u4E86\u3057\u307E\u3059\u304B\uFF1F";
        dialog.question = L"\u30BB\u30FC\u30D6\u3057\u3066\u3044\u306A\u3044\u9032\u884C\u72B6\u6CC1\u306F\u5931\u308F\u308C\u307E\u3059\u3002";
        dialog.yesLabel = L"\u306F\u3044";
        dialog.noLabel = L"\u3044\u3044\u3048";
    } else {
        dialog.windowTitle = L"Confirmation";
        dialog.title = L"Quit the game?";
        dialog.question = L"Progress that has not been saved will be lost.";
        dialog.yesLabel = L"Yes";
        dialog.noLabel = L"No";
    }

    InterlockedExchange(&exitDialogOpen, 1);
    const bool confirmed = ShowConfirmDialog(window, dialog);
    InterlockedExchange(&exitDialogOpen, 2);
    asking = false;
    return confirmed;
}

constexpr UINT_PTR kTimerExitCombo = 2;  // polls the gamepad quit combo on the game window
constexpr UINT kExitComboPollMs = 50;

// Alt+Enter: switches the game window between borderless fullscreen (a popup window covering the whole monitor it is on) and the
// regular windowed mode. The windowed placement (position, size, maximized state) is remembered and restored. The window is only
// restyled and moved: the GPU swapchain notices the new client size by itself (out-of-date/suboptimal -> recreated).
void ToggleBorderlessFullscreen(HWND window) {
    static bool havePlacement = false;
    static WINDOWPLACEMENT windowedPlacement{};
    static LONG_PTR windowedStyle = WS_OVERLAPPEDWINDOW | WS_VISIBLE;
    static LONG_PTR windowedExStyle = 0;

    const bool fullscreen = (GetWindowLongPtrW(window, GWL_STYLE) & WS_POPUP) != 0;  // the window may have started borderless
    if (!fullscreen) {
        MONITORINFO monitor{};
        monitor.cbSize = sizeof monitor;
        if (!GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor)) return;
        const LONG_PTR style = GetWindowLongPtrW(window, GWL_STYLE);
        windowedPlacement = {};
        windowedPlacement.length = sizeof windowedPlacement;
        havePlacement = (style & WS_POPUP) == 0 && GetWindowPlacement(window, &windowedPlacement) != FALSE;
        if ((style & WS_POPUP) == 0) windowedStyle = style;
        windowedExStyle = GetWindowLongPtrW(window, GWL_EXSTYLE);
        SetWindowLongPtrW(window, GWL_STYLE, (style & ~static_cast<LONG_PTR>(WS_OVERLAPPEDWINDOW)) | WS_POPUP | WS_VISIBLE);
        SetWindowPos(window, HWND_TOP, monitor.rcMonitor.left, monitor.rcMonitor.top, monitor.rcMonitor.right - monitor.rcMonitor.left,
                     monitor.rcMonitor.bottom - monitor.rcMonitor.top, SWP_FRAMECHANGED | SWP_NOOWNERZORDER | SWP_SHOWWINDOW);
        Log("Alt+Enter: borderless fullscreen");
    } else {
        SetWindowLongPtrW(window, GWL_STYLE, (windowedStyle & ~static_cast<LONG_PTR>(WS_POPUP)) | WS_OVERLAPPEDWINDOW | WS_VISIBLE);
        if (havePlacement) {
            SetWindowPlacement(window, &windowedPlacement);
            SetWindowPos(window, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        } else {
            // The game started borderless (ORBIS_WINDOW_BORDERLESS), so there is no windowed placement yet: use a centered window at
            // the video aspect ratio, taking up to 80% of the work area of the monitor.
            MONITORINFO monitor{};
            monitor.cbSize = sizeof monitor;
            GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor);
            const RECT work = monitor.rcWork;
            u32 videoWidth = 0;
            u32 videoHeight = 0;
            {
                auto& state = Global();
                std::lock_guard guard(state.lock);
                videoWidth = state.windowWidth;
                videoHeight = state.windowHeight;
            }
            if (videoWidth == 0 || videoHeight == 0) {
                videoWidth = 1920;
                videoHeight = 1080;
            }
            RECT frame{0, 0, 0, 0};
            AdjustWindowRectEx(&frame, WS_OVERLAPPEDWINDOW, FALSE, static_cast<DWORD>(windowedExStyle));
            const double frameWidth = frame.right - frame.left;
            const double frameHeight = frame.bottom - frame.top;
            double clientWidth = (work.right - work.left) * 0.8 - frameWidth;
            double clientHeight = clientWidth * videoHeight / videoWidth;
            const double maxHeight = (work.bottom - work.top) * 0.8 - frameHeight;
            if (clientHeight > maxHeight) {
                clientHeight = maxHeight;
                clientWidth = clientHeight * videoWidth / videoHeight;
            }
            const int outerWidth = static_cast<int>(clientWidth + frameWidth);
            const int outerHeight = static_cast<int>(clientHeight + frameHeight);
            const int x = work.left + ((work.right - work.left) - outerWidth) / 2;
            const int y = work.top + ((work.bottom - work.top) - outerHeight) / 2;
            SetWindowPos(window, HWND_NOTOPMOST, x, y, outerWidth, outerHeight, SWP_FRAMECHANGED | SWP_NOOWNERZORDER | SWP_SHOWWINDOW);
        }
        Log("Alt+Enter: windowed");
    }
    InvalidateRect(window, nullptr, FALSE);
}

LRESULT CALLBACK WindowProcedure(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_PAINT:
        PaintLast(window);
        return 0;
    case WM_ERASEBKGND: {
        // Paint the background black. Returning 1 without painting left the client area at the system default (white) until the first
        // frame arrived, which showed up as a short white flash at startup. Only when the GDI path is already showing a converted
        // frame (it repaints the whole client area itself) is the erase skipped, to avoid flicker while resizing.
        auto& state = Global();
        std::unique_lock guard(state.lock, std::try_to_lock);
        if (guard.owns_lock()) {
            if (!state.directPresentation && state.stagingValid) return 1;
            guard.unlock();
        }
        RECT client{};
        GetClientRect(window, &client);
        FillRect(reinterpret_cast<HDC>(wParam), &client, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
        return 1;
    }
    case kTitleMessage: {
        std::wstring title;
        {
            auto& state = Global();
            std::lock_guard guard(state.lock);
            title = state.pendingTitle;
        }
        SetWindowTextW(window, title.c_str());
        return 0;
    }
    case WM_KEYDOWN:
        // Esc acts like Alt+F4 (WM_CLOSE -> exit confirmation). Auto-repeat (bit 30 of lParam: the key was already down) is ignored, so
        // holding Esc, or Esc that has just closed the dialog as "No" and is still held, does not open the dialog again.
        if (wParam == VK_ESCAPE && (lParam & (1 << 30)) == 0) {
            PostMessageW(window, WM_CLOSE, 0, 0);
            return 0;
        }
        return DefWindowProcW(window, message, wParam, lParam);
    case WM_SYSKEYDOWN:
        // Alt+Enter toggles borderless fullscreen / windowed. Auto-repeat (bit 30 of lParam) is ignored so holding the keys does not
        // flicker between the modes. Not while the exit confirmation dialog is open.
        if (wParam == VK_RETURN && (lParam & (1 << 29)) != 0) {
            if ((lParam & (1 << 30)) == 0 && exitDialogOpen == 0) ToggleBorderlessFullscreen(window);
            return 0;
        }
        return DefWindowProcW(window, message, wParam, lParam);
    case WM_SYSCHAR:
        if (wParam == VK_RETURN) return 0;  // no "ding" for Alt+Enter
        return DefWindowProcW(window, message, wParam, lParam);
    case WM_TIMER:
        if (wParam == kTimerExitCombo) {
            // Gamepad quit combo: acts like Alt+F4 (WM_CLOSE -> exit confirmation). Only the moment the combo becomes held counts, so
            // holding it through the dialog does not reopen it.
            static bool held = false;
            const bool now = confirm_ui::ExitComboHeld();
            if (now && !held) PostMessageW(window, WM_CLOSE, 0, 0);
            held = now;
            return 0;
        }
        return DefWindowProcW(window, message, wParam, lParam);
    case WM_CLOSE:
        if (!ConfirmExit(window)) {
            return 0;  // the user chose "No": keep running
        }
        Log("window closed by the user; exiting");
        ShowWindow(window, SW_HIDE);
        Sleep(500); // Time given to a save data write that may be in progress before the process is terminated. TerminateProcess skips the slow ExitProcess shutdown (other threads, DLL detach); stderr is flushed on every Log call.
        TerminateProcess(GetCurrentProcess(), 0);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(window, message, wParam, lParam);
    }
}

std::wstring TitleBase() {
    if (UseJapanese()) {
        return L"\u9B54\u5973\u3068\u767E\u9A0E\u5175 Revival";
    }
    return L"The Witch and the Hundred Knight: Revival Edition";
}

u32 EnvironmentNumber(const char* name) {
    const char* value = std::getenv(name);
    return value != nullptr ? static_cast<u32>(std::strtoul(value, nullptr, 10)) : 0;
}

void WindowThread(u32 width, u32 height) {
    auto& state = Global();
    WNDCLASSW windowClass{};
    windowClass.lpfnWndProc = WindowProcedure;
    windowClass.hInstance = GetModuleHandleW(nullptr);
    windowClass.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    windowClass.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));  // no white default background before the first frame
    windowClass.lpszClassName = L"AnyPS4VideoOut";
    RegisterClassW(&windowClass);
    if (HMODULE user32 = GetModuleHandleW(L"user32.dll")) {
        using SetAware = BOOL(WINAPI*)();
        if (auto setAware = reinterpret_cast<SetAware>(reinterpret_cast<void*>(GetProcAddress(user32, "SetProcessDPIAware")))) setAware();
    }
    const int screenWidth = GetSystemMetrics(SM_CXSCREEN);
    const int screenHeight = GetSystemMetrics(SM_CYSCREEN);
    const u32 requestedWidth = EnvironmentNumber("ORBIS_WINDOW_WIDTH");
    const u32 requestedHeight = EnvironmentNumber("ORBIS_WINDOW_HEIGHT");
    // Borderless fullscreen unless ORBIS_WINDOW_BORDERLESS is set to 0 (empty or unset gives the default: borderless).
    wchar_t borderlessText[16] = {};
    const DWORD borderlessLength = GetEnvironmentVariableW(L"ORBIS_WINDOW_BORDERLESS", borderlessText, 16);
    const bool borderless = borderlessLength == 0 || borderlessLength >= 16 || std::wcstoul(borderlessText, nullptr, 10) != 0;
    DWORD style = WS_OVERLAPPEDWINDOW;
    int x = CW_USEDEFAULT;
    int y = CW_USEDEFAULT;
    int outerWidth = 0;
    int outerHeight = 0;
    double scale = 1.0;
    if (borderless) {
        style = WS_POPUP;
        x = 0;
        y = 0;
        outerWidth = screenWidth;
        outerHeight = screenHeight;
        scale = static_cast<double>(outerWidth) / width;
    } else {
        RECT frame{0, 0, 0, 0};
        using AdjustForDpi = BOOL(WINAPI*)(LPRECT, DWORD, BOOL, DWORD, UINT);
        using SystemDpi = UINT(WINAPI*)();
        HMODULE user32 = GetModuleHandleW(L"user32.dll");
        auto adjustForDpi = user32 != nullptr ? reinterpret_cast<AdjustForDpi>(reinterpret_cast<void*>(GetProcAddress(user32, "AdjustWindowRectExForDpi"))) : nullptr;
        auto systemDpi = user32 != nullptr ? reinterpret_cast<SystemDpi>(reinterpret_cast<void*>(GetProcAddress(user32, "GetDpiForSystem"))) : nullptr;
        if (adjustForDpi != nullptr && systemDpi != nullptr) adjustForDpi(&frame, style, FALSE, 0, systemDpi());
        else AdjustWindowRect(&frame, style, FALSE);
        if (requestedWidth > 0 && requestedHeight > 0) {
            RECT work{0, 0, screenWidth, screenHeight};
            SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
            const double fitWidth = static_cast<double>(work.right - work.left - (frame.right - frame.left)) / requestedWidth;
            const double fitHeight = static_cast<double>(work.bottom - work.top - (frame.bottom - frame.top)) / requestedHeight;
            const double fit = std::min({1.0, fitWidth, fitHeight});
            outerWidth = static_cast<int>(requestedWidth * fit) + (frame.right - frame.left);
            outerHeight = static_cast<int>(requestedHeight * fit) + (frame.bottom - frame.top);
            scale = static_cast<double>(requestedWidth * fit) / width;
        } else {
            while (width * scale > screenWidth * 0.9 || height * scale > screenHeight * 0.85) scale *= 0.5;
            outerWidth = static_cast<int>(width * scale) + (frame.right - frame.left);
            outerHeight = static_cast<int>(height * scale) + (frame.bottom - frame.top);
        }
    }
    HWND window = CreateWindowExW(0, windowClass.lpszClassName, TitleBase().c_str(), style | WS_VISIBLE, x, y, outerWidth, outerHeight, nullptr, nullptr,
                                  windowClass.hInstance, nullptr);
    {
        std::lock_guard guard(state.lock);
        state.window = window;
        state.windowWidth = width;
        state.windowHeight = height;
    }
    if (window != nullptr) SetTimer(window, kTimerExitCombo, kExitComboPollMs, nullptr);
    char text[160];
    std::snprintf(text, sizeof text, "window created: %ux%u shown at %.0f%% (hwnd %p)", width, height, scale * 100.0, static_cast<void*>(window));
    Log(text);
    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
}

void EnsureWindow(u32 width, u32 height) {
    auto& state = Global();
    std::lock_guard guard(state.lock);
    if (state.windowStarted) return;
    state.windowStarted = true;
    std::thread(WindowThread, width, height).detach();
}

void Convert(const Buffer& buffer, const BufferAttribute& attribute) {
    auto& state = Global();
    const u32 width = attribute.width;
    const u32 height = attribute.height;
    const u32 pitch = attribute.pitchInPixel != 0 ? attribute.pitchInPixel : width;
    if (width == 0 || height == 0 || buffer.address == nullptr) return;
    if (state.staging.size() != static_cast<std::size_t>(width) * height) state.staging.assign(static_cast<std::size_t>(width) * height, 0);
    state.stagingWidth = width;
    state.stagingHeight = height;
    const auto* source = static_cast<const u32*>(buffer.address);
    const bool swap = attribute.pixelFormat == kPixelFormatAbgr;
    for (u32 y = 0; y < height; ++y) {
        const u32* row = source + static_cast<std::size_t>(y) * pitch;
        u32* out = state.staging.data() + static_cast<std::size_t>(y) * width;
        if (!swap) {
            std::memcpy(out, row, static_cast<std::size_t>(width) * 4);
        } else {
            for (u32 x = 0; x < width; ++x) {
                const u32 pixel = row[x];
                out[x] = (pixel & 0xFF00FF00u) | ((pixel & 0xFFu) << 16) | ((pixel >> 16) & 0xFFu);
            }
        }
    }
    state.stagingValid = true;
    if (attribute.tilingMode == 0 && !state.warnedTiled) {
        state.warnedTiled = true;
        Log("display buffers are tiled; without the renderer they are shown as linear memory");
    }
}

void Pace() {
    auto& state = Global();
    const u32 divisor = state.flipRate == 1 ? 2 : state.flipRate == 2 ? 3 : 1;
    const auto period = std::chrono::microseconds(16667 * divisor);
    const auto now = std::chrono::steady_clock::now();
    if (state.lastPresent.time_since_epoch().count() != 0) {
        const auto target = state.lastPresent + period;
        if (target > now) std::this_thread::sleep_until(target);
    }
    state.lastPresent = std::chrono::steady_clock::now();
}

struct PixelSource {
    const void* pixels;
    u32 width;
    u32 height;
    u32 stride;
    bool swapRedBlue;
};

void CopyPixels(const PixelSource& source) {
    auto& state = Global();
    if (source.pixels == nullptr || source.width == 0 || source.height == 0) return;
    if (state.staging.size() != static_cast<std::size_t>(source.width) * source.height) state.staging.assign(static_cast<std::size_t>(source.width) * source.height, 0);
    state.stagingWidth = source.width;
    state.stagingHeight = source.height;
    for (u32 y = 0; y < source.height; ++y) {
        const auto* row = reinterpret_cast<const u32*>(static_cast<const u8*>(source.pixels) + static_cast<std::size_t>(y) * source.stride);
        u32* out = state.staging.data() + static_cast<std::size_t>(y) * source.width;
        if (!source.swapRedBlue) {
            std::memcpy(out, row, static_cast<std::size_t>(source.width) * 4);
        } else {
            for (u32 x = 0; x < source.width; ++x) {
                const u32 pixel = row[x];
                out[x] = (pixel & 0xFF00FF00u) | ((pixel & 0xFFu) << 16) | ((pixel >> 16) & 0xFFu);
            }
        }
    }
    state.stagingValid = true;
}

void Present(s32 bufferIndex, s64 flipArg, const PixelSource* source = nullptr) {
    auto& state = Global();
    std::unique_lock guard(state.lock);
    if (bufferIndex < 0 || static_cast<std::size_t>(bufferIndex) >= kMaxBuffers) return;
    const Buffer buffer = state.buffers[static_cast<std::size_t>(bufferIndex)];
    const BufferAttribute attribute = buffer.group >= 0 ? state.groups[static_cast<std::size_t>(buffer.group)] : BufferAttribute{};
    guard.unlock();
    Pace();
    guard.lock();
    if (source != nullptr) CopyPixels(*source); else if (!state.directPresentation) Convert(buffer, attribute);
    ++state.flip.count;
    state.flip.processTime = ProcessTimeMicroseconds();
    state.flip.tsc = __rdtsc();
    state.flip.flipArg = flipArg;
    state.flip.currentBuffer = bufferIndex;
    state.flip.flipPendingNum = std::max(0, state.pending.fetch_sub(1) - 1);
    ++state.vblanks;
    HWND window = state.window;
    if (window != nullptr && state.stagingValid && !state.directPresentation) {
        HDC dc = GetDC(window);
        if (dc != nullptr) {
            RECT client{};
            GetClientRect(window, &client);
            BITMAPINFO info{};
            info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            info.bmiHeader.biWidth = static_cast<LONG>(state.stagingWidth);
            info.bmiHeader.biHeight = -static_cast<LONG>(state.stagingHeight);
            info.bmiHeader.biPlanes = 1;
            info.bmiHeader.biBitCount = 32;
            info.bmiHeader.biCompression = BI_RGB;
            SetStretchBltMode(dc, HALFTONE);
            StretchDIBits(dc, 0, 0, client.right, client.bottom, 0, 0, static_cast<int>(state.stagingWidth), static_cast<int>(state.stagingHeight),
                          state.staging.data(), &info, DIB_RGB_COLORS, SRCCOPY);
            ReleaseDC(window, dc);
        }
    }
    if (state.flip.count == 1 || state.flip.count % 300 == 0) {
        char text[200];
        std::snprintf(text, sizeof text, "flip #%llu presented: buffer %d (%ux%u, format %#x, tiling %d), arg %lld, pending %d, %.1f fps",
                      static_cast<unsigned long long>(state.flip.count), bufferIndex, attribute.width, attribute.height, attribute.pixelFormat,
                      attribute.tilingMode, static_cast<long long>(flipArg), state.flip.flipPendingNum, state.fps);
        Log(text);
    }
}

}  // namespace

extern "C" {

// Address of the "exit confirmation dialog is open" flag, for libScePad.prx. The pad resolves it once and then only reads the value.
__declspec(dllexport) volatile LONG* OrbisVideoOutExitDialogFlag() {
    return &exitDialogOpen;
}

__declspec(dllexport) void OrbisVideoOutPresent(s32 bufferIndex, s64 flipArg) {
    Present(bufferIndex, flipArg);
}

__declspec(dllexport) void* OrbisVideoOutWindowHandle() {
    auto& state = Global();
    for (int attempt = 0; attempt < 200; ++attempt) {
        {
            std::lock_guard guard(state.lock);
            if (state.window != nullptr) {
                state.directPresentation = true;
                Log("the GPU presents directly into the window; GDI presentation is off");
                return state.window;
            }
            if (!state.windowStarted) return nullptr;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return nullptr;
}

__declspec(dllexport) void OrbisVideoOutFlipPresented(s32 bufferIndex, s64 flipArg) {
    auto& state = Global();
    std::lock_guard guard(state.lock);
    ++state.flip.count;
    state.flip.processTime = ProcessTimeMicroseconds();
    state.flip.tsc = __rdtsc();
    state.flip.flipArg = flipArg;
    state.flip.currentBuffer = bufferIndex;
    state.flip.flipPendingNum = std::max(0, state.pending.fetch_sub(1) - 1);
    ++state.vblanks;
    state.lastPresent = std::chrono::steady_clock::now();
    if (state.flip.count == 1 || state.flip.count % 600 == 0) {
        char text[160];
        std::snprintf(text, sizeof text, "flip #%llu presented by the GPU: buffer %d, arg %lld, %.1f fps",
                      static_cast<unsigned long long>(state.flip.count), bufferIndex, static_cast<long long>(flipArg), state.fps);
        Log(text);
    }
}

__declspec(dllexport) void OrbisVideoOutPresentPixels(s32 bufferIndex, s64 flipArg, const void* pixels, u32 width, u32 height, u32 stride, s32 swapRedBlue) {
    const PixelSource source{pixels, width, height, stride, swapRedBlue != 0};
    Present(bufferIndex, flipArg, &source);
}

__declspec(dllexport) s32 OrbisVideoOutGetBuffer(s32 bufferIndex, const void** address, BufferAttribute* attribute) {
    auto& state = Global();
    std::lock_guard guard(state.lock);
    if (bufferIndex < 0 || static_cast<std::size_t>(bufferIndex) >= kMaxBuffers || address == nullptr || attribute == nullptr) return -1;
    const Buffer& buffer = state.buffers[static_cast<std::size_t>(bufferIndex)];
    if (buffer.address == nullptr || buffer.group < 0) return -1;
    *address = buffer.address;
    *attribute = state.groups[static_cast<std::size_t>(buffer.group)];
    return 0;
}

__declspec(dllexport) void OrbisVideoOutFlipRequested(s32, s64) {
    auto& state = Global();
    state.pending.fetch_add(1);
    state.flip.submitTsc = __rdtsc();
}

ORBIS_SYSV_ABI s32 orbis_sceVideoOutOpen(s32 userId, s32 busType, s32 index, const void*) {
    Trace("sceVideoOutOpen", "Up36PTk687E");
    auto& state = Global();
    {
        std::lock_guard guard(state.lock);
        if (state.open) return kErrorResourceBusy;
        state.open = true;
        state.flip = FlipStatus{};
        state.flip.flipArg = -1;
        state.flip.currentBuffer = -1;
    }
    char text[120];
    std::snprintf(text, sizeof text, "sceVideoOutOpen(user %d, bus %d, index %d) -> handle %d", userId, busType, index, kHandle);
    Log(text);
    EnsureWindow(1920, 1080);
    return kHandle;
}

ORBIS_SYSV_ABI s32 orbis_sceVideoOutClose(s32 handle) {
    Trace("sceVideoOutClose", "uquVH4-Du78");
    if (handle != kHandle) return kErrorInvalidHandle;
    auto& state = Global();
    std::lock_guard guard(state.lock);
    state.open = false;
    return 0;
}

ORBIS_SYSV_ABI void orbis_sceVideoOutSetBufferAttribute(BufferAttribute* attribute, u32 pixelFormat, u32 tilingMode, u32 aspectRatio, u32 width, u32 height, u32 pitchInPixel) {
    Trace("sceVideoOutSetBufferAttribute", "i6-sR91Wt-4");
    if (attribute == nullptr) return;
    std::memset(attribute, 0, sizeof *attribute);
    attribute->pixelFormat = pixelFormat;
    attribute->tilingMode = static_cast<s32>(tilingMode);
    attribute->aspectRatio = static_cast<s32>(aspectRatio);
    attribute->width = width;
    attribute->height = height;
    attribute->pitchInPixel = pitchInPixel;
}

ORBIS_SYSV_ABI s32 orbis_sceVideoOutRegisterBuffers(s32 handle, s32 startIndex, const void* const* addresses, s32 bufferNum, const BufferAttribute* attribute) {
    Trace("sceVideoOutRegisterBuffers", "w3BY+tAEiQY");
    if (handle != kHandle) return kErrorInvalidHandle;
    if (addresses == nullptr || attribute == nullptr) return kErrorInvalidAddress;
    if (startIndex < 0 || bufferNum <= 0 || static_cast<std::size_t>(startIndex + bufferNum) > kMaxBuffers) return kErrorInvalidIndex;
    auto& state = Global();
    s32 group = -1;
    {
        std::lock_guard guard(state.lock);
        for (std::size_t k = 0; k < kMaxGroups; ++k) {
            if (!state.groupUsed[k]) {
                group = static_cast<s32>(k);
                break;
            }
        }
        if (group < 0) return kErrorInvalidValue;
        state.groupUsed[static_cast<std::size_t>(group)] = true;
        state.groups[static_cast<std::size_t>(group)] = *attribute;
        for (s32 k = 0; k < bufferNum; ++k) {
            auto& buffer = state.buffers[static_cast<std::size_t>(startIndex + k)];
            buffer.address = addresses[k];
            buffer.group = group;
        }
    }
    char text[200];
    std::snprintf(text, sizeof text, "sceVideoOutRegisterBuffers: %d buffers from index %d, %ux%u pitch %u, format %#x, tiling %d, first at %p -> group %d",
                  bufferNum, startIndex, attribute->width, attribute->height, attribute->pitchInPixel, attribute->pixelFormat, attribute->tilingMode, addresses[0], group);
    Log(text);
    EnsureWindow(attribute->width, attribute->height);
    return group;
}

ORBIS_SYSV_ABI s32 orbis_sceVideoOutRegisterStereoBuffers(s32 handle, s32, const void*, s32, const void*) {
    Trace("sceVideoOutRegisterStereoBuffers", "lCTCOogRbk0");
    return handle == kHandle ? 0 : kErrorInvalidHandle;
}

ORBIS_SYSV_ABI s32 orbis_sceVideoOutUnregisterBuffers(s32 handle, s32 attributeIndex) {
    Trace("sceVideoOutUnregisterBuffers", "N5KDtkIjjJ4");
    if (handle != kHandle) return kErrorInvalidHandle;
    if (attributeIndex < 0 || static_cast<std::size_t>(attributeIndex) >= kMaxGroups) return kErrorInvalidIndex;
    auto& state = Global();
    std::lock_guard guard(state.lock);
    state.groupUsed[static_cast<std::size_t>(attributeIndex)] = false;
    for (auto& buffer : state.buffers) {
        if (buffer.group == attributeIndex) buffer = Buffer{};
    }
    return 0;
}

ORBIS_SYSV_ABI s32 orbis_sceVideoOutSetFlipRate(s32 handle, s32 rate) {
    Trace("sceVideoOutSetFlipRate", "CBiu4mCE1DA");
    if (handle != kHandle) return kErrorInvalidHandle;
    if (rate < 0 || rate > 2) return kErrorInvalidValue;
    Global().flipRate = static_cast<u32>(rate);
    return 0;
}

ORBIS_SYSV_ABI s32 orbis_sceVideoOutGetFlipStatus(s32 handle, FlipStatus* status) {
    Trace("sceVideoOutGetFlipStatus", "lZSthJm4ikM");
    if (handle != kHandle) return kErrorInvalidHandle;
    if (status == nullptr) return kErrorInvalidAddress;
    auto& state = Global();
    std::lock_guard guard(state.lock);
    *status = state.flip;
    status->flipPendingNum = state.pending.load();
    return 0;
}

ORBIS_SYSV_ABI s32 orbis_sceVideoOutIsFlipPending(s32 handle) {
    Trace("sceVideoOutIsFlipPending", "zgXifHT9ErY");
    if (handle != kHandle) return kErrorInvalidHandle;
    return Global().pending.load();
}

ORBIS_SYSV_ABI s32 orbis_sceVideoOutSubmitFlip(s32 handle, s32 bufferIndex, s32 flipMode, s64 flipArg) {
    Trace("sceVideoOutSubmitFlip", "U46NwOiJpys");
    if (handle != kHandle) return kErrorInvalidHandle;
    if (bufferIndex < -1 || static_cast<std::size_t>(bufferIndex) >= kMaxBuffers) return kErrorInvalidIndex;
    (void)flipMode;
    OrbisVideoOutFlipRequested(bufferIndex, flipArg);
    if (bufferIndex >= 0) Present(bufferIndex, flipArg);
    return 0;
}

ORBIS_SYSV_ABI s32 orbis_sceVideoOutAddFlipEvent(void* equeue, s32 handle, void*) {
    Trace("sceVideoOutAddFlipEvent", "HXzjK9yI30k");
    if (handle != kHandle) return kErrorInvalidHandle;
    if (equeue == nullptr) return kErrorInvalidAddress;
    static bool warned = false;
    if (!warned) {
        warned = true;
        Log("sceVideoOutAddFlipEvent: flip events are not delivered to equeues yet; titles polling sceVideoOutGetFlipStatus work");
    }
    return 0;
}

ORBIS_SYSV_ABI s32 orbis_sceVideoOutGetResolutionStatus(s32 handle, ResolutionStatus* status) {
    Trace("sceVideoOutGetResolutionStatus", "6kPnj51T62Y");
    if (handle != kHandle) return kErrorInvalidHandle;
    if (status == nullptr) return kErrorInvalidAddress;
    std::memset(status, 0, sizeof *status);
    status->fullWidth = 1920;
    status->fullHeight = 1080;
    status->paneWidth = 1920;
    status->paneHeight = 1080;
    status->refreshRate = 3;
    status->screenSizeInInch = 50.0f;
    return 0;
}

ORBIS_SYSV_ABI s32 orbis_sceVideoOutGetDeviceCapabilityInfo(s32 handle, u64* info) {
    Trace("sceVideoOutGetDeviceCapabilityInfo", "kGVLc3htQE8");
    if (handle != kHandle) return kErrorInvalidHandle;
    if (info == nullptr) return kErrorInvalidAddress;
    *info = 0;
    return 0;
}

ORBIS_SYSV_ABI s32 orbis_sceVideoOutConfigureOutputMode_(s32 handle, u32, const void*, const void*, std::size_t) {
    Trace("sceVideoOutConfigureOutputMode_", "N1bEoJ4SRw4");
    return handle == kHandle ? 0 : kErrorInvalidHandle;
}

ORBIS_SYSV_ABI s32 orbis_sceVideoOutModeSetAny_(s32 handle, u32, u32, u32, u32, u64) {
    Trace("sceVideoOutModeSetAny_", "pjkDsgxli6c");
    return handle == kHandle ? 0 : kErrorInvalidHandle;
}

ORBIS_SYSV_ABI s32 orbis_sceVideoOutGetVblankStatus(s32 handle, VblankStatus* status) {
    Trace("sceVideoOutGetVblankStatus", "kGVLc3htQE8");
    if (handle != kHandle) return kErrorInvalidHandle;
    if (status == nullptr) return kErrorInvalidAddress;
    auto& state = Global();
    std::lock_guard guard(state.lock);
    std::memset(status, 0, sizeof *status);
    status->count = state.vblanks;
    status->processTime = ProcessTimeMicroseconds();
    status->tsc = __rdtsc();
    return 0;
}

}
