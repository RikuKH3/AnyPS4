#include "Settings.hpp"

#include <windows.h>
#include <shlobj.h>
#include <cstdio>
#include <cwchar>
#include <cwctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
#include <iterator>
#include <cstddef>

#include "PadKeyNames.hpp"

namespace launcher {

    namespace {

        constexpr const wchar_t* kSection = L"anyps4";

        std::wstring Widen(const std::string& text) {
            if (text.empty()) return {};

            const int length = MultiByteToWideChar(
                CP_UTF8, 0, text.data(),
                static_cast<int>(text.size()), nullptr, 0
            );

            if (length <= 0) return {};

            std::wstring wide(static_cast<std::size_t>(length), L'\0');

            MultiByteToWideChar(
                CP_UTF8, 0, text.data(),
                static_cast<int>(text.size()), wide.data(), length
            );

            return wide;
        }

        std::string Narrow(const std::wstring& text) {
            if (text.empty()) return {};

            const int length = WideCharToMultiByte(
                CP_UTF8, 0, text.data(),
                static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr
            );

            if (length <= 0) return {};

            std::string narrow(static_cast<std::size_t>(length), '\0');

            WideCharToMultiByte(
                CP_UTF8, 0, text.data(),
                static_cast<int>(text.size()), narrow.data(), length, nullptr, nullptr
            );

            return narrow;
        }

        std::wstring Trim(const std::wstring& value) {
            const auto first = value.find_first_not_of(L" \t");
            if (first == std::wstring::npos) return {};

            const auto last = value.find_last_not_of(L" \t");
            return value.substr(first, last - first + 1);
        }

        class IniFile {
        public:
            explicit IniFile(const std::wstring& path) : path_(path) {
                std::ifstream file(std::filesystem::path(path), std::ios::binary);
                if (!file) return;

                std::string data(
                    (std::istreambuf_iterator<char>(file)),
                    std::istreambuf_iterator<char>()
                );

                // Remove UTF-8 BOM if present.
                if (data.size() >= 3 &&
                    static_cast<unsigned char>(data[0]) == 0xEF &&
                    static_cast<unsigned char>(data[1]) == 0xBB &&
                    static_cast<unsigned char>(data[2]) == 0xBF) {
                    data.erase(0, 3);
                }

                std::size_t start = 0;

                while (start < data.size()) {
                    const std::size_t end = data.find('\n', start);

                    std::string line = data.substr(
                        start,
                        end == std::string::npos
                        ? std::string::npos
                        : end - start
                    );

                    if (!line.empty() && line.back() == '\r')
                        line.pop_back();

                    lines_.push_back(Widen(line));

                    if (end == std::string::npos)
                        break;

                    start = end + 1;
                }
            }

            std::wstring GetString(
                const wchar_t* section,
                const wchar_t* key,
                const std::wstring& fallback
            ) const {
                std::wstring currentSection;

                for (const auto& raw : lines_) {
                    const std::wstring line = Trim(raw);

                    if (line.empty() || line[0] == L';' || line[0] == L'#')
                        continue;

                    if (line.front() == L'[' && line.back() == L']') {
                        currentSection = Trim(line.substr(1, line.size() - 2));
                        continue;
                    }

                    if (_wcsicmp(currentSection.c_str(), section) != 0)
                        continue;

                    const auto equal = line.find(L'=');
                    if (equal == std::wstring::npos)
                        continue;

                    const std::wstring name = Trim(line.substr(0, equal));

                    if (_wcsicmp(name.c_str(), key) == 0)
                        return Trim(line.substr(equal + 1));
                }

                return fallback;
            }

            int GetInt(
                const wchar_t* section,
                const wchar_t* key,
                int fallback
            ) const {
                const std::wstring value = GetString(section, key, L"");

                if (value.empty())
                    return fallback;

                wchar_t* end = nullptr;
                const long result = std::wcstol(value.c_str(), &end, 10);

                if (end == value.c_str() || *end != L'\0')
                    return fallback;

                return static_cast<int>(result);
            }

