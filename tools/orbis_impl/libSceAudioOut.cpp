// libSceAudioOut over SDL3.
//
// The port bookkeeping follows the console's libSceAudioOut (handles, validation order, error codes, what a port state
// reports); the output goes to SDL3.dll, which is loaded at run time: next to the executable, or next to this library.
// Every mixed port owns an SDL audio stream on the default playback device and a thread that converts the guest buffer,
// paces the output and queues it. A 7.1 buffer is folded down to a stereo or a 5.1 device with the console's
// coefficients. Without SDL3.dll the ports still run, paced, and are silent.
#include <common/OrbisHle.hpp>
#include <windows.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "../../3rdparty/shadps4-ngs2/shims/AnyPS4LiveAudio.hpp"

namespace {

using s16 = std::int16_t;
using s32 = std::int32_t;
using s64 = std::int64_t;

using u8  = std::uint8_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;

// ---- error codes -------------------------------------------------------------------------------------------------
constexpr s32 kErrorNotOpened = static_cast<s32>(0x80260001);
constexpr s32 kErrorBusy = static_cast<s32>(0x80260002);
constexpr s32 kErrorInvalidPort = static_cast<s32>(0x80260003);
constexpr s32 kErrorInvalidPointer = static_cast<s32>(0x80260004);
constexpr s32 kErrorPortFull = static_cast<s32>(0x80260005);
constexpr s32 kErrorInvalidSize = static_cast<s32>(0x80260006);
constexpr s32 kErrorInvalidFormat = static_cast<s32>(0x80260007);
constexpr s32 kErrorInvalidSampleFreq = static_cast<s32>(0x80260008);
constexpr s32 kErrorInvalidPortType = static_cast<s32>(0x8026000a);
constexpr s32 kErrorAlreadyInit = static_cast<s32>(0x8026000e);
constexpr s32 kErrorNotInit = static_cast<s32>(0x8026000f);
constexpr s32 kErrorInvalidMixLevel = static_cast<s32>(0x80260014);

// ---- handles and port types --------------------------------------------------------------------------------------
// A handle is 0x20000000 | type << 16 | port index; there are 26 port records.
constexpr u32 kHandleTag = 0x20000000;
constexpr u32 kHandleTagMask = 0x3f000000;
constexpr u32 kMaxPortIndex = 0x19;
constexpr u32 kPortSlots = kMaxPortIndex + 1;
constexpr u32 kMaxOutputs = 0x19;  // ports in one sceAudioOutOutputs call

constexpr u32 kTypeMain = 0;
constexpr u32 kTypeBgm = 1;
constexpr u32 kTypeVoice = 2;
constexpr u32 kTypePersonal = 3;
constexpr u32 kTypePadSpk = 4;
constexpr u32 kTypeAux = 0xe;
constexpr u32 kTypeSpecial = 0x7d;
constexpr u32 kTypeAudio3d = 0x7e;
constexpr u32 kTypeSpecialAux = 0x7f;

constexpr u32 kSampleRate = 48000;
constexpr s32 kMixLevelPadSpkDefault = 0x2d6a;  // 0 dB of the pad speaker mix level
constexpr s32 kMixLevelPadSpkMax = 0x8000;
constexpr s32 kVolumeMax = 0x8000;

u32 MakeHandle(u32 type, u32 index) {
    return (type << 16) | index | kHandleTag;
}

bool SplitHandle(u32 handle, u32& type, u32& index) {
    if ((handle & kHandleTagMask) != kHandleTag) return false;
    index = handle & 0xff;
    if (index > kMaxPortIndex) return false;
    type = (handle >> 16) & 0xff;
    return true;
}

// Port records per type: main 0-7, bgm 8, voice 9-12, personal 13-16, pad speaker 17-20, aux 22, special 23.
bool SlotsFor(u32 type, u32& first, u32& count) {
    switch (type) {
    case kTypeMain: first = 0; count = 8; return true;
    case kTypeBgm: first = 8; count = 1; return true;
    case kTypeVoice: first = 9; count = 4; return true;
    case kTypePersonal: first = 13; count = 4; return true;
    case kTypePadSpk: first = 17; count = 4; return true;
    case kTypeAux: first = 22; count = 1; return true;
    case kTypeSpecialAux: first = 23; count = 1; return true;
    default: return false;
    }
}

// The types sceAudioOutGetPortState accepts.
bool StateTypeKnown(u32 type) {
    return type <= kTypePadSpk || type == kTypeAux || type == kTypeSpecialAux || type == kTypeSpecial;
}

// Only these reach the speakers; the pad speaker and the rest are paced sinks.
bool MixedType(u32 type) {
    return type == kTypeMain || type == kTypeBgm || type == kTypeVoice || type == kTypePersonal;
}

// ---- sample formats ------------------------------------------------------------------------------------------------
struct Format {
    u32 channels = 0;
    bool isFloat = false;
    bool isStd = false;  // the standard 8 channel layout swaps the back and side pairs
    u32 bytesPerFrame = 0;
};

bool DecodeFormat(u32 code, Format& format) {
    switch (code) {
    case 0: format = {1, false, false, 2}; return true;   // S16 mono
    case 1: format = {2, false, false, 4}; return true;   // S16 stereo
    case 2: format = {8, false, false, 16}; return true;  // S16 8ch
    case 3: format = {1, true, false, 4}; return true;    // float mono
    case 4: format = {2, true, false, 8}; return true;    // float stereo
    case 5: format = {8, true, false, 32}; return true;   // float 8ch
    case 6: format = {8, false, true, 16}; return true;   // S16 8ch std
    case 7: format = {8, true, true, 32}; return true;    // float 8ch std
    default: return false;
    }
}

// What a port of this type may carry: voice, personal and aux ports are mono or stereo, the pad speaker is mono.
bool FormatAllowed(u32 type, u32 code) {
    switch (type) {
    case kTypeVoice:
    case kTypePersonal:
    case kTypeAux: return code == 0 || code == 1 || code == 3 || code == 4;
    case kTypePadSpk: return code == 0 || code == 3;
    default: return true;
    }
}

// ---- SDL3, loaded at run time -------------------------------------------------------------------------------------
struct SdlSpec {
    u32 format;
    int channels;
    int freq;
};
struct SdlStream;

constexpr u32 kSdlInitAudio = 0x00000010u;
constexpr u32 kSdlAudioF32 = 0x8120u;  // SDL_AUDIO_F32 (little endian)
constexpr u32 kSdlDefaultPlayback = 0xFFFFFFFFu;

struct SdlApi {
    HMODULE module = nullptr;
    bool (*InitSubSystem)(u32) = nullptr;
    const char* (*GetError)() = nullptr;
    SdlStream* (*OpenAudioDeviceStream)(u32, const SdlSpec*, void*, void*) = nullptr;
    u32 (*GetAudioStreamDevice)(SdlStream*) = nullptr;
    bool (*GetAudioDeviceFormat)(u32, SdlSpec*, int*) = nullptr;
    bool (*SetAudioStreamGain)(SdlStream*, float) = nullptr;
    bool (*SetAudioStreamInputChannelMap)(SdlStream*, const int*, int) = nullptr;  // optional
    bool (*ResumeAudioStreamDevice)(SdlStream*) = nullptr;
    bool (*PutAudioStreamData)(SdlStream*, const void*, int) = nullptr;
    int (*GetAudioStreamQueued)(SdlStream*) = nullptr;
    bool (*ClearAudioStream)(SdlStream*) = nullptr;
    void (*DestroyAudioStream)(SdlStream*) = nullptr;
};

template <typename T>
bool Bind(HMODULE module, const char* name, T& slot) {
    slot = reinterpret_cast<T>(reinterpret_cast<void*>(GetProcAddress(module, name)));
    return slot != nullptr;
}

HMODULE LoadSdlLibrary() {
    HMODULE module = LoadLibraryW(L"SDL3.dll");
    if (module != nullptr) return module;
    // Next to this library (libs\), when it is not beside the executable.
    HMODULE self = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&LoadSdlLibrary), &self))
        return nullptr;
    wchar_t path[MAX_PATH];
    const DWORD length = GetModuleFileNameW(self, path, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) return nullptr;
    std::wstring beside(path, length);
    const std::size_t slash = beside.find_last_of(L"\\/");
    if (slash == std::wstring::npos) return nullptr;
    beside.resize(slash + 1);
    beside += L"SDL3.dll";
    return LoadLibraryW(beside.c_str());
}

