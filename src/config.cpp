#include "config.h"
#include <algorithm>
#include <cstdio>
#include <cwctype>

static ModConfig g_cfg;

ModConfig& GetConfig() { return g_cfg; }

const char* BorderModeName(BorderMode m) {
    switch (m) {
        case BorderMode::AutoTheme:   return "AutoTheme";
        case BorderMode::Hybrid:      return "Hybrid";
        case BorderMode::FrameImage:  return "FrameImage";
        case BorderMode::AmbientBlur: return "AmbientBlur";
        case BorderMode::BlackBars:   return "BlackBars";
        default:                      return "Hybrid";
    }
}

const wchar_t* BorderModeNameW(BorderMode m) {
    switch (m) {
        case BorderMode::AutoTheme:   return L"场景自适应动态边框 (AutoTheme)";
        case BorderMode::Hybrid:      return L"实时画面模糊+复古粗边框 (Hybrid)";
        case BorderMode::FrameImage:  return L"自定义边框背景图 (Frame)";
        case BorderMode::AmbientBlur: return L"实时同色调模糊+立体边线 (AmbientBlur)";
        case BorderMode::BlackBars:   return L"经典纯黑边 (Black)";
        default:                      return L"Hybrid";
    }
}

const char* SceneThemeName(SceneTheme t) {
    switch (t) {
        case SceneTheme::SnowDay:      return "SnowDay";
        case SceneTheme::SnowCloudy:   return "SnowCloudy";
        case SceneTheme::IndoorWarm:   return "IndoorWarm";
        case SceneTheme::IndoorSchool: return "IndoorSchool";
        case SceneTheme::SunsetDusk:   return "SunsetDusk";
        case SceneTheme::NightSnow:    return "NightSnow";
        case SceneTheme::NightIndoor:  return "NightIndoor";
        default:                       return "SnowDay";
    }
}

const wchar_t* SceneThemeNameW(SceneTheme t) {
    switch (t) {
        case SceneTheme::SnowDay:      return L"冬日晴雪";
        case SceneTheme::SnowCloudy:   return L"阴雪寒冬";
        case SceneTheme::IndoorWarm:   return L"木质卧室/温馨室内";
        case SceneTheme::IndoorSchool: return L"校园/医院室内";
        case SceneTheme::SunsetDusk:   return L"冬暮夕阳";
        case SceneTheme::NightSnow:    return L"低亮夜雪";
        case SceneTheme::NightIndoor:  return L"月光暗木室内";
        default:                       return L"冬日晴雪";
    }
}

static bool HasImageExt(const std::wstring& name) {
    auto dot = name.find_last_of(L'.');
    if (dot == std::wstring::npos) return false;
    std::wstring ext = name.substr(dot);
    for (auto& c : ext) c = (wchar_t)towlower(c);
    return ext == L".png" || ext == L".jpg" || ext == L".jpeg" || ext == L".bmp";
}

static bool StartsWithI(const std::wstring& s, const std::wstring& prefix) {
    if (s.size() < prefix.size()) return false;
    for (size_t i = 0; i < prefix.size(); ++i) {
        if (towlower(s[i]) != towlower(prefix[i])) return false;
    }
    return true;
}

static float ReadIniFloat(const wchar_t* sec, const wchar_t* key, float defVal, const wchar_t* path) {
    wchar_t buf[64] = {};
    GetPrivateProfileStringW(sec, key, L"", buf, 64, path);
    if (buf[0] == 0) return defVal;
    return (float)_wtof(buf);
}

static const wchar_t* kThemeIniKeys[7] = {
    L"SnowDay", L"SnowCloudy", L"IndoorWarm", L"IndoorSchool",
    L"SunsetDusk", L"NightSnow", L"NightIndoor"
};

static const wchar_t* kThemeDefaults[7] = {
    L"theme_01_snow_day.png",
    L"theme_02_snow_cloudy.png",
    L"frame_02_indoor_cozy_soft.png",
    L"theme_04_indoor_school.png",
    L"frame_03_sunset_dusk_soft.png",
    L"theme_06_night_snow.png",
    L"theme_07_night_indoor.png"
};

void Config_Init(HMODULE selfModule) {
    wchar_t path[MAX_PATH] = {};
    if (GetModuleFileNameW(selfModule, path, MAX_PATH) > 0) {
        std::wstring full(path);
        auto slash = full.find_last_of(L"\\/");
        g_cfg.gameDir = (slash != std::wstring::npos) ? full.substr(0, slash) : L".";
    } else {
        g_cfg.gameDir = L".";
    }
    g_cfg.iniPath = g_cfg.gameDir + L"\\kanon_cg_frame.ini";
    g_cfg.framesDir = g_cfg.gameDir + L"\\cg_frames";
    Config_Load();
    Config_ScanFrames();
}