            void SetString(
                const wchar_t* section,
                const wchar_t* key,
                const std::wstring& value
            ) {
                std::size_t sectionStart = lines_.size();
                std::size_t sectionEnd = lines_.size();

                std::wstring currentSection;

                for (std::size_t i = 0; i < lines_.size(); ++i) {
                    const std::wstring line = Trim(lines_[i]);

                    if (line.size() >= 2 &&
                        line.front() == L'[' &&
                        line.back() == L']') {

                        currentSection = Trim(line.substr(1, line.size() - 2));

                        if (_wcsicmp(currentSection.c_str(), section) == 0) {
                            sectionStart = i;
                            sectionEnd = lines_.size();
                        }
                        else if (sectionStart != lines_.size()) {
                            sectionEnd = i;
                            break;
                        }
                    }
                }

                if (sectionStart == lines_.size()) {
                    if (!lines_.empty() && !lines_.back().empty())
                        lines_.push_back(L"");

                    lines_.push_back(std::wstring(L"[") + section + L"]");

                    sectionStart = lines_.size() - 1;
                    sectionEnd = lines_.size();
                }

                for (std::size_t i = sectionStart + 1; i < sectionEnd; ++i) {
                    const std::wstring line = Trim(lines_[i]);

                    if (line.empty() || line[0] == L';' || line[0] == L'#')
                        continue;

                    const auto equal = line.find(L'=');
                    if (equal == std::wstring::npos)
                        continue;

                    const std::wstring name = Trim(line.substr(0, equal));

                    if (_wcsicmp(name.c_str(), key) == 0) {
                        lines_[i] = std::wstring(key) + L"=" + value;
                        return;
                    }
                }

                lines_.insert(
                    lines_.begin() + static_cast<std::ptrdiff_t>(sectionEnd),
                    std::wstring(key) + L"=" + value
                );
            }

            void SetInt(
                const wchar_t* section,
                const wchar_t* key,
                int value
            ) {
                SetString(section, key, std::to_wstring(value));
            }

            void Save() const {
                std::ofstream file(
                    std::filesystem::path(path_),
                    std::ios::binary | std::ios::trunc
                );

                if (!file)
                    return;

                for (std::size_t i = 0; i < lines_.size(); ++i) {
                    if (i != 0)
                        file << "\r\n";

                    file << Narrow(lines_[i]);
                }

                if (!lines_.empty())
                    file << "\r\n";
            }

        private:
            std::wstring path_;
            std::vector<std::wstring> lines_;
        };

        std::wstring ReadString(
            const IniFile& ini,
            const wchar_t* key,
            const std::wstring& fallback
        ) {
            return ini.GetString(kSection, key, fallback);
        }

        int ReadInt(
            const IniFile& ini,
            const wchar_t* key,
            int fallback
        ) {
            return ini.GetInt(kSection, key, fallback);
        }

        void WriteString(
            IniFile& ini,
            const wchar_t* key,
            const std::wstring& value
        ) {
            ini.SetString(kSection, key, value);
        }

        void WriteInt(
            IniFile& ini,
            const wchar_t* key,
            int value
        ) {
            ini.SetInt(kSection, key, value);
        }

    }  // namespace

    std::wstring SettingsPath() {
        wchar_t exePath[MAX_PATH];
    
        const DWORD length = GetModuleFileNameW(
            nullptr,
            exePath,
            MAX_PATH
        );
    
        if (length == 0 || length >= MAX_PATH)
            return L"launcher.ini";
    
        std::filesystem::path iniPath(exePath);
        iniPath.replace_extension(L".ini");
    
        return iniPath.wstring();
    }

    Settings LoadSettings() {
        Settings settings;

        const std::wstring file = SettingsPath();
        IniFile ini(file);

        settings.installDirectory = ReadString(ini, L"install", L"CUSA02799");
        settings.executable = ReadString(ini, L"executable", settings.installDirectory + L"\\witch.exe");
        settings.presentMode = ReadString(ini, L"present", L"Mailbox");
        settings.fpsCap = ReadInt(ini, L"fps_cap", 60);
        settings.validation = ReadInt(ini, L"validation", 0) != 0;
        settings.pipelineCache = ReadInt(ini, L"pipeline_cache", 1) != 0;
        settings.headless = ReadInt(ini, L"headless", 0) != 0;
        settings.writeWatch = ReadInt(ini, L"write_watch", 0) != 0;
        settings.diagnostics = ReadInt(ini, L"diagnostics", 0) != 0;
        settings.bgmVolume = ReadInt(ini, L"bgm_volume", 70);
        settings.mainVolume = ReadInt(ini, L"main_volume", 100);
        settings.musicFloor = ReadInt(ini, L"music_floor_v2", 0);
        settings.xinput = ReadInt(ini, L"xinput", 1) != 0;

        // Defaults follow the Windows UI language: Japanese (1041) selects
        // Japanese and Circle-to-confirm, anything else (including a failed
        // call, which returns 0) selects English and Cross-to-confirm.
        // Explicit "language" / "confirm_button" values in launcher.ini
        // still take precedence.
        const LANGID uiLanguage = GetUserDefaultUILanguage();
        const bool japaneseUi = uiLanguage == 0x0411;  // LANG_JAPANESE
        settings.language = ReadInt(ini, L"language", japaneseUi ? 0 : 1);
        settings.confirmButton = ReadInt(ini, L"confirm_button", japaneseUi ? 0 : 1) != 0 ? 1 : 0;

        settings.resolution = ReadString(ini, L"resolution", L"1920x1080");
        settings.borderless = ReadInt(ini, L"borderless", 1) != 0;
        settings.saveSlot = ReadInt(ini, L"save_slot", 1);

        if (settings.saveSlot < 1 || settings.saveSlot > kSaveSlotCount)
            settings.saveSlot = 1;

        settings.askSaveSlot = ReadInt(ini, L"ask_save_slot", 0) != 0;
        settings.uncappedFps = ReadInt(ini, L"uncapped_fps", 0) != 0;

        if (settings.fpsCap == 0) {
            settings.fpsCap = 60;
            settings.uncappedFps = true;
        }

        settings.discordEnabled = ReadInt(ini, L"discord", 0) != 0;
        settings.discordClientId = ReadString(ini, L"discord_client_id", L"");

        std::size_t count = 0;
        const anyps4::PadBinding* bindings = anyps4::PadBindings(count);

        for (std::size_t k = 0; k < count && k < settings.keys.size(); ++k) {
            const std::wstring key = L"key_" + Widen(bindings[k].setting);

            const std::wstring name = ReadString(
                ini,
                key.c_str(),
                Widen(anyps4::PadKeyName_(bindings[k].defaultKey))
            );

            settings.keys[k] = anyps4::PadKeyFromName(Narrow(name));
        }

        return settings;
    }

