#include <common/OrbisHle.hpp>
#include <windows.h>
#include <xinput.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "PadKeyNames.hpp"

namespace {

using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;
using s32 = std::int32_t;

constexpr s32 kHandle = 1;
constexpr s32 kErrorInvalidArg = static_cast<s32>(0x80920001);
constexpr s32 kErrorInvalidHandle = static_cast<s32>(0x80920003);

struct AnalogStick {
    u8 x;
    u8 y;
};

struct AnalogButtons {
    u8 l2;
    u8 r2;
    u8 padding[2];
};

struct Quaternion {
    float x, y, z, w;
};

struct Vector3 {
    float x, y, z;
};

struct Touch {
    u16 x;
    u16 y;
    u8 id;
    u8 reserve[3];
};

struct TouchData {
    u8 touchNum;
    u8 reserve[3];
    u32 timeSinceTouchHeldDown;
    Touch touch[2];
};

struct ExtensionUnitData {
    u32 extensionUnitId;
    u8 reserve[1];
    u8 dataLength;
    u8 data[10];
};

struct PadData {
    u32 buttons;
    AnalogStick leftStick;
    AnalogStick rightStick;
    AnalogButtons analogButtons;
    Quaternion orientation;
    Vector3 acceleration;
    Vector3 angularVelocity;
    TouchData touchData;
    bool connected;
    u64 timestamp;
    ExtensionUnitData extensionUnitData;
    u8 connectedCount;
    u8 reserve[2];
    u8 deviceUniqueDataLen;
    u8 deviceUniqueData[12];
};

struct ControllerInformation {
    float pixelDensity;
    struct {
        u16 x;
        u16 y;
    } resolution;
    u8 deadZoneLeft;
    u8 deadZoneRight;
    u8 connectionType;
    u8 connectedCount;
    bool connected;
    u32 deviceClass;
    u8 reserve[8];
};

enum Button : u32 {
    kL3 = 0x2,
    kR3 = 0x4,
    kOptions = 0x8,
    kUp = 0x10,
    kRight = 0x20,
    kDown = 0x40,
    kLeft = 0x80,
    kL2 = 0x100,
    kR2 = 0x200,
    kL1 = 0x400,
    kR1 = 0x800,
    kTriangle = 0x1000,
    kCircle = 0x2000,
    kCross = 0x4000,
    kSquare = 0x8000,
    kTouchPad = 0x100000,
};

bool open = false;

struct Mapping {
    std::array<int, 25> keys{};
    bool xinput = true;
    bool loaded = false;
};

Mapping mapping;
bool xinputConnected = false;
std::chrono::steady_clock::time_point xinputChecked{};

std::string ExecutableDirectory() {
    char buffer[MAX_PATH];
    const DWORD length = GetModuleFileNameA(nullptr, buffer, MAX_PATH);
    std::string path(buffer, length);
    const std::size_t slash = path.find_last_of("\\/");
    return slash == std::string::npos ? std::string(".") : path.substr(0, slash);
}

// Creates every missing directory in the path of a file (the file itself is not touched).
void CreateParentDirectories(const std::string& filePath) {
    for (std::size_t i = 1; i < filePath.size(); ++i) {
        if (filePath[i] != '\\' && filePath[i] != '/') continue;
        if (filePath[i - 1] == ':') continue;  // skip the drive root, e.g. C:
        CreateDirectoryA(filePath.substr(0, i).c_str(), nullptr);  // fails harmlessly if it already exists
    }
}

// Writes a pad.ini holding the default mapping. Returns false if the file could not be created.
bool CreateDefaultConfig(const std::string& path, const anyps4::PadBinding* bindings, std::size_t count) {
    CreateParentDirectories(path);
    std::ofstream file(path, std::ios::out | std::ios::trunc);
    if (!file) return false;
    file << "[pad]\n";
    file << "xinput=1\n";
    for (std::size_t k = 0; k < count && k < mapping.keys.size(); ++k) {
        file << bindings[k].setting << "=" << anyps4::PadKeyName_(bindings[k].defaultKey) << "\n";
    }
    file.flush();
    return static_cast<bool>(file);
}

void LoadMapping() {
    if (mapping.loaded) return;
    mapping.loaded = true;
    std::size_t count = 0;
    const anyps4::PadBinding* bindings = anyps4::PadBindings(count);
    for (std::size_t k = 0; k < count && k < mapping.keys.size(); ++k) mapping.keys[k] = bindings[k].defaultKey;
    const char* configured = std::getenv("ORBIS_PAD_CONFIG");
    const std::string path = configured != nullptr ? std::string(configured) : ExecutableDirectory() + "\\anyps4\\pad.ini";
    if (GetFileAttributesA(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        if (CreateDefaultConfig(path, bindings, count)) {
            ORBIS_LOG_STDERR("[Pad] no %s: created it with the default mapping\n", path.c_str());
        } else {
            ORBIS_LOG_STDERR("[Pad] no %s and it could not be created: default keyboard mapping, XInput on\n", path.c_str());
            return;
        }
    }
    char value[64];
    for (std::size_t k = 0; k < count && k < mapping.keys.size(); ++k) {
        GetPrivateProfileStringA("pad", bindings[k].setting, "", value, sizeof value, path.c_str());
        if (value[0] != '\0') mapping.keys[k] = anyps4::PadKeyFromName(value);
    }
    mapping.xinput = GetPrivateProfileIntA("pad", "xinput", 1, path.c_str()) != 0;
    std::string summary;
    for (std::size_t k = 0; k < count && k < mapping.keys.size(); ++k) summary += std::string(k == 0 ? "" : ", ") + bindings[k].setting + "=" + anyps4::PadKeyName_(mapping.keys[k]);
    ORBIS_LOG_STDERR("[Pad] mapping from %s: %s; XInput %s\n", path.c_str(), summary.c_str(), mapping.xinput ? "on" : "off");
}

constexpr u16 kTouchpadLeftX = 480;
constexpr u16 kTouchpadRightX = 1440;
constexpr u16 kTouchpadButtonY = 470;
constexpr u16 kTouchpadMovementX = 2;

bool ReadXInput(PadData* data, u32& buttons, u16& touchpadX) {
    if (!mapping.xinput) return false;
    const auto now = std::chrono::steady_clock::now();
    if (!xinputConnected && now - xinputChecked < std::chrono::seconds(2)) return false;
    XINPUT_STATE state{};
    const DWORD result = XInputGetState(0, &state);
    xinputChecked = now;
    const bool connected = result == ERROR_SUCCESS;
    if (connected != xinputConnected) {
        ORBIS_LOG_STDERR("[Pad] XInput gamepad %s\n", connected ? "connected" : "disconnected");
        xinputConnected = connected;
    }
    if (!connected) return false;
    const WORD w = state.Gamepad.wButtons;
    if (w & XINPUT_GAMEPAD_A) buttons |= kCross;
    if (w & XINPUT_GAMEPAD_B) buttons |= kCircle;
    if (w & XINPUT_GAMEPAD_X) buttons |= kSquare;
    if (w & XINPUT_GAMEPAD_Y) buttons |= kTriangle;
    if (w & XINPUT_GAMEPAD_DPAD_UP) buttons |= kUp;
    if (w & XINPUT_GAMEPAD_DPAD_DOWN) buttons |= kDown;
    if (w & XINPUT_GAMEPAD_DPAD_LEFT) buttons |= kLeft;
    if (w & XINPUT_GAMEPAD_DPAD_RIGHT) buttons |= kRight;
    if (w & XINPUT_GAMEPAD_LEFT_SHOULDER) buttons |= kL1;
    if (w & XINPUT_GAMEPAD_RIGHT_SHOULDER) buttons |= kR1;
    if (w & XINPUT_GAMEPAD_LEFT_THUMB) buttons |= kL3;
    if (w & XINPUT_GAMEPAD_RIGHT_THUMB) buttons |= kR3;
    if (w & XINPUT_GAMEPAD_START) buttons |= kOptions;
    if (w & XINPUT_GAMEPAD_BACK) {
        buttons |= kTouchPad;
        touchpadX = (w & XINPUT_GAMEPAD_B)
            ? kTouchpadRightX
            : kTouchpadLeftX;
    }
    if (state.Gamepad.bLeftTrigger > 30) buttons |= kL2;
    if (state.Gamepad.bRightTrigger > 30) buttons |= kR2;
    auto axis = [](SHORT value) {
        if (value > -7849 && value < 7849) return static_cast<u8>(128);
        const int scaled = (static_cast<int>(value) + 32768) * 255 / 65535;
        return static_cast<u8>(std::clamp(scaled, 0, 255));
    };
    data->leftStick = {axis(state.Gamepad.sThumbLX), static_cast<u8>(255 - axis(state.Gamepad.sThumbLY))};
    data->rightStick = {axis(state.Gamepad.sThumbRX), static_cast<u8>(255 - axis(state.Gamepad.sThumbRY))};
    data->analogButtons.l2 = state.Gamepad.bLeftTrigger;
    data->analogButtons.r2 = state.Gamepad.bRightTrigger;
    return true;
}

struct ScriptedPress {
    std::uint64_t startMs;
    u32 buttons;
    std::uint64_t durationMs;
    int lx = -1;
    int ly = -1;
    int rx = -1;
    int ry = -1;
};

struct ScriptedState {
    u32 buttons = 0;
    int lx = -1;
    int ly = -1;
    int rx = -1;
    int ry = -1;
};

std::vector<ScriptedPress> script;
bool scriptLoaded = false;
std::chrono::steady_clock::time_point firstRead{};
std::uint64_t readCount = 0;

// XInput Back alone selects X=480; B + Back selects X=1440.
// The first report establishes contact; the next moves the finger by two pixels
// while pressing the touchpad button. This small movement is required by the game
// to recognize the emulated press. The button is released before contact ends.
// Touch IDs remain stable for the entire contact and wrap from 127 to 1.

enum class TouchpadPhase : u8 {
    Idle,
    ContactPriming,
    ButtonDown,
    ReleaseAfterShortTap,
    ReleasePending,
};
TouchpadPhase touchpadPhase = TouchpadPhase::Idle;
u8 nextTouchId = 1;
u8 touchpadButtonTouchId = 0;
u16 touchpadButtonTouchX = 0;
u16 touchpadButtonTouchY = 0;
std::chrono::steady_clock::time_point touchpadButtonTouchStart{};

void LoadScript() {
    if (scriptLoaded) return;
    scriptLoaded = true;
    const char* path = std::getenv("ORBIS_PAD_SCRIPT");
    if (path == nullptr) return;
    std::ifstream file(path);
    std::string line;
    while (std::getline(file, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::uint64_t start = 0, duration = 0;
        char buttons[32] = {};
        int lx = -1, ly = -1, rx = -1, ry = -1;
        const int fields = std::sscanf(line.c_str(), "%llu %31s %llu %d %d %d %d", &start, buttons, &duration, &lx, &ly, &rx, &ry);
        if (fields < 3) continue;
        script.push_back({start, static_cast<u32>(std::strtoul(buttons, nullptr, 0)), duration, lx, ly, rx, ry});
    }
    ORBIS_LOG_STDERR("[Pad] scripted input: %zu presses from %s\n", script.size(), path);
}

ScriptedState Scripted(std::uint64_t elapsedMs) {
    ScriptedState state;
    for (const auto& press : script) {
        if (elapsedMs >= press.startMs && elapsedMs < press.startMs + press.durationMs) {
            state.buttons |= press.buttons;
            if (press.lx >= 0) state.lx = press.lx;
            if (press.ly >= 0) state.ly = press.ly;
            if (press.rx >= 0) state.rx = press.rx;
            if (press.ry >= 0) state.ry = press.ry;
        }
    }
    return state;
}

void Trace(const char* function, const char* nid) {
    static std::uint64_t calls = 0;
    OrbisHleTrace("libScePad.prx", function, nid, ++calls, __builtin_return_address(0));
}

bool GameWindowFocused() {
    const HWND foreground = GetForegroundWindow();
    if (foreground == nullptr) return false;
    DWORD process = 0;
    GetWindowThreadProcessId(foreground, &process);
    return process == GetCurrentProcessId();
}

bool Down(int key) {
    static bool focused = false;
    static std::uint64_t checks = 0;
    if (checks++ % 64 == 0) focused = GameWindowFocused();
    return focused && (GetAsyncKeyState(key) & 0x8000) != 0;
}

u8 Axis(int negative, int positive) {
    if (Down(negative) && !Down(positive)) return 0;
    if (Down(positive) && !Down(negative)) return 255;
    return 128;
}

int Key(std::size_t binding) {
    return mapping.keys[binding];
}

// Points at the exit dialog flag (0 closed, 1 open, 2 closed but buttons still to be released) exported by libSceVideoOut.prx. Resolved once, on the first read; if the module or
// the export is missing it points at a flag that stays 0, so a read never costs more than one load and one branch.
volatile LONG* exitDialogFlag = nullptr;

volatile LONG* ResolveExitDialogFlag() {
    static volatile LONG never = 0;
    using FlagFunction = volatile LONG* (*)();
    HMODULE videoOut = GetModuleHandleW(L"libSceVideoOut.prx");
    if (videoOut == nullptr) {
        videoOut = GetModuleHandleW(L"libSceVideoOut.dll");
    }
    if (videoOut != nullptr) {
        const auto function = reinterpret_cast<FlagFunction>(reinterpret_cast<void*>(GetProcAddress(videoOut, "OrbisVideoOutExitDialogFlag")));
        if (function != nullptr) return function();
    }
    return &never;
}

}  // namespace

extern "C" {

ORBIS_SYSV_ABI s32 orbis_scePadInit() {
    Trace("scePadInit", "hv1luiJrqQM");
    return 0;
}

ORBIS_SYSV_ABI s32 orbis_scePadOpen(s32 userId, s32 type, s32 index, const void*) {
    Trace("scePadOpen", "xk0AcarP3V4");
    if (type != 0 && type != 1) return kErrorInvalidArg;
    ORBIS_LOG_STDERR("[Pad] scePadOpen(user %d, type %d, index %d) -> handle %d\n", userId, type, index, kHandle);
    LoadMapping();
    open = true;
    return kHandle;
}

ORBIS_SYSV_ABI s32 orbis_scePadClose(s32 handle) {
    Trace("scePadClose", "6ncge5+l5Qs");
    if (handle != kHandle) return kErrorInvalidHandle;
    open = false;
    return 0;
}

ORBIS_SYSV_ABI s32 orbis_scePadReadState(s32 handle, PadData* data) {
    Trace("scePadReadState", "YndgXqQVV7c");
    if (handle != kHandle) return kErrorInvalidHandle;
    if (data == nullptr) return kErrorInvalidArg;
    std::memset(data, 0, sizeof *data);
    if (exitDialogFlag == nullptr) exitDialogFlag = ResolveExitDialogFlag();
    const auto now = std::chrono::steady_clock::now();
    u32 buttons = 0;
    u16 requestedTouchpadX = kTouchpadLeftX;
    const LONG exitDialog = *exitDialogFlag;
    if (exitDialog == 1) {
        // The exit confirmation dialog is on screen: report a pad with nothing pressed (and skip reading the keyboard, XInput and the
        // script altogether). The memset above already gives l2 = r2 = 0, no touch contact and buttons = 0.
        data->leftStick = {128, 128};
        data->rightStick = {128, 128};
    } else {
        LoadMapping();
        if (Down(Key(0))) buttons |= kCross;
        if (Down(Key(1))) buttons |= kCircle;
        if (Down(Key(2))) buttons |= kSquare;
        if (Down(Key(3))) buttons |= kTriangle;
        if (Down(Key(4))) buttons |= kUp;
        if (Down(Key(5))) buttons |= kDown;
        if (Down(Key(6))) buttons |= kLeft;
        if (Down(Key(7))) buttons |= kRight;
        if (Down(Key(8))) buttons |= kL1;
        if (Down(Key(9))) buttons |= kR1;
        if (Down(Key(10))) buttons |= kL2;
        if (Down(Key(11))) buttons |= kR2;
        if (Down(Key(12))) buttons |= kL3;
        if (Down(Key(13))) buttons |= kR3;
        if (Down(Key(14))) buttons |= kOptions;
        const bool touchpadLeftKeyDown = Down(Key(15));
        const bool touchpadRightKeyDown = Down(Key(24));
        if (touchpadLeftKeyDown || touchpadRightKeyDown) buttons |= kTouchPad;
        requestedTouchpadX = touchpadRightKeyDown && !touchpadLeftKeyDown
            ? kTouchpadRightX
            : kTouchpadLeftX;
        data->leftStick = {Axis(Key(18), Key(19)), Axis(Key(16), Key(17))};
        data->rightStick = {Axis(Key(22), Key(23)), Axis(Key(20), Key(21))};
        data->analogButtons.l2 = Down(Key(10)) ? 255 : 0;
        data->analogButtons.r2 = Down(Key(11)) ? 255 : 0;
        ReadXInput(data, buttons, requestedTouchpadX);
        LoadScript();
        static const bool scriptOnly = std::getenv("ORBIS_PAD_SCRIPT_ONLY") != nullptr;
        if (scriptOnly && !script.empty()) {
            buttons = 0;
            data->leftStick = {128, 128};
            data->rightStick = {128, 128};
            data->analogButtons.l2 = 0;
            data->analogButtons.r2 = 0;
        }
        if (readCount++ == 0) firstRead = now;
        const auto elapsedMs = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(now - firstRead).count());
        const ScriptedState scripted = Scripted(elapsedMs);
        buttons |= scripted.buttons;
        if (scripted.lx >= 0) data->leftStick.x = static_cast<u8>(scripted.lx);
        if (scripted.ly >= 0) data->leftStick.y = static_cast<u8>(scripted.ly);
        if (scripted.rx >= 0) data->rightStick.x = static_cast<u8>(scripted.rx);
        if (scripted.ry >= 0) data->rightStick.y = static_cast<u8>(scripted.ry);
        if (exitDialog == 2) {
            // The dialog has just closed. The button that closed it is usually still held and must not reach the game as a new press:
            // keep reporting nothing pressed until all buttons are up, then go back to normal.
            if (buttons == 0) {
                InterlockedCompareExchange(exitDialogFlag, 0, 2);  // not 0 blindly: a new dialog may have set 1 meanwhile
            } else {
                buttons = 0;
                data->leftStick = {128, 128};
                data->rightStick = {128, 128};
                data->analogButtons.l2 = 0;
                data->analogButtons.r2 = 0;
            }
        }
    }
    const bool touchpadButtonDown = (buttons & kTouchPad) != 0;
    bool reportTouchpadButtonDown = false;
    bool touchContactActive = touchpadPhase != TouchpadPhase::Idle;

    switch (touchpadPhase) {
    case TouchpadPhase::Idle:
        if (touchpadButtonDown) {
            touchpadPhase = TouchpadPhase::ContactPriming;
            touchpadButtonTouchId = nextTouchId;
            nextTouchId = nextTouchId == 127 ? 1 : static_cast<u8>(nextTouchId + 1);
            touchpadButtonTouchX = requestedTouchpadX;
            touchpadButtonTouchY = kTouchpadButtonY;
            touchpadButtonTouchStart = now;
            touchContactActive = true;
        }
        break;

    case TouchpadPhase::ContactPriming:
        if (touchpadButtonDown) {
            // The previous read exposed the contact. Move it slightly as the
            // touchpad button is pressed so the game recognizes the gesture.
            touchpadButtonTouchX = static_cast<u16>(touchpadButtonTouchX + kTouchpadMovementX);
            touchpadPhase = TouchpadPhase::ButtonDown;
            reportTouchpadButtonDown = true;
        } else {
            // A very short physical tap may end before the next read. It has
            // nevertheless had one contact-only report, so emit one click
            // report now rather than dropping the tap entirely.
            touchpadButtonTouchX = static_cast<u16>(touchpadButtonTouchX + kTouchpadMovementX);
            touchpadPhase = TouchpadPhase::ReleaseAfterShortTap;
            reportTouchpadButtonDown = true;
        }
        break;

    case TouchpadPhase::ButtonDown:
        if (touchpadButtonDown) {
            reportTouchpadButtonDown = true;
        } else {
            // Clear the button first; keep the finger down for this report.
            touchpadPhase = TouchpadPhase::ReleasePending;
        }
        break;

    case TouchpadPhase::ReleaseAfterShortTap:
        // The short-tap click was reported on the preceding read. Clear its
        // button bit now, while retaining the contact for the release report.
        touchpadPhase = TouchpadPhase::ReleasePending;
        break;

    case TouchpadPhase::ReleasePending:
        if (touchpadButtonDown) {
            // A new press arrived while the previous contact was being lifted.
            // Start a fresh contact and prime it before reporting its click.
            touchpadPhase = TouchpadPhase::ContactPriming;
            touchpadButtonTouchId = nextTouchId;
            nextTouchId = nextTouchId == 127 ? 1 : static_cast<u8>(nextTouchId + 1);
            touchpadButtonTouchX = requestedTouchpadX;
            touchpadButtonTouchY = kTouchpadButtonY;
            touchpadButtonTouchStart = now;
            touchContactActive = true;
        } else {
            touchpadPhase = TouchpadPhase::Idle;
            touchContactActive = false;
        }
        break;
    }

    // The guest sees the touchpad button only after a contact-only report.
    // Other button bits are passed through unchanged.
    if (reportTouchpadButtonDown) buttons |= kTouchPad;
    else buttons &= ~kTouchPad;

    data->buttons = buttons;

    // Keep the last contact's coordinates and ID in the report after release;
    // touchNum determines whether the contact is currently active.
    data->touchData.touchNum = touchContactActive ? 1 : 0;
    data->touchData.touch[0].x = touchpadButtonTouchX;
    data->touchData.touch[0].y = touchpadButtonTouchY;
    data->touchData.touch[0].id = touchpadButtonTouchId;
    if (touchContactActive) {
        // sceKernelGetProcessTime() used by the original implementation is
        // expressed in microseconds; use the same unit here.
        const auto heldUs = std::chrono::duration_cast<std::chrono::microseconds>(
            now - touchpadButtonTouchStart).count();
        data->touchData.timeSinceTouchHeldDown = static_cast<u32>(
            std::clamp<std::int64_t>(heldUs, 0, UINT32_MAX));
    } else {
        data->touchData.timeSinceTouchHeldDown = 0;
    }

    data->orientation = {0.0f, 0.0f, 0.0f, 1.0f};
    data->acceleration = {0.0f, 1.0f, 0.0f};
    data->connected = true;
    data->timestamp = static_cast<u64>(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
    data->connectedCount = 1;
    return 0;
}

ORBIS_SYSV_ABI s32 orbis_scePadGetControllerInformation(s32 handle, ControllerInformation* info) {
    Trace("scePadGetControllerInformation", "gjP9-KQzoUk");
    if (handle != kHandle) return kErrorInvalidHandle;
    if (info == nullptr) return kErrorInvalidArg;
    std::memset(info, 0, sizeof *info);
    info->pixelDensity = 1.0f;
    info->resolution.x = 1920;
    info->resolution.y = 942;
    info->deadZoneLeft = 13;
    info->deadZoneRight = 13;
    info->connectionType = 0;
    info->connectedCount = 1;
    info->connected = true;
    info->deviceClass = 0;
    return 0;
}

ORBIS_SYSV_ABI s32 orbis_scePadSetLightBar(s32 handle, const void*) {
    Trace("scePadSetLightBar", "RR4novUEENY");
    return handle == kHandle ? 0 : kErrorInvalidHandle;
}

ORBIS_SYSV_ABI s32 orbis_scePadSetMotionSensorState(s32 handle, bool) {
    Trace("scePadSetMotionSensorState", "clVvL4ZDntw");
    return handle == kHandle ? 0 : kErrorInvalidHandle;
}

ORBIS_SYSV_ABI s32 orbis_scePadSetVibration(s32 handle, const void*) {
    Trace("scePadSetVibration", "yFVnOdGxvZY");
    return handle == kHandle ? 0 : kErrorInvalidHandle;
}

ORBIS_SYSV_ABI s32 orbis_scePadResetOrientation(s32 handle) {
    Trace("scePadResetOrientation", "rIZnR6eSpvk");
    return handle == kHandle ? 0 : kErrorInvalidHandle;
}

}
