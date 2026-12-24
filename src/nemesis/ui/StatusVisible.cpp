#include "ui/StatusVisible.h"

#include "app/GameSession.h"
#include "base/Geometry.h"
#include "base/StringUtilities.h"
#include "base/Strings.h"
#include "game/CommandPump.h"
#include "game/Game.h"
#include "game/GameSettings.h"
#include "game/GameTime.h"
#include "game/PlayerScripts.h"
#include "game/PlayerStatistics.h"
#include "game/Projectile.h"
#include "game/ScriptAI.h"
#include "game/ScriptEnvironment.h"
#include "graphics/Font.h"
#include "graphics/MemoryDC.h"
#include "graphics/TextImage.h"
#include "resource/TranslationTable.h"
#include "ui/BasicGame.h"
#include "ui/MapView.h"
#include "ui/MultiplayerLobby.h"
#include "ui/ScriptInterface.h"
#include "world/Visible.h"

#include "stl/list.h"
#include "stl/string.h"
#include "stl/vector.h"

namespace
{
enum ScoreMode
{
    MilitaryScore = 1,
    PowerScore = 2,
    DevelopmentScore = 3,
    OverallScore = 4
};

const unsigned int kScoreRefreshInterval = 1000;
const unsigned int kScorePanelWidth = 360;
const int kScorePlayerCount = 8;
const int kScorePanelBottomPadding = 10;
const int kScoreOverlaySortValue = 10000;
const unsigned int kScoreTextColor = 0x7fff;
const unsigned int kScoreShadowColor = 0;
const unsigned int kSolidLinePattern = 0xffff;
const int kDefeatedPlayerState = 2;

void DrawScoreStrikeout(CDC* surface, int left, int right, int y)
{
    surface->DrawLine(left, y, right, y, kScoreTextColor, kSolidLinePattern);
    surface->DrawLine(left, y + 1, right, y + 1, kScoreShadowColor, kSolidLinePattern);
    surface->DrawLine(left, y - 1, right, y - 1, kScoreShadowColor, kSolidLinePattern);
}

const int kScorePanelDrawWidth = 360;

void DrawScoreText(void* surface, CFont* font, int x, int y, const char* text)
{
    int length = CountUtf8Characters(reinterpret_cast<const unsigned char*>(text));
    DrawText(reinterpret_cast<int>(surface), font, x - 1, y - 1, text, length, kScoreShadowColor);
    length = CountUtf8Characters(reinterpret_cast<const unsigned char*>(text));
    DrawText(reinterpret_cast<int>(surface), font, x + 1, y + 1, text, length, kScoreShadowColor);
    length = CountUtf8Characters(reinterpret_cast<const unsigned char*>(text));
    DrawText(reinterpret_cast<int>(surface), font, x, y, text, length, kScoreTextColor);
}

enum
{
    kFirstPositiveAnnouncement = 1,
    kLastPositiveAnnouncement = 2147483647,
    kFirstNegativeAnnouncement = -2147483647 - 1,
    kLastNegativeAnnouncement = -1,
    kStatusSortOrder = 10000,
    kStatusPanelWidth = 300,
    kStatusTopMargin = 10,
    kActivePlayerCount = 8,
    kTextOutlineColor = 0,
    kStatusTextColor = 0x7fff
};

int CurrentStatusPlayer()
{
    return static_cast<int>(g_game->currentPlayer - g_game->players);
}

stl::vector<PlayerStatusEntry>& PlayerStatusEntries(CVXTeamStatus& status, int player)
{
    stl::vector<PlayerStatusEntry>* entries[] =
    {
        &status.playerStatuses,
        &status.player1Statuses,
        &status.player2Statuses,
        &status.player3Statuses,
        &status.player4Statuses,
        &status.player5Statuses,
        &status.player6Statuses,
        &status.player7Statuses,
        &status.player8Statuses,
        &status.player9Statuses,
        &status.player10Statuses,
        &status.player11Statuses,
        &status.player12Statuses,
        &status.player13Statuses,
        &status.player14Statuses,
        &status.player15Statuses
    };
    return *entries[player];
}

const int MaximumActivePlayers = 8;
const int MaximumAnnouncementOrder = 0x7fffffff;
const int MinimumAnnouncementOrder = -MaximumAnnouncementOrder - 1;
const int StatusTextIndent = 4;
const int OutlineColor = 0;
const int TextColor = 0x7fff;

int GetCurrentPlayerIndex()
{
    return g_game->currentPlayer - g_game->players;
}

bool IsReplayFinished()
{
    if (g_tickLimit != 0)
    {
        return true;
    }
    CVXGame* replayGame = g_game ? static_cast<CVXGame*>(g_game->CastTo(g_cvxGameClassName)) : nullptr;
    return static_cast<unsigned int>(replayGame->replayState.savedTime) <= g_game->commandTime;
}

void CopyTranslation(char* destination, const char* message)
{
    strcpy(destination, g_gameLocalization->TranslateNoteText(message, kEmptyTextLiteral).c_str());
}

// Writes outlined text lines below each other.
struct StatusLineWriter
{
    const CVXStatusVisible& status;
    void* surface;
    const Point32& origin;
    int lineHeight;
    int lineCount;

