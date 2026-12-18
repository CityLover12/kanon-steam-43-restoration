#pragma once
#include <windows.h>
#include <string>
#include <vector>

enum class BorderMode : int {
    AutoTheme = 0,    // Undertale-style automatic 7-theme scene-adaptive 2000s border (with smooth cross-fade!)
    Hybrid = 1,       // Live color-matched game blur + switchable crisp 2000s retro bezel overlay (F8 switches bezel!)
    FrameImage = 2,   // Locked custom border background from cg_frames/ (F8 switches frame image!)
    AmbientBlur = 3,  // Live cached edge ambient blur + sculpted built-in metallic bezel
    BlackBars = 4,    // Classic pure black pillarboxes
    Count = 5
};

enum class SceneTheme : int {
    SnowDay = 0,
    SnowCloudy = 1,
    IndoorWarm = 2,
    IndoorSchool = 3,
    SunsetDusk = 4,
    NightSnow = 5,
    NightIndoor = 6,
    Count = 7
};

struct ModConfig {
    bool enabled = true;
    bool uncropDailyBG = true;                // Also uncrop 1280x960 daily 4:3 BGs from modded BGCG.PAK
    BorderMode mode = BorderMode::AutoTheme;  // Default: Exact scene-adaptive 2000s borders!
    BorderMode prevManualMode = BorderMode::Hybrid;

    int frameIndex = 0;
    std::wstring preferredFrame;              // Preferred full-frame image inside cg_frames/
    int overlayIndex = 0;
    std::wstring overlayFile = L"overlay_01_kanon_frost_lace.png"; // Preferred bezel overlay inside cg_frames/

    // 7 AutoTheme filenames inside cg_frames/ (optional: if missing in Lite edition, AutoTheme uses Live Blur + scene-matched bezel!)
    std::wstring themeFiles[7] = {
        L"theme_01_snow_day.png",
        L"theme_02_snow_cloudy.png",
        L"frame_02_indoor_cozy_soft.png",
        L"theme_04_indoor_school.png",
        L"frame_03_sunset_dusk_soft.png",
        L"theme_06_night_snow.png",
        L"theme_07_night_indoor.png"
    };

    float blurDarken = 0.36f;                 // How much to darken ambient blur side panels (0..1)
    float blurSaturation = 0.88f;             // Slight desaturation so side bars never steal focus
    float vignetteStrength = 0.42f;           // Outer & inner vignette strength
    bool drawDividerLine = true;              // Sculpted metallic bezel divider in AmbientBlur mode
    bool borderInGallery = true;              // Also show borders in CGGallery when zoomed out to 4:3
    bool showWindowTitleHint = true;          // Briefly show current mode/bezel in window title on hotkey press
    bool debugLog = false;

    int keyToggleMod = VK_F6;
    int keyCycleMode = VK_F7;
    int keyCycleFrame = VK_F8;
    int keyReload = VK_F9;
    int keyToggleAutoTheme = VK_F11;

    std::wstring gameDir;
    std::wstring iniPath;
    std::wstring framesDir;
    std::vector<std::wstring> frameFiles;     // Selectable full border images (excluding overlay_*)
    std::vector<std::wstring> overlayFiles;   // Selectable transparent bezel overlays (overlay_*)
};

ModConfig& GetConfig();
void Config_Init(HMODULE selfModule);
void Config_Load();
void Config_Save();
void Config_ScanFrames();
const char* BorderModeName(BorderMode m);
const wchar_t* BorderModeNameW(BorderMode m);
const char* SceneThemeName(SceneTheme t);
const wchar_t* SceneThemeNameW(SceneTheme t);
