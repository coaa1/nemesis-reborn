#include "game/GameOptions.h"

#include "app/Application.h"
#include "app/GameSession.h"
#include "base/StandardContainers.h"
#include "engine/ThreadManager.h"
#include "game/GameSoundManager.h"
#include "game/PlayerProfile.h"
#include "game/ScriptAI.h"
#include "game/ScriptMap.h"
#include "game/Settlement.h"
#include "game/SimulationCommand.h"
#include "graphics/CursorManager.h"
#include "platform/DisplayResolution.h"
#include "platform/WindowEventDispatcher.h"
#include "resource/IndexedHandlePool.h"
#include "resource/IniConfiguration.h"
#include "ui/MapView.h"
#include "ui/MultiplayerLobby.h"
#include "ui/OptionsDialog.h"
#include "ui/ScriptInterface.h"
#include "ui/SelectionController.h"
#include "world/RandomMapGenerator.h"
#include "world/World.h"

#include "stl/vector.h"

namespace
{
constexpr int NoResolutionSelection = -1;
constexpr int MinimumGameSpeed = 700;
constexpr int MaximumGameSpeed = 3000;
constexpr unsigned int GameSpeedScale = 2301;
constexpr int OptionPercentageRange = 100;
constexpr int DefaultPercentage = 50;
constexpr int DefaultGameSpeedPosition = 14;

enum SoundCategory
{
    MusicCategory = 1,
    NatureCategory = 2,
    SpeechCategory = 3,
    EffectsCategory = 4,
    SecondarySpeechCategory = 5,
    SecondaryEffectsCategory = 6,
    TertiaryEffectsCategory = 7,
    SecondaryNatureCategory = 8,
    AdditionalEffectsCategory = 10
};

int ScaleGameSpeedPosition(int speed)
{
    const unsigned int scaled = (static_cast<unsigned int>(speed) - MinimumGameSpeed) * OptionPercentageRange;
    return static_cast<int>(scaled) / static_cast<int>(GameSpeedScale);
}

const unsigned short DisplayPixelFormat16Bit = 3;
const unsigned int UnspecifiedGameSpeed = static_cast<unsigned int>(-1);

bool EqualOptions(const GameOptions& left, const GameOptions& right)
{
    return left.reverseSpeakers == right.reverseSpeakers &&
           left.noObjectAnimations == right.noObjectAnimations &&
           left.noWaterAnimation == right.noWaterAnimation &&
           left.music == right.music &&
           left.soundFX == right.soundFX &&
           left.natureSounds == right.natureSounds &&
           left.speech == right.speech &&
           left.conversations == right.conversations &&
           left.gameSpeed == right.gameSpeed &&
           left.scrollSpeed == right.scrollSpeed &&
           left.soundVolume == right.soundVolume &&
           left.musicVolume == right.musicVolume &&
           left.speechVolume == right.speechVolume &&
           left.resolutionIndex == right.resolutionIndex;
}

void RefreshSettlementMapIcons()
{
    ThreadRecord refresh;
    refresh.ownerArrayIndex = 0;
    refresh.owner = nullptr;
    refresh.id = 0;
    refresh.scheduledTime = 0;
    World* world = g_world;
    for (int index = 0; index < static_cast<int>(world->settlements.size()); ++index)
    {
        if (world->settlements.empty())
            continue;
        CVXSettlement* settlement = world->settlements[index];
        if (!settlement)
            continue;
        settlement->CreateMapIcon(&refresh);
        world = g_world;
    }
}

bool TryApplySelectedResolution(int resolutionIndex)
{
    unsigned short width = static_cast<unsigned short>(g_displayResolutionsBegin[resolutionIndex].width);
    unsigned short height = static_cast<unsigned short>(g_displayResolutionsBegin[resolutionIndex].height);
    unsigned short currentWidth;
    unsigned short currentHeight;
    unsigned short currentFormat;
    WindowEventDispatcher* input = g_keyboardInput;
    bool validMode = input->GetDisplayModeDimensionsAndPixelFormat(
        input->GetCurrentDisplayMode(), &currentWidth, &currentHeight, &currentFormat) != 0;
    bool changeResolution = !validMode || width != static_cast<short>(currentWidth) ||
                            height != static_cast<short>(currentHeight) ||
                            static_cast<short>(currentFormat) != DisplayPixelFormat16Bit;
    SelectCursor("wait");
    if (!changeResolution)
    {
        SelectCursor("default");
        return true;
    }

    int centerX;
    int centerY;
    if (g_game)
    {
        centerX = (g_mapView->viewport.left + g_mapView->viewport.right) / 2;
        centerY = (g_mapView->viewport.top + g_mapView->viewport.bottom) / 2;
        g_game->DestroyGameInterface();
    }
    if (static_cast<short>(ConfigureDisplayViewport(true, width, height)) == NoResolutionSelection)
    {
        SelectCursor("default");
        return false;
    }

    g_menuRestartRequested = 1;
    if (g_game)
    {
        g_game->CreateGameInterface();
        g_mapView->CenterOn(centerX, centerY, 0);
        RefreshSettlementMapIcons();
    }
    SelectCursor("default");
    return true;
}

const unsigned short NoSelectedResolutionWidth = 0xffff;
constexpr unsigned int SettingsSectionIndexSize = 32;
constexpr unsigned int SettingsEntryIndexSize = 128;

// The three resolution pointers are declared one by one, but together they are the storage of one vector.
stl::vector<DisplayResolution>& AvailableResolutions()
{
    return reinterpret_cast<stl::vector<DisplayResolution>&>(g_displayResolutionsBegin);
}

bool HasMenuSettings()
{
    return g_menuFrame && g_menuFrame->settings;
}

// The menu keeps the settings file open; outside of it a temporary copy is loaded.
IniFile* OpenSettings(const char* filename)
{
    if (HasMenuSettings())
        return g_menuFrame->settings;

    IniFile* settings = new IniFile(SettingsSectionIndexSize, SettingsEntryIndexSize, g_memoryPointerPool, false);
    settings->LoadFromFile(filename);
    return settings;
}
}

