#include "SavePicker.hpp"

#include <windows.h>
#include <xinput.h>

#include <chrono>
#include <ctime>
#include <filesystem>

#include "Settings.hpp"
#include "Localization.hpp"
#include "Ui.hpp"

namespace launcher {

namespace {

namespace fs = std::filesystem;

constexpr int kClientWidth = 440;
constexpr int kRowTop = 96;
constexpr int kRowHeight = 44;
constexpr int kRowGap = 8;
constexpr int kButtonTop = kRowTop + kSaveSlotCount * (kRowHeight + kRowGap) + 4;
constexpr int kClientHeight = kButtonTop + 36 + 24;
constexpr int kCancelFocus = kSaveSlotCount;
constexpr UINT_PTR kTimerWatch = 1;
constexpr UINT_PTR kTimerPad = 2;
constexpr UINT kPadPollMilliseconds = 16;
constexpr SHORT kStickThreshold = 16000;
constexpr ULONGLONG kRepeatDelayMilliseconds = 400;
constexpr ULONGLONG kRepeatIntervalMilliseconds = 120;
const wchar_t* const kClassName = L"AnyPS4SlotPicker";

struct Picker {
    HWND window = nullptr;
    std::wstring status[kSaveSlotCount];
    int active = 1;
    int focus = 0;
    int result = 0;
    bool withdrawn = false;
    bool done = false;
    const std::function<bool()>* stillWanted = nullptr;
    bool useXInput = false;
    bool confirmIsB = false;
    bool prevConfirm = false;
    bool prevCancel = false;
    int navDir = 0;
    ULONGLONG navNext = 0;
};

Picker g_picker;

std::wstring DescribeSlot(const fs::path& slotDirectory) {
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
                found = true;
            }
        }
    }
    if (!found) return loc::Tr(L"Empty");
    const std::time_t stamp = std::chrono::system_clock::to_time_t(std::chrono::clock_cast<std::chrono::system_clock>(newest));
    std::tm local{};
    if (localtime_s(&local, &stamp) != 0) return loc::Tr(L"Saved");
    wchar_t text[48];
    wcsftime(text, 48, loc::Tr(L"Saved %d/%m/%Y %H:%M"), &local);
    return text;
}

RECT RowRect(int index) {
    return ui::Rect(24, kRowTop + index * (kRowHeight + kRowGap), kClientWidth - 48, kRowHeight);
}

RECT CancelRect() {
    return ui::Rect(kClientWidth - 24 - 148, kButtonTop, 148, 36);
}

int HitTest(int x, int y) {
    const POINT point{x, y};
    for (int k = 0; k < kSaveSlotCount; ++k) {
        const RECT row = RowRect(k);
        if (PtInRect(&row, point)) return k;
    }
    const RECT cancel = CancelRect();
    return PtInRect(&cancel, point) ? kCancelFocus : -1;
}

void Finish(int slot) {
    g_picker.result = slot;
    g_picker.done = true;
    DestroyWindow(g_picker.window);
}

