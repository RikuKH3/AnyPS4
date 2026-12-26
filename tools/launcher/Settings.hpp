#pragma once

#include <array>
#include <string>

namespace launcher {

constexpr int kSaveSlotCount = 5;

struct Settings {
    std::wstring gameDirectory = L"";
    std::wstring installDirectory = L"CUSA02799";
    std::wstring executable = installDirectory + L"\\witch.exe";
    std::wstring repoRoot;
    std::wstring buildDirectory;
    std::wstring shadps4Checkout;
    std::wstring toolchainBin;
    std::wstring relinker;
    std::wstring python = L"python";
    std::wstring cmake = L"cmake";
    std::wstring presentMode = L"Mailbox";
    int fpsCap = 60;
    bool validation = false;
    bool pipelineCache = true;
    bool headless = false;
    bool writeWatch = false;
    bool diagnostics = false;
    int bgmVolume = 70;
    int mainVolume = 100;
    int musicFloor = 0;
    bool xinput = true;
    int language = 1;
    int confirmButton = 1;  // 1 = Cross, 0 = Circle
    std::wstring resolution = L"1920x1080";
    bool borderless = true;
    int saveSlot = 1;
    bool askSaveSlot = false;
    bool uncappedFps = false;
    bool discordEnabled = false;
    std::wstring discordClientId;
    std::array<int, 25> keys{};
};

std::wstring SettingsPath();
Settings LoadSettings();
void SaveSettings(const Settings& settings);
void SavePadConfiguration(const Settings& settings);
std::wstring PadConfigurationPath(const Settings& settings);

}  // namespace launcher