void InitializeOptionsDefaults()
{
    g_options.reverseSpeakers = 0;
    g_options.noObjectAnimations = 0;
    g_options.noWaterAnimation = 0;
    g_options.music = 1;
    g_options.soundFX = 1;
    g_options.natureSounds = 1;
    g_options.speech = 1;
    g_options.conversations = 1;
    g_options.gameSpeed = DefaultGameSpeedPosition;
    g_options.scrollSpeed = DefaultPercentage;
    g_options.soundVolume = DefaultPercentage;
    g_options.musicVolume = DefaultPercentage;
    g_options.speechVolume = DefaultPercentage;
    g_options.resolutionIndex = NoResolutionSelection;
}

bool ApplyOptions(GameOptions* settings)
{
    ApplySoundOptions(settings);
    if (EqualOptions(*settings, g_options))
        return true;

    if (settings->resolutionIndex != g_optionsDisplayModeIndex)
    {
        bool restoreResolutionSelection = settings->resolutionIndex == NoResolutionSelection;
        if (!restoreResolutionSelection)
            restoreResolutionSelection = !TryApplySelectedResolution(settings->resolutionIndex);
        if (restoreResolutionSelection && g_invalidCompressionArgumentError)
            settings->resolutionIndex = g_optionsDisplayModeIndex;
    }

    if (g_game && g_editableGameSettings->gameSpeed == UnspecifiedGameSpeed)
    {
        CVXCmdSetSpeed* command = new CVXCmdSetSpeed;
        command->Submit(g_game->currentPlayer);
        command->speed = static_cast<int>(static_cast<unsigned int>(settings->gameSpeed) * GameSpeedScale) /
                         100 + MinimumGameSpeed;
        g_game->EnqueueLocalCommand(command);
    }
    g_options = *settings;
    return true;
}