    void SaveSettings(const Settings& settings) {
        const std::wstring file = SettingsPath();
        IniFile ini(file);

        WriteString(ini, L"install", settings.installDirectory);
        WriteString(ini, L"executable", settings.executable);
        WriteString(ini, L"present", settings.presentMode);
        WriteInt(ini, L"fps_cap", settings.fpsCap);
        WriteInt(ini, L"validation", settings.validation ? 1 : 0);
        WriteInt(ini, L"pipeline_cache", settings.pipelineCache ? 1 : 0);
        WriteInt(ini, L"headless", settings.headless ? 1 : 0);
        WriteInt(ini, L"write_watch", settings.writeWatch ? 1 : 0);
        WriteInt(ini, L"diagnostics", settings.diagnostics ? 1 : 0);
        WriteInt(ini, L"bgm_volume", settings.bgmVolume);
        WriteInt(ini, L"main_volume", settings.mainVolume);
        WriteInt(ini, L"music_floor_v2", settings.musicFloor);
        WriteInt(ini, L"xinput", settings.xinput ? 1 : 0);
        WriteInt(ini, L"language", settings.language);
        WriteInt(ini, L"confirm_button", settings.confirmButton != 0 ? 1 : 0);
        WriteString(ini, L"resolution", settings.resolution);
        WriteInt(ini, L"borderless", settings.borderless ? 1 : 0);
        WriteInt(ini, L"save_slot", settings.saveSlot);
        WriteInt(ini, L"ask_save_slot", settings.askSaveSlot ? 1 : 0);
        WriteInt(ini, L"uncapped_fps", settings.uncappedFps ? 1 : 0);
        WriteInt(ini, L"discord", settings.discordEnabled ? 1 : 0);
        WriteString(ini, L"discord_client_id", settings.discordClientId);

        std::size_t count = 0;
        const anyps4::PadBinding* bindings = anyps4::PadBindings(count);

        for (std::size_t k = 0; k < count && k < settings.keys.size(); ++k) {
            const std::wstring key = L"key_" + Widen(bindings[k].setting);

            WriteString(
                ini,
                key.c_str(),
                Widen(anyps4::PadKeyName_(settings.keys[k]))
            );
        }

        ini.Save();
    }

    std::wstring PadConfigurationPath(const Settings& settings) {
        if (settings.installDirectory.empty())
            return {};
    
        std::error_code error;
    
        std::filesystem::path installPath =
            std::filesystem::absolute(
                std::filesystem::path(settings.installDirectory),
                error
            );
    
        if (error)
            return {};
    
        return (
            installPath /
            L"anyps4" /
            L"pad.ini"
        ).lexically_normal().wstring();
    }

    void SavePadConfiguration(const Settings& settings) {
        const std::wstring path = PadConfigurationPath(settings);

        if (path.empty())
            return;

        std::error_code error;

        std::filesystem::create_directories(
            std::filesystem::path(path).parent_path(),
            error
        );

        std::ofstream file(std::filesystem::path(path), std::ios::trunc);

        file << "[pad]\n";
        file << "xinput=" << (settings.xinput ? 1 : 0) << "\n";

        std::size_t count = 0;
        const anyps4::PadBinding* bindings = anyps4::PadBindings(count);

        for (std::size_t k = 0; k < count && k < settings.keys.size(); ++k) {
            file << bindings[k].setting
                << "="
                << anyps4::PadKeyName_(settings.keys[k])
                << "\n";
        }
    }

}  // namespace launcher