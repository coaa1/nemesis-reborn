#include "ui/GameConsole.h"

#include "base/Geometry.h"
#include "base/Logger.h"
#include "base/StringUtilities.h"
#include "base/Strings.h"
#include "base/TextBuffer.h"
#include "engine/ScriptCompiler.h"
#include "engine/ThreadManager.h"
#include "game/CommandPump.h"
#include "game/ScriptAI.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptExecution.h"
#include "graphics/Font.h"
#include "graphics/MemoryDC.h"
#include "graphics/TextImage.h"
#include "resource/IndexedResourceReader.h"
#include "resource/TranslationTable.h"
#include "ui/BasicGame.h"
#include "ui/GameMenu.h"
#include "ui/MapView.h"
#include "ui/MultiplayerLobby.h"
#include "ui/ScriptInterface.h"
#include "ui/ZoomMapView.h"
#include "world/RandomMapGenerator.h"
#include "world/Visible.h"

#include "stl/algorithm.h"
#include "stl/string.h"

namespace
{
const int kConsoleSortValue = 100000;
const unsigned int kHistoryCapacity = 40000;
const int kConsoleLineLimit = 255;
const int kTextOutlineColor = 0;
const int kTextForegroundColor = 0x7fff;

bool IsLineBreak(unsigned short character)
{
    return character == '\n' || character == '\r';
}

const unsigned char* Utf8Bytes(const char* text)
{
    return reinterpret_cast<const unsigned char*>(text);
}

Logger* EnsureConsoleLogger()
{
    if (!g_logger)
        g_logger = new Logger;
    return g_logger;
}

struct WrappedTextLayout
{
    explicit WrappedTextLayout(int capacity)
        : positions(new int[capacity]), characters(new unsigned short[capacity])
    {
    }

    ~WrappedTextLayout()
    {
        delete[] positions;
        delete[] characters;
    }

    int* positions;
    unsigned short* characters;
};

const unsigned short kIdeographicSpace = 0x3000;

int CountFittingWrappedCharacters(const WrappedTextLayout& layout, int count, int maxWidth)
{
    int fit = 0;
    while (layout.positions[fit] <= maxWidth)
    {
        if (fit >= count)
        {
            return count;
        }
        ++fit;
    }

    const int fittingCharacters = stl::max(fit - 1, 0);
    for (int breakPosition = fittingCharacters; breakPosition > 0; --breakPosition)
    {
        const unsigned short character = layout.characters[breakPosition - 1];
        if (character <= ' ' || character == kIdeographicSpace)
        {
            return breakPosition;
        }
    }
    return fittingCharacters;
}

constexpr unsigned int kScrollThreadId = 0;
constexpr int kLineSpacingNumerator = 4;
constexpr int kLineSpacingDenominator = 3;
const int kMaximumConsoleLineCharacters = 255;
const int kMaximumFormattedConsoleBytes = 1023;
const unsigned int kConsoleScrollThreadId = 0;
const int kConsoleWidthPart = 2;
const int kConsoleWidthWhole = 3;
const int kScrollFallbackByteMask = 0xff;

struct DecodedConsoleText
{
    explicit DecodedConsoleText(int capacity)
        : characters(static_cast<unsigned short*>(operator new(capacity * sizeof(unsigned short))))
    {
    }

    ~DecodedConsoleText()
    {
        operator delete(characters);
    }

    unsigned short* characters;
};

void RemoveOldestConsoleLine(GameConsole* console)
{
    int index = 0;
    for (; index < console->lineCount - 1; ++index)
    {
        console->lines[index]->SetText(console->lines[index + 1]->text);
    }
    for (; index < console->lineCount; ++index)
    {
        console->lines[index]->SetText(kEmptyTextLiteral);
    }
    console->lineCount = stl::max(console->lineCount - 1, 0);
}
}

ConsoleTextLine::ConsoleTextLine(unsigned int firstLayoutArgument, unsigned int secondLayoutArgument,
    CFont* fontArgument, unsigned int thirdLayoutArgument)
    : CVXVisible(),
      offsetX(firstLayoutArgument), offsetY(secondLayoutArgument),
      horizontalAlignment(thirdLayoutArgument), font(fontArgument)
{
    sortNode.Register(this, kConsoleSortValue, 0);
    characterCount = 0;
    textWidth = 0;
    text[0] = 0;
    UpdateBounds();
}

