#include "core/Config.h"
#include "core/Logger.h"

#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <fstream>

namespace camscreen {

using json = nlohmann::json;

namespace {

float SafeFloat(float v, float def, float lo, float hi) {
    if (!std::isfinite(v)) return def;
    return std::clamp(v, lo, hi);
}

RgbColor SafeColor(const RgbColor& c, const RgbColor& def) {
    return {
        SafeFloat(c.r, def.r, 0.0f, 1.0f),
        SafeFloat(c.g, def.g, 0.0f, 1.0f),
        SafeFloat(c.b, def.b, 0.0f, 1.0f)
    };
}

} // namespace

void AppConfig::ResetAppearanceDefaults() {
    bgImagePath.clear();
    bgScaleMode   = BgScaleMode::Cover;
    bgDimming     = 0.45f;
    bgCardOpacity = 0.88f;
    bgBlurAmount  = 0.0f;

    themePreset     = ThemePreset::EmeraldGreen;
    accentPrimary   = { 16.0f / 255.0f, 185.0f / 255.0f, 129.0f / 255.0f };
    accentSecondary = {  0.0f / 255.0f, 230.0f / 255.0f, 118.0f / 255.0f };
    panelColor      = { 17.0f / 255.0f,  29.0f / 255.0f,  22.0f / 255.0f };
    textColor       = {232.0f / 255.0f, 245.0f / 255.0f, 236.0f / 255.0f };

    themeAnimMode       = ThemeAnimMode::Static;
    themeAnimSpeed      = 1.0f;
    themeAnimSaturation = 1.0f;
    themeAnimBrightness = 1.0f;
    gradColor1 = { 16.0f / 255.0f, 185.0f / 255.0f, 129.0f / 255.0f };
    gradColor2 = {  6.0f / 255.0f, 182.0f / 255.0f, 212.0f / 255.0f };
    gradColor3 = {139.0f / 255.0f,  92.0f / 255.0f, 246.0f / 255.0f };
    gradUse3Colors      = false;
    animZoneButtons     = true;
    animZoneCardBorders = true;
    animZoneTitlebar    = true;
    animZoneVisualizer  = true;
}

void AppConfig::Sanitize(const std::string& defaultVideoDir, const std::string& defaultAudioDir) {
    if (outputDirectory.empty()) {
        outputDirectory = defaultVideoDir;
    }
    if (audioDirectory.empty()) {
        audioDirectory = defaultAudioDir.empty() ? outputDirectory : defaultAudioDir;
    }
    monitorIndex         = std::max(0, monitorIndex);
    micVolume                 = SafeFloat(micVolume, 1.0f, 0.0f, 2.5f);
    systemVolume              = SafeFloat(systemVolume, 0.85f, 0.0f, 2.5f);
    discordVolume             = SafeFloat(discordVolume, 1.0f, 0.0f, 2.5f);
    micGainDb                 = SafeFloat(micGainDb, 0.0f, -24.0f, 24.0f);
    noiseSuppressionStrength  = SafeFloat(noiseSuppressionStrength, 0.75f, 0.0f, 1.0f);
    noiseGateThresholdDb      = SafeFloat(noiseGateThresholdDb, -42.0f, -60.0f, -10.0f);
    discordGainDb             = SafeFloat(discordGainDb, 8.0f, -12.0f, 24.0f);
    audioBitrateKbps     = std::clamp(audioBitrateKbps, 96, 320);
    targetFps            = std::clamp(targetFps, 15, 120);
    videoBitrateMbps     = std::clamp(videoBitrateMbps, 2, 80);
    windowWidth          = std::clamp(windowWidth, 920, 3840);
    windowHeight         = std::clamp(windowHeight, 620, 2160);
    region.x             = std::clamp(region.x, 0, 16384);
    region.y             = std::clamp(region.y, 0, 16384);
    region.width         = std::clamp(region.width & ~1, 64, 16384);
    region.height        = std::clamp(region.height & ~1, 64, 16384);

    browserCropTop    = std::clamp(browserCropTop, 0, 400);
    browserCropBottom = std::clamp(browserCropBottom, 0, 400);
    browserCropLeft   = std::clamp(browserCropLeft, 0, 400);
    browserCropRight  = std::clamp(browserCropRight, 0, 400);

    uiSoundsVolume = SafeFloat(uiSoundsVolume, 0.55f, 0.0f, 1.0f);
    uiSoundPreset  = static_cast<UiSoundPreset>(std::clamp(static_cast<int>(uiSoundPreset), 0, 4));

    bgScaleMode   = static_cast<BgScaleMode>(std::clamp(static_cast<int>(bgScaleMode), 0, 2));
    bgDimming     = SafeFloat(bgDimming, 0.45f, 0.0f, 0.90f);
    bgCardOpacity = SafeFloat(bgCardOpacity, 0.88f, 0.25f, 1.0f);
    bgBlurAmount  = SafeFloat(bgBlurAmount, 0.0f, 0.0f, 1.0f);

    themePreset     = static_cast<ThemePreset>(std::clamp(static_cast<int>(themePreset), 0, 6));
    accentPrimary   = SafeColor(accentPrimary,   {16.0f/255.0f, 185.0f/255.0f, 129.0f/255.0f});
    accentSecondary = SafeColor(accentSecondary, { 0.0f/255.0f, 230.0f/255.0f, 118.0f/255.0f});
    panelColor      = SafeColor(panelColor,      {17.0f/255.0f,  29.0f/255.0f,  22.0f/255.0f});
    textColor       = SafeColor(textColor,       {232.0f/255.0f, 245.0f/255.0f, 236.0f/255.0f});

    themeAnimMode       = static_cast<ThemeAnimMode>(std::clamp(static_cast<int>(themeAnimMode), 0, 4));
    themeAnimSpeed      = SafeFloat(themeAnimSpeed, 1.0f, 0.1f, 3.0f);
    themeAnimSaturation = SafeFloat(themeAnimSaturation, 1.0f, 0.2f, 1.5f);
    themeAnimBrightness = SafeFloat(themeAnimBrightness, 1.0f, 0.5f, 1.4f);
    gradColor1          = SafeColor(gradColor1, {16.0f/255.0f, 185.0f/255.0f, 129.0f/255.0f});
    gradColor2          = SafeColor(gradColor2, { 6.0f/255.0f, 182.0f/255.0f, 212.0f/255.0f});
    gradColor3          = SafeColor(gradColor3, {139.0f/255.0f, 92.0f/255.0f, 246.0f/255.0f});
}

bool AppConfig::Load(const std::filesystem::path& path,
                     const std::string& defaultVideoDir,
                     const std::string& defaultAudioDir) {
    *this = AppConfig{};
    Sanitize(defaultVideoDir, defaultAudioDir);
    try {
        std::error_code ec;
        if (!std::filesystem::exists(path, ec) || ec) {
            CSLOG_INFO("Config file not found; using defaults.");
            return false;
        }
        std::ifstream ifs(path);
        if (!ifs.is_open()) return false;

        json j;
        ifs >> j;
        if (!j.is_object()) {
            CSLOG_WARN("Config JSON root is not an object; resetting to safe defaults.");
            *this = AppConfig{};
            Sanitize(defaultVideoDir, defaultAudioDir);
            return false;
        }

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
        auto getColor = [&](const char* key, RgbColor def) {
            if (j.contains(key) && j[key].is_array() && j[key].size() == 3 &&
                j[key][0].is_number() && j[key][1].is_number() && j[key][2].is_number()) {
                return RgbColor{ j[key][0].get<float>(), j[key][1].get<float>(), j[key][2].get<float>() };
            }
            return def;
        };

        activeMode     = static_cast<AppMode>(std::clamp(getInt("activeMode", 0), 0, 3));
        captureSource  = static_cast<CaptureSourceType>(std::clamp(getInt("captureSource", 0), 0, 2));
        captureBackend = static_cast<CaptureBackendPref>(std::clamp(getInt("captureBackend", 0), 0, 1));
        monitorIndex   = getInt("monitorIndex", 0);
        captureCursor  = getBool("captureCursor", true);

        cropBrowserHeader     = getBool("cropBrowserHeader", false);
        browserCropTop        = getInt("browserCropTop", 88);
        browserCropBottom     = getInt("browserCropBottom", 0);
        browserCropLeft       = getInt("browserCropLeft", 0);
        browserCropRight      = getInt("browserCropRight", 0);
        recordWindowAudioOnly = getBool("recordWindowAudioOnly", false);

        if (j.contains("region") && j["region"].is_object()) {
            const auto& r = j["region"];
            if (r.contains("x") && r["x"].is_number_integer()) region.x = r["x"].get<int32_t>();
            if (r.contains("y") && r["y"].is_number_integer()) region.y = r["y"].get<int32_t>();
            if (r.contains("width") && r["width"].is_number_integer()) region.width = r["width"].get<int32_t>();
            if (r.contains("height") && r["height"].is_number_integer()) region.height = r["height"].get<int32_t>();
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

        micGainDb                 = getFloat("micGainDb", 0.0f);
        noiseSuppressionEnabled   = getBool("noiseSuppressionEnabled", true);
        noiseSuppressionStrength  = getFloat("noiseSuppressionStrength", 0.75f);
        whisperSuppressionEnabled = getBool("whisperSuppressionEnabled", true);
        noiseGateEnabled          = getBool("noiseGateEnabled", true);
        noiseGateThresholdDb      = getFloat("noiseGateThresholdDb", -42.0f);
        voiceFormat               = static_cast<VoiceFormat>(std::clamp(getInt("voiceFormat", 0), 0, 3));
        audioBitrateKbps          = getInt("audioBitrateKbps", 192);

        discordMultitrack    = getBool("discordMultitrack", true);
        discordCaptureVideo  = getBool("discordCaptureVideo", false);
        discordAllowFallback = getBool("discordAllowFallback", true);
        discordGainDb        = getFloat("discordGainDb", 8.0f);
        discordAutoBoost     = getBool("discordAutoBoost", true);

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
                const auto& o = j[keyName];
                if (o.contains("modifiers") && o["modifiers"].is_number_unsigned()) {
                    hk.modifiers = o["modifiers"].get<uint32_t>() & (kModAlt | kModCtrl | kModShift);
                }
                if (o.contains("key") && o["key"].is_number_unsigned()) {
                    hk.key = o["key"].get<uint32_t>();
                } else if (o.contains("vk") && o["vk"].is_number_unsigned()) {
                    hk.key = o["vk"].get<uint32_t>();
                }
            }
        };
        loadHotkey("hotkeyRecord", hotkeyRecord);
        loadHotkey("hotkeyPause",  hotkeyPause);
        loadHotkey("hotkeyMute",   hotkeyMute);

        // UI sounds
        uiSoundsEnabled = getBool("uiSoundsEnabled", true);
        uiSoundsVolume  = getFloat("uiSoundsVolume", 0.55f);
        uiSoundPreset   = static_cast<UiSoundPreset>(std::clamp(getInt("uiSoundPreset", 0), 0, 4));

        // Background & Theme
        bgImagePath   = getStr("bgImagePath", "");
        bgScaleMode   = static_cast<BgScaleMode>(std::clamp(getInt("bgScaleMode", 0), 0, 2));
        bgDimming     = getFloat("bgDimming", 0.45f);
        bgCardOpacity = getFloat("bgCardOpacity", 0.88f);
        bgBlurAmount  = getFloat("bgBlurAmount", 0.0f);

        themePreset     = static_cast<ThemePreset>(std::clamp(getInt("themePreset", 0), 0, 6));
        accentPrimary   = getColor("accentPrimary",   accentPrimary);
        accentSecondary = getColor("accentSecondary", accentSecondary);
        panelColor      = getColor("panelColor",      panelColor);
        textColor       = getColor("textColor",       textColor);

        themeAnimMode       = static_cast<ThemeAnimMode>(std::clamp(getInt("themeAnimMode", 0), 0, 4));
        themeAnimSpeed      = getFloat("themeAnimSpeed", 1.0f);
        themeAnimSaturation = getFloat("themeAnimSaturation", 1.0f);
        themeAnimBrightness = getFloat("themeAnimBrightness", 1.0f);
        gradColor1          = getColor("gradColor1", gradColor1);
        gradColor2          = getColor("gradColor2", gradColor2);
        gradColor3          = getColor("gradColor3", gradColor3);
        gradUse3Colors      = getBool("gradUse3Colors", false);
        animZoneButtons     = getBool("animZoneButtons", true);
        animZoneCardBorders = getBool("animZoneCardBorders", true);
        animZoneTitlebar    = getBool("animZoneTitlebar", true);
        animZoneVisualizer  = getBool("animZoneVisualizer", true);

        Sanitize(defaultVideoDir, defaultAudioDir);
        CSLOG_INFO("Loaded config.json successfully.");
        return true;
    } catch (const std::exception& e) {
        CSLOG_WARN("Failed to parse config.json (%s); resetting to safe defaults.", e.what());
        *this = AppConfig{};
        Sanitize(defaultVideoDir, defaultAudioDir);
        return false;
    }
}