    void DrawAt(const char* text, int offsetX, int offsetY, int color) const
    {
        const int length = CountUtf8Characters(reinterpret_cast<const unsigned char*>(text));
        DrawText(reinterpret_cast<int>(surface), status.font, origin.x + StatusTextIndent + offsetX,
            origin.y + lineCount * lineHeight + offsetY, text, length, color);
    }

    void WriteLine(const char* text)
    {
        DrawAt(text, -1, -1, OutlineColor);
        DrawAt(text, 1, 1, OutlineColor);
        DrawAt(text, 0, 0, TextColor);
        ++lineCount;
    }

    bool HasRoomForLine() const
    {
        const Rect32& bounds = status.viewBounds;
        return (lineCount + 1) * lineHeight <= bounds.bottom - bounds.top + 1;
    }

    template <class Iterator>
    void WriteAnnouncements(Iterator announcement, Iterator end)
    {
        for (; announcement != end && HasRoomForLine(); ++announcement)
        {
            WriteLine(announcement->c_str());
        }
    }
};
}

const char* CVXScoreVisible::GetClassName()
{
    return g_scoreVisibleClassName;
}

void* CVXScoreVisible::CastTo(const char* className)
{
    if (className == g_scoreVisibleClassName)
    {
        return this;
    }
    return CVXVisible::CastTo(className);
}

CVXScoreVisible::CVXScoreVisible(CVXTeamStatus* owner)
    : CVXVisible(), teamStatus(owner), font(g_statusFont)
{
    sortNode.Register(this, kScoreOverlaySortValue, 0);
    activePlayerCount = 0;
    for (int playerIndex = 0; playerIndex < kScorePlayerCount; ++playerIndex)
    {
        if (g_editableGameSettings->diplomacyParticipants[playerIndex].active)
        {
            ++activePlayerCount;
        }
    }

    UpdateLayout();
    lastScoreUpdateTime = g_game->scoreDisplayTime - (kScoreRefreshInterval + 1);
}

void CVXScoreVisible::RefreshScores()
{
    if (g_game->scoreDisplayTime - lastScoreUpdateTime < kScoreRefreshInterval)
    {
        return;
    }

    for (int playerIndex = 0; playerIndex < kScorePlayerCount; ++playerIndex)
    {
        teamScoreX[playerIndex] = 0;
        playerScoreX[playerIndex] = 0;
    }

    char text[1024];
    unsigned int maximumTeamScoreWidth = 0;
    for (int playerIndex = 0; playerIndex < kScorePlayerCount; ++playerIndex)
    {
        if (!g_editableGameSettings->diplomacyParticipants[playerIndex].active)
        {
            continue;
        }

        switch (teamStatus->scoremode)
        {
        case MilitaryScore:
            playerScores[playerIndex] = g_game->gameStatistics.GetPlayerStatistics(playerIndex)->GetScoreMultiplier();
            teamScores[playerIndex] = GetTeamMilitaryScore(playerIndex);
            break;
        case PowerScore:
            playerScores[playerIndex] = g_game->gameStatistics.GetPlayerStatistics(playerIndex)->GetOverallScore();
            teamScores[playerIndex] = GetTeamPowerScore(playerIndex);
            break;
        case DevelopmentScore:
            playerScores[playerIndex] = g_game->gameStatistics.GetPlayerStatistics(playerIndex)->GetPowerScoreBonus();
            teamScores[playerIndex] = GetTeamAchievementsScore(playerIndex);
            break;
        case OverallScore:
            playerScores[playerIndex] = g_game->gameStatistics.GetPlayerStatistics(playerIndex)->GetPowerScore();
            teamScores[playerIndex] = GetTeamOverallScore(playerIndex);
            break;
        }

        sprintf(text, "%d", playerScores[playerIndex]);
        playerScoreX[playerIndex] = MeasureTextWidth(font, text, -1);
        sprintf(text, "%d", teamScores[playerIndex]);
        unsigned int width = MeasureTextWidth(font, text, -1);
        teamScoreX[playerIndex] = width;
        if (maximumTeamScoreWidth <= width)
        {
            maximumTeamScoreWidth = width;
        }
    }

    unsigned int separatorWidth = MeasureTextWidth(font, kDirectorySlashSuffix, -1);
    for (int playerIndex = 0; playerIndex < kScorePlayerCount; ++playerIndex)
    {
        playerScoreX[playerIndex] =
            kScorePanelWidth - playerScoreX[playerIndex] - separatorWidth - maximumTeamScoreWidth;
        teamScoreX[playerIndex] = kScorePanelWidth - teamScoreX[playerIndex];
    }
}