void RefreshOptionsFromRuntime()
{
    g_options.Load();
    unsigned short width;
    unsigned short height;
    unsigned short pixelFormat;
    WindowEventDispatcher* input = g_keyboardInput;
    g_keyboardInput->GetDisplayModeDimensionsAndPixelFormat(
        input->GetCurrentDisplayMode(), &width, &height, &pixelFormat);

    short resolutionIndex = 0;
    int resolutionCount = static_cast<int>(g_displayResolutionsEnd - g_displayResolutionsBegin);
    if (static_cast<short>(pixelFormat) == DisplayPixelFormat16Bit)
    {
        short searchCount = static_cast<short>(resolutionCount);
        for (; resolutionIndex < searchCount; ++resolutionIndex)
        {
            const DisplayResolution& resolution = g_displayResolutionsBegin[resolutionIndex];
            if (resolution.width == static_cast<short>(width) && resolution.height == static_cast<short>(height))
                break;
        }
    }
    if (resolutionIndex < resolutionCount)
        g_optionsDisplayModeIndex = resolutionIndex;
    else if (g_optionsDisplayModeIndex != NoResolutionSelection)
        ApplyOptions(&g_options);

    if (g_game)
    {
        int speed = g_game->gameTime.gameSpeed;
        if (speed < MinimumGameSpeed)
            speed = MinimumGameSpeed;
        else if (speed > MaximumGameSpeed)
            speed = MaximumGameSpeed;
        g_optionsScaledRangePosition = ((speed - MinimumGameSpeed) * 100) / static_cast<int>(GameSpeedScale);
    }
}

void GameOptions::SetScaledOptionPosition(int input)
{
    gameSpeed = ScaleGameSpeedPosition(input);
}

void ApplySoundOptions(const GameOptions* settings)
{
    g_soundManager->SetCategoryEnabled(MusicCategory, settings->music);
    g_soundManager->SetCategoryEnabled(NatureCategory, settings->natureSounds);
    g_soundManager->SetCategoryEnabled(SecondaryNatureCategory, settings->natureSounds);
    g_soundManager->SetCategoryEnabled(SpeechCategory, settings->speech);
    g_soundManager->SetCategoryEnabled(EffectsCategory, settings->soundFX);
    g_soundManager->SetCategoryEnabled(AdditionalEffectsCategory, settings->soundFX);
    g_soundManager->SetCategoryEnabled(SecondarySpeechCategory, settings->speech);
    g_soundManager->SetCategoryEnabled(SecondaryEffectsCategory, settings->soundFX);
    g_soundManager->SetCategoryEnabled(TertiaryEffectsCategory, settings->soundFX);
    g_soundManager->SetCategoryVolume(MusicCategory, static_cast<unsigned short>(settings->musicVolume));
    g_soundManager->SetCategoryVolume(NatureCategory, static_cast<unsigned short>(settings->soundVolume));
    g_soundManager->SetCategoryVolume(SecondaryNatureCategory, static_cast<unsigned short>(settings->soundVolume));
    g_soundManager->SetCategoryVolume(SpeechCategory, static_cast<unsigned short>(settings->speechVolume));
    g_soundManager->SetCategoryVolume(EffectsCategory, static_cast<unsigned short>(settings->soundVolume));
    g_soundManager->SetCategoryVolume(AdditionalEffectsCategory, static_cast<unsigned short>(settings->soundVolume));
    g_soundManager->SetCategoryVolume(SecondarySpeechCategory, static_cast<unsigned short>(settings->speechVolume));
    g_soundManager->SetCategoryVolume(SecondaryEffectsCategory, static_cast<unsigned short>(settings->soundVolume));
    g_soundManager->SetCategoryVolume(TertiaryEffectsCategory, static_cast<unsigned short>(settings->soundVolume));
    g_soundManager->SetReverseSpeakers(settings->reverseSpeakers);
    g_soundManager->UpdateChannelVolumesAndPanning();
}