void Config_Load() {
    const wchar_t* p = g_cfg.iniPath.c_str();
    if (GetFileAttributesW(p) == INVALID_FILE_ATTRIBUTES) {
        Config_Save();
    }

    g_cfg.enabled = GetPrivateProfileIntW(L"General", L"Enabled", 1, p) != 0;
    g_cfg.uncropDailyBG = GetPrivateProfileIntW(L"General", L"UncropDailyBG", 1, p) != 0;

    wchar_t modeBuf[64] = {};
    GetPrivateProfileStringW(L"General", L"BorderMode", L"AutoTheme", modeBuf, 64, p);
    if (_wcsicmp(modeBuf, L"AutoTheme") == 0 || _wcsicmp(modeBuf, L"0") == 0) g_cfg.mode = BorderMode::AutoTheme;
    else if (_wcsicmp(modeBuf, L"Hybrid") == 0 || _wcsicmp(modeBuf, L"1") == 0) g_cfg.mode = BorderMode::Hybrid;
    else if (_wcsicmp(modeBuf, L"FrameImage") == 0 || _wcsicmp(modeBuf, L"2") == 0) g_cfg.mode = BorderMode::FrameImage;
    else if (_wcsicmp(modeBuf, L"AmbientBlur") == 0 || _wcsicmp(modeBuf, L"3") == 0) g_cfg.mode = BorderMode::AmbientBlur;
    else if (_wcsicmp(modeBuf, L"BlackBars") == 0 || _wcsicmp(modeBuf, L"4") == 0) g_cfg.mode = BorderMode::BlackBars;
    else g_cfg.mode = BorderMode::AutoTheme;

    wchar_t frameBuf[MAX_PATH] = {};
    GetPrivateProfileStringW(L"General", L"FrameImage", L"theme_01_snow_day.png", frameBuf, MAX_PATH, p);
    g_cfg.preferredFrame = frameBuf;

    wchar_t ovBuf[MAX_PATH] = {};
    GetPrivateProfileStringW(L"General", L"OverlayImage", L"overlay_01_kanon_frost_lace.png", ovBuf, MAX_PATH, p);
    g_cfg.overlayFile = ovBuf;

    for (int i = 0; i < 7; ++i) {
        wchar_t tb[MAX_PATH] = {};
        GetPrivateProfileStringW(L"AutoTheme", kThemeIniKeys[i], kThemeDefaults[i], tb, MAX_PATH, p);
        g_cfg.themeFiles[i] = tb;
    }

    g_cfg.blurDarken = ReadIniFloat(L"AmbientBlur", L"Darken", 0.36f, p);
    g_cfg.blurSaturation = ReadIniFloat(L"AmbientBlur", L"Saturation", 0.88f, p);
    g_cfg.vignetteStrength = ReadIniFloat(L"AmbientBlur", L"Vignette", 0.42f, p);
    g_cfg.drawDividerLine = GetPrivateProfileIntW(L"AmbientBlur", L"DividerLine", 1, p) != 0;
    g_cfg.borderInGallery = GetPrivateProfileIntW(L"General", L"BorderInGallery", 1, p) != 0;

    g_cfg.showWindowTitleHint = GetPrivateProfileIntW(L"General", L"ShowTitleHint", 1, p) != 0;
    g_cfg.debugLog = GetPrivateProfileIntW(L"General", L"DebugLog", 0, p) != 0;

    g_cfg.keyToggleMod = GetPrivateProfileIntW(L"Hotkeys", L"ToggleMod", VK_F6, p);
    g_cfg.keyCycleMode = GetPrivateProfileIntW(L"Hotkeys", L"CycleMode", VK_F7, p);
    g_cfg.keyCycleFrame = GetPrivateProfileIntW(L"Hotkeys", L"CycleFrame", VK_F8, p);
    g_cfg.keyReload = GetPrivateProfileIntW(L"Hotkeys", L"Reload", VK_F9, p);
    g_cfg.keyToggleAutoTheme = GetPrivateProfileIntW(L"Hotkeys", L"ToggleAutoTheme", VK_F11, p);
}