__declspec(noinline) void CVXScoreVisible::UpdateLayout()
{
    if (g_game->savedGameActionsEnabled)
    {
        SetViewBounds(0, 0, 0, 0);
        updateBounds = Rect32(0, 0, 0, 0);
    }
    else
    {
        int right = g_mapView->viewport.right;
        int bottom = g_mapView->viewport.bottom + kScorePanelBottomPadding;
        ListFontMetrics metrics;
        float lineHeight = g_statusFont->GetListMetrics(&metrics)->height;
        int rowCount = activePlayerCount + 1;
        short height = static_cast<short>(
            static_cast<long long>(static_cast<long double>(rowCount) * lineHeight + kProgressIncrementAndPanelPadding));
        int left = g_mapView->viewport.right - kScorePanelWidth;
        int top = g_mapView->viewport.bottom - height;
        x = left;
        sortNode.cachedX = left;
        y = top;
        sortNode.cachedY = top;
        SetViewBounds(left, top, right, bottom);
        updateBounds = Rect32(left, top, right, bottom);
    }

    ReorderVisibleSortNode(&sortNode);
}

void CVXScoreVisible::DrawScores(void* surface, Point32* origin)
{
    if (hidden || !font)
    {
        return;
    }

    RefreshScores();
    ListFontMetrics metrics;
    int spacing = static_cast<int>(g_statusFont->GetListMetrics(&metrics)->height);
    char text[1024];
    switch (teamStatus->scoremode)
    {
    case MilitaryScore:
        CopyString(text, "Military score");
        break;
    case PowerScore:
        CopyString(text, "Power score");
        break;
    case DevelopmentScore:
        CopyString(text, "Development score");
        break;
    case OverallScore:
        CopyString(text, "Overall score");
        break;
    }

    g_gameLocalization->TranslateInPlace(text, 1023, "score");
    DrawScoreText(surface, font, origin->x + spacing + 4, origin->y, text);
    int row = 1;
    int rowY = spacing;
    CDC* renderer = static_cast<CDC*>(surface);
    for (int playerIndex = 0; playerIndex < kScorePlayerCount; ++playerIndex)
    {
        if (!g_editableGameSettings->diplomacyParticipants[playerIndex].active)
        {
            continue;
        }

        PlayerState& player = g_game->players[playerIndex];
        sprintf(text, "%s", player.name);
        DrawScoreText(surface, font, origin->x + spacing + 4, origin->y + rowY, text);
        int nameLength = CountUtf8Characters(reinterpret_cast<const unsigned char*>(text));
        int nameWidth = MeasureTextWidth(font, text, nameLength);
        sprintf(text, "%d/", playerScores[playerIndex]);
        DrawScoreText(surface, font, origin->x + playerScoreX[playerIndex], origin->y + rowY, text);
        sprintf(text, "%d", teamScores[playerIndex]);
        DrawScoreText(surface, font, origin->x + teamScoreX[playerIndex], origin->y + rowY, text);

        if (player.status == kDefeatedPlayerState)
        {
            int middle = row * spacing + spacing / 2;
            int left = static_cast<unsigned short>(
                static_cast<unsigned short>(origin->x) + static_cast<unsigned short>(spacing)) + 4;
            int center = static_cast<unsigned short>(middle + origin->y);
            DrawScoreStrikeout(renderer, left, left + nameWidth, center);
            int scoreLeft = static_cast<unsigned short>(playerScoreX[playerIndex] + origin->x);
            int right = static_cast<unsigned short>(origin->x) + kScorePanelDrawWidth;
            DrawScoreStrikeout(renderer, scoreLeft, right, center);
        }

        Rect16 colorBox;
        colorBox.left = static_cast<short>(origin->x + 1);
        colorBox.top = static_cast<short>(origin->y + rowY + 1);
        colorBox.right = static_cast<short>(origin->x + spacing - 2);
        colorBox.bottom = static_cast<short>(origin->y + rowY + spacing - 2);
        renderer->DrawRect(&colorBox, kScoreShadowColor, kSolidLinePattern);
        ++colorBox.left;
        ++colorBox.top;
        --colorBox.right;
        --colorBox.bottom;
        renderer->DrawRect(&colorBox, kScoreShadowColor, kSolidLinePattern);
        ++colorBox.left;
        ++colorBox.top;
        --colorBox.right;
        --colorBox.bottom;
        renderer->FillRect(&colorBox, player.minimapColor);
        ++row;
        rowY += spacing;
    }
}