void ConsoleTextLine::SetText(const char* newText)
{
    Rect32 bounds = viewBounds;
    g_mapView->InvalidateRectangle(&bounds);
    unsigned int byteCount = strlen(newText);
    if (byteCount <= kConsoleLineLimit)
        characterCount = CountUtf8Characters(Utf8Bytes(newText));
    else
    {
        characterCount = 0;
        const char* end = newText;
        for (;;)
        {
            const char* next = AdvanceUtf8Characters(const_cast<char*>(end), 1);
            if (next - newText > kConsoleLineLimit)
                break;
            end = next;
            ++characterCount;
        }
        byteCount = end - newText;
    }
    memcpy(text, newText, byteCount);
    text[byteCount] = 0;
    textWidth = font ? MeasureTextWidth(font, text, characterCount) + 2 : 0;
    UpdateBounds();
    bounds = viewBounds;
    g_mapView->InvalidateRectangle(&bounds);
    if (g_zoomMap && g_zoomMap->IsVisible())
        g_zoomMap->Invalidate();
}

void ConsoleTextLine::SetLayoutArguments(unsigned int firstArgument, unsigned int secondArgument,
    unsigned int thirdArgument)
{
    Rect32 bounds = viewBounds;
    g_mapView->InvalidateRectangle(&bounds);
    offsetX = firstArgument;
    offsetY = secondArgument;
    horizontalAlignment = thirdArgument;
    UpdateBounds();
    bounds = viewBounds;
    g_mapView->InvalidateRectangle(&bounds);
}

void ConsoleTextLine::UpdateBounds()
{
    x = g_mapView->viewport.left + offsetX;
    sortNode.cachedX = x;
    y = g_mapView->viewport.top + offsetY;
    sortNode.cachedY = y;
    ListFontMetrics metrics;
    font->GetListMetrics(&metrics);
    int height = font ? stl::max(static_cast<int>(metrics.height) + 2, 1) : 1;
    int width = stl::max(textWidth, 1);
    SetViewBounds(x - 1, y - 1, width + x - 2, y - 2 + height * 2);
    if (horizontalAlignment == 1)
        SetViewBounds(viewBounds.left - textWidth, viewBounds.top, viewBounds.right - textWidth, viewBounds.bottom);
    else if (horizontalAlignment == 2)
        SetViewBounds(viewBounds.left - textWidth / 2, viewBounds.top,
            viewBounds.right - textWidth / 2, viewBounds.bottom);
    updateBounds = viewBounds;
    ReorderVisibleSortNode(&sortNode);
}

void ConsoleTextLine::DrawText(int target, const Point32* position)
{
    int drawX = position->x;
    int drawY = position->y;
    ListFontMetrics metrics;
    int lineHeight = static_cast<int>(font->GetListMetrics(&metrics)->height);
    char line[2048];
    const char* cursor = text;
    while (*cursor)
    {
        const char* start = cursor;
        while (*cursor && *cursor != '\n')
            cursor = AdvanceUtf8Characters(const_cast<char*>(cursor), 1);
        unsigned int length = cursor - start;
        strncpy(line, start, length);
        line[length] = 0;
        if (*cursor)
            cursor = AdvanceUtf8Characters(const_cast<char*>(cursor), 1);
        ::DrawText(target, font, drawX + 1, drawY + 1, line, -1, kTextOutlineColor);
        ::DrawText(target, font, drawX - 1, drawY - 1, line, -1, kTextOutlineColor);
        ::DrawText(target, font, static_cast<short>(drawX), static_cast<short>(drawY),
            line, -1, kTextForegroundColor);
        drawY += lineHeight;
    }
}

void ConsoleTextLine::Draw(void* target, int drawingContext)
{
    if (!font)
    {
        return;
    }

    Rect16 rectangle;
    static_cast<CDC*>(target)->GetClipRect(&rectangle);
    if (rectangle.left <= static_cast<short>(viewBounds.right) &&
        rectangle.right >= static_cast<short>(viewBounds.left) &&
        rectangle.top <= static_cast<short>(viewBounds.bottom) &&
        rectangle.bottom >= static_cast<short>(viewBounds.top))
    {
        DrawText(reinterpret_cast<int>(target), GetPosition());
    }
}