bool AppConfig::Save(const std::filesystem::path& path) const {
    try {
        auto colArr = [](const RgbColor& c) { return json::array({c.r, c.g, c.b}); };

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

        j["cropBrowserHeader"]     = cropBrowserHeader;
        j["browserCropTop"]        = browserCropTop;
        j["browserCropBottom"]     = browserCropBottom;
        j["browserCropLeft"]       = browserCropLeft;
        j["browserCropRight"]      = browserCropRight;
        j["recordWindowAudioOnly"] = recordWindowAudioOnly;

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

        j["micGainDb"]                 = micGainDb;
        j["noiseSuppressionEnabled"]   = noiseSuppressionEnabled;
        j["noiseSuppressionStrength"]  = noiseSuppressionStrength;
        j["whisperSuppressionEnabled"] = whisperSuppressionEnabled;
        j["noiseGateEnabled"]          = noiseGateEnabled;
        j["noiseGateThresholdDb"]      = noiseGateThresholdDb;
        j["voiceFormat"]               = static_cast<int>(voiceFormat);
        j["audioBitrateKbps"]          = audioBitrateKbps;

        j["discordMultitrack"]    = discordMultitrack;
        j["discordCaptureVideo"]  = discordCaptureVideo;
        j["discordAllowFallback"] = discordAllowFallback;
        j["discordGainDb"]        = discordGainDb;
        j["discordAutoBoost"]     = discordAutoBoost;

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

        j["uiSoundsEnabled"] = uiSoundsEnabled;
        j["uiSoundsVolume"]  = uiSoundsVolume;
        j["uiSoundPreset"]   = static_cast<int>(uiSoundPreset);

        j["bgImagePath"]   = bgImagePath;
        j["bgScaleMode"]   = static_cast<int>(bgScaleMode);
        j["bgDimming"]     = bgDimming;
        j["bgCardOpacity"] = bgCardOpacity;
        j["bgBlurAmount"]  = bgBlurAmount;

        j["themePreset"]     = static_cast<int>(themePreset);
        j["accentPrimary"]   = colArr(accentPrimary);
        j["accentSecondary"] = colArr(accentSecondary);
        j["panelColor"]      = colArr(panelColor);
        j["textColor"]       = colArr(textColor);

        j["themeAnimMode"]       = static_cast<int>(themeAnimMode);
        j["themeAnimSpeed"]      = themeAnimSpeed;
        j["themeAnimSaturation"] = themeAnimSaturation;
        j["themeAnimBrightness"] = themeAnimBrightness;
        j["gradColor1"]          = colArr(gradColor1);
        j["gradColor2"]          = colArr(gradColor2);
        j["gradColor3"]          = colArr(gradColor3);
        j["gradUse3Colors"]      = gradUse3Colors;
        j["animZoneButtons"]     = animZoneButtons;
        j["animZoneCardBorders"] = animZoneCardBorders;
        j["animZoneTitlebar"]    = animZoneTitlebar;
        j["animZoneVisualizer"]  = animZoneVisualizer;

        if (path.has_parent_path()) {
            std::filesystem::create_directories(path.parent_path());
        }
        // Atomic-style write via temp file to prevent corrupted config on abrupt power loss
        std::filesystem::path tmpPath = path;
        tmpPath += ".tmp";
        {
            std::ofstream ofs(tmpPath, std::ios::out | std::ios::trunc);
            if (!ofs.is_open()) return false;
            ofs << j.dump(2);
            ofs.flush();
            if (!ofs.good()) return false;
        }
        std::error_code ec;
        std::filesystem::rename(tmpPath, path, ec);
        if (ec) {
            std::filesystem::copy_file(tmpPath, path, std::filesystem::copy_options::overwrite_existing, ec);
            std::filesystem::remove(tmpPath, ec);
        }
        return !ec;
    } catch (const std::exception& e) {
        CSLOG_ERROR("Failed to save config.json: %s", e.what());
        return false;
    }
}

} // namespace camscreen
