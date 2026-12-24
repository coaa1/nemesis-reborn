#include "ui/StatisticsWindow.h"

#include "app/GameSession.h"
#include "base/Geometry.h"
#include "base/TextParsing.h"
#include "editor/BuildingImportDialog.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/PlayerStatistics.h"
#include "game/ScriptAI.h"
#include "game/ScriptEnvironment.h"
#include "graphics/VXImage.h"
#include "resource/TranslationTable.h"
#include "ui/Dialog.h"
#include "ui/Frame.h"
#include "ui/MultiplayerLobby.h"
#include "ui/ScriptInterface.h"
#include "ui/TextControl.h"
#include "ui/Window.h"
#include "world/MapResourceData.h"

#include "stl/algorithm.h"
#include "stl/string.h"

namespace
{
constexpr unsigned int kVisibleWindowFlag = 2;
constexpr unsigned int kTimeTextCapacity = 1024;
constexpr unsigned int kStatisticCellTextCapacity = 256;
constexpr unsigned int kPercentageScale = 100;
constexpr unsigned int kDecimalBase = 10;
constexpr unsigned int kDecimalPairRange = 100;
constexpr int kGameTimeLabelId = 9;
constexpr int kStatisticsRowBase = 0x400;
constexpr int kStatisticsRowStride = 16;
constexpr int kPercentColumnOffset = 3;
constexpr unsigned int kMillisecondsPerSecond = 1000;
constexpr unsigned int kSecondsPerMinute = 60;
constexpr unsigned int kSecondsPerHour = 3600;
constexpr unsigned int kSecondsPerHundredHours = 360000;

void AppendTwoDigits(stl::string& digits, unsigned int value)
{
    digits += static_cast<char>(value / kDecimalBase + '0');
    digits += static_cast<char>(value % kDecimalBase + '0');
}

enum
{
    kStatisticsTitle = 0x1007f,
    kHeadingCount = 4,
    kLeftTitleOrnament = 0x75ee,
    kRightTitleOrnament = 0x75ef,
    kFirstColumnTitle = 1,
    kSecondColumnTitle = 2,
    kThirdColumnTitle = 3,
    kFirstValueColumn = 2,
    kSecondValueColumn = 3,
    kThirdValueColumn = 4,
    kVisibleFlag = 2,
    kPlayerControlBase = 0x400,
    kPlayerControlStride = 16,
    kPlayerLimit = 16,
    kDefaultStatisticScale = 100,
    kColorComponentMask = 31,
    kColorComponentMaximum = 255,
    kGreenComponentShift = 5,
    kRedComponentShift = 10
};

CUITextW* FindText(StatisticsWindow& window, int id)
{
    return static_cast<CUITextW*>(window.FindChildOfClass(id, g_cUITextWClassName));
}

void ShowHeadings(StatisticsWindow& window, const char* title,
    const char* firstColumn, const char* secondColumn, const char* thirdColumn)
{
    const char* labels[] = {title, firstColumn, secondColumn, thirdColumn};
    for (int heading = 0; heading < kHeadingCount; ++heading)
    {
        const int controlId = heading == 0 ? kStatisticsTitle : heading;
        CUITextW* control = FindText(window, controlId);
        if (heading == kThirdColumnTitle)
        {
            control->ModifyFlags(kVisibleFlag, 0, 1);
        }
        control->SetText(GetTranslatedStringData(
            g_gameLocalization->TranslateNoteText(
                stl::string(labels[heading]), stl::string(kEmptyTextLiteral))), 1);
        if (heading == 0)
        {
            PositionNamedControlsBesideDialogText(
                &window, kStatisticsTitle, kLeftTitleOrnament, kRightTitleOrnament);
            window.UpdateGameTimeText();
        }
    }
}

PlayerGameStatistics* GetStatistics(int playerId)
{
    return g_game->gameStatistics.GetPlayerStatistics(playerId);
}

int TotalOrDefault(int maximum)
{
    return maximum ? maximum : kDefaultStatisticScale;
}

void ShowPlayer(StatisticsWindow& window, int row, int playerId)
{
    PlayerState* player = playerId < kPlayerLimit ? &g_game->players[playerId] : nullptr;
    CUIBkgnd* background = static_cast<CUIBkgnd*>(
        window.FindChildOfClass(kPlayerControlBase + kPlayerControlStride * row, g_cUIBkgndClassName));
    IniColor color = {};
    color.blue = static_cast<unsigned char>(
        (player->minimapColor & kColorComponentMask) * kColorComponentMaximum / kColorComponentMask);
    color.green = static_cast<unsigned char>(
        ((player->minimapColor >> kGreenComponentShift) & kColorComponentMask) *
        kColorComponentMaximum / kColorComponentMask);
    color.red = static_cast<unsigned char>(
        ((player->minimapColor >> kRedComponentShift) & kColorComponentMask) *
        kColorComponentMaximum / kColorComponentMask);
    background->SetColors(&color, nullptr, nullptr, nullptr, nullptr);
    FindText(window, kPlayerControlBase + 1 + kPlayerControlStride * row)->SetText(player->name.c_str(), 1);
}

enum
{
    kPlayerColorControl = 0x400,
    kPlayerNameControl = 0x401,
    kDefaultStatisticTotal = 100,
    kColorComponentBits = 5
};

CUITextW* FindStatisticsText(StatisticsWindow& window, unsigned int id)
{
    return static_cast<CUITextW*>(window.FindChildOfClass(id, g_cUITextWClassName));
}

struct StatisticsHeading
{
    unsigned int controlId;
    const char* text;
};

void ShowStatisticsHeadings(StatisticsWindow& window,
    const StatisticsHeading (&headings)[kHeadingCount])
{
    for (const StatisticsHeading& heading : headings)
    {
        CUITextW* control = FindStatisticsText(window, heading.controlId);
        if (heading.controlId == kThirdColumnTitle)
        {
            control->ModifyFlags(kVisibleFlag, 0, 1);
        }
        control->SetText(GetTranslatedStringData(
            g_gameLocalization->TranslateNoteText(heading.text, kEmptyTextLiteral)), 1);
        if (heading.controlId == kStatisticsTitle)
        {
            PositionNamedControlsBesideDialogText(&window, kStatisticsTitle,
                kLeftTitleOrnament, kRightTitleOrnament);
            window.UpdateGameTimeText();
        }
    }
}

void ShowStatisticsPlayer(StatisticsWindow& window, int row, int playerId)
{
    PlayerState* player = playerId < kPlayerLimit ? &g_game->players[playerId] : nullptr;
    CUIBkgnd* background = static_cast<CUIBkgnd*>(
        window.FindChildOfClass(kPlayerColorControl + row * kPlayerControlStride, g_cUIBkgndClassName));
    IniColor color;
    color.blue = static_cast<unsigned char>(
        (player->minimapColor & kColorComponentMask) * kColorComponentMaximum / kColorComponentMask);
    color.green = static_cast<unsigned char>(
        ((player->minimapColor >> kColorComponentBits) & kColorComponentMask) *
        kColorComponentMaximum / kColorComponentMask);
    color.red = static_cast<unsigned char>(
        ((player->minimapColor >> (2 * kColorComponentBits)) & kColorComponentMask) *
        kColorComponentMaximum / kColorComponentMask);
    color.reserved = 0;
    background->SetColors(&color, nullptr, nullptr, nullptr, nullptr);
    FindStatisticsText(window, kPlayerNameControl + row * kPlayerControlStride)->SetText(player->name.c_str(), 1);
}

enum
{
    statisticsTitleId = 0x1007f,
    titleAdjacentControlId = 0x75ee,
    titleParentControlId = 0x75ef,
    visibleControlFlag = 2,
    emptyStatisticMaximum = 100,
    firstPlayerRowId = 0x400,
    playerRowIdStride = 0x10,
    playerSlotCount = 16,
    colorComponentMask = 31,
    colorComponentMaximum = 255,
    statisticLabelCount = 3,
    goldLabelId = 1,
    foodLabelId = 2,
    unusedLabelId = 3,
    goldStatisticColumn = 2,
    foodStatisticColumn = 3,
    firstUnusedCellOffset = 3,
    secondUnusedCellOffset = 6,
    textUpdateOption = 1,
    greenColorShift = 5,
    redColorShift = 10
};

void SetStatisticsLabel(CUITextW* control, const char* text)
{
    control->SetText(GetTranslatedStringData(g_gameLocalization->TranslateNoteText(text, kEmptyTextLiteral)), textUpdateOption);
}

IniColor ExpandPlayerColor(unsigned int color)
{
    IniColor expanded = {};
    expanded.blue = static_cast<unsigned char>(
        (color & colorComponentMask) * colorComponentMaximum / colorComponentMask);
    expanded.green = static_cast<unsigned char>(
        ((color >> greenColorShift) & colorComponentMask) * colorComponentMaximum / colorComponentMask);
    expanded.red = static_cast<unsigned char>(
        ((color >> redColorShift) & colorComponentMask) * colorComponentMaximum / colorComponentMask);
    return expanded;
}

constexpr int maximumDisplayedPlayers = 8;
constexpr int controlsPerPlayerRow = 8;
constexpr unsigned int buttonActivatedNotification = 0x12345604;

enum StatisticsButton
{
    resourcesButton = 4,
    goldProductionButton = 5,
    unitStatisticsButton = 6,
    scoresButton = 7,
    closeStatisticsButton = 8
};

void SetStatisticsLabel(StatisticsWindow& window, unsigned int controlId, const char* text)
{
    CUITextW* control = static_cast<CUITextW*>(window.FindChildOfClass(controlId, g_cUITextWClassName));
    control->SetText(GetTranslatedStringData(g_gameLocalization->TranslateNoteText(text, "")), 1);
}
}