bool LoadSdl(SdlApi& api) {
    HMODULE module = LoadSdlLibrary();
    if (module == nullptr) return false;
    api.module = module;
    const bool required =
        Bind(module, "SDL_InitSubSystem", api.InitSubSystem) && Bind(module, "SDL_GetError", api.GetError) &&
        Bind(module, "SDL_OpenAudioDeviceStream", api.OpenAudioDeviceStream) &&
        Bind(module, "SDL_GetAudioStreamDevice", api.GetAudioStreamDevice) &&
        Bind(module, "SDL_GetAudioDeviceFormat", api.GetAudioDeviceFormat) &&
        Bind(module, "SDL_SetAudioStreamGain", api.SetAudioStreamGain) &&
        Bind(module, "SDL_ResumeAudioStreamDevice", api.ResumeAudioStreamDevice) &&
        Bind(module, "SDL_PutAudioStreamData", api.PutAudioStreamData) &&
        Bind(module, "SDL_GetAudioStreamQueued", api.GetAudioStreamQueued) &&
        Bind(module, "SDL_ClearAudioStream", api.ClearAudioStream) &&
        Bind(module, "SDL_DestroyAudioStream", api.DestroyAudioStream);
    Bind(module, "SDL_SetAudioStreamInputChannelMap", api.SetAudioStreamInputChannelMap);
    return required;
}