void CVXScoreVisible::Draw(void* target, int flags)
{
    Rect16 clip;
    static_cast<CDC*>(target)->GetClipRect(&clip);
    if (clip.left <= static_cast<short>(viewBounds.right) && clip.right >= static_cast<short>(viewBounds.left) &&
        clip.top <= static_cast<short>(viewBounds.bottom) && clip.bottom >= static_cast<short>(viewBounds.top))
    {
        DrawScores(target, GetPosition());
    }
}

bool CVXScoreVisible::UpdateView()
{
    if (hidden)
    {
        return false;
    }

    Rect32 previousBounds = updateBounds;
    g_mapView->InvalidateRectangle(&previousBounds);
    UpdateLayout();
    Rect32 currentBounds = updateBounds;
    g_mapView->InvalidateRectangle(&currentBounds);
    return false;
}

const char* CVXStatusVisible::GetClassName()
{
    return g_cvxStatusVisibleClassName;
}

void* CVXStatusVisible::CastTo(const char* className)
{
    if (className == g_cvxStatusVisibleClassName)
        return this;
    return CVXVisible::CastTo(className);
}

CVXStatusVisible::CVXStatusVisible(CVXTeamStatus* owner)
    : CVXVisible(), teamStatus(owner), font(g_statusFont),
      displayLineCount(1), showDetails(0)
{
    sortNode.Register(this, kStatusSortOrder, 0);
    UpdateLayout();
}

int CVXStatusVisible::CountDisplayLines()
{
    unsigned int total = g_playerAnnouncementTables[CurrentStatusPlayer()].CountVisibleAnnouncements(
        kFirstPositiveAnnouncement, kLastPositiveAnnouncement);
    total += g_announcementTables[0].CountVisibleAnnouncements(
        kFirstPositiveAnnouncement, kLastPositiveAnnouncement);

    if (showDetails)
    {
        unsigned int negative = g_playerAnnouncementTables[CurrentStatusPlayer()].CountVisibleAnnouncements(
            kFirstNegativeAnnouncement, kLastNegativeAnnouncement);
        total += g_announcementTables[0].CountVisibleAnnouncements(
            kFirstNegativeAnnouncement, kLastNegativeAnnouncement);
        total += negative + 1;
    }

    const auto& entries = PlayerStatusEntries(*teamStatus, CurrentStatusPlayer());
    for (const auto& entry : entries)
    {
        if ((showDetails || entry.important) && !entry.text.empty())
            ++total;
    }
    if (HasEnabledGameSettingsFlag())
        ++total;
    return static_cast<int>(total);
}

void CVXStatusVisible::UpdateLayout()
{
    displayLineCount = CountDisplayLines();
    ListFontMetrics metrics;
    int height = static_cast<int>(static_cast<double>(displayLineCount) * g_statusFont->GetListMetrics(&metrics)->height);

    const Rect32& viewport = g_mapView->viewport;
    short viewportLeft = static_cast<short>(viewport.left);
    short viewportTop = static_cast<short>(viewport.top);
    short viewportRight = static_cast<short>(viewport.right);
    short viewportBottom = static_cast<short>(viewport.bottom);
    short top = static_cast<short>(viewportTop + kStatusTopMargin);
    short left = static_cast<short>(viewportRight - kStatusPanelWidth);
    short right = static_cast<short>(left + kStatusPanelWidth - 1);
    short bottom = static_cast<short>(static_cast<unsigned int>(top) + static_cast<unsigned int>(height));

    if (left < viewportLeft)
    {
        right = static_cast<short>(right + viewportLeft - left);
        left = viewportLeft;
    }
    if (right > viewportRight)
    {
        left = static_cast<short>(left + viewportRight - right);
        right = viewportRight;
    }
    if (top < viewportTop)
    {
        bottom = static_cast<short>(bottom + viewportTop - top);
        top = viewportTop;
    }
    if (bottom > viewportBottom)
    {
        top = static_cast<short>(top + viewportBottom - bottom);
        bottom = viewportBottom;
    }

    x = left;
    sortNode.cachedX = left;
    y = top;
    sortNode.cachedY = top;
    SetViewBounds(left, top, right, bottom);
    SetUpdateBounds(left, top, right, bottom);
    ReorderVisibleSortNode(&sortNode);
}