void StatisticsWindow::UpdateGameTimeText()
{
    CUITextW* label = static_cast<CUITextW*>(FindChildOfClass(kGameTimeLabelId, g_cUITextWClassName));
    const unsigned int totalSeconds = g_game->commandTime / kMillisecondsPerSecond;
    stl::string seconds;
    stl::string minutes;
    stl::string hours;
    AppendTwoDigits(seconds, totalSeconds % kSecondsPerMinute);
    AppendTwoDigits(minutes, (totalSeconds / kSecondsPerMinute) % kSecondsPerMinute);
    const unsigned int hourCount = totalSeconds / kSecondsPerHour;
    if (hourCount == 0)
    {
        hours = "00";
    }
    else
    {
        const unsigned int hundreds = totalSeconds / kSecondsPerHundredHours;
        if (hundreds != 0)
        {
            hours += static_cast<char>(hundreds + '0');
        }
        AppendTwoDigits(hours, hourCount % kDecimalPairRange);
    }
    char text[kTimeTextCapacity];
    label->SetText(TranslateFormat(g_gameLocalization, text, "Game time: %s1:%s2:%s3",
        hours.c_str(), minutes.c_str(), seconds.c_str()), 1);
}

void StatisticsWindow::UpdateStatisticCell(int row, int column, int value, int total)
{
    char text[kStatisticCellTextCapacity];
    CUITextW* amountLabel = static_cast<CUITextW*>(
        FindChildOfClass(kStatisticsRowBase + row * kStatisticsRowStride + column, g_cUITextWClassName));
    sprintf(text, "%d", value);
    amountLabel->ModifyFlags(kVisibleWindowFlag, 0, 1);
    amountLabel->SetText(text, 1);
    const unsigned int* color = &kAmountTextColorsByCompletion[value == total];
    amountLabel->UpdateOptionalTextSettings(color, nullptr, nullptr);
    CUITextW* percentageLabel = static_cast<CUITextW*>(FindChildOfClass(
        kStatisticsRowBase + row * kStatisticsRowStride + column + kPercentColumnOffset, g_cUITextWClassName));
    const int percentage = static_cast<int>(static_cast<unsigned int>(value) * kPercentageScale) / total;
    sprintf(text, "(%d%%)", percentage);
    percentageLabel->ModifyFlags(kVisibleWindowFlag, 0, 1);
    percentageLabel->SetText(text, 1);
    percentageLabel->UpdateOptionalTextSettings(color, nullptr, nullptr);
}