// ---- time ----------------------------------------------------------------------------------------------------------
u64 NowMicroseconds() {
    return static_cast<u64>(
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

constexpr u64 kVolumeCheckIntervalUs = 50000;
constexpr u64 kMinSleepThresholdUs = 10;
constexpr u64 kTimingResyncThresholdUs = 100000;  // resync when more than this behind
constexpr u32 kQueueMultiplier = 4;               // an SDL queue this many buffers deep is backed up
constexpr u64 kStatsIntervalUs = 10000000;
// The output is paced by the SDL queue level: the title may go on only while the queue holds at most one device buffer
// plus this many guest buffers, so every device callback finds a full buffer of audio waiting.
constexpr u32 kQueueTargetPeriods = 2;
constexpr u64 kQueuePollUs = 1000;      // how often the queue level is looked at while waiting
constexpr u64 kQueueWaitMaxUs = 50000;  // the device did not drain the queue for this long: fall back to the schedule
#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

// ---- ports ---------------------------------------------------------------------------------------------------------
enum class Convert { Passthrough, DownmixStereo, Fold51 };

// 7.1 to stereo with the console's coefficients: front 1.0, centre 0.7071, each side and back channel 0.7071, LFE dropped.
constexpr float kDownmixFront = 1.0f;
constexpr float kDownmixCenter = 0.7071f;
constexpr float kDownmixSurround = 0.7071f;

struct Backend {
    SdlStream* stream = nullptr;
    Convert convert = Convert::Passthrough;
    u32 streamChannels = 0;
    u64 periodUs = 0;
    u64 nextOutputUs = 0;
    u64 lastGainCheckUs = 0;
    float appliedGain = -1.0f;
    u32 queueThresholdBytes = 0;
    u32 queueTargetBytes = 0;
    HANDLE timer = nullptr;  // high resolution waitable timer of the port thread
    u64 outputs = 0;
    u64 clears = 0;
    u64 lastStatsUs = 0;
    std::vector<float> converted;
    std::vector<float> floatInput;
    std::vector<s16> shortInput;
};

struct Port {
    // Set once while the port is opened.
    bool open = false;
    u32 handle = 0;
    u32 index = 0;
    u32 type = 0;
    s32 userId = 0;
    u32 length = 0;  // frames per buffer
    u32 rate = kSampleRate;
    u32 param = 0;
    Format format;
    // Changed by the title.
    std::array<std::atomic<s32>, 8> volume;
    std::atomic<s32> padSpkMixLevel{kMixLevelPadSpkDefault};
    // The buffer handed over by sceAudioOutOutputs and the thread that plays it.
    std::mutex mutex;
    std::condition_variable cv;
    bool ready = false;
    bool closing = false;
    std::vector<u8> pending;
    std::thread thread;
    Backend backend;

    Port() {
        for (auto& channel : volume) channel.store(kVolumeMax);
    }
};

struct State {
    std::mutex mutex;  // the port table and the flags below
    bool initStarted = false;
    bool initialized = false;
    SdlApi sdl;
    bool sdlReady = false;
    u32 deviceChannels = 2;  // channels of the default playback device
    std::array<std::shared_ptr<Port>, kPortSlots> ports{};
    std::atomic<s32> primaryHandle{-1};  // the mixed port whose buffers count as audio cycles for NGS2
};

State& Global() {
    static State state;
    return state;
}

void Log(const char* text) {
    ORBIS_LOG_STDERR("[AudioOut] %s\n", text);
}

void Trace(const char* function, const char* nid) {
    static std::atomic<unsigned long long> calls{0};
    OrbisHleTrace("libSceAudioOut.prx", function, nid, ++calls, __builtin_return_address(0));
}

// ---- conversion ----------------------------------------------------------------------------------------------------
template <typename T, bool kFloat>
float Sample(const T* source, std::size_t index) {
    if constexpr (kFloat) {
        return source[index];
    } else {
        return static_cast<float>(source[index]) * (1.0f / 32768.0f);
    }
}

template <typename T, bool kFloat>
void ConvertFrames(const T* in, u32 frames, u32 inChannels, Convert convert, float* out) {
    switch (convert) {
    case Convert::DownmixStereo:
        for (u32 frame = 0; frame < frames; ++frame) {
            const std::size_t base = static_cast<std::size_t>(frame) * 8;
            const float center = kDownmixCenter * Sample<T, kFloat>(in, base + 2);
            out[frame * 2 + 0] = kDownmixFront * Sample<T, kFloat>(in, base + 0) + center +
                                 kDownmixSurround * (Sample<T, kFloat>(in, base + 4) + Sample<T, kFloat>(in, base + 6));
            out[frame * 2 + 1] = kDownmixFront * Sample<T, kFloat>(in, base + 1) + center +
                                 kDownmixSurround * (Sample<T, kFloat>(in, base + 5) + Sample<T, kFloat>(in, base + 7));
        }
        break;
    case Convert::Fold51:
        for (u32 frame = 0; frame < frames; ++frame) {
            const std::size_t base = static_cast<std::size_t>(frame) * 8;
            float* target = out + static_cast<std::size_t>(frame) * 6;
            target[0] = Sample<T, kFloat>(in, base + 0);
            target[1] = Sample<T, kFloat>(in, base + 1);
            target[2] = Sample<T, kFloat>(in, base + 2);
            target[3] = Sample<T, kFloat>(in, base + 3);
            target[4] = Sample<T, kFloat>(in, base + 4) + Sample<T, kFloat>(in, base + 6);
            target[5] = Sample<T, kFloat>(in, base + 5) + Sample<T, kFloat>(in, base + 7);
        }
        break;
    case Convert::Passthrough:
        for (std::size_t k = 0, total = static_cast<std::size_t>(frames) * inChannels; k < total; ++k)
            out[k] = Sample<T, kFloat>(in, k);
        break;
    }
}

void ConvertBuffer(const Port& port, Backend& backend, const std::vector<u8>& data) {
    const std::size_t samples = static_cast<std::size_t>(port.length) * backend.streamChannels;
    backend.converted.resize(samples);
    const std::size_t inSamples = static_cast<std::size_t>(port.length) * port.format.channels;
    if (data.size() < inSamples * (port.format.isFloat ? sizeof(float) : sizeof(s16))) {
        std::fill(backend.converted.begin(), backend.converted.end(), 0.0f);
        return;
    }
    if (port.format.isFloat) {
        backend.floatInput.resize(inSamples);
        std::memcpy(backend.floatInput.data(), data.data(), inSamples * sizeof(float));
        ConvertFrames<float, true>(backend.floatInput.data(), port.length, port.format.channels, backend.convert,
                                   backend.converted.data());
    } else {
        backend.shortInput.resize(inSamples);
        std::memcpy(backend.shortInput.data(), data.data(), inSamples * sizeof(s16));
        ConvertFrames<s16, false>(backend.shortInput.data(), port.length, port.format.channels, backend.convert,
                                  backend.converted.data());
    }
}

// ---- the SDL stream of a port ---------------------------------------------------------------------------------------
void OpenBackend(State& g, Port& port) {
    Backend& backend = port.backend;
    backend.periodUs = (static_cast<u64>(port.length) * 1000000 + port.rate / 2) / port.rate;
    if (!MixedType(port.type) || !g.sdlReady) return;

    const u32 guest = port.format.channels;
    const u32 device = g.deviceChannels;
    if (guest >= 6 && device >= 1 && device <= 2) {
        backend.convert = Convert::DownmixStereo;
        backend.streamChannels = 2;
    } else if (guest == 8 && device == 6) {
        backend.convert = Convert::Fold51;
        backend.streamChannels = 6;
    } else {
        backend.convert = Convert::Passthrough;
        backend.streamChannels = guest;
    }
    const SdlSpec spec{kSdlAudioF32, static_cast<int>(backend.streamChannels), static_cast<int>(port.rate)};
    backend.stream = g.sdl.OpenAudioDeviceStream(kSdlDefaultPlayback, &spec, nullptr, nullptr);
    if (backend.stream == nullptr) {
        ORBIS_LOG_STDERR("[AudioOut] could not open an audio stream for port 0x%x: %s\n", port.handle, g.sdl.GetError());
        return;
    }
    if (backend.convert == Convert::Passthrough && guest == 8 && port.format.isStd && g.sdl.SetAudioStreamInputChannelMap) {
        // The standard layout lists the side pair before the back pair.
        static const int kStdMap[8] = {0, 1, 2, 3, 6, 7, 4, 5};
        g.sdl.SetAudioStreamInputChannelMap(backend.stream, kStdMap, 8);
    }
    g.sdl.ResumeAudioStreamDevice(backend.stream);

    SdlSpec deviceSpec{};
    int deviceFrames = 0;
    g.sdl.GetAudioDeviceFormat(g.sdl.GetAudioStreamDevice(backend.stream), &deviceSpec, &deviceFrames);
    const u32 guestBytes = port.length * backend.streamChannels * static_cast<u32>(sizeof(float));
    const u32 deviceBytes = static_cast<u32>(deviceFrames) * backend.streamChannels * static_cast<u32>(sizeof(float));
    backend.queueThresholdBytes = std::max(guestBytes, deviceBytes) * kQueueMultiplier;
    const u32 deviceSourceFrames =
        deviceSpec.freq > 0 ? static_cast<u32>(static_cast<u64>(deviceFrames) * port.rate / static_cast<u64>(deviceSpec.freq))
                            : static_cast<u32>(deviceFrames);
    const u32 deviceSourceBytes = deviceSourceFrames * backend.streamChannels * static_cast<u32>(sizeof(float));
    backend.queueTargetBytes = std::max(deviceSourceBytes, guestBytes) + guestBytes * kQueueTargetPeriods;
    ORBIS_LOG_STDERR("[AudioOut] port 0x%x: type %u, %u channels %s -> %u channel stream (%s), device %u channels, %u frames of %u us, queue limit %u bytes\n",
                     port.handle, port.type, guest, port.format.isFloat ? "float" : "s16", backend.streamChannels,
                     backend.convert == Convert::DownmixStereo ? "7.1 to stereo downmix"
                     : backend.convert == Convert::Fold51     ? "7.1 to 5.1 fold"
                                                              : "passthrough",
                     device, port.length, static_cast<unsigned>(backend.periodUs), backend.queueThresholdBytes);
}

void CloseBackend(State& g, Port& port) {
    Backend& backend = port.backend;
    if (backend.stream != nullptr) {
        g.sdl.DestroyAudioStream(backend.stream);
        backend.stream = nullptr;
    }
}

// The launcher's volume sliders and the title's per-channel volumes, applied as the gain of the stream.
void UpdateGain(State& g, Port& port, u64 now) {
    Backend& backend = port.backend;
    if (backend.stream == nullptr) return;
    if (backend.appliedGain >= 0.0f && now - backend.lastGainCheckUs < kVolumeCheckIntervalUs) return;
    backend.lastGainCheckUs = now;
    s32 loudest = 0;
    for (u32 channel = 0; channel < std::min<u32>(port.format.channels, 8); ++channel)
        loudest = std::max(loudest, port.volume[channel].load());
    const float live = port.type == kTypeBgm ? anyps4::LiveBgmGain() : anyps4::LiveMainGain();
    const float gain = static_cast<float>(loudest) / static_cast<float>(kVolumeMax) * live;
    if (gain != backend.appliedGain) {
        g.sdl.SetAudioStreamGain(backend.stream, gain);
        backend.appliedGain = gain;
    }
}

// The system may report a 1 ms timer while this process still sleeps in 15.6 ms steps: a process only gets the fine timer
// when it asks for it itself.
void RaiseTimerResolution() {
    static const bool once = [] {
        HMODULE winmm = LoadLibraryW(L"winmm.dll");
        if (winmm == nullptr) return false;
        using BeginFn = UINT(WINAPI*)(UINT);
        const BeginFn begin = reinterpret_cast<BeginFn>(reinterpret_cast<void*>(GetProcAddress(winmm, "timeBeginPeriod")));
        return begin != nullptr && begin(1) == 0;
    }();
    (void)once;
}

void PreciseSleep(Backend& backend, u64 us) {
    if (backend.timer != nullptr) {
        LARGE_INTEGER due;
        due.QuadPart = -static_cast<LONGLONG>(us) * 10;  // relative, in 100 ns
        if (SetWaitableTimer(backend.timer, &due, 0, nullptr, nullptr, FALSE)) {
            WaitForSingleObject(backend.timer, INFINITE);
            return;
        }
    }
    std::this_thread::sleep_for(std::chrono::microseconds(us));
}

void HandleTiming(Backend& backend, u64 now) {
    if (backend.nextOutputUs == 0) {
        // The first buffer starts the schedule.
        backend.nextOutputUs = now + backend.periodUs;
        return;
    }
    const s64 difference = static_cast<s64>(now - backend.nextOutputUs);
    if (difference > static_cast<s64>(kTimingResyncThresholdUs)) {
        // Far behind: start the schedule again.
        backend.nextOutputUs = now + backend.periodUs;
    } else if (difference < 0) {
        // Ahead of the schedule: wait for most of the difference.
        const u64 wait = static_cast<u64>(-difference);
        backend.nextOutputUs += backend.periodUs;
        if (wait > kMinSleepThresholdUs) PreciseSleep(backend, wait - kMinSleepThresholdUs);
    } else {
        backend.nextOutputUs += backend.periodUs;
    }
}

void ManageQueue(State& g, Backend& backend) {
    const int queued = g.sdl.GetAudioStreamQueued(backend.stream);
    if (queued >= 0 && static_cast<u32>(queued) >= backend.queueThresholdBytes) {
        // The device is not keeping up: drop what is queued rather than let the delay grow.
        g.sdl.ClearAudioStream(backend.stream);
        ++backend.clears;
    }
}

// Lets the title go on only once the device has drained the SDL queue to the target level. The pace follows the device's
// own clock (no drift), the queue does not run dry while the thread keeps up, and a late wake-up cannot make a burst.
// Returns false when the device did not drain the queue in time.
bool PaceByQueue(State& g, Backend& backend) {
    const u64 startUs = NowMicroseconds();
    for (;;) {
        const int queued = g.sdl.GetAudioStreamQueued(backend.stream);
        if (queued < 0 || static_cast<u32>(queued) <= backend.queueTargetBytes) return true;
        if (NowMicroseconds() - startUs >= kQueueWaitMaxUs) return false;
        PreciseSleep(backend, kQueuePollUs);
    }
}

void Process(State& g, Port& port, const std::vector<u8>& data) {
    Backend& backend = port.backend;
    const u64 now = NowMicroseconds();
    UpdateGain(g, port, now);
    if (backend.stream != nullptr) {
        ConvertBuffer(port, backend, data);
        if (!PaceByQueue(g, backend)) {
            // The device is not draining the queue: use the wall clock schedule for this output and drop a backlog.
            HandleTiming(backend, NowMicroseconds());
            ManageQueue(g, backend);
        }
        g.sdl.PutAudioStreamData(backend.stream, backend.converted.data(),
                                 static_cast<int>(backend.converted.size() * sizeof(float)));
    } else {
        HandleTiming(backend, now);
    }
    ++backend.outputs;
    if (backend.stream != nullptr && now - backend.lastStatsUs >= kStatsIntervalUs) {
        backend.lastStatsUs = now;
        ORBIS_LOG_STDERR("[AudioOut] port 0x%x (type %u): %llu outputs, queue %d bytes, %llu queue clears\n", port.handle,
                         port.type, static_cast<unsigned long long>(backend.outputs),
                         g.sdl.GetAudioStreamQueued(backend.stream), static_cast<unsigned long long>(backend.clears));
    }
}

void PortThread(std::shared_ptr<Port> port) {
    State& g = Global();
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    port->backend.timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    std::vector<u8> working;
    std::unique_lock lock(port->mutex);
    for (;;) {
        port->cv.wait(lock, [&] { return port->ready || port->closing; });
        if (port->closing) break;
        working.swap(port->pending);
        lock.unlock();
        Process(g, *port, working);
        lock.lock();
        working.swap(port->pending);
        port->ready = false;
        port->cv.notify_all();
    }
    port->ready = false;
    port->cv.notify_all();
    if (port->backend.timer != nullptr) {
        CloseHandle(port->backend.timer);
        port->backend.timer = nullptr;
    }
}

void StopPort(State& g, const std::shared_ptr<Port>& port) {
    {
        std::lock_guard lock(port->mutex);
        port->closing = true;
        port->cv.notify_all();
    }
    if (port->thread.joinable()) port->thread.join();
    CloseBackend(g, *port);
    s32 expected = static_cast<s32>(port->handle);
    g.primaryHandle.compare_exchange_strong(expected, -1);
}

// ---- sceAudioOutOpen -----------------------------------------------------------------------------------------------
s32 OpenPort(s32 userId, s32 requestedType, u32 length, u32 sampleRate, u32 param) {
    State& g = Global();
    std::lock_guard lock(g.mutex);
    if (!g.initialized) return kErrorNotInit;
    if (length - 1 > 0x7ff || (length & 0xff) != 0) return kErrorInvalidSize;

    const u32 type = static_cast<u32>(requestedType);
    if (type != kTypePersonal && (param & 0x20000) != 0) return kErrorInvalidFormat;
    if (type != kTypeMain && (param & 0x70000000) != 0) return kErrorInvalidFormat;
    if ((param & 0x8ffcff00) != 0) return kErrorInvalidFormat;

    if (type == kTypeAudio3d) {
        // The console hands out a handle for this type without a port behind it.
        return static_cast<s32>(MakeHandle(type, 0));
    }
    u32 first = 0;
    u32 count = 0;
    if (!SlotsFor(type, first, count)) return kErrorInvalidPortType;
    if (sampleRate != kSampleRate) return kErrorInvalidSampleFreq;

    Format format;
    const u32 code = param & 0xff;
    if (!DecodeFormat(code, format) || !FormatAllowed(type, code)) return kErrorInvalidFormat;

    u32 slot = first + count;
    for (u32 candidate = first; candidate < first + count; ++candidate) {
        if (!g.ports[candidate] || !g.ports[candidate]->open) {
            slot = candidate;
            break;
        }
    }
    if (slot == first + count) return kErrorPortFull;

    auto port = std::make_shared<Port>();
    port->open = true;
    port->index = slot;
    port->type = type;
    port->handle = MakeHandle(type, slot);
    port->userId = userId;
    port->length = length;
    port->rate = sampleRate;
    port->param = param;
    port->format = format;
    OpenBackend(g, *port);
    port->thread = std::thread(PortThread, port);
    g.ports[slot] = port;
    return static_cast<s32>(port->handle);
}

// ---- sceAudioOutOutputs --------------------------------------------------------------------------------------------
struct OutputParam {
    s32 handle;
    s32 reserved;
    const void* data;
};

s32 SubmitOutputs(const OutputParam* params, u32 count) {
    State& g = Global();
    std::array<std::shared_ptr<Port>, kMaxOutputs> selected;
    u32 length = 0;
    {
        std::lock_guard lock(g.mutex);
        if (!g.initialized) return kErrorNotInit;
        if (count == 0 || count > kMaxOutputs) return kErrorPortFull;
        if (params == nullptr) return kErrorInvalidPointer;
        for (u32 i = 0; i < count; ++i) {
            u32 type = 0;
            u32 index = 0;
            const u32 handle = static_cast<u32>(params[i].handle);
            if (!SplitHandle(handle, type, index)) return kErrorInvalidPort;
            // Two entries for one port are refused when there is more than one.
            if (count != 1) {
                for (u32 j = 0; j < i; ++j)
                    if (params[j].handle == params[i].handle) return kErrorInvalidPort;
            }
            const std::shared_ptr<Port>& port = g.ports[index];
            if (!port || !port->open || port->type != type) return kErrorNotOpened;
            // All the ports of one call take buffers of the same size.
            if (i != 0 && port->length != length) return kErrorInvalidSize;
            length = port->length;
            selected[i] = port;
        }
    }

    State& state = g;
    s32 result = static_cast<s32>(length);
    for (u32 i = 0; i < count; ++i) {
        Port& port = *selected[i];
        std::unique_lock lock(port.mutex);
        // The previous buffer of the port has to be played out first.
        port.cv.wait(lock, [&] { return !port.ready || port.closing; });
        if (port.closing) {
            result = kErrorBusy;
            continue;
        }
        const u8* data = static_cast<const u8*>(params[i].data);
        if (data == nullptr) continue;
        port.pending.assign(data, data + static_cast<std::size_t>(port.length) * port.format.bytesPerFrame);
        port.ready = true;
        port.cv.notify_all();
        lock.unlock();

        if (MixedType(port.type)) {
            s32 expected = -1;
            state.primaryHandle.compare_exchange_strong(expected, static_cast<s32>(port.handle));
            if (state.primaryHandle.load() == static_cast<s32>(port.handle)) anyps4::LiveOutputCycleAdvance();
        }
    }
    return result;
}

}  // namespace

extern "C" {

ORBIS_SYSV_ABI s32 orbis_sceAudioOutInit() {
    Trace("sceAudioOutInit", "JfEPXVxhFqA");
    State& g = Global();
    std::lock_guard lock(g.mutex);
    if (g.initStarted) return kErrorAlreadyInit;
    g.initStarted = true;
    for (auto& port : g.ports) port.reset();
    g.primaryHandle.store(-1);

    RaiseTimerResolution();
    g.sdlReady = false;
    if (!LoadSdl(g.sdl)) {
        Log("SDL3.dll was not found (next to the executable or in libs): the audio ports run without sound");
    } else if (!g.sdl.InitSubSystem(kSdlInitAudio)) {
        ORBIS_LOG_STDERR("[AudioOut] SDL_InitSubSystem failed: %s; the audio ports run without sound\n", g.sdl.GetError());
    } else {
        SdlSpec deviceSpec{};
        int deviceFrames = 0;
        if (g.sdl.GetAudioDeviceFormat(kSdlDefaultPlayback, &deviceSpec, &deviceFrames) && deviceSpec.channels > 0)
            g.deviceChannels = static_cast<u32>(deviceSpec.channels);
        g.sdlReady = true;
        ORBIS_LOG_STDERR("[AudioOut] SDL3 audio ready: default device %d channels at %d Hz, %d frames\n",
                         static_cast<int>(g.deviceChannels), deviceSpec.freq, deviceFrames);
    }
    g.initialized = true;
    return 0;
}

ORBIS_SYSV_ABI s32 orbis_sceAudioOutOpen(s32 userId, s32 type, s32 /*index*/, u32 length, u32 sampleRate, u32 param) {
    Trace("sceAudioOutOpen", "ekNvsT22rsY");
    return OpenPort(userId, type, length, sampleRate, param);
}

ORBIS_SYSV_ABI s32 orbis_sceAudioOutClose(s32 handle) {
    Trace("sceAudioOutClose", "s1--uE9mBFw");
    State& g = Global();
    std::shared_ptr<Port> port;
    {
        std::lock_guard lock(g.mutex);
        if (!g.initialized) return kErrorNotInit;
        u32 type = 0;
        u32 index = 0;
        if (!SplitHandle(static_cast<u32>(handle), type, index)) return kErrorInvalidPort;
        port = g.ports[index];
        if (!port || !port->open || port->type != type) return kErrorNotOpened;
        port->open = false;
        g.ports[index].reset();
    }
    StopPort(g, port);
    return 0;
}

ORBIS_SYSV_ABI s32 orbis_sceAudioOutOutput(s32 handle, const void* data) {
    Trace("sceAudioOutOutput", "QOQtbeDqsT4");
    const OutputParam param{handle, 0, data};
    return SubmitOutputs(&param, 1);
}

ORBIS_SYSV_ABI s32 orbis_sceAudioOutOutputs(const OutputParam* params, u32 count) {
    Trace("sceAudioOutOutputs", "w3PdaSTSwGE");
    return SubmitOutputs(params, count);
}

ORBIS_SYSV_ABI s32 orbis_sceAudioOutSetVolume(s32 handle, s32 flag, const s32* volume) {
    Trace("sceAudioOutSetVolume", "b+uAV89IlxE");
    State& g = Global();
    std::lock_guard lock(g.mutex);
    if (!g.initialized) return kErrorNotInit;
    u32 type = 0;
    u32 index = 0;
    if (!SplitHandle(static_cast<u32>(handle), type, index)) return kErrorInvalidPort;
    const std::shared_ptr<Port>& port = g.ports[index];
    if (!port || !port->open || port->type != type) return kErrorNotOpened;
    if (volume == nullptr) return kErrorInvalidPointer;
    // One value for each channel bit that is set, in order.
    u32 next = 0;
    for (u32 channel = 0; channel < 8; ++channel) {
        if ((flag & (1 << channel)) == 0) continue;
        port->volume[channel].store(std::clamp(volume[next++], 0, kVolumeMax));
    }
    return 0;
}

ORBIS_SYSV_ABI s32 orbis_sceAudioOutGetPortState(s32 handle, void* state) {
    Trace("sceAudioOutGetPortState", "GrQ9s4IrNaQ");
    if (state == nullptr) return kErrorInvalidPointer;
    State& g = Global();
    std::lock_guard lock(g.mutex);
    if (!g.initialized) return kErrorNotInit;
    u32 type = 0;
    u32 index = 0;
    if (!SplitHandle(static_cast<u32>(handle), type, index)) return kErrorInvalidPort;
    if (!StateTypeKnown(type)) return kErrorInvalidPortType;
    const std::shared_ptr<Port>& port = g.ports[index];
    if (!port || !port->open || port->type != type) return kErrorNotOpened;

    // u16 output, u8 channel, u8 pad, s16 volume, u16 reroute counter, u64 flag, 16 reserved bytes.
    std::uint8_t bytes[32] = {};
    const std::uint16_t output = 1;  // the default playback device is the connected output
    std::uint8_t channel = 0;
    std::int16_t volume = -1;  // not known
    if (index >= 0x11 && index <= 0x14) {
        // The pad speaker is always one channel and reports its own volume.
        channel = 1;
        volume = 127;
    } else if (port->format.channels == 1) {
        channel = 1;
    } else if (port->format.channels == 2) {
        channel = 2;
    } else if (index < 9) {
        // A surround port reports what the device takes: the rest is folded down.
        channel = static_cast<std::uint8_t>(std::min<u32>(g.deviceChannels, 8));
    }
    std::memcpy(bytes + 0, &output, sizeof output);
    bytes[2] = channel;
    std::memcpy(bytes + 4, &volume, sizeof volume);
    std::memcpy(state, bytes, sizeof bytes);
    return 0;
}

ORBIS_SYSV_ABI s32 orbis_sceAudioOutSetMixLevelPadSpk(s32 handle, s32 mixLevel) {
    Trace("sceAudioOutSetMixLevelPadSpk", "wVwPU50pS1c");
    State& g = Global();
    std::lock_guard lock(g.mutex);
    if (!g.initialized) return kErrorNotInit;
    const u32 raw = static_cast<u32>(handle);
    if ((raw & kHandleTagMask) != kHandleTag) return kErrorInvalidPort;
    const u32 index = raw & 0xff;
    if (index < 0x11 || index > 0x15) return kErrorInvalidPort;
    if (((raw >> 16) & 0xff) != kTypePadSpk) return kErrorInvalidPortType;
    const std::shared_ptr<Port>& port = g.ports[index];
    if (!port || !port->open) return kErrorNotOpened;
    if (static_cast<u32>(mixLevel) > static_cast<u32>(kMixLevelPadSpkMax)) return kErrorInvalidMixLevel;
    port->padSpkMixLevel.store(mixLevel);
    return 0;
}

}  // extern "C"