void Paint(HDC target, const RECT& client) {
    const int width = client.right - client.left;
    const int height = client.bottom - client.top;
    HDC dc = CreateCompatibleDC(target);
    HBITMAP bitmap = CreateCompatibleBitmap(target, width, height);
    HGDIOBJ previous = SelectObject(dc, bitmap);
    ui::FillSolid(dc, RECT{0, 0, width, height}, ui::kBackground);
    ui::DrawTextLine(dc, loc::Tr(L"Save data"), ui::Rect(24, 14, 392, 42), ui::kFontTitle, ui::kText, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    ui::DrawTextLine(dc, loc::Tr(L"Where do you want to save your progress?\nThe other slots stay as they are."), ui::Rect(24, 56, 392, 36), ui::kFontSmall, ui::kMuted,
                     DT_LEFT | DT_TOP | DT_WORDBREAK);
    for (int k = 0; k < kSaveSlotCount; ++k) {
        const RECT row = RowRect(k);
        const bool focused = g_picker.focus == k;
        const bool active = g_picker.active == k + 1;
        ui::FillRound(dc, row, ui::S(10), focused ? ui::kButtonHover : ui::kCard, focused ? ui::kViolet : ui::kCardBorder);
        RECT name = row;
        name.left += ui::S(16);
        name.right = row.left + ui::S(150);
        ui::DrawTextLine(dc, loc::Fmt(L"Save Slot {0}", {std::to_wstring(k + 1)}), name, ui::kFontButton, ui::kText, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        if (active) {
            RECT tag = row;
            // The Japanese slot name is wider than the English one, so its tag starts further right.
            tag.left += ui::S(loc::IsJapanese() ? 134 : 112);
            tag.right = row.left + ui::S(loc::IsJapanese() ? 220 : 190);
            ui::DrawTextLine(dc, loc::Tr(L"active"), tag, ui::kFontSmall, ui::kVioletLight, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        }
        RECT status = row;
        status.right -= ui::S(16);
        ui::DrawTextLine(dc, g_picker.status[k], status, ui::kFontSmall, g_picker.status[k] == loc::Tr(L"Empty") ? ui::kDisabled : ui::kMuted, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    }
    const RECT cancel = CancelRect();
    const bool cancelFocused = g_picker.focus == kCancelFocus;
    ui::FillRound(dc, cancel, ui::S(8), cancelFocused ? ui::kButtonHover : ui::kButton, cancelFocused ? ui::kViolet : ui::kCardBorder);
    ui::DrawTextLine(dc, loc::Tr(L"Cancel"), cancel, ui::kFontButton, ui::kText, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    BitBlt(target, client.left, client.top, width, height, dc, 0, 0, SRCCOPY);
    SelectObject(dc, previous);
    DeleteObject(bitmap);
    DeleteDC(dc);
}

using XInputGetStateFn = DWORD(WINAPI*)(DWORD, XINPUT_STATE*);
XInputGetStateFn g_xinputGetState = nullptr;
bool g_xinputTried = false;

bool LoadXInput() {
    if (g_xinputTried) return g_xinputGetState != nullptr;
    g_xinputTried = true;
    for (const wchar_t* name : {L"xinput1_4.dll", L"xinput1_3.dll", L"xinput9_1_0.dll"}) {
        HMODULE module = LoadLibraryW(name);
        if (module == nullptr) continue;
        g_xinputGetState = reinterpret_cast<XInputGetStateFn>(reinterpret_cast<void*>(GetProcAddress(module, "XInputGetState")));
        if (g_xinputGetState != nullptr) break;
        FreeLibrary(module);
    }
    return g_xinputGetState != nullptr;
}

struct PadState {
    bool up = false;
    bool down = false;
    bool a = false;
    bool b = false;
};

// Merges all connected pads. Returns false when none is connected.
bool ReadPad(PadState& pad) {
    if (!LoadXInput()) return false;
    bool any = false;
    for (DWORD i = 0; i < XUSER_MAX_COUNT; ++i) {
        XINPUT_STATE state{};
        if (g_xinputGetState(i, &state) != ERROR_SUCCESS) continue;
        any = true;
        const WORD buttons = state.Gamepad.wButtons;
        pad.up = pad.up || (buttons & XINPUT_GAMEPAD_DPAD_UP) != 0 || state.Gamepad.sThumbLY > kStickThreshold;
        pad.down = pad.down || (buttons & XINPUT_GAMEPAD_DPAD_DOWN) != 0 || state.Gamepad.sThumbLY < -kStickThreshold;
        pad.a = pad.a || (buttons & XINPUT_GAMEPAD_A) != 0;
        pad.b = pad.b || (buttons & XINPUT_GAMEPAD_B) != 0;
    }
    return any;
}

void MoveFocus(HWND window, int delta) {
    const int count = kSaveSlotCount + 1;
    g_picker.focus = ((g_picker.focus + delta) % count + count) % count;
    InvalidateRect(window, nullptr, FALSE);
}

void ArmPad() {
    PadState pad;
    ReadPad(pad);
    // A button that is already held when the picker opens must be released before it counts.
    g_picker.prevConfirm = g_picker.confirmIsB ? pad.b : pad.a;
    g_picker.prevCancel = g_picker.confirmIsB ? pad.a : pad.b;
    g_picker.navDir = 0;
}

void PollPad(HWND window) {
    PadState pad;
    if (!ReadPad(pad)) return;
    const bool confirmNow = g_picker.confirmIsB ? pad.b : pad.a;
    const bool cancelNow = g_picker.confirmIsB ? pad.a : pad.b;
    const bool confirmPressed = confirmNow && !g_picker.prevConfirm;
    const bool cancelPressed = cancelNow && !g_picker.prevCancel;
    g_picker.prevConfirm = confirmNow;
    g_picker.prevCancel = cancelNow;

    const int dir = pad.up == pad.down ? 0 : (pad.up ? -1 : 1);
    const ULONGLONG now = GetTickCount64();
    if (dir != g_picker.navDir) {
        g_picker.navDir = dir;
        g_picker.navNext = now + kRepeatDelayMilliseconds;
        if (dir != 0) MoveFocus(window, dir);
    } else if (dir != 0 && now >= g_picker.navNext) {
        g_picker.navNext = now + kRepeatIntervalMilliseconds;
        MoveFocus(window, dir);
    }

    if (confirmPressed) Finish(g_picker.focus == kCancelFocus ? 0 : g_picker.focus + 1);
    else if (cancelPressed) Finish(0);
}

LRESULT CALLBACK PickerProcedure(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(window, &paint);
        RECT client{};
        GetClientRect(window, &client);
        Paint(dc, client);
        EndPaint(window, &paint);
        return 0;
    }
    case WM_MOUSEMOVE: {
        const int hit = HitTest(static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)));
        if (hit >= 0 && hit != g_picker.focus) {
            g_picker.focus = hit;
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
        if (wParam == VK_ESCAPE) {
            Finish(0);
        } else if (wParam >= '1' && wParam < '1' + kSaveSlotCount) {
            Finish(static_cast<int>(wParam - '0'));
        } else if (wParam >= VK_NUMPAD1 && wParam < VK_NUMPAD1 + kSaveSlotCount) {
            Finish(static_cast<int>(wParam - VK_NUMPAD0));
        } else if (wParam == VK_UP || wParam == VK_DOWN) {
            MoveFocus(window, wParam == VK_DOWN ? 1 : -1);
        } else if (wParam == VK_RETURN || wParam == VK_SPACE) {
            Finish(g_picker.focus == kCancelFocus ? 0 : g_picker.focus + 1);
        }
        return 0;
    case WM_TIMER:
        if (wParam == kTimerPad) {
            if (!g_picker.done) PollPad(window);
            return 0;
        }
        if (wParam == kTimerWatch && g_picker.stillWanted != nullptr && !(*g_picker.stillWanted)()) {
            g_picker.withdrawn = true;
            Finish(0);
        }
        return 0;
    case WM_CLOSE:
        Finish(0);
        return 0;
    case WM_DESTROY:
        KillTimer(window, kTimerWatch);
        KillTimer(window, kTimerPad);
        g_picker.done = true;
        return 0;
    default:
        break;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

}  // namespace

SlotChoice PickSaveSlot(const std::wstring& installDirectory, int activeSlot, const std::function<bool()>& stillWanted, bool useXInput, int confirmButton) {
    HINSTANCE instance = GetModuleHandleW(nullptr);
    static bool registered = false;
    if (!registered) {
        WNDCLASSW windowClass{};
        windowClass.lpfnWndProc = PickerProcedure;
        windowClass.hInstance = instance;
        windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        windowClass.lpszClassName = kClassName;
        RegisterClassW(&windowClass);
        registered = true;
    }
    g_picker = Picker{};
    g_picker.active = activeSlot >= 1 && activeSlot <= kSaveSlotCount ? activeSlot : 1;
    g_picker.focus = g_picker.active - 1;
    g_picker.stillWanted = &stillWanted;
    g_picker.useXInput = useXInput;
    g_picker.confirmIsB = confirmButton == 0;
    for (int k = 0; k < kSaveSlotCount; ++k) g_picker.status[k] = DescribeSlot(fs::path(installDirectory) / L"savedata" / (L"slot_" + std::to_wstring(k + 1)));

    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    const DWORD extended = WS_EX_TOPMOST | WS_EX_DLGMODALFRAME;
    RECT frame{0, 0, ui::S(kClientWidth), ui::S(kClientHeight)};
    AdjustWindowRectEx(&frame, style, FALSE, extended);
    const int width = frame.right - frame.left;
    const int height = frame.bottom - frame.top;
    MONITORINFO monitor{};
    monitor.cbSize = sizeof monitor;
    GetMonitorInfoW(MonitorFromWindow(GetForegroundWindow(), MONITOR_DEFAULTTOPRIMARY), &monitor);
    const int x = monitor.rcWork.left + (monitor.rcWork.right - monitor.rcWork.left - width) / 2;
    const int y = monitor.rcWork.top + (monitor.rcWork.bottom - monitor.rcWork.top - height) / 2;
    g_picker.window = CreateWindowExW(extended, kClassName, loc::Tr(L"Save Manager"), style, x, y, width, height, nullptr, nullptr, instance, nullptr);
    if (g_picker.window == nullptr) return SlotChoice{0, true};
    ui::StyleWindow(g_picker.window);
    ShowWindow(g_picker.window, SW_SHOW);
    SetWindowPos(g_picker.window, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
    SetForegroundWindow(g_picker.window);
    SetFocus(g_picker.window);
    SetTimer(g_picker.window, kTimerWatch, 100, nullptr);
    if (g_picker.useXInput) {
        ArmPad();
        SetTimer(g_picker.window, kTimerPad, kPadPollMilliseconds, nullptr);
    }

    MSG message{};
    while (!g_picker.done) {
        const BOOL got = GetMessageW(&message, nullptr, 0, 0);
        if (got <= 0) {
            if (got == 0) PostQuitMessage(static_cast<int>(message.wParam));
            break;
        }
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    if (IsWindow(g_picker.window)) DestroyWindow(g_picker.window);
    return SlotChoice{g_picker.result, g_picker.withdrawn};
}

}  // namespace launcher
