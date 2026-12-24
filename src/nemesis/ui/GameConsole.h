#pragma once
#include "stl/string.h"
#include "base/Geometry.h"
#include "base/Strings.h"
#include "engine/ThreadManager.h"
#include "graphics/Font.h"
#include "world/Visible.h"

class CFont;
class ConsoleTextLine;
class GameConsole;
class Point32;
class Rect32;
class VisibleSortNode;

#pragma pack(push, 2)
class ConsoleTextLine : public CVXVisible
{
public:
    virtual ~ConsoleTextLine();
    virtual void Draw(void* target, int drawingContext);
    virtual bool UpdateView();
    virtual void DrawText(int target, const Point32* position);
    virtual void DrawAtOffset(unsigned int target, const Point32* position);
    ConsoleTextLine(unsigned int firstLayoutArgument, unsigned int secondLayoutArgument, CFont* fontArgument, unsigned int thirdLayoutArgument);
    void SetText(const char* text);
    void SetLayoutArguments(unsigned int firstArgument, unsigned int secondArgument, unsigned int thirdArgument);
    void UpdateBounds();
    Rect32* GetBounds(Rect32* result);

    unsigned char reserved[4];   // allocated by the original, never read or written
    char text[256];
    unsigned int characterCount;
    int textWidth;
    VisibleSortNode sortNode;
    int offsetX;
    int offsetY;
    int horizontalAlignment;
    CFont* font;
};

class GameConsole : public CVXThreadable
{
public:
    virtual ~GameConsole();
    virtual void DispatchThread(void* context);
    virtual unsigned int GetThreadCount();
    GameConsole(CFont* font, int x, int y, int lineCapacity);
    void StartScrolling();
    void Clear();
    void DrawLines(unsigned int target, const Point32* position);

    ConsoleTextLine* lines[64];
    int lineCapacity;
    int lineCount;
    char formatBuffer[1024];
};

// An unresolved command target class name and its optional text and command strings.
struct PendingCommandText
{
    bool operator<(const PendingCommandText& other) const
    {
        return className < other.className;
    }
    ~PendingCommandText()
    {
        delete[] text;
        delete[] command;
    }
    PendingCommandText(const stl::string& targetClass, const char* commandText, const char* defaultText)
        : className(targetClass), text(Duplicate(commandText)), command(Duplicate(defaultText))
    {
    }
    PendingCommandText(const PendingCommandText& other)
        : className(other.className), text(Duplicate(other.text)), command(Duplicate(other.command))
    {
    }
    static char* Duplicate(const char* source)
    {
        return source ? CopyString(new char[StringLength(source) + 1], source) : 0;
    }

    stl::string className;
    const char* text;
    const char* command;
};
#pragma pack(pop)

int MeasureWrappedTextLine(const unsigned short* text, int length, int maxCharacters, int maxWidth, CFont* font, int* lineCharacters);
void PrintConsoleFormatted(GameConsole* console, const char* format, ...);
void InitializeLargeStringHistory();
void DestroyLargeStringHistory();
void PrintPauseNotifications(unsigned int playerMask);
bool CompileScriptFileWithDiagnostics(const char* filename, const char* signature);

extern const void* const kConsoleTextLineVirtualTable[];
extern int g_mapInputLeft;
extern int g_mapInputRight;