void Config_Save() {
    const wchar_t* p = g_cfg.iniPath.c_str();
    WritePrivateProfileStringW(L"General", L"Enabled", g_cfg.enabled ? L"1" : L"0", p);
    WritePrivateProfileStringW(L"General", L"UncropDailyBG", g_cfg.uncropDailyBG ? L"1" : L"0", p);
    wchar_t modeW[32] = {};
    switch (g_cfg.mode) {
        case BorderMode::AutoTheme:   wcscpy(modeW, L"AutoTheme"); break;
        case BorderMode::Hybrid:      wcscpy(modeW, L"Hybrid"); break;
        case BorderMode::FrameImage:  wcscpy(modeW, L"FrameImage"); break;
        case BorderMode::AmbientBlur: wcscpy(modeW, L"AmbientBlur"); break;
        case BorderMode::BlackBars:   wcscpy(modeW, L"BlackBars"); break;
        default:                      wcscpy(modeW, L"AutoTheme"); break;
    }
    WritePrivateProfileStringW(L"General", L"BorderMode", modeW, p);

    if (!g_cfg.frameFiles.empty() && g_cfg.frameIndex >= 0 && g_cfg.frameIndex < (int)g_cfg.frameFiles.size()) {
        g_cfg.preferredFrame = g_cfg.frameFiles[g_cfg.frameIndex];
    }
    if (!g_cfg.overlayFiles.empty() && g_cfg.overlayIndex >= 0 && g_cfg.overlayIndex < (int)g_cfg.overlayFiles.size()) {
        g_cfg.overlayFile = g_cfg.overlayFiles[g_cfg.overlayIndex];
    }
    WritePrivateProfileStringW(L"General", L"FrameImage", g_cfg.preferredFrame.c_str(), p);
    WritePrivateProfileStringW(L"General", L"OverlayImage", g_cfg.overlayFile.c_str(), p);
    WritePrivateProfileStringW(L"General", L"BorderInGallery", g_cfg.borderInGallery ? L"1" : L"0", p);
    WritePrivateProfileStringW(L"General", L"ShowTitleHint", g_cfg.showWindowTitleHint ? L"1" : L"0", p);
    WritePrivateProfileStringW(L"General", L"DebugLog", g_cfg.debugLog ? L"1" : L"0", p);

    for (int i = 0; i < 7; ++i) {
        WritePrivateProfileStringW(L"AutoTheme", kThemeIniKeys[i], g_cfg.themeFiles[i].c_str(), p);
    }

    wchar_t numBuf[32];
    swprintf(numBuf, 32, L"%.2f", g_cfg.blurDarken);
    WritePrivateProfileStringW(L"AmbientBlur", L"Darken", numBuf, p);
    swprintf(numBuf, 32, L"%.2f", g_cfg.blurSaturation);
    WritePrivateProfileStringW(L"AmbientBlur", L"Saturation", numBuf, p);
    swprintf(numBuf, 32, L"%.2f", g_cfg.vignetteStrength);
    WritePrivateProfileStringW(L"AmbientBlur", L"Vignette", numBuf, p);
    WritePrivateProfileStringW(L"AmbientBlur", L"DividerLine", g_cfg.drawDividerLine ? L"1" : L"0", p);

    swprintf(numBuf, 32, L"%d", g_cfg.keyToggleMod);
    WritePrivateProfileStringW(L"Hotkeys", L"ToggleMod", numBuf, p);
    swprintf(numBuf, 32, L"%d", g_cfg.keyCycleMode);
    WritePrivateProfileStringW(L"Hotkeys", L"CycleMode", numBuf, p);
    swprintf(numBuf, 32, L"%d", g_cfg.keyCycleFrame);
    WritePrivateProfileStringW(L"Hotkeys", L"CycleFrame", numBuf, p);
    swprintf(numBuf, 32, L"%d", g_cfg.keyReload);
    WritePrivateProfileStringW(L"Hotkeys", L"Reload", numBuf, p);
    swprintf(numBuf, 32, L"%d", g_cfg.keyToggleAutoTheme);
    WritePrivateProfileStringW(L"Hotkeys", L"ToggleAutoTheme", numBuf, p);
}

void Config_ScanFrames() {
    g_cfg.frameFiles.clear();
    g_cfg.overlayFiles.clear();
    std::wstring pat = g_cfg.framesDir + L"\\*";
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(pat.c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
                std::wstring name(fd.cFileName);
                if (HasImageExt(name)) {
                    if (StartsWithI(name, L"overlay_")) {
                        g_cfg.overlayFiles.push_back(name);
                    } else {
                        g_cfg.frameFiles.push_back(name);
                    }
                }
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    std::sort(g_cfg.frameFiles.begin(), g_cfg.frameFiles.end());
    std::sort(g_cfg.overlayFiles.begin(), g_cfg.overlayFiles.end());

    g_cfg.frameIndex = 0;
    for (size_t i = 0; i < g_cfg.frameFiles.size(); ++i) {
        if (_wcsicmp(g_cfg.frameFiles[i].c_str(), g_cfg.preferredFrame.c_str()) == 0) {
            g_cfg.frameIndex = (int)i;
            break;
        }
    }

    g_cfg.overlayIndex = 0;
    for (size_t i = 0; i < g_cfg.overlayFiles.size(); ++i) {
        if (_wcsicmp(g_cfg.overlayFiles[i].c_str(), g_cfg.overlayFile.c_str()) == 0) {
            g_cfg.overlayIndex = (int)i;
            break;
        }
    }
}