// Compiler gap: not proven equal to the original (different: 178 of 198 trials agree. First difference: call #7 to 004a0320: stack argument 3 is 0x1000e40b in the original, 0x1000e40a in the rebuilt). The game runs the original machine code for this function.
void StatisticsWindow::ShowGoldProduction()
{
    ShowHeadings(*this, "Gold production", "From taxes", "Other", "Captured");

    int maxTaxes = 0;
    int maxOther = 0;
    int maxCaptured = 0;
    for (int row = 0; row < playerCount; ++row)
    {
        maxTaxes = stl::max(maxTaxes, GetStatistics(playerIds[row])->townHallGold);
        maxOther = stl::max(maxOther, GetStatistics(playerIds[row])->outpostGold);
        maxCaptured = stl::max(maxCaptured, static_cast<int>(GetStatistics(playerIds[row])->goldCaptured));
    }
    maxTaxes = TotalOrDefault(maxTaxes);
    maxOther = TotalOrDefault(maxOther);
    maxCaptured = TotalOrDefault(maxCaptured);

    for (int row = 0; row < playerCount; ++row)
    {
        ShowPlayer(*this, row, playerIds[row]);
        UpdateStatisticCell(row, kFirstValueColumn, GetStatistics(playerIds[row])->townHallGold, maxTaxes);
        UpdateStatisticCell(row, kSecondValueColumn, GetStatistics(playerIds[row])->outpostGold, maxOther);
        UpdateStatisticCell(row, kThirdValueColumn, GetStatistics(playerIds[row])->goldCaptured, maxCaptured);
    }
}