bool CVXStatusVisible::UpdateView()
{
    if (hidden)
        return false;
    Rect32 previousBounds = updateBounds;
    g_mapView->InvalidateRectangle(&previousBounds);
    UpdateLayout();
    Rect32 currentBounds = updateBounds;
    g_mapView->InvalidateRectangle(&currentBounds);
    return false;
}

void CVXStatusVisible::DrawStatusText(void* surface, const Point32* origin)
{
    if (hidden || !font)
    {
        return;
    }

    ListFontMetrics metrics;
    const int lineHeight = static_cast<int>(g_statusFont->GetListMetrics(&metrics)->height);
    StatusLineWriter writer = {*this, surface, *origin, lineHeight, 0};

    if (showDetails)
    {
        if (GetCurrentPlayerIndex() >= MaximumActivePlayers && !HasEnabledGameSettingsFlag())
        {
            return;
        }

        const unsigned int elapsedSeconds = g_game->commandTime / 1000;
        char hours[16];
        char minutes[16];
        char seconds[16];
        sprintf(hours, "%02d", elapsedSeconds / 3600);
        sprintf(minutes, "%02d", elapsedSeconds / 60 % 60);
        sprintf(seconds, "%02d", elapsedSeconds % 60);

        char line[1024];
        TranslateFormat(g_gameLocalization, line, "Game time: %s1:%s2:%s3", hours, minutes, seconds);
        writer.WriteLine(line);

        if (HasEnabledGameSettingsFlag())
        {
            CopyTranslation(line, IsReplayFinished() ? "Replay (finished)" : "Replay");
            writer.WriteLine(line);
        }
    }

    if (teamStatus)
    {
        const auto& statusLists = reinterpret_cast<const CVXTeamStatus::PlayerStatusLists&>(teamStatus->playerStatuses);
        const stl::vector<PlayerStatusEntry>& entries = statusLists[GetCurrentPlayerIndex()];
        for (unsigned int index = 0; index < entries.size(); ++index)
        {
            const PlayerStatusEntry& entry = entries[index];
            if ((showDetails || entry.important) && !entry.text.empty())
            {
                CountUtf8Characters(reinterpret_cast<const unsigned char*>(entry.text.c_str()));
                writer.WriteLine(entry.text.c_str());
            }
        }
    }

    // Announcements with a negative order belong to the detailed view, those with a positive order are always shown.
    stl::list<stl::string> detailsForAll;
    stl::list<stl::string> detailsForPlayer;
    stl::list<stl::string> announcementsForAll;
    stl::list<stl::string> announcementsForPlayer;
    g_announcementTables[0].GetVisibleAnnouncements(MinimumAnnouncementOrder, -1, &detailsForAll);
    g_playerAnnouncementTables[GetCurrentPlayerIndex()].GetVisibleAnnouncements(
        MinimumAnnouncementOrder, -1, &detailsForPlayer);
    g_announcementTables[0].GetVisibleAnnouncements(1, MaximumAnnouncementOrder, &announcementsForAll);
    g_playerAnnouncementTables[GetCurrentPlayerIndex()].GetVisibleAnnouncements(
        1, MaximumAnnouncementOrder, &announcementsForPlayer);

    if (showDetails)
    {
        writer.WriteAnnouncements(detailsForAll.rbegin(), detailsForAll.rend());
        writer.WriteAnnouncements(detailsForPlayer.rbegin(), detailsForPlayer.rend());
    }
    writer.WriteAnnouncements(announcementsForAll.begin(), announcementsForAll.end());
    writer.WriteAnnouncements(announcementsForPlayer.begin(), announcementsForPlayer.end());
}

void CVXStatusVisible::Draw(void* target, int flags)
{
    if (hidden || !font)
    {
        return;
    }

    Rect16 clipBounds;
    static_cast<CDC*>(target)->GetClipRect(&clipBounds);
    if (clipBounds.left > static_cast<short>(viewBounds.right) ||
        clipBounds.right < static_cast<short>(viewBounds.left) ||
        clipBounds.top > static_cast<short>(viewBounds.bottom) ||
        clipBounds.bottom < static_cast<short>(viewBounds.top))
    {
        return;
    }

    DrawStatusText(target, GetPosition());
}

void RefreshTeamStatusDisplay()
{
    if (g_teamStatus)
    {
        g_teamStatus->RefreshDisplay(0);
    }
}

StoredUnsignedWord::StoredUnsignedWord(unsigned int initialWord)
    : value(initialWord)
{
}