void ConsoleTextLine::DrawAtOffset(unsigned int target, const Point32* position)
{
    if (!font)
        return;
    Point32 translated = {offsetX + position->x, offsetY + position->y};
    DrawText(target, &translated);
}

bool ConsoleTextLine::UpdateView()
{
    Rect32 bounds = updateBounds;
    g_mapView->InvalidateRectangle(&bounds);
    UpdateBounds();
    bounds = updateBounds;
    g_mapView->InvalidateRectangle(&bounds);
    return false;
}

GameConsole::GameConsole(CFont* font, int x, int y, int lineCapacity)
    : CVXThreadable(g_game->threadManagers[2], 0, 1)
{
    this->lineCapacity = lineCapacity;
    ListFontMetrics metrics;
    font->GetListMetrics(&metrics);
    for (int index = 0; index < this->lineCapacity; ++index)
    {
        const short spacing = static_cast<short>(static_cast<int>(metrics.height));
        lines[index] = new ConsoleTextLine(x, y + spacing * index * kLineSpacingNumerator /
            kLineSpacingDenominator, font, 0);
    }
    lineCount = 0;
}

void GameConsole::DispatchThread(void* context)
{
    ThreadRecord* event = static_cast<ThreadRecord*>(context);
    if (event->id != kScrollThreadId)
    {
        if (EnsureConsoleLogger()->reportInvalidThread)
        {
            LogFormatted(EnsureConsoleLogger(), "\r\n ");
            Logger* logger = EnsureConsoleLogger();
            LogFormattedWithContinuationPrefix(logger, "Invalid thread ID: %d", event->id);
        }
        return;
    }

    const int oldCount = lineCount;
    int setting;
    g_gameplayConfiguration->ReadInteger("GamePlay", "ConsoleNoScrolledLines", &setting);
    if (oldCount > setting)
    {
        int index = 0;
        for (; index < lineCount - 1; ++index)
        {
            lines[index]->SetText(lines[index + 1]->text);
        }
        for (; index < lineCount; ++index)
        {
            lines[index]->SetText(kEmptyTextLiteral);
        }
        lineCount = stl::max(lineCount - 1, 0);
    }
    g_gameplayConfiguration->ReadInteger("GamePlay", "ConsoleScrollTime", &setting);
    ScheduleThread(kScrollThreadId, setting);
}

void GameConsole::StartScrolling()
{
    InitializeThreads();
    int scrollValue;
    g_gameplayConfiguration->ReadInteger("GamePlay", "ConsoleScroll", &scrollValue);
    if (scrollValue != 0)
    {
        g_gameplayConfiguration->ReadInteger("GamePlay", "ConsoleScrollTime", &scrollValue);
        ScheduleThread(kScrollThreadId, scrollValue);
    }
}

void GameConsole::Clear()
{
    for (int index = 0; index < lineCapacity; ++index)
    {
        lines[index]->SetText(kEmptyTextLiteral);
    }
    lineCount = 0;
}

int MeasureWrappedTextLine(const unsigned short* text, int length, int maxCharacters,
    int maxWidth, CFont* font, int* lineCharacters)
{
    *lineCharacters = 0;
    if (length < 0)
    {
        length = GetWideStringLength(reinterpret_cast<const short*>(text));
    }

    int count = 0;
    const int limit = stl::min(maxCharacters, length);
    while (count < limit && !IsLineBreak(text[count]))
    {
        ++count;
    }

    if (count > 0)
    {
        const int capacity = count + 1;
        WrappedTextLayout layout(capacity);
        if (reinterpret_cast<IndexedResourceReader*>(font)->LayoutText(
            text, count, layout.characters, 0, layout.positions, 0, 0, capacity))
        {
            count = CountFittingWrappedCharacters(layout, count, maxWidth);
            *lineCharacters = count;
        }
    }

    if (count < length && IsLineBreak(text[count]))
    {
        ++count;
        if (count < length && text[count - 1] + text[count] == '\r' + '\n')
        {
            ++count;
        }
    }
    return count;
}