// Compiler gap: not proven equal to the original (different: 182 of 235 trials agree. First difference: call #7 to 004a0320: stack argument 3 is 0xb in the original, 0xa in the rebuilt). The game runs the original machine code for this function.
void StatisticsWindow::ShowScores()
{
    const StatisticsHeading headings[] = {
        {kStatisticsTitle, "Scores"},
        {kFirstColumnTitle, "Military"},
        {kSecondColumnTitle, "Development"},
        {kThirdColumnTitle, "Overall"}
    };
    ShowStatisticsHeadings(*this, headings);

    int maxMilitary = 0;
    int maxDevelopment = 0;
    int maxOverall = 0;
    for (int row = 0; row < playerCount; ++row)
    {
        maxMilitary = stl::max(maxMilitary, static_cast<int>(GetStatistics(playerIds[row])->GetScoreMultiplier()));
        maxDevelopment = stl::max(maxDevelopment,
            static_cast<int>(GetStatistics(playerIds[row])->GetPowerScoreBonus()));
        maxOverall = stl::max(maxOverall, GetStatistics(playerIds[row])->GetPowerScore());
    }
    maxMilitary = TotalOrDefault(maxMilitary);
    maxDevelopment = TotalOrDefault(maxDevelopment);
    maxOverall = TotalOrDefault(maxOverall);

    for (int row = 0; row < playerCount; ++row)
    {
        ShowStatisticsPlayer(*this, row, playerIds[row]);
        UpdateStatisticCell(row, kFirstValueColumn,
            static_cast<int>(GetStatistics(playerIds[row])->GetScoreMultiplier()), maxMilitary);
        UpdateStatisticCell(row, kSecondValueColumn,
            static_cast<int>(GetStatistics(playerIds[row])->GetPowerScoreBonus()), maxDevelopment);
        UpdateStatisticCell(row, kThirdValueColumn, GetStatistics(playerIds[row])->GetPowerScore(), maxOverall);
    }
}

// Compiler gap: not proven equal to the original (different: 213 of 261 trials agree. First difference: call #7 to 004a0320: stack argument 3 is 0x10000607 in the original, 0x10000606 in the rebuilt). The game runs the original machine code for this function.
void StatisticsWindow::ShowUnitStatistics()
{
    ShowHeadings(*this, "Units", "Killed", "Lost", "Maximum");

    int maxKilled = 0;
    int maxLost = 0;
    int maxUnits = 0;
    for (int row = 0; row < playerCount; ++row)
    {
        maxKilled = stl::max(maxKilled, GetStatistics(playerIds[row])->unitsKilled);
        maxLost = stl::max(maxLost, GetStatistics(playerIds[row])->unitsLost);
        maxUnits = stl::max(maxUnits, GetStatistics(playerIds[row])->maximumUnits);
    }
    maxKilled = TotalOrDefault(maxKilled);
    maxLost = TotalOrDefault(maxLost);
    maxUnits = TotalOrDefault(maxUnits);

    for (int row = 0; row < playerCount; ++row)
    {
        ShowPlayer(*this, row, playerIds[row]);
        UpdateStatisticCell(row, kFirstValueColumn, GetStatistics(playerIds[row])->unitsKilled, maxKilled);
        UpdateStatisticCell(row, kSecondValueColumn, GetStatistics(playerIds[row])->unitsLost, maxLost);
        UpdateStatisticCell(row, kThirdValueColumn, GetStatistics(playerIds[row])->maximumUnits, maxUnits);
    }
}

