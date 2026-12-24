#pragma once

struct DisplayResolution;
class GameOptions;

#pragma pack(push, 2)
// Fourteen integer game options supporting INI loading and saving.
class GameOptions
{
public:
    void SetScaledOptionPosition(int input);
    void Load();
    void Save();

    int reverseSpeakers;
    int noObjectAnimations;
    int noWaterAnimation;
    int music;
    int soundFX;
    int natureSounds;
    int speech;
    int conversations;
    int gameSpeed;
    int scrollSpeed;
    int soundVolume;
    int musicVolume;
    int speechVolume;
    int resolutionIndex;
};
#pragma pack(pop)

void InitializeOptionsDefaults();
bool ApplyOptions(GameOptions* settings);
void RefreshOptionsFromRuntime();
void ApplySoundOptions(const GameOptions* settings);
void GetSelectedResolution(unsigned short* width, unsigned short* height);
bool LoadAvailableResolutions();

extern DisplayResolution* g_displayResolutionsBegin;
extern int g_optionsFirstEnabledSetting;
extern int g_optionsSecondEnabledSetting;
extern int g_optionsThirdEnabledSetting;
extern int g_optionsFourthEnabledSetting;
extern int g_optionsFifthEnabledSetting;
extern int g_optionsScaledRangePosition;
extern int g_optionsSecondMidpointSetting;
extern int g_optionsThirdMidpointSetting;
extern int g_optionsFourthMidpointSetting;
extern int g_optionsDisplayModeIndex;
extern int g_menuRestartRequested;