void PrintConsoleFormatted(GameConsole* console, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    const int length = _vsnprintf(console->formatBuffer, kMaximumFormattedConsoleBytes, format, arguments);
    va_end(arguments);
    console->formatBuffer[kMaximumFormattedConsoleBytes] = '\0';
    if (length >= 0)
    {
        console->formatBuffer[length] = '\0';
    }

    char* text = console->formatBuffer;
    const int characterCount = CountUtf8Characters(Utf8Bytes(text));
    int scrollOption = reinterpret_cast<int>(console);
    {
        DecodedConsoleText decoded(characterCount + 1);
        DecodeUtf8ToUcs2(decoded.characters, characterCount + 1,
            Utf8Bytes(text), characterCount);
        decoded.characters[characterCount] = 0;
        unsigned short* remaining = decoded.characters;
        const int width = static_cast<int>(
            static_cast<unsigned int>(g_mapInputRight - g_mapInputLeft) * kConsoleWidthPart
                + kConsoleWidthPart) / kConsoleWidthWhole;
        do
        {
            if (console->lineCount >= console->lineCapacity)
            {
                RemoveOldestConsoleLine(console);
            }

            int visibleCharacters;
            const int consumed = MeasureWrappedTextLine(remaining, -1, kMaximumConsoleLineCharacters,
                width, console->lines[console->lineCount]->font, &visibleCharacters);
            char* next = AdvanceUtf8Characters(text, consumed);
            char* end = AdvanceUtf8Characters(text, visibleCharacters);
            const char savedCharacter = *end;
            *end = '\0';
            scrollOption = (scrollOption & ~kScrollFallbackByteMask) | static_cast<unsigned char>(savedCharacter);
            ConsoleTextLine* destination = console->lines[console->lineCount++];
            destination->SetText(text);
            *end = savedCharacter;
            remaining += consumed;
            text = next;
        } while (*remaining);

    }
    g_gameplayConfiguration->ReadInteger("GamePlay", "ConsoleScroll", &scrollOption);
    if (scrollOption)
    {
        g_gameplayConfiguration->ReadInteger("GamePlay", "ConsoleScrollTime", &scrollOption);
        console->ScheduleThread(kConsoleScrollThreadId, scrollOption);
    }
}

void GameConsole::DrawLines(unsigned int target, const Point32* position)
{
    for (int index = 0; index < lineCount; ++index)
    {
        lines[index]->DrawAtOffset(target, position);
    }
}

void InitializeLargeStringHistory()
{
    new (&g_commandPumpLogRing) StringRing(kHistoryCapacity);
    atexit(DestroyLargeStringHistory);
}

void DestroyLargeStringHistory()
{
    g_commandPumpLogRing.~StringRing();
}

Rect32* ConsoleTextLine::GetBounds(Rect32* result)
{
    *result = viewBounds;
    return result;
}

void PrintPauseNotifications(unsigned int playerMask)
{
    if (playerMask && g_game && g_game->CastTo(kMultiplayerGameClassName))
    {
        char text[1024];
        for (int index = 0; index < 8 && playerMask; ++index, playerMask >>= 1)
        {
            if (!(playerMask & 1))
            {
                continue;
            }

            PlayerState* player = &g_game->players[index];
            stl::string message;
            if (g_game->IsPaused())
            {
                message = TranslateFormat(g_gameLocalization, text, "%s1 paused the game", player->name);
            }
            else
            {
                message = TranslateFormat(g_gameLocalization, text, "%s1 unpaused the game", player->name);
            }
            PrintConsoleFormatted(g_game->console, message.c_str());
        }
    }
    else
    {
        PrintConsoleFormatted(g_game->console,
            g_gameLocalization->TranslateNoteText("Pause toggled", kEmptyTextLiteral).c_str());
    }
}

bool CompileScriptFileWithDiagnostics(const char* filename, int mode)
{
    const char* error = g_scriptCompilerDiagnostics->diagnosticBuffer;
    const char* compilationError = g_scriptLibrary->CompileScriptFile(filename, filename,
        reinterpret_cast<const char*>(mode), false);
    if (compilationError)
    {
        if (EnsureConsoleLogger()->reportInvalidThread)
        {
            LogFormatted(EnsureConsoleLogger(), "\r\n ");
            LogFormattedWithContinuationPrefix(EnsureConsoleLogger(), "Error compiling %s: %s", filename, error);
        }
        if (g_game && g_game->console && g_showScriptCompilationErrorsInConsole)
            PrintConsoleFormatted(g_game->console, "Error compiling %s: %s", filename, error);
    }
    return compilationError == 0;
}
