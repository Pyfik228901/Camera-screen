#include "core/Config.h"
#include "core/Logger.h"

#include <nlohmann/json.hpp>
#include <algorithm>
#include <fstream>

namespace verdant {

using json = nlohmann::json;

void AppConfig::Sanitize(const std::string& defaultVideoDir, const std::string& defaultAudioDir) {
    if (outputDirectory.empty()) {
        outputDirectory = defaultVideoDir;
    }
    if (audioDirectory.empty()) {
        audioDirectory = defaultAudioDir.empty() ? outputDirectory : defaultAudioDir;
    }
    monitorIndex = std::max(0, monitorIndex);
    micVolume = std::clamp(micVolume, 0.0f, 2.0f);
    systemVolume = std::clamp(systemVolume, 0.0f, 2.0f);
    discordVolume = std::clamp(discordVolume, 0.0f, 2.0f);
    micGainDb = std::clamp(micGainDb, -24.0f, 24.0f);
    noiseGateThresholdDb = std::clamp(noiseGateThresholdDb, -60.0f, -10.0f);
    audioBitrateKbps = std::clamp(audioBitrateKbps, 96, 320);
    targetFps = std::clamp(targetFps, 15, 120);
    videoBitrateMbps = std::clamp(videoBitrateMbps, 2, 80);
    windowWidth = std::clamp(windowWidth, 920, 3840);
    windowHeight = std::clamp(windowHeight, 620, 2160);
    region.width = std::max(64, region.width & ~1);
    region.height = std::max(64, region.height & ~1);
}

bool AppConfig::Load(const std::filesystem::path& path,
                     const std::string& defaultVideoDir,
                     const std::string& defaultAudioDir) {
    Sanitize(defaultVideoDir, defaultAudioDir);
    try {
        if (!std::filesystem::exists(path)) {
            VLOG_INFO("Config file not found; using defaults.");
            return false;
        }
        std::ifstream ifs(path);
        if (!ifs.is_open()) return false;

        json j;
        ifs >> j;

        auto getInt = [&](const char* key, int def) {
            return j.contains(key) && j[key].is_number_integer() ? j[key].get<int>() : def;
        };
        auto getFloat = [&](const char* key, float def) {
            return j.contains(key) && j[key].is_number() ? j[key].get<float>() : def;
        };
        auto getBool = [&](const char* key, bool def) {
            return j.contains(key) && j[key].is_boolean() ? j[key].get<bool>() : def;
        };
        auto getStr = [&](const char* key, const std::string& def) {
            return j.contains(key) && j[key].is_string() ? j[key].get<std::string>() : def;
        };

        activeMode     = static_cast<AppMode>(std::clamp(getInt("activeMode", 0), 0, 3));
        captureSource  = static_cast<CaptureSourceType>(std::clamp(getInt("captureSource", 0), 0, 2));
        captureBackend = static_cast<CaptureBackendPref>(std::clamp(getInt("captureBackend", 0), 0, 1));
        monitorIndex   = getInt("monitorIndex", 0);
        captureCursor  = getBool("captureCursor", true);

        if (j.contains("region") && j["region"].is_object()) {
            const auto& r = j["region"];
            region.x      = r.value("x", region.x);
            region.y      = r.value("y", region.y);
            region.width  = r.value("width", region.width);
            region.height = r.value("height", region.height);
        }

        recordSystemAudio  = getBool("recordSystemAudio", true);
        recordMicAudio     = getBool("recordMicAudio", true);
        recordDiscordAudio = getBool("recordDiscordAudio", false);

        micDeviceId    = getStr("micDeviceId", "");
        renderDeviceId = getStr("renderDeviceId", "");
        micVolume      = getFloat("micVolume", 1.0f);
        systemVolume   = getFloat("systemVolume", 0.85f);
        discordVolume  = getFloat("discordVolume", 1.0f);
        micMuted       = getBool("micMuted", false);
        systemMuted    = getBool("systemMuted", false);
        discordMuted   = getBool("discordMuted", false);

        micGainDb            = getFloat("micGainDb", 0.0f);
        noiseGateEnabled     = getBool("noiseGateEnabled", true);
        noiseGateThresholdDb = getFloat("noiseGateThresholdDb", -42.0f);
        voiceFormat          = static_cast<VoiceFormat>(std::clamp(getInt("voiceFormat", 0), 0, 3));
        audioBitrateKbps     = getInt("audioBitrateKbps", 192);

        discordMultitrack    = getBool("discordMultitrack", true);
        discordCaptureVideo  = getBool("discordCaptureVideo", false);
        discordAllowFallback = getBool("discordAllowFallback", true);

        videoCodec       = static_cast<VideoCodec>(std::clamp(getInt("videoCodec", 0), 0, 1));
        videoContainer   = static_cast<VideoContainer>(std::clamp(getInt("videoContainer", 0), 0, 1));
        hwEncoderPref    = static_cast<HwEncoderPref>(std::clamp(getInt("hwEncoderPref", 0), 0, 4));
        resolutionPreset = static_cast<ResolutionPreset>(std::clamp(getInt("resolutionPreset", 0), 0, 3));
        targetFps        = getInt("targetFps", 60);
        videoBitrateMbps = getInt("videoBitrateMbps", 14);

        outputDirectory       = getStr("outputDirectory", defaultVideoDir);
        audioDirectory        = getStr("audioDirectory", defaultAudioDir);
        windowWidth           = getInt("windowWidth", 1240);
        windowHeight          = getInt("windowHeight", 780);
        minimizeToTrayOnClose = getBool("minimizeToTrayOnClose", false);

        auto loadHotkey = [&](const char* keyName, HotkeyBinding& hk) {
            if (j.contains(keyName) && j[keyName].is_object()) {
                hk.modifiers = j[keyName].value("modifiers", hk.modifiers);
                if (j[keyName].contains("key")) {
                    hk.key = j[keyName].value("key", hk.key);
                } else if (j[keyName].contains("vk")) {
                    hk.key = j[keyName].value("vk", hk.key);
                }
            }
        };
        loadHotkey("hotkeyRecord", hotkeyRecord);
        loadHotkey("hotkeyPause",  hotkeyPause);
        loadHotkey("hotkeyMute",   hotkeyMute);

        Sanitize(defaultVideoDir, defaultAudioDir);
        VLOG_INFO("Loaded config.json successfully.");
        return true;
    } catch (const std::exception& e) {
        VLOG_WARN("Failed to parse config.json (%s); using defaults.", e.what());
        Sanitize(defaultVideoDir, defaultAudioDir);
        return false;
    }
}

bool AppConfig::Save(const std::filesystem::path& path) const {
    try {
        json j;
        j["activeMode"]     = static_cast<int>(activeMode);
        j["captureSource"]  = static_cast<int>(captureSource);
        j["captureBackend"] = static_cast<int>(captureBackend);
        j["monitorIndex"]   = monitorIndex;
        j["captureCursor"]  = captureCursor;
        j["region"] = {
            {"x", region.x}, {"y", region.y},
            {"width", region.width}, {"height", region.height}
        };

        j["recordSystemAudio"]  = recordSystemAudio;
        j["recordMicAudio"]     = recordMicAudio;
        j["recordDiscordAudio"] = recordDiscordAudio;

        j["micDeviceId"]    = micDeviceId;
        j["renderDeviceId"] = renderDeviceId;
        j["micVolume"]      = micVolume;
        j["systemVolume"]   = systemVolume;
        j["discordVolume"]  = discordVolume;
        j["micMuted"]       = micMuted;
        j["systemMuted"]    = systemMuted;
        j["discordMuted"]   = discordMuted;

        j["micGainDb"]            = micGainDb;
        j["noiseGateEnabled"]     = noiseGateEnabled;
        j["noiseGateThresholdDb"] = noiseGateThresholdDb;
        j["voiceFormat"]          = static_cast<int>(voiceFormat);
        j["audioBitrateKbps"]     = audioBitrateKbps;

        j["discordMultitrack"]    = discordMultitrack;
        j["discordCaptureVideo"]  = discordCaptureVideo;
        j["discordAllowFallback"] = discordAllowFallback;

        j["videoCodec"]       = static_cast<int>(videoCodec);
        j["videoContainer"]   = static_cast<int>(videoContainer);
        j["hwEncoderPref"]    = static_cast<int>(hwEncoderPref);
        j["resolutionPreset"] = static_cast<int>(resolutionPreset);
        j["targetFps"]        = targetFps;
        j["videoBitrateMbps"] = videoBitrateMbps;

        j["outputDirectory"]       = outputDirectory;
        j["audioDirectory"]        = audioDirectory;
        j["windowWidth"]           = windowWidth;
        j["windowHeight"]          = windowHeight;
        j["minimizeToTrayOnClose"] = minimizeToTrayOnClose;

        j["hotkeyRecord"] = {{"modifiers", hotkeyRecord.modifiers}, {"key", hotkeyRecord.key}};
        j["hotkeyPause"]  = {{"modifiers", hotkeyPause.modifiers},  {"key", hotkeyPause.key}};
        j["hotkeyMute"]   = {{"modifiers", hotkeyMute.modifiers},   {"key", hotkeyMute.key}};

        if (path.has_parent_path()) {
            std::filesystem::create_directories(path.parent_path());
        }
        std::ofstream ofs(path, std::ios::out | std::ios::trunc);
        if (!ofs.is_open()) return false;
        ofs << j.dump(2);
        return true;
    } catch (const std::exception& e) {
        VLOG_ERROR("Failed to save config.json: %s", e.what());
        return false;
    }
}

} // namespace verdant