// Compiler gap: not proven equal to the original (different: 231 of 264 trials agree. First difference: call #1 to 004a0320: stack argument 3 is 0x1000420a in the original, 0x10004209 in the rebuilt). The game runs the original machine code for this function.
void StatisticsWindow::ShowResourceStatistics()
{
    const char* labels[] = {"Resources", "Gold spent", "Food spent"};
    for (int labelIndex = 0; labelIndex < statisticLabelCount; ++labelIndex)
    {
        const int controlId = labelIndex == 0 ? statisticsTitleId : (labelIndex == 1 ? goldLabelId : foodLabelId);
        CUITextW* label = static_cast<CUITextW*>(FindChildOfClass(controlId, g_cUITextWClassName));
        SetStatisticsLabel(label, labels[labelIndex]);
        if (labelIndex == 0)
        {
            PositionNamedControlsBesideDialogText(this, statisticsTitleId, titleAdjacentControlId, titleParentControlId);
            UpdateGameTimeText();
        }
    }

    CWindow* control = static_cast<CWindow*>(FindChildOfClass(unusedLabelId, g_cUITextWClassName));
    control->ModifyFlags(0, visibleControlFlag, 1);

    int maximumGold = 0;
    int maximumFood = 0;
    for (int row = 0; row < playerCount; ++row)
    {
        PlayerGameStatistics* statistics = g_game->gameStatistics.GetPlayerStatistics(playerIds[row]);
        if (statistics->goldUsed > maximumGold)
        {
            maximumGold = statistics->goldUsed;
        }
        statistics = g_game->gameStatistics.GetPlayerStatistics(playerIds[row]);
        if (statistics->foodUsed > maximumFood)
        {
            maximumFood = statistics->foodUsed;
        }
    }

    if (maximumGold == 0)
    {
        maximumGold = emptyStatisticMaximum;
    }
    if (maximumFood == 0)
    {
        maximumFood = emptyStatisticMaximum;
    }

    for (int row = 0; row < playerCount; ++row)
    {
        const int nameControlId = firstPlayerRowId + row * playerRowIdStride + 1;
        const int playerId = playerIds[row];
        PlayerState* player = playerId < playerSlotCount ? &g_game->players[playerId] : nullptr;
        CUIBkgnd* background = static_cast<CUIBkgnd*>(
            FindChildOfClass(nameControlId - 1, g_cUIBkgndClassName));
        const IniColor color = ExpandPlayerColor(player->minimapColor);
        background->SetColors(&color, nullptr, nullptr, nullptr, nullptr);

        CUITextW* nameControl = static_cast<CUITextW*>(FindChildOfClass(nameControlId, g_cUITextWClassName));
        nameControl->SetText(player->name.c_str(), textUpdateOption);

        PlayerGameStatistics* statistics = g_game->gameStatistics.GetPlayerStatistics(playerIds[row]);
        UpdateStatisticCell(row, goldStatisticColumn, statistics->goldUsed, maximumGold);
        statistics = g_game->gameStatistics.GetPlayerStatistics(playerIds[row]);
        UpdateStatisticCell(row, foodStatisticColumn, statistics->foodUsed, maximumFood);

        control = static_cast<CWindow*>(FindChildOfClass(nameControlId + firstUnusedCellOffset, g_cUITextWClassName));
        control->ModifyFlags(0, visibleControlFlag, 1);
        control = static_cast<CWindow*>(FindChildOfClass(nameControlId + secondUnusedCellOffset, g_cUITextWClassName));
        control->ModifyFlags(0, visibleControlFlag, 1);
    }
}

