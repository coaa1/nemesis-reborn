#pragma once
#include "base/Geometry.h"
#include "base/Object.h"
#include "resource/IndexedResourceReader.h"
#include "ui/Control.h"
#include "ui/ScrollControl.h"
#include "ui/Window.h"

class CUIControl;
class CUIScroll;
class CUITextW;
class CWindow;
class IndexedResourceReader;
class Point16;
class Rect16;
struct UndoRecord;

#pragma pack(push, 2)
// A linked undo record header followed by its saved UTF-16 characters.
struct UndoRecord
{

    int previousDistance;
    unsigned int rangeStart;
    unsigned int rangeEnd;
    int length;
};

class CUITextW : public CUIControl, virtual public CObject
{
public:
    virtual ~CUITextW();
    virtual void SetBounds(const void* newBounds, int redraw, int moveChildren);
    virtual void SetFlags(unsigned int flags, int redraw);
    virtual void Draw(void* renderer, Rect16* bounds);
    virtual int HandleEvent(void* event);
    virtual void HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData);
    virtual void HandleInputMessage(unsigned int message, unsigned int argument);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CUITextW(CWindow* parent, const Rect16* initialBounds, unsigned int style, int id, int target);
    void InitializeTextBuffer(unsigned short* text, unsigned int capacity, IndexedResourceReader* font, void* source, unsigned int undoBufferSize);
    const char* ReplaceTextRange(unsigned int start, unsigned int end, const unsigned short* source, unsigned int count, int notify);
    void ReplaceTextRangeAndReflow(unsigned int start, unsigned int end, const unsigned short* replacement, unsigned int replacementLength);
    void ExtendMouseSelection(unsigned int position);
    const char* Undo();
    const char* Redo();
    UndoRecord* ResizeUndoRecord(UndoRecord* record, int newLength);
    int EnsureUndoBufferSpace(unsigned int requestedBytes);
    const char* BeginUndoRecord();
    const char* ReplaceAllTextAndResetView(const void* replacementText, unsigned int options);
    void SelectAll();
    void SetCaretPosition(unsigned int position, unsigned int invalidate, unsigned int extendSelection);
    void UpdateCaretBounds();
    int GetPreviousCaretPosition(unsigned int position, int byWord);
    unsigned int GetNextCaretPosition(unsigned int position, int byWord);
    int GetTextPositionMetrics(unsigned int index, int* xOut, int* lineOut, int* columnOut, int* glyphRightOut, int* edgeOut);
    void EnsureTextPositionVisible(unsigned int position, unsigned int update);
    void UpdateScrollbars(int update);
    unsigned int MeasureMaximumLineWidth();
    int GetTextIndexAtPoint(const Point16* point, int* rowOut);
    unsigned int GetRowCount();
    void LayoutText(unsigned short* text, int count, unsigned short* characters, int* indices, unsigned int* positions, unsigned int* indexedPositions, int* characterClasses, int capacity);
    const char* CopyTextRange(unsigned short* destination, unsigned int capacity, unsigned int start, unsigned int end);
    const char* CopyTextBytes(unsigned char* destination, unsigned int capacity);
    const char* CopyText(char* destination, unsigned int capacity);
    const char* CutSelection(unsigned short* destination, unsigned int capacity);
    const char* CopySelection(unsigned short* destination, unsigned int capacity);
    const char* InsertText(unsigned short* text);
    const char* SetText(const unsigned char* text, unsigned int option);
    void SetCaretRowColumn(unsigned int row, unsigned int column, unsigned int option1, unsigned int option2);
    void UpdateOptionalTextSettings(const unsigned int* firstSetting, const unsigned int* secondSetting, const unsigned int* thirdSetting);
    int ClampNumericValue();
    void NotifyCaretPosition();
    CUITextW(int parent, int option, unsigned int style, int id, int target)
        : CUITextW(reinterpret_cast<CWindow*>(parent), option, style, id, target)
    {
    }
    CUITextW(CWindow* parent, int option, unsigned int style, int id, int target)
        : CUITextW(parent, reinterpret_cast<const Rect16*>(option), style, id, target)
    {
    }
    const char* SetText(const char* text, unsigned int option)
    {
        return SetText(reinterpret_cast<const unsigned char*>(text), option);
    }

    IndexedResourceReader* font;
    float fontMetrics[2];
    float caretWidthScale;
    unsigned int fontMetricAfterCaretScale;
    float fontExtraHeight;
    unsigned int trailingFontMetrics[9];
    unsigned int undoMode;
    unsigned short* textBuffer;
    unsigned int lineCount;
    unsigned int* lineStarts;
    unsigned int textLength;
    unsigned int textLimit;
    unsigned int firstVisibleLine;
    unsigned int textWidth;
    unsigned int horizontalScrollOffset;
    unsigned int lineHeight;
    unsigned long horizontalScrollId;
    unsigned long verticalScrollId;
    CUIScroll* horizontalScrollBar;
    CUIScroll* verticalScrollBar;
    unsigned int textColor;
    unsigned int selectedTextColor;
    unsigned int selectionBackgroundColor;
    unsigned int textDrawColor;
    unsigned int selectedTextDrawColor;
    unsigned int selectionDrawColor;
    unsigned int caretPosition;
    unsigned int selectionStart;
    unsigned int selectionEnd;
    int preferredCaretX;
    int wordSelectionMode;
    unsigned int wordSelectionAnchor;
    Rect16 caretBounds;
    unsigned int caretBlinkGeneration;
    unsigned int selectionTimerGeneration;
    short lastMousePosition[2];
    unsigned short* characterFilter;
    unsigned int tabWidth;
    unsigned int maximumLineWidth;
    int caretBlinkTimerActive;
    unsigned int inputState;
    int pendingFocusNotification;
    unsigned int undoBufferSize;
    unsigned char* undoBuffer;
    unsigned int undoCompactionBytes;
    unsigned int conversionBufferCapacity;
    unsigned short* conversionBuffer;
    unsigned char* currentUndoRecord;
    unsigned char* redoRecord;
    unsigned char* undoBufferEnd;
    int minNumber;
    int maxNumber;
    CWindow* previousFocus;
};

class IndexedTextControl : public CUITextW
{
public:
    virtual void Draw(void* renderer, Rect16* bounds);
    virtual int HitTest(const void* point);
    virtual int HandleEvent(void* event);
    virtual void HandleInputMessage(unsigned int message, unsigned int argument);
    IndexedTextControl(int argument, int option, unsigned int style, int initialIndex);

    unsigned int allowedPlayerMask;
    int entryIndex;
    unsigned int requiredSelectionFlags;
};

// An undo record containing its header and the first trailing saved UTF-16 character.
struct TextUndoRecord
{

    int previousDistance;
    unsigned int rangeStart;
    unsigned int rangeEnd;
    int length;
    unsigned short savedText[2];
};

// An undo record header followed by its saved UTF-16 characters.
struct StoredTextUndoRecord
{

    UndoRecord header;
    unsigned short savedText[2];
};
#pragma pack(pop)

void ReleaseControlFontAndBuffer(CUIControl* control);
const char* ConvertLfToCrLf(char* buffer, unsigned int capacity);
int RemoveCarriageReturns(char* text, unsigned int capacity);
int InstallFallbackEditCharacterSet(CUITextW* editor);

extern const void* const kUndoUnavailableReturnPointer;
extern const char* const kTextEditReturnToken;
extern const char* g_undoRecordError;
extern const char* g_textConversionError;
extern const char* g_textAllocationError;
extern const wchar_t kFallbackEditCharacterSequence[];
extern unsigned int g_textControlInstanceCount;