void GetSelectedResolution(unsigned short* width, unsigned short* height)
{
    LoadAvailableResolutions();
    if (g_options.resolutionIndex == NoResolutionSelection)
    {
        *width = NoSelectedResolutionWidth;
        return;
    }

    *width = static_cast<unsigned short>(g_displayResolutionsBegin[g_options.resolutionIndex].width);
    *height = static_cast<unsigned short>(g_displayResolutionsBegin[g_options.resolutionIndex].height);
}

bool LoadAvailableResolutions()
{
    stl::vector<DisplayResolution>& resolutions = AvailableResolutions();
    if (resolutions.size() > 0)
        return true;

    char key[64];
    int index = 1;
    sprintf(key, "Res%d_x", index);
    while (g_gameplayConfiguration->GetString("Resolutions", key))
    {
        DisplayResolution resolution;
        g_gameplayConfiguration->ReadInteger("Resolutions", key, &resolution.width);
        sprintf(key, "Res%d_y", index);
        g_gameplayConfiguration->ReadInteger("Resolutions", key, &resolution.height);
        resolutions.push_back(resolution);
        ++index;
        sprintf(key, "Res%d_x", index);
    }
    return resolutions.size() > 0;
}

void GameOptions::Load()
{
    IniFile* settings = OpenSettings("settings.ini");
    IniConfiguration* configuration = settings->GetConfiguration();
    if (configuration->GetString("Options", "Resolution"))
    {
        configuration->ReadInteger("Options", "ReverseSpeakers", &reverseSpeakers);
        configuration->ReadInteger("Options", "NoObjectAnimations", &noObjectAnimations);
        configuration->ReadInteger("Options", "NoWaterAnimation", &noWaterAnimation);
        configuration->ReadInteger("Options", "Music", &music);
        configuration->ReadInteger("Options", "SoundFX", &soundFX);
        configuration->ReadInteger("Options", "NatureSounds", &natureSounds);
        configuration->ReadInteger("Options", "Speech", &speech);
        configuration->ReadInteger("Options", "Conversations", &conversations);
        configuration->ReadInteger("Options", "GameSpeed", &gameSpeed);
        configuration->ReadInteger("Options", "ScrollSpeed", &scrollSpeed);
        configuration->ReadInteger("Options", "SoundVolume", &soundVolume);
        configuration->ReadInteger("Options", "MusicVolume", &musicVolume);
        configuration->ReadInteger("Options", "SpeechVolume", &speechVolume);
        configuration->ReadInteger("Options", "Resolution", &resolutionIndex);
    }

    if (!HasMenuSettings())
        delete settings;
}

void GameOptions::Save()
{
    IniFile* settings = OpenSettings("Settings.ini");
    IniConfiguration* configuration = settings->GetConfiguration();
    configuration->SetInteger("Options", "ReverseSpeakers", reverseSpeakers);
    configuration->SetInteger("Options", "NoObjectAnimations", noObjectAnimations);
    configuration->SetInteger("Options", "NoWaterAnimation", noWaterAnimation);
    configuration->SetInteger("Options", "Music", music);
    configuration->SetInteger("Options", "SoundFX", soundFX);
    configuration->SetInteger("Options", "NatureSounds", natureSounds);
    configuration->SetInteger("Options", "Speech", speech);
    configuration->SetInteger("Options", "Conversations", conversations);
    configuration->SetInteger("Options", "GameSpeed", gameSpeed);
    configuration->SetInteger("Options", "ScrollSpeed", scrollSpeed);
    configuration->SetInteger("Options", "SoundVolume", soundVolume);
    configuration->SetInteger("Options", "MusicVolume", musicVolume);
    configuration->SetInteger("Options", "SpeechVolume", speechVolume);
    configuration->SetInteger("Options", "Resolution", resolutionIndex);

    if (!HasMenuSettings())
    {
        configuration->SaveToFile("Settings.ini");
        delete settings;
    }
}