StatisticsWindow::StatisticsWindow() : InterfaceDialog(g_uiRootWindow)
{
    InterfaceDialog::LoadFromFile("menuini/Statistics.ini", nullptr, nullptr,
        reinterpret_cast<unsigned int>(kSharedDialogArgumentBlock));
    PositionNamedControlsBesideDialogText(this, statisticsTitleId, titleAdjacentControlId, titleParentControlId);
    InterfaceDialog::Initialize();

    playerCount = 0;
    for (int playerId = 0; playerId < playerSlotCount; ++playerId)
    {
        if (g_editableGameSettings->diplomacyParticipants[playerId].active != 0)
        {
            playerIds[playerCount++] = playerId;
            if (playerCount >= maximumDisplayedPlayers)
            {
                break;
            }
        }
    }
    if (playerCount < 1)
    {
        return;
    }

    for (int rowId = firstPlayerRowId + playerCount * playerRowIdStride;
        rowId < firstPlayerRowId + maximumDisplayedPlayers * playerRowIdStride; rowId += playerRowIdStride)
    {
        for (int column = 0; column < controlsPerPlayerRow; ++column)
        {
            CWindow* control = static_cast<CWindow*>(CUIDialog::FindChildOfClass(rowId + column, g_uiControlClassName));
            if (control)
            {
                control->ModifyFlags(0, visibleControlFlag, 1);
            }
        }
    }

    Rect16 windowBounds;
    CWindow::GetBounds(&windowBounds);
    Rect16 parentBounds;
    g_uiRootWindow->GetBounds(&parentBounds);
    Point16 targetCenter;
    targetCenter.x = static_cast<short>((int(parentBounds.left) + int(parentBounds.right)) / 2);
    targetCenter.y = static_cast<short>((int(parentBounds.top) + int(parentBounds.bottom)) / 2);
    Point16 currentCenter;
    windowBounds.GetCenter(&currentCenter);
    const short deltaX = static_cast<short>(targetCenter.x - currentCenter.x);
    const short deltaY = static_cast<short>(targetCenter.y - currentCenter.y);
    windowBounds.left = static_cast<short>(windowBounds.left + deltaX);
    windowBounds.right = static_cast<short>(windowBounds.right + deltaX);
    windowBounds.top = static_cast<short>(windowBounds.top + deltaY);
    windowBounds.bottom = static_cast<short>(windowBounds.bottom + deltaY);
    CUIDialog::SetBounds(&windowBounds, 1, 1);
    ShowResourceStatistics();
}

int StatisticsWindow::HandleEvent(void* event)
{
    const WindowEvent& notification = *static_cast<WindowEvent*>(event);
    const unsigned int sourceId = notification.source ? notification.source->GetId() : 0;
    if (notification.notificationCode == buttonActivatedNotification)
    {
        switch (sourceId)
        {
        case resourcesButton:
            ShowResourceStatistics();
            break;
        case goldProductionButton:
            ShowGoldProduction();
            break;
        case unitStatisticsButton:
            ShowUnitStatistics();
            break;
        case scoresButton:
            ShowScores();
            break;
        case closeStatisticsButton:
            Invalidate(nullptr, 1);
            delete g_statisticsWindow;
            g_statisticsWindow = nullptr;
            return 0;
        }
    }
    return InterfaceDialog::HandleEvent(event);
}

void ShowStatisticsWindow()
{
    if (g_game->savedGameActionsEnabled != 0)
    {
        return;
    }
    if (g_statisticsWindow)
    {
        g_statisticsWindow->SetFlags(kVisibleWindowFlag, 1);
        return;
    }
    g_statisticsWindow = new StatisticsWindow;
    if (g_statisticsWindow->playerCount != 0)
    {
        return;
    }
    g_statisticsWindow->Invalidate(nullptr, 1);
    if (g_statisticsWindow)
    {
        delete g_statisticsWindow;
        g_statisticsWindow = nullptr;
    }
}

void DestroyStatisticsWindow()
{
    if (g_statisticsWindow)
    {
        delete g_statisticsWindow;
        g_statisticsWindow = nullptr;
    }
}
