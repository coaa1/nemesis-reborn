#include "ui/TextControl.h"

#include "base/Geometry.h"
#include "base/Memory.h"
#include "base/NoiseGenerator.h"
#include "base/Object.h"
#include "base/PtrPool.h"
#include "base/StringUtilities.h"
#include "base/Strings.h"
#include "editor/BuildingImportDialog.h"
#include "engine/ScriptInterpreter.h"
#include "game/Building.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/ScriptAI.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptObjectLists.h"
#include "game/Settlement.h"
#include "game/Unit.h"
#include "graphics/MemoryDC.h"
#include "graphics/TextImage.h"
#include "platform/OSWindow.h"
#include "resource/CompressedFile.h"
#include "resource/HandleObject.h"
#include "resource/IndexedResourceReader.h"
#include "ui/Control.h"
#include "ui/ControlDefinitionLoader.h"
#include "ui/HelpViewer.h"
#include "ui/InterfaceWindow.h"
#include "ui/OptionsDialog.h"
#include "ui/ScriptInterface.h"
#include "ui/ScrollControl.h"
#include "ui/SelectionController.h"
#include "ui/UserInput.h"
#include "ui/Window.h"
#include "world/MapObject.h"

#include "stl/algorithm.h"
#include "stl/string.h"
#include "stl/vector.h"

namespace
{
const unsigned int kNullTerminatedText = ~0u;
const unsigned int kInitialTextWidth = 32000;
const unsigned int kInitialConversionCapacity = 32;
const unsigned int kLineAllocationGranularity = 256;
const unsigned int kLayoutSpareCapacity = 256;
const unsigned int kControlEnabled = 0x00000001;
const unsigned int kCaretEnabled = 0x00100000;
const unsigned int kTextControlFlag = 0x00200000;
const unsigned int kCenteredText = 0x03000000;
const unsigned int kRightAlignedText = 0x02000000;
const unsigned int kFitWidthToText = 0x08000000;
const unsigned int kUndoEnabled = 0x20000000;
const unsigned int kFontResourceType = 13;
const unsigned int kTextLimitNotification = 0x02babde8;
const unsigned int kTextChangedNotification = 0x02babde1;
const unsigned int kCaretBlinkNotification = 0x02babdfe;
const unsigned int kCaretBlinkInterval = 400;
const unsigned int kFocusProperty = 0x2001c;
const unsigned int kWhiteText = 0x00ffffff;
const unsigned int kUnsetDrawColor = ~0u;
const int kWordBreakClass = 2;

struct TextNormalizationBuffer
{
    unsigned short* characters;

    TextNormalizationBuffer() : characters(nullptr)
    {
    }

    ~TextNormalizationBuffer()
    {
        if (characters)
            delete[] characters;
    }
};

UndoRecord* CurrentUndoRecord(CUITextW& editor)
{
    return reinterpret_cast<UndoRecord*>(editor.currentUndoRecord);
}

unsigned short* UndoSavedText(UndoRecord* record)
{
    return reinterpret_cast<TextUndoRecord*>(record)->savedText;
}

unsigned int FindTextLine(
    unsigned int position, unsigned int lineCount, const unsigned int* lineStarts)
{
    unsigned int line = 1;
    while (line < lineCount && lineStarts[line] <= position)
        ++line;
    return line - 1;
}

unsigned int TextLineStart(
    unsigned int line, unsigned int lineCount, const unsigned int* lineStarts, unsigned int textLength)
{
    return lineStarts && line < lineCount ? lineStarts[line] : textLength;
}

enum TextControlFlags
{
    TextColorsDirty = 0x10,
    TextInputDisabled = 0x200,
    TextSelectionEnabled = 0x80000,
    TextFocusEnabled = 0x100000,
    TextCaretVisible = 0x200000,
    TextAlignRight = 0x2000000,
    TextAlignCenter = 0x3000000,
    TextUndoEnabled = 0x20000000
};

enum TextPointerMessage
{
    TextPointerMoved = 0x101,
    TextPointerPressed = 0x111,
    TextPointerReleased = 0x112,
    TextPointerDoubleClicked = 0x113
};

const unsigned int TextFocusEntered = 0x2babde6;
const unsigned int TextFocusExited = 0x2babde7;
const unsigned int TextSelectionTimer = 0x2006c2d;
const unsigned int TextSelectionTimerDelay = 150;
const unsigned int TextLayoutCapacity = 2048;
const int TextDelimiterClass = 2;
const unsigned short IdeographicSpace = 0x3000;

bool IsTextWordDelimiter(IndexedResourceReader* font, unsigned short character)
{
    if (!font)
        return false;
    if (character <= ' ' || character == IdeographicSpace)
        return true;

    int classes[2];
    font->LayoutText(&character, 1, nullptr, nullptr, nullptr, nullptr, classes, 2);
    return classes[0] == TextDelimiterClass;
}

StoredTextUndoRecord* TextUndoRecordAt(unsigned char* storage)
{
    return reinterpret_cast<StoredTextUndoRecord*>(storage);
}

unsigned char* PreviousTextUndoRecord(unsigned char* storage)
{
    int distance = TextUndoRecordAt(storage)->header.previousDistance;
    return distance ? storage + distance : nullptr;
}

enum TextControlFlag
{
    TextRequiredFlag = 1,
    TextColorsChanged = 0x10,
    TextUnavailable = 0x200,
    TextSelectable = 0x80000,
    TextCaretEnabled = 0x100000,
    TextCaretBlinkVisible = 0x200000,
    TextRightAligned = 0x2000000,
    TextCenterAligned = 0x3000000,
    TextNumeric = 0x4000000,
    TextMeasureWidth = 0x8000000
};

enum TextControlMessage
{
    TextMouseMove = 0x101,
    TextMouseDown = 0x111,
    TextMouseUp = 0x112,
    TextMouseDoubleClick = 0x113,
    TextScrollWheel = 0x1200,
    TextFindControl = 0x2867354,
    TextFocusGained = 0x2babde6,
    TextFocusLost = 0x2babde7,
    TextCaretTimer = 0x2babdfe,
    TextResolveScrollbars = 0x2dfbdfb,
    TextAdjustNumber = 0x1a000000,
    TextScrollNotificationBegin = 0x23432300,
    TextScrollNotificationEnd = 0x23432304
};

const unsigned int TextCaretInterval = 400;
const unsigned int TextScrollbarModifyArgument = 0x50000;
const int TextNumberRadix = 10;

CUIScroll* ResolveTextScrollbar(unsigned int response)
{
    CUIControl* control = reinterpret_cast<CUIControl*>(response);
    CObject* object = control;
    return object ? static_cast<CUIScroll*>(object->CastTo(g_cUIScrollClassName)) : nullptr;
}

void AdjustTextControlNumber(CUITextW* control, unsigned int increment)
{
    char numberText[128];
    control->CopyText(numberText, sizeof(numberText));
    int value = static_cast<int>(static_cast<unsigned int>(atoi(numberText)) + increment);
    if (value < control->minNumber)
        value = control->minNumber;
    else if (value > control->maxNumber)
        value = control->maxNumber;
    _itoa(value, numberText, TextNumberRadix);
    control->SetText(reinterpret_cast<const unsigned char*>(numberText), 1);
}

enum TextEditConstants
{
    KeyPressedMessage = 0x201,
    KeyReleasedMessage = 0x202,
    CharacterMessage = 0x203,
    FocusGainedMessage = 0x204,
    FocusLostMessage = 0x205,
    RequestCaretNotificationMessage = 0x210,
    CancelCaretNotificationMessage = 0x211,
    BlurOwnerProperty = 0x2001c,
    UndoCharacter = 0x1a,
    RedoCharacter = 0x19,
    SeparatorClassification = 2,
    TextEditFlags = 0x580000,
    SelectionEnabled = 0x80000,
    CaretEnabled = 0x100000,
    CaretVisible = 0x200000,
    NumericInput = 0x4000000,
    UndoEnabled = 0x20000000,
    AcceptTab = 0x40000000,
    ConfirmNotification = 0x2babde4,
    CancelNotification = 0x2babde5,
    FocusNotification = 0x2babde6,
    BlurNotification = 0x2babde7,
    RejectedCharacterNotification = 0x2babde9,
    UpNotification = 0x2babdea,
    DownNotification = 0x2babdeb,
    CaretTimerNotification = 0x2babdfe,
    CaretBlinkDelay = 400,
    LineEndHitTestX = 32000,
    LineStartHitTestX = -32000
};

union WideCharacterArgument
{
    unsigned int value;
    unsigned short characters[2];
};

bool IsWordSeparator(IndexedResourceReader* layout, const unsigned short* text,
                            unsigned int position, unsigned int& scratch)
{
    WideCharacterArgument input;
    input.value = scratch;
    input.characters[0] = text[position];
    scratch = input.value;
    if (!layout)
        return false;
    if (input.characters[0] <= L' ' || input.characters[0] == IdeographicSpace)
        return true;
    int classification[2];
    layout->LayoutText(input.characters, 1, nullptr, nullptr, nullptr, nullptr, classification, 2);
    scratch = classification[0] == SeparatorClassification;
    return scratch != 0;
}

constexpr unsigned int EditableText = 0x00100000;
constexpr unsigned int CenteredText = 0x03000000;
constexpr unsigned int RightAlignedText = 0x02000000;
constexpr unsigned int RecordUndo = 0x20000000;
constexpr unsigned int LayoutCapacity = 2048;
constexpr int SeparatorClass = 2;

struct UndoRecordHeader
{
    int previousDistance;
    unsigned int rangeStart;
    unsigned int rangeEnd;
    int length;
};

UndoRecordHeader ReadUndoHeader(const unsigned char* position)
{
    UndoRecordHeader header;
    memcpy(&header, position, sizeof(header));
    return header;
}

void WriteUndoHeader(unsigned char* position, const UndoRecordHeader& header)
{
    memcpy(position, &header, sizeof(header));
}

unsigned char* UndoRecordEnd(unsigned char* position, int length)
{
    return position + sizeof(UndoRecordHeader) + length * sizeof(unsigned short);
}

const unsigned int kConversionBufferGrowth = 16;
const unsigned int kAnySelectionFlags = ~0u;
const unsigned int kUnrestrictedPlayerMask = 0x80000000u;
const unsigned int kBuildingObjectFlag = 0x00800000u;
const unsigned int kTextScriptInstructionLimit = 0x0fffffffu;
const unsigned int kEditableTextFlag = 0x00100000u;
const unsigned int kCaretVisibleFlag = 0x00200000u;
const unsigned int kSelectionChangedNotification = 0x02babde2u;
const unsigned int kCaretMovedNotification = 0x02babde3u;
const unsigned short kInvalidObjectHandle = 0xffff;
const unsigned int HorizontalPageRange = 0x20000;
const unsigned int VerticalPageRange = 0x40000;
const unsigned int ScrollPositionChanged = 0x02babde3;
const unsigned int RedrawRequired = 0x10;
const int HorizontalScrollStep = 10;
const unsigned int PositionVisited = 0x80000000;
const unsigned int MaximumUnmarkedPosition = 0x7fffffff;

struct WideTextCopy
{
    explicit WideTextCopy(const unsigned short* text)
    {
        unsigned int length = 0;
        while (text[length])
            ++length;
        characters = new unsigned short[length + 1];
        stl::copy(text, text + length + 1, characters);
    }

    ~WideTextCopy()
    {
        delete[] characters;
    }

    unsigned short* characters;
};

const unsigned int kLineLayoutCapacity = 2048;
const int kNoEntryIndex = -1;
const unsigned int kActiveTextEntryState = 2;

struct LineLayout
{
    unsigned short characters[kLineLayoutCapacity];
    unsigned int positions[kLineLayoutCapacity];
};

ScriptClassDefinition* GetSelectionDisplay()
{
    return g_userInput->GetSelectionDisplayClass();
}

bool HasRequiredFlags(const ScriptClassDefinition& display, unsigned int required)
{
    return required == kAnySelectionFlags || (display.selectionFlags & required) == required;
}

bool IsOwnerPermitted(const CVXScriptObj* subject, unsigned int playerMask)
{
    return subject && (subject->player->diplomacyFlags[g_game->currentPlayer->playerIndex] & playerMask);
}

const PackedScriptStorage& GetTextEntry(const ScriptClassDefinition& display, int index)
{
    // No entry (-1) reads the slot just before the first one, as the original does.
    return display.resourceStorage[index];
}

enum
{
    NumericTextFlag = 0x04000000,
    CaretPositionProperty = 0x2001b,
    SelectionEntryHelpMessage = 0x122,
    ActiveSelectionEntry = 2,
    UnrestrictedPlayerMask = 0x80000000u,
    MaximumTextScriptInstructions = 0x0fffffff,
    SettlementLinkedObjectFlag = 0x00800000u
};

struct CaretPositionMessage
{
    const short* origin;
    Point16* position;
};

bool IsPlayerPermitted(const CVXScriptObj* selected, unsigned int playerMask)
{
    if (playerMask & kUnrestrictedPlayerMask)
        return true;
    return selected && (selected->player->diplomacyFlags[g_game->currentPlayer->playerIndex] & playerMask);
}

bool CanSettlementBeCaptured(const CVXBuilding& building)
{
    return static_cast<CVXSettlement*>(ResolveHandle(building.settlementId))->canBeCaptured != 0;
}

bool HasRequiredFlagsForDrawing(const ScriptClassDefinition& display, unsigned int required)
{
    return required == ~0u || (display.selectionFlags & required) == required;
}

bool IsSettlementUnflagged(const CVXBuilding* building)
{
    const CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(building->settlementId));
    return settlement->canBeCaptured == 0;
}

const ScriptBytecodeHeader* FindTextScript(const ScriptClassDefinition* display, int index)
{
    const ScriptClassDefinition* selected = display;
    for (const ScriptClassDefinition* node = display; node; node = node->parent)
    {
        if (GetTextEntry(*node, index).state == kActiveTextEntryState && GetTextEntry(*node, index).textScript)
        {
            selected = node;
            break;
        }
    }
    return GetTextEntry(*selected, index).textScript;
}
}

void ReleaseControlFontAndBuffer(CUIControl* control)
{
    CUITextW* editor = static_cast<CUITextW*>(control);
    if (editor->textBuffer)
    {
        GetMemoryPool()->Free(editor->textBuffer);
        editor->textBuffer = nullptr;
    }
    if (editor->font)
        g_resourceManager->ReleaseResource(kFontResourceType, &editor->font);
}

const char* CUITextW::GetClassName()
{
    return g_cUITextWClassName;
}

void* CUITextW::CastTo(const char* className)
{
    if (className == g_cUITextWClassName)
        return this;
    return CUIControl::CastTo(className);
}

const char* ConvertLfToCrLf(char* buffer, unsigned int capacity)
{
    char* position = buffer;
    unsigned int newlineCount = 0;
    while (*position)
    {
        if (*position == '\n')
            ++newlineCount;
        position = AdvanceUtf8Characters(position, 1);
    }
    if (static_cast<unsigned int>(position - buffer) + newlineCount > capacity)
        return g_textConversionError;

    char* segmentEnd = position;
    *position = '\0';
    while (position != buffer)
    {
        if (*position == '\n')
        {
            memmove(position + newlineCount + 1, position + 1, segmentEnd - position);
            position[newlineCount - 1] = '\r';
            position[newlineCount] = '\n';
            segmentEnd = position - 1;
            --newlineCount;
        }
        position = AdvanceUtf8Characters(position, -1);
    }
    return nullptr;
}

int RemoveCarriageReturns(char* text)
{
    char* source = text;
    char* destination = text;
    while (*source)
    {
        if (*source == '\r')
        {
            ++source;
            continue;
        }
        char* characterEnd = AdvanceUtf8Characters(source, 1);
        while (source < characterEnd)
            *destination++ = *source++;
    }
    *destination = '\0';
    return 0;
}

CUITextW::CUITextW(CWindow* parent, const Rect16* initialBounds, unsigned int style, int id, int target)
    : CUIControl(parent, initialBounds, style | kControlEnabled, id, target, nullptr)
{
    textBuffer = nullptr;
    textLength = 0;
    font = nullptr;
    horizontalScrollOffset = 0;
    firstVisibleLine = 0;
    verticalScrollId = 0;
    horizontalScrollId = 0;
    textDrawColor = kUnsetDrawColor;
    textColor = 0;
    selectionBackgroundColor = 0;
    selectedTextColor = kWhiteText;
    caretPosition = 0;
    selectionEnd = 0;
    selectionStart = 0;
    preferredCaretX = 0;
    wordSelectionMode = 0;
    wordSelectionAnchor = 0;
    caretBounds.left = 0;
    caretBounds.top = 0;
    caretBounds.right = -1;
    caretBounds.bottom = -1;
    verticalScrollBar = nullptr;
    horizontalScrollBar = nullptr;
    selectionTimerGeneration = 0;
    lastMousePosition[1] = 0;
    lastMousePosition[0] = 0;
    characterFilter = nullptr;
    inputState = 0;
    pendingFocusNotification = 0;
    currentUndoRecord = nullptr;
    redoRecord = nullptr;
    undoBuffer = nullptr;
    tabWidth = 16;
    undoMode = 1;
    flags |= kTextControlFlag;
    textWidth = kInitialTextWidth;
    conversionBufferCapacity = kInitialConversionCapacity;
    conversionBuffer = static_cast<unsigned short*>(
        GetMemoryPool()->Allocate(conversionBufferCapacity * sizeof(unsigned short)));
    ++g_textControlInstanceCount;
    lineCount = 1;
    lineStarts = static_cast<unsigned int*>(
        ResizeArrayStorage(nullptr, 0, lineCount, kLineAllocationGranularity, sizeof(unsigned int)));
    if (lineStarts)
        stl::fill_n(lineStarts, lineCount, 0u);
    else
        lineCount = 0;
}

void CUITextW::InitializeTextBuffer(
    unsigned short* text, unsigned int capacity, IndexedResourceReader* font, void* source, unsigned int undoBufferSize)
{
    textLimit = capacity - 1;
    textBuffer = text;
    this->font = font;
    *text = 0;
    ListFontMetrics metrics;
    const ListFontMetrics& selectedMetrics = *reinterpret_cast<ListFontMetrics*>(
        font->CopySelectedEntryIntegersAsFloats(reinterpret_cast<float*>(&metrics)));
    fontMetrics[0] = selectedMetrics.height;
    memcpy(&fontMetrics[1], &selectedMetrics.additionalMetrics[0], sizeof(fontMetrics[1]));
    memcpy(&caretWidthScale, &selectedMetrics.additionalMetrics[1], sizeof(caretWidthScale));
    fontMetricAfterCaretScale = selectedMetrics.additionalMetrics[2];
    fontExtraHeight = selectedMetrics.extraHeight;
    stl::copy(selectedMetrics.trailingMetrics, selectedMetrics.trailingMetrics + 9, trailingFontMetrics);
    lineHeight = static_cast<int>(static_cast<double>(fontExtraHeight) + fontMetrics[0]);
    characterFilter = static_cast<unsigned short*>(source);
    maximumLineWidth = 0;
    minNumber = 0;
    maxNumber = 100;
    if (HasFlags(kUndoEnabled))
    {
        this->undoBufferSize = undoBufferSize;
        undoBuffer = new unsigned char[undoBufferSize + 1];
        currentUndoRecord = undoBuffer;
        redoRecord = undoBuffer;
        undoBufferEnd = undoBuffer;
    }
    const short boundsWidth = static_cast<short>(bounds[2] - bounds[0] + 1);
    if (HasFlags(kFitWidthToText))
        textWidth = boundsWidth;
    else
        maximumLineWidth = textWidth;
    horizontalScrollOffset = 0;
    if (HasFlags(kCenteredText))
        horizontalScrollOffset = (textWidth - static_cast<unsigned int>(static_cast<int>(boundsWidth))) >> 1;
    else if (HasFlags(kRightAlignedText))
        horizontalScrollOffset = textWidth - static_cast<unsigned int>(static_cast<int>(boundsWidth));
    SetCaretPosition(0, false, false);
    EnsureTextPositionVisible(caretPosition, true);
    caretBlinkTimerActive = 0;
    if (HasFlags(kCaretEnabled) && desktop->GetFocus() == this)
    {
        PostNotification(this, kCaretBlinkNotification, caretBlinkGeneration, 0, kCaretBlinkInterval);
        caretBlinkTimerActive = 1;
    }
}

CUITextW::~CUITextW()
{
    --g_textControlInstanceCount;
    if (undoBuffer)
        delete[] undoBuffer;
    if (conversionBuffer)
        GetMemoryPool()->Free(conversionBuffer);
    lineStarts = static_cast<unsigned int*>(
        ResizeArrayStorage(lineStarts, lineCount, 0, kLineAllocationGranularity, sizeof(unsigned int)));
    if (pendingFocusNotification && desktop && desktop->owner)
        desktop->owner->SetProperty(kFocusProperty, nullptr);
    pendingFocusNotification = 0;
}

const char* CUITextW::ReplaceTextRange(
    unsigned int start, unsigned int end, const unsigned short* source, unsigned int count, int notify)
{
    if (end > textLength)
    {
        end = textLength;
        if (start > end)
            start = end;
    }
    if (count == kNullTerminatedText)
        count = GetWideStringLength(reinterpret_cast<const short*>(source));
    if (start >= end && count == 0)
        return nullptr;
    if (start - end + count + textLength >= textLimit)
    {
        NotifyControl(targetId, kTextLimitNotification, 0, 0, 0);
        return g_textConversionError;
    }

    {
        TextNormalizationBuffer normalizedText;
        unsigned int firstCarriageReturn = 0;
        while (firstCarriageReturn < count && source[firstCarriageReturn] != '\r')
            ++firstCarriageReturn;
        if (firstCarriageReturn < count)
        {
            normalizedText.characters = new unsigned short[count + 1];
            if (firstCarriageReturn && source[firstCarriageReturn - 1] == '\n')
                --firstCarriageReturn;
            stl::copy(source, source + firstCarriageReturn, normalizedText.characters);
            unsigned int output = firstCarriageReturn;
            for (unsigned int input = firstCarriageReturn; input < count; ++input)
            {
                const unsigned short character = source[input];
                if (character == '\n' || character == '\r')
                {
                    normalizedText.characters[output] = '\n';
                    if (input + 1 < count && character + source[input + 1] == '\n' + '\r')
                        ++input;
                }
                else
                {
                    normalizedText.characters[output] = character;
                }
                ++output;
            }
            normalizedText.characters[output] = 0;
            count = output;
            source = normalizedText.characters;
        }
    
        if (HasFlags(kUndoEnabled))
        {
            UndoRecord* record = CurrentUndoRecord(*this);
            if (count == 1 && start == end)
            {
                if (undoMode || record->rangeEnd != start)
                {
                    BeginUndoRecord();
                    record = CurrentUndoRecord(*this);
                    record->rangeStart = caretPosition;
                    record->rangeEnd = record->rangeStart;
                }
                ++record->rangeEnd;
                undoMode = 0;
            }
            else
            {
                BeginUndoRecord();
                record = CurrentUndoRecord(*this);
                const unsigned int removedCount = end - start;
                if (ResizeUndoRecord(record, removedCount))
                {
                    stl::copy(textBuffer + start, textBuffer + start + removedCount, UndoSavedText(record));
                    record->rangeStart = start;
                    record->rangeEnd = start + count;
                    undoMode = 1;
                }
            }
        }
    
        ReplaceTextRangeAndReflow(start, end, source, count);
    }
    if (notify)
        UpdateScrollbars(1);
    return nullptr;
}

void CUITextW::ReplaceTextRangeAndReflow(
    unsigned int start, unsigned int end, const unsigned short* replacement, unsigned int replacementLength)
{
    if (end > textLength)
        end = textLength;
    if (replacementLength == kNullTerminatedText)
        replacementLength = GetWideStringLength(reinterpret_cast<const short*>(replacement));

    unsigned int line = FindTextLine(start, lineCount, lineStarts);
    unsigned int firstLine = line;
    if (line && textBuffer[TextLineStart(line, lineCount, lineStarts, textLength) - 1] != '\n')
        --firstLine;
    if (start < end)
        line = FindTextLine(end, lineCount, lineStarts);
    unsigned int lastLine = line + 1;
    while (lastLine < lineCount &&
        textBuffer[TextLineStart(lastLine, lineCount, lineStarts, textLength) - 1] != '\n')
    {
        ++lastLine;
    }

    const unsigned int regionStart = lineStarts[firstLine];
    unsigned int regionEnd = lastLine < lineCount ? lineStarts[lastLine] : textLength;
    const unsigned int lengthChange = start - end + replacementLength;
    for (unsigned int nextLine = lastLine; nextLine < lineCount; ++nextLine)
        lineStarts[nextLine] += lengthChange;
    regionEnd += lengthChange;
    memmove(textBuffer + start + replacementLength, textBuffer + end,
        (textLength - end + 1) * sizeof(unsigned short));
    stl::copy(replacement, replacement + replacementLength, textBuffer + start);
    textLength += lengthChange;

    if (HasFlags(kFitWidthToText))
    {
        const int boundsWidth = static_cast<short>(bounds[2] - bounds[0] + 1);
        if (static_cast<int>(MeasureMaximumLineWidth()) > boundsWidth)
            textWidth = MeasureMaximumLineWidth();
        else
            textWidth = static_cast<short>(bounds[2] - bounds[0] + 1);
    }

    {
        const unsigned int regionLength = regionEnd - regionStart;
        const unsigned int capacity = regionLength + kLayoutSpareCapacity;
        stl::vector<unsigned int> scratch(capacity * 3, 0u);
        unsigned int* characterClasses = scratch.data();
        unsigned int* positions = scratch.data() + capacity;
        unsigned int* breaks = scratch.data() + capacity * 2;
        font->LayoutText(textBuffer + regionStart, regionLength, nullptr, nullptr, positions, nullptr,
            reinterpret_cast<int*>(characterClasses), capacity);
    
        int origin = static_cast<int>(positions[0]);
        unsigned int breakCount = 0;
        for (unsigned int position = regionStart; position < regionEnd; ++position)
        {
            const unsigned int offset = position - regionStart;
            int distance = static_cast<int>(positions[offset + 1]) - origin;
            if (distance < 0)
                distance = origin - static_cast<int>(positions[offset + 1]);
            if (distance > static_cast<int>(textWidth))
            {
                if (breaks[breakCount] == 0)
                {
                    if (position == (breakCount ? breaks[breakCount - 1] : regionStart))
                        ++position;
                    breaks[breakCount] = position;
                }
                position = breaks[breakCount];
                origin = static_cast<int>(positions[position - regionStart]);
                ++breakCount;
                --position;
            }
            else if (textBuffer[position] == '\n')
            {
                if (position + 1 < regionEnd || lastLine == lineCount)
                {
                    breaks[breakCount++] = position + 1;
                    origin = static_cast<int>(positions[offset + 1]);
                }
            }
            else if (characterClasses[offset] == kWordBreakClass)
            {
                breaks[breakCount] = position + 1;
            }
        }
    
        const unsigned int insertionLine = firstLine + 1;
        const unsigned int newLineCount = lineCount - lastLine + breakCount + insertionLine;
        if (lineCount != newLineCount)
        {
            lineStarts = static_cast<unsigned int*>(
                ResizeArrayStorage(lineStarts, lineCount, newLineCount, kLineAllocationGranularity, sizeof(unsigned int)));
            if (lastLine < lineCount)
            {
                memmove(lineStarts + insertionLine + breakCount, lineStarts + lastLine,
                    (lineCount - lastLine) * sizeof(unsigned int));
            }
        }
        if (breakCount)
            stl::copy(breaks, breaks + breakCount, lineStarts + insertionLine);
        lineCount = newLineCount;
    }
    NotifyControl(targetId, kTextChangedNotification, 0, 0, 0);
}

void CUITextW::Draw(void* renderer, Rect16* clipBounds)
{
    if (!font || !textBuffer || HasFlags(TextInputDisabled))
        return;

    CDC* drawingContext = static_cast<CDC*>(renderer);
    struct TextLayoutBuffers
    {
        unsigned short glyphs[TextLayoutCapacity];
        unsigned int selectionPositions[TextLayoutCapacity];
        unsigned int glyphPositions[TextLayoutCapacity];
        int sourceIndices[TextLayoutCapacity];
    } layout;

    if (flags & TextColorsDirty)
    {
        drawingContext->LocalToSurface(&selectedTextColor, &selectedTextDrawColor);
        drawingContext->LocalToSurface(&selectionBackgroundColor, &selectionDrawColor);
        drawingContext->LocalToSurface(&textColor, &textDrawColor);
        flags &= ~TextColorsDirty;
    }

    unsigned int visibleLines = static_cast<unsigned int>(bounds[3] - bounds[1]) / lineHeight + 1;
    int y = bounds[1];
    for (unsigned int row = 0, line = firstVisibleLine; row < visibleLines; ++row, ++line)
    {
        unsigned int beginIndex = lineStarts && line < lineCount ? lineStarts[line] : textLength;
        unsigned short* begin = textBuffer + beginIndex;
        unsigned int start = begin - textBuffer;
        unsigned int nextLine = line + 1;
        unsigned int endIndex = lineStarts && nextLine < lineCount ? lineStarts[nextLine] : textLength;
        unsigned short* end = textBuffer + endIndex;
        if (begin >= end)
            break;

        int length = end - begin;
        LayoutText(begin, length, layout.glyphs, layout.sourceIndices, layout.glyphPositions,
                   layout.selectionPositions, nullptr, TextLayoutCapacity);

        unsigned int x = static_cast<unsigned int>(bounds[0]) - horizontalScrollOffset;
        if (HasFlags(TextAlignCenter))
            x += (textWidth - layout.glyphPositions[length]) >> 1;
        else if (HasFlags(TextAlignRight))
            x += textWidth - layout.glyphPositions[length];

        unsigned int limit = start + length;
        if (selectionStart != selectionEnd && selectionStart < limit && selectionEnd >= start)
        {
            unsigned int highlightStart = selectionStart > start ? selectionStart : start;
            unsigned int highlightEnd = selectionEnd < limit ? selectionEnd : limit;
            Rect16 highlight;
            highlight.left = static_cast<short>(layout.selectionPositions[highlightStart - start] + x);
            highlight.top = static_cast<short>(y);
            highlight.right = static_cast<short>(layout.selectionPositions[highlightEnd - start] + x);
            highlight.bottom = static_cast<short>(y + lineHeight);
            drawingContext->FillRect(&highlight, selectionDrawColor);
        }

        for (unsigned int glyph = 0; layout.glyphs[glyph]; ++glyph)
        {
            unsigned int index = start + layout.sourceIndices[glyph];
            if (layout.glyphs[glyph] <= ' ' || layout.glyphs[glyph] == IdeographicSpace)
                continue;

            unsigned int color = index >= selectionStart && index < selectionEnd
                ? selectedTextDrawColor : textDrawColor;
            font->DrawGlyph(renderer, layout.glyphPositions[glyph] + x, y, layout.glyphs[glyph], color);
        }

        if (!*end)
            break;
        y += lineHeight;
    }

    if (HasFlags(TextFocusEnabled) && HasFlags(TextCaretVisible) &&
        selectionStart >= selectionEnd && desktop->focusedWindow == this)
    {
        drawingContext->FillRect(&caretBounds, textDrawColor);
    }
}

void CUITextW::SetFlags(unsigned int newFlags, int redraw)
{
    CWindow::SetFlags(newFlags | TextRequiredFlag, redraw);
    if (!caretBlinkTimerActive && HasFlags(TextCaretEnabled))
    {
        if (desktop->GetFocus() == this)
        {
            PostNotification(reinterpret_cast<unsigned int>(this), TextCaretTimer, caretBlinkGeneration, 0,
                TextCaretInterval);
            caretBlinkTimerActive = 1;
        }
    }
    if (HasFlags(TextMeasureWidth) && textBuffer)
        textWidth = MeasureMaximumLineWidth();
    if (font && textBuffer)
        UpdateScrollbars(true);
}

void CUITextW::HandleInputMessage(unsigned int message, unsigned int argument)
{
    if (HasFlags(TextInputDisabled))
    {
        if (desktop->mouseCapture == this)
            desktop->SetMouseCapture(nullptr);
        return;
    }

    bool extend = false;
    if (HasFlags(TextSelectionEnabled))
        extend = desktop->inputDispatcher->IsKeyDown(VK_SHIFT) != 0;

    const Point16* point = reinterpret_cast<const Point16*>(argument);
    lastMousePosition[0] = point->x;
    lastMousePosition[1] = point->y;
    Point16 relative;
    relative.x = static_cast<short>(point->x - bounds[0]);
    relative.y = static_cast<short>(point->y - bounds[1]);
    unsigned int position = GetTextIndexAtPoint(&relative, nullptr);

    switch (message)
    {
    case TextPointerMoved:
        if (desktop->mouseCapture == this)
        {
            ExtendMouseSelection(position);
            EnsureTextPositionVisible(caretPosition, true);
            GetTextPositionMetrics(position, nullptr, nullptr, nullptr, nullptr,
                                   &preferredCaretX);
            preferredCaretX += horizontalScrollOffset;
        }
        break;

    case TextPointerPressed:
    {
        if (!HitTest(point))
        {
            if (desktop->GetFocus() == this)
            {
                desktop->SetFocus(previousFocus);
                NotifyControl(targetId, TextFocusExited, 0, 0, 0);
                break;
            }
        }

        bool activate = desktop->GetFocus() == this;
        if (!activate && HasFlags(TextFocusEnabled))
        {
            previousFocus = desktop->GetFocus();
            desktop->SetFocus(this);
            flags |= TextCaretVisible;
            NotifyControl(targetId, TextFocusEntered, 0, 0, 0);
            activate = true;
        }

        if (activate)
        {
            SetCaretPosition(position, false, extend);
            GetTextPositionMetrics(position, nullptr, nullptr, nullptr, nullptr,
                                   &preferredCaretX);
            preferredCaretX += horizontalScrollOffset;
            desktop->SetMouseCapture(this);
            ++selectionTimerGeneration;
            PostNotification(this, TextSelectionTimer, selectionTimerGeneration, 0, TextSelectionTimerDelay);
        }

        wordSelectionMode = 0;
        UpdateScrollbars(1);
        break;
    }

    case TextPointerReleased:
        if (desktop->mouseCapture == this)
            desktop->SetMouseCapture(nullptr);
        wordSelectionMode = 0;
        UpdateScrollbars(1);
        break;

    case TextPointerDoubleClicked:
    {
        unsigned int end = position < textLength ? position : textLength;
        unsigned int start = end;
        while (start && !IsTextWordDelimiter(font, textBuffer[start]))
            --start;
        if (IsTextWordDelimiter(font, textBuffer[start]))
            ++start;
        while (end < textLength && !IsTextWordDelimiter(font, textBuffer[end]))
            ++end;

        if (start < end)
        {
            if (caretPosition < start || caretPosition > end)
            {
                SetCaretPosition(position, false, extend);
            }
            else if (HasFlags(TextSelectionEnabled))
            {
                SetCaretPosition(start, false, false);
                SetCaretPosition(end, true, true);
            }
        }

        wordSelectionAnchor = position;
        GetTextPositionMetrics(position, nullptr, nullptr, nullptr, nullptr,
                               &preferredCaretX);
        preferredCaretX += horizontalScrollOffset;
        desktop->SetMouseCapture(this);
        ++selectionTimerGeneration;
        PostNotification(this, TextSelectionTimer, selectionTimerGeneration, 0, TextSelectionTimerDelay);
        wordSelectionMode = 1;
        break;
    }
    }

    CUIControl::HandleInputMessage(message, argument);
}

int CUITextW::HandleEvent(void* event)
{
    WindowEvent* notification = static_cast<WindowEvent*>(event);
    switch (notification->notificationCode)
    {
    case TextCaretTimer:
        if (HasFlags(TextCaretEnabled) && desktop->focusedWindow == this)
        {
            if (notification->firstParameter == caretBlinkGeneration)
            {
                if (selectionStart < selectionEnd)
                    flags |= TextCaretBlinkVisible;
                else
                {
                    flags ^= TextCaretBlinkVisible;
                    Invalidate(&caretBounds, 1);
                }
            }
            PostNotification(reinterpret_cast<unsigned int>(this), TextCaretTimer, caretBlinkGeneration, 0,
                TextCaretInterval);
        }
        else
            caretBlinkTimerActive = 0;
        break;

    case TextScrollWheel:
    {
        int position = static_cast<int>(firstVisibleLine - notification->secondParameter);
        if (position < 0)
            position = 0;
        else
        {
            int last = static_cast<int>(lineCount - 1);
            if (position > last)
                position = last;
        }
        firstVisibleLine = position;
        UpdateScrollbars(true);
        break;
    }

    case TextResolveScrollbars:
    {
        CUIScroll* resolved = ResolveTextScrollbar(NotifyControl(horizontalScrollId, TextFindControl, 0, 0, -1));
        horizontalScrollBar = resolved;
        resolved = ResolveTextScrollbar(NotifyControl(verticalScrollId, TextFindControl, 0, 0, -1));
        verticalScrollBar = resolved;
        if (horizontalScrollBar)
            horizontalScrollBar->ModifyFlags(TextScrollbarModifyArgument, 0, 0);
        if (verticalScrollBar)
            verticalScrollBar->ModifyFlags(TextScrollbarModifyArgument, 0, 0);
        UpdateScrollbars(true);
        break;
    }

    case TextAdjustNumber:
        if (HasFlags(TextNumeric))
        {
            AdjustTextControlNumber(this, notification->firstParameter);
        }
        break;

    default:
        if (notification->notificationCode > TextScrollNotificationBegin &&
            notification->notificationCode <= TextScrollNotificationEnd)
        {
            if (static_cast<void*>(notification->source) == horizontalScrollBar)
                horizontalScrollOffset = static_cast<short>(notification->firstParameter);
            if (static_cast<void*>(notification->source) == verticalScrollBar)
                firstVisibleLine = static_cast<short>(notification->firstParameter);
            UpdateScrollbars(true);
        }
        break;
    }
    return CUIControl::HandleEvent(event);
}

void CUITextW::HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData)
{
    auto notify = [&](unsigned int notification, unsigned int argument = 0)
    {
        NotifyControl(targetId, notification, argument, 0, 0);
    };
    auto keyDown = [&](unsigned int virtualKey)
    {
        return desktop->inputDispatcher->IsKeyDown(virtualKey) != 0;
    };

    if (message == RequestCaretNotificationMessage)
    {
        auto acknowledged = reinterpret_cast<unsigned char*>(((key & 0xffff) << 16) | (keyData & 0xffff));
        if (acknowledged)
            *acknowledged = 1;
        pendingFocusNotification = 1;
        NotifyCaretPosition();
        return;
    }
    if (message == CancelCaretNotificationMessage)
    {
        pendingFocusNotification = 0;
        return;
    }

    if (message == KeyReleasedMessage && static_cast<unsigned short>(key) == VK_ESCAPE)
    {
        notify(CancelNotification);
    }
    else
    {
        if (message == FocusGainedMessage)
        {
            if (!caretBlinkTimerActive && HasFlags(CaretEnabled))
            {
                flags |= CaretVisible;
                UpdateCaretBounds();
                Invalidate(nullptr, 1);
                PostNotification(this, CaretTimerNotification,
                                 caretBlinkGeneration, 0, CaretBlinkDelay);
                caretBlinkTimerActive = 1;
                notify(FocusNotification);
            }
        }
        else if (message == FocusLostMessage)
        {
            if (HasFlags(SelectionEnabled))
            {
                SetCaretPosition(0, false, false);
                SetCaretPosition(0, true, true);
            }
            flags &= ~CaretVisible;
            Invalidate(nullptr, 1);
            notify(BlurNotification);
            if (pendingFocusNotification && desktop && desktop->owner)
                desktop->owner->SetProperty(BlurOwnerProperty, nullptr);
            pendingFocusNotification = 0;
            return;
        }

        if (static_cast<unsigned short>(key) == VK_TAB && keyDown(VK_CONTROL))
            return;

        if (message == CharacterMessage && HasFlags(TextEditFlags))
        {
            WideCharacterArgument input;
            input.value = keyData;
            unsigned short character = input.characters[0];
            if (character == UndoCharacter)
            {
                Undo();
            }
            else if (character == RedoCharacter)
            {
                Redo();
            }
            else if (((character == L'\t' || character >= L' ') && !HasFlags(NumericInput)) ||
                     (character >= L'0' && character <= L'9') || character == L'-')
            {
                if (character == L'\t' && (!HasFlags(AcceptTab) || keyDown(VK_CONTROL)))
                {
                    CUIControl::HandleKeyEvent(CharacterMessage, key, L'\t');
                    return;
                }
                key = keyData;
                if (characterFilter &&
                    ((characterFilter[0] == L'-') ==
                     (FindWideStringCharacter(characterFilter + 1, static_cast<unsigned short>(keyData)) != nullptr)))
                {
                    notify(RejectedCharacterNotification, key & 0xffff);
                    return;
                }
                unsigned int start = selectionStart;
                if (ReplaceTextRange(start, selectionEnd, input.characters, 1, 1))
                    return;
                unsigned int next = GetNextCaretPosition(start, false);
                SetCaretPosition(next, true, false);
                EnsureTextPositionVisible(caretPosition, true);
                return;
            }
        }
    }

    bool shift = HasFlags(SelectionEnabled) && keyDown(VK_SHIFT);
    bool control = HasFlags(SelectionEnabled) && keyDown(VK_CONTROL);

    if (message == KeyPressedMessage)
    {
        unsigned int virtualKey = key & 0xffff;
        switch (virtualKey)
        {
        case 0:
        case VK_RETURN:
            if (!HasFlags(kWindowInputModeMask) || !HasFlags(TextEditFlags) || keyDown(VK_CONTROL))
            {
                notify(ConfirmNotification);
            }
            else
            {
                WideCharacterArgument newline;
                newline.value = L'\n';
                if (!ReplaceTextRange(caretPosition, caretPosition, newline.characters, 1, 1))
                {
                    SetCaretPosition(caretPosition + 1, true, false);
                    EnsureTextPositionVisible(caretPosition, true);
                }
            }
            break;
        case VK_BACK:
            if (HasFlags(TextEditFlags))
            {
                if (selectionStart < selectionEnd)
                {
                    ReplaceTextRange(selectionStart, selectionEnd, nullptr, 0, 1);
                    SetCaretPosition(selectionStart, false, false);
                }
                else if (caretPosition)
                {
                    ReplaceTextRange(caretPosition - 1, caretPosition, nullptr, 0, 1);
                    SetCaretPosition(caretPosition - 1, false, false);
                }
                EnsureTextPositionVisible(caretPosition, true);
            }
            break;
        case VK_LEFT:
            undoMode = 1;
            if (!shift && selectionStart < selectionEnd)
                SetCaretPosition(selectionStart, false, false);
            else
                SetCaretPosition(GetPreviousCaretPosition(caretPosition, control), false, shift);
            EnsureTextPositionVisible(caretPosition, true);
            Invalidate(nullptr, 1);
            break;
        case VK_RIGHT:
            undoMode = 1;
            if (!shift && selectionStart < selectionEnd)
                SetCaretPosition(selectionEnd, false, false);
            else
                SetCaretPosition(GetNextCaretPosition(caretPosition, control), false, shift);
            EnsureTextPositionVisible(caretPosition, true);
            Invalidate(nullptr, 1);
            break;
        case VK_DELETE:
            if (!shift && HasFlags(TextEditFlags))
            {
                if (selectionStart < selectionEnd)
                {
                    ReplaceTextRange(selectionStart, selectionEnd, nullptr, 0, 1);
                    SetCaretPosition(selectionStart, false, false);
                }
                else if (caretPosition < textLength)
                {
                    ReplaceTextRange(caretPosition, caretPosition + 1, nullptr, 0, 1);
                    SetCaretPosition(caretPosition, false, false);
                }
                EnsureTextPositionVisible(caretPosition, true);
            }
            break;
        case VK_PRIOR:
        case VK_NEXT:
        case VK_END:
        case VK_HOME:
        case VK_UP:
        case VK_DOWN:
        {
            if ((!HasFlags(kWindowInputModeMask) || !HasFlags(TextEditFlags)) &&
                static_cast<unsigned short>(key) == VK_UP)
                notify(UpNotification);
            if ((!HasFlags(kWindowInputModeMask) || !HasFlags(TextEditFlags)) &&
                static_cast<unsigned short>(key) == VK_DOWN)
                notify(DownNotification);

            int line = 0;
            GetTextPositionMetrics(caretPosition, nullptr, &line, nullptr, nullptr, nullptr);
            unsigned int savedX = preferredCaretX;
            Point16 point;
            point.x = static_cast<short>(savedX - horizontalScrollOffset);
            point.y = static_cast<short>((static_cast<unsigned int>(static_cast<unsigned short>(line)) -
                                         static_cast<unsigned short>(firstVisibleLine)) *
                                        static_cast<unsigned short>(lineHeight));
            bool preserveX = true;
            bool mapPoint = true;
            bool refresh = true;
            switch (virtualKey)
            {
            case VK_PRIOR:
            {
                unsigned int pageLines =
                    static_cast<unsigned int>(static_cast<short>(bounds[3] - bounds[1] + 1)) / lineHeight;
                if (firstVisibleLine < pageLines)
                {
                    firstVisibleLine = 0;
                    point.y = 0;
                }
                else
                {
                    firstVisibleLine -=
                        static_cast<unsigned int>(static_cast<short>(bounds[3] - bounds[1] + 1)) / lineHeight;
                }
                break;
            }
            case VK_NEXT:
                firstVisibleLine +=
                    static_cast<unsigned int>(static_cast<short>(bounds[3] - bounds[1] + 1)) / lineHeight;
                break;
            case VK_END:
                if (keyDown(VK_CONTROL))
                {
                    SetCaretPosition(textLength, false, shift);
                    point.x = static_cast<short>(preferredCaretX);
                    mapPoint = false;
                }
                else
                {
                    point.x = LineEndHitTestX;
                    preserveX = false;
                }
                break;
            case VK_HOME:
                if (keyDown(VK_CONTROL))
                {
                    SetCaretPosition(0, false, shift);
                    EnsureTextPositionVisible(caretPosition, true);
                    mapPoint = false;
                    refresh = false;
                }
                else
                {
                    point.x = LineStartHitTestX;
                    preserveX = false;
                }
                break;
            case VK_UP:
                if (!line)
                {
                    mapPoint = false;
                    refresh = false;
                }
                else
                {
                    point.y = static_cast<short>(point.y - static_cast<unsigned short>(lineHeight));
                }
                break;
            case VK_DOWN:
                if (static_cast<unsigned int>(line) + 1 >= lineCount)
                {
                    mapPoint = false;
                    refresh = false;
                }
                else
                {
                    point.y = static_cast<short>(point.y + static_cast<unsigned short>(lineHeight));
                }
                break;
            }
            if (mapPoint)
            {
                if (firstVisibleLine > lineCount)
                    firstVisibleLine = lineCount - 1;
                unsigned int position = GetTextIndexAtPoint(&point, nullptr);
                SetCaretPosition(position, false, shift);
                if (preserveX)
                    preferredCaretX = savedX;
            }
            if (refresh)
                EnsureTextPositionVisible(caretPosition, true);
            break;
        }
        }
    }
    else if (message == KeyReleasedMessage && static_cast<unsigned short>(key) == VK_TAB && HasFlags(AcceptTab))
    {
        return;
    }
    CUIControl::HandleKeyEvent(message, key, keyData);
}

void CUITextW::SetBounds(const void* bounds, int redraw, int moveChildren)
{
    CWindow::SetBounds(bounds, redraw, moveChildren);
    UpdateCaretBounds();
}

void CUITextW::ExtendMouseSelection(unsigned int position)
{
    if (!wordSelectionMode)
    {
        SetCaretPosition(position, false, true);
        return;
    }
    unsigned int scratch = textLength;
    unsigned int anchorRight = stl::min(wordSelectionAnchor, textLength);
    unsigned int anchorLeft = anchorRight;
    while (anchorLeft && !IsWordSeparator(font, textBuffer, anchorLeft, scratch))
        --anchorLeft;
    if (IsWordSeparator(font, textBuffer, anchorLeft, scratch))
        ++anchorLeft;
    while (anchorRight < textLength && !IsWordSeparator(font, textBuffer, anchorRight, scratch))
    {
        scratch = textLength;
        ++anchorRight;
    }
    scratch = textLength;
    unsigned int targetRight = stl::min(position, textLength);
    unsigned int targetLeft = targetRight;
    while (targetLeft && !IsWordSeparator(font, textBuffer, targetLeft, scratch))
        --targetLeft;
    if (IsWordSeparator(font, textBuffer, targetLeft, scratch))
        ++targetLeft;
    while (targetRight < textLength && !IsWordSeparator(font, textBuffer, targetRight, scratch))
    {
        scratch = textLength;
        ++targetRight;
    }
    if (position > wordSelectionAnchor)
    {
        if (anchorLeft != selectionStart || caretPosition != selectionEnd)
            SetCaretPosition(anchorLeft, false, false);
        SetCaretPosition(targetRight, false, true);
    }
    else
    {
        if (anchorRight != selectionEnd || caretPosition != selectionStart)
            SetCaretPosition(anchorRight, false, false);
        SetCaretPosition(targetLeft, false, true);
    }
}

const char* CUITextW::Undo()
{
    if (!HasFlags(TextUndoEnabled) || redoRecord == undoBuffer)
        return static_cast<const char*>(kUndoUnavailableReturnPointer);

    StoredTextUndoRecord* record = TextUndoRecordAt(currentUndoRecord);
    unsigned int oldLength = record->header.length;
    unsigned int replacedLength = record->header.rangeEnd - record->header.rangeStart;
    unsigned short* savedText = new unsigned short[replacedLength + 1];
    stl::copy(textBuffer + record->header.rangeStart, textBuffer + record->header.rangeEnd, savedText);
    ReplaceTextRangeAndReflow(record->header.rangeStart, record->header.rangeEnd, record->savedText, record->header.length);

    bool redoWasEmpty = redoRecord == undoBufferEnd;
    if (!ResizeUndoRecord(&TextUndoRecordAt(currentUndoRecord)->header, replacedLength))
    {
        SetCaretPosition(TextUndoRecordAt(currentUndoRecord)->header.rangeStart, false, false);
        unsigned char* previousRecord = PreviousTextUndoRecord(currentUndoRecord);
        currentUndoRecord = previousRecord ? previousRecord : undoBuffer;
        undoBufferEnd = currentUndoRecord;
        redoRecord = currentUndoRecord;
    }
    else
    {
        unsigned char* recordStorage = currentUndoRecord;
        record = TextUndoRecordAt(recordStorage);
        unsigned char* previousRecord = PreviousTextUndoRecord(recordStorage);
        currentUndoRecord = previousRecord ? previousRecord : undoBuffer;
        record->header.previousDistance = !redoWasEmpty && redoRecord ? redoRecord - recordStorage : 0;
        redoRecord = recordStorage;
        record->header.rangeEnd = record->header.rangeStart + oldLength;
        record->header.length = replacedLength;
        stl::copy(savedText, savedText + replacedLength, record->savedText);
        SetCaretPosition(record->header.rangeEnd, false, false);
        delete[] savedText;
    }

    undoMode = 1;
    EnsureTextPositionVisible(caretPosition, true);
    return nullptr;
}

const char* CUITextW::Redo()
{
    if (!HasFlags(TextUndoEnabled) || redoRecord == undoBufferEnd)
        return kTextEditReturnToken;

    StoredTextUndoRecord* record = TextUndoRecordAt(redoRecord);
    unsigned int replacedLength = record->header.rangeEnd - record->header.rangeStart;
    unsigned int oldLength = record->header.length;
    unsigned short* savedText = new unsigned short[replacedLength + 1];
    stl::copy(textBuffer + record->header.rangeStart, textBuffer + record->header.rangeEnd, savedText);
    ReplaceTextRangeAndReflow(record->header.rangeStart, record->header.rangeEnd, record->savedText, record->header.length);

    if (ResizeUndoRecord(&TextUndoRecordAt(redoRecord)->header, replacedLength))
    {
        unsigned char* recordStorage = redoRecord;
        record = TextUndoRecordAt(recordStorage);
        unsigned char* previousRecord = PreviousTextUndoRecord(recordStorage);
        redoRecord = previousRecord ? previousRecord : undoBufferEnd;
        record->header.previousDistance = redoRecord != undoBuffer && currentUndoRecord
            ? currentUndoRecord - recordStorage : 0;
        currentUndoRecord = recordStorage;
        record->header.rangeEnd = record->header.rangeStart + oldLength;
        record->header.length = replacedLength;
        stl::copy(savedText, savedText + replacedLength, record->savedText);
        SetCaretPosition(record->header.rangeEnd, false, false);
        EnsureTextPositionVisible(caretPosition, true);
        undoMode = 1;
        delete[] savedText;
        return nullptr;
    }

    unsigned int start = TextUndoRecordAt(redoRecord)->header.rangeStart;
    ReplaceTextRangeAndReflow(start, start + oldLength, savedText, TextUndoRecordAt(currentUndoRecord)->header.length);
    delete[] savedText;
    return kTextEditReturnToken;
}

__declspec(noinline) UndoRecord* CUITextW::ResizeUndoRecord(UndoRecord* record, int newLength)
{
    unsigned char* recordBytes = reinterpret_cast<unsigned char*>(record);
    int difference = static_cast<int>(static_cast<unsigned int>(newLength) -
                                      static_cast<unsigned int>(record->length));
    if (difference > 0)
    {
        if (!EnsureUndoBufferSpace(static_cast<unsigned int>(difference) * sizeof(unsigned short)))
            return nullptr;
        recordBytes -= undoCompactionBytes;
        record = reinterpret_cast<UndoRecord*>(recordBytes);
    }

    int changedBytes = static_cast<int>(static_cast<unsigned int>(difference) * sizeof(unsigned short));
    if (difference != 0)
    {
        unsigned char* following = recordBytes + sizeof(UndoRecord) +
                                   static_cast<unsigned int>(record->length) * sizeof(unsigned short);
        memmove(following + changedBytes, following, undoBufferEnd - following);
    }

    record->length = newLength;
    if (recordBytes >= redoRecord && record->previousDistance != 0 &&
        recordBytes + record->previousDistance != nullptr)
        record->previousDistance += changedBytes;
    if (recordBytes < currentUndoRecord)
        currentUndoRecord += changedBytes;
    if (recordBytes < redoRecord)
        redoRecord += changedBytes;
    undoBufferEnd += changedBytes;
    return record;
}

__declspec(noinline) int CUITextW::EnsureUndoBufferSpace(unsigned int requestedBytes)
{
    unsigned int available = undoBufferSize - (undoBufferEnd - undoBuffer);
    undoCompactionBytes = 0;
    if (available >= requestedBytes)
        return true;
    if (undoBufferSize < requestedBytes || redoRecord == currentUndoRecord)
        return false;

    unsigned char* threshold = undoBuffer + requestedBytes - available;
    for (unsigned char* record = currentUndoRecord;;)
    {
        UndoRecordHeader header = ReadUndoHeader(record);
        if (header.previousDistance == 0)
            return false;
        unsigned char* previous = record + header.previousDistance;
        if (!previous)
            return false;
        if (previous < threshold)
        {
            undoCompactionBytes = record - undoBuffer;
            memmove(undoBuffer, record, undoBufferEnd - record);
            currentUndoRecord -= undoCompactionBytes;
            redoRecord -= undoCompactionBytes;
            undoBufferEnd -= undoCompactionBytes;
            header = ReadUndoHeader(undoBuffer);
            header.previousDistance = 0;
            WriteUndoHeader(undoBuffer, header);
            return true;
        }
        record = previous;
    }
}

__declspec(noinline) const char* CUITextW::BeginUndoRecord()
{
    if ((HasFlags(RecordUndo) &&
         (ReadUndoHeader(currentUndoRecord).length != 0 ||
          ReadUndoHeader(currentUndoRecord).rangeStart != ReadUndoHeader(currentUndoRecord).rangeEnd)) ||
        undoBuffer == undoBufferEnd)
    {
        unsigned char* position = undoBuffer;
        if (redoRecord != position)
            position = UndoRecordEnd(currentUndoRecord, ReadUndoHeader(currentUndoRecord).length);
        undoBufferEnd = position;
        redoRecord = position;
        if (!EnsureUndoBufferSpace(sizeof(UndoRecordHeader)))
            return g_undoRecordError;

        unsigned char* record = currentUndoRecord;
        int previousDistance = 0;
        if (redoRecord != undoBuffer)
        {
            record = UndoRecordEnd(currentUndoRecord, ReadUndoHeader(currentUndoRecord).length);
            if (currentUndoRecord)
                previousDistance = currentUndoRecord - record;
        }
        UndoRecordHeader header = {previousDistance, 0, 0, 0};
        WriteUndoHeader(record, header);
        currentUndoRecord = record;
        undoBufferEnd = record + sizeof(UndoRecordHeader);
        redoRecord = undoBufferEnd;
    }
    return nullptr;
}

__declspec(noinline) const char* CUITextW::ReplaceAllTextAndResetView(const void* replacementText, unsigned int options)
{
    SetCaretPosition(0, false, false);
    const char* error = ReplaceTextRange(0, textLength, static_cast<const unsigned short*>(replacementText),
                                        ~0u, options);
    undoBufferEnd = undoBuffer;
    redoRecord = undoBuffer;
    currentUndoRecord = undoBuffer;
    SetCaretPosition(0, false, false);
    EnsureTextPositionVisible(0, true);
    return error;
}

__declspec(noinline) void CUITextW::SelectAll()
{
    SetCaretPosition(0, false, false);
    SetCaretPosition(textLength, true, true);
}

__declspec(noinline) void CUITextW::SetCaretPosition(unsigned int position, unsigned int invalidate,
                                                   unsigned int extendSelection)
{
    if (!HasFlags(kEditableTextFlag))
        return;
    if (position > textLength)
        position = textLength - 1;
    if (extendSelection)
    {
        if (caretPosition == selectionStart)
        {
            selectionStart = position;
            NotifyControl(targetId, kSelectionChangedNotification, 0, 0, 0);
        }
        else if (caretPosition == selectionEnd)
        {
            selectionEnd = position;
            NotifyControl(targetId, kSelectionChangedNotification, 0, 0, 0);
        }
        if (selectionEnd < selectionStart)
        {
            stl::swap(selectionStart, selectionEnd);
            NotifyControl(targetId, kSelectionChangedNotification, 0, 0, 0);
        }
    }
    else
    {
        selectionEnd = position;
        selectionStart = position;
        NotifyControl(targetId, kSelectionChangedNotification, 0, 0, 0);
    }
    ++caretBlinkGeneration;
    caretPosition = position;
    flags |= kCaretVisibleFlag;
    UpdateCaretBounds();
    preferredCaretX = caretBounds.left - bounds[0] + horizontalScrollOffset;
    NotifyControl(targetId, kCaretMovedNotification, 0, 0, 0);
    if (invalidate)
        Invalidate(nullptr, 1);
}

__declspec(noinline) void CUITextW::UpdateCaretBounds()
{
    caretBounds.left = bounds[0];
    caretBounds.top = bounds[1];
    caretBounds.right = static_cast<short>(bounds[0] - 1);
    caretBounds.bottom = static_cast<short>(bounds[1] - 1);
    if (!HasFlags(EditableText) || !textBuffer)
        return;
    if (desktop->GetFocus() != this)
        return;
    Rect16 previous = caretBounds;
    int row = 0;
    int edge = 0;
    GetTextPositionMetrics(caretPosition, nullptr, &row, nullptr, nullptr, &edge);
    int y = (row - firstVisibleLine) * lineHeight;
    if (y >= 0 && y < static_cast<short>(bounds[3] - bounds[1] + 1))
    {
        short height = static_cast<short>(lineHeight);
        short width = static_cast<short>(static_cast<long long>(caretWidthScale));
        caretBounds.top = static_cast<short>(y + bounds[1]);
        caretBounds.left = static_cast<short>(bounds[0] - static_cast<short>(horizontalScrollOffset) + edge);
        caretBounds.right = static_cast<short>(caretBounds.left + (width >> 3));
        caretBounds.bottom = static_cast<short>(caretBounds.top + height - 1);
    }
    if (previous.left != caretBounds.left || previous.top != caretBounds.top ||
        previous.right != caretBounds.right || previous.bottom != caretBounds.bottom)
        NotifyCaretPosition();
}

__declspec(noinline) int CUITextW::GetPreviousCaretPosition(unsigned int position, int byWord)
{
    if (position >= textLength)
        position = textLength;
    if (position == 0)
        return 0;
    if (!byWord)
        return position - 1;

    int classification[2];
    const unsigned short* cursor = textBuffer + position - 1;
    for (; cursor >= textBuffer; --cursor)
    {
        unsigned short character = *cursor;
        if (character == '\n' || !font)
            break;
        if (character > ' ' && character != 0x3000)
        {
            font->LayoutText(&character, 1, nullptr, nullptr, nullptr, nullptr, classification, 2);
            if (classification[0] != SeparatorClass)
                break;
        }
        if (cursor == textBuffer)
            return 0;
    }
    if (cursor >= textBuffer && *cursor == '\n')
        return cursor - textBuffer;
    for (; cursor >= textBuffer; --cursor)
    {
        unsigned short character = *cursor;
        if (character == '\n')
            break;
        if (font)
        {
            if (character <= ' ' || character == 0x3000)
                break;
            font->LayoutText(&character, 1, nullptr, nullptr, nullptr, nullptr, classification, 2);
            if (classification[0] == SeparatorClass)
                break;
        }
        if (cursor == textBuffer)
            return 0;
    }
    return cursor - textBuffer + 1;
}

__declspec(noinline) unsigned int CUITextW::GetNextCaretPosition(unsigned int position, int byWord)
{
    unsigned int cursor = position + 1;
    if (cursor >= textLength)
        return textLength;
    if (!byWord)
        return cursor;
    int classification[2];
    if (textBuffer[position] != '\n')
    {
        cursor = position;
        for (; cursor < textLength; ++cursor)
        {
            unsigned short character = textBuffer[cursor];
            if (character == '\n')
                break;
            if (font)
            {
                if (character <= ' ' || character == 0x3000)
                    break;
                font->LayoutText(&character, 1, nullptr, nullptr, nullptr, nullptr, classification, 2);
                if (classification[0] == SeparatorClass)
                    break;
            }
        }
    }
    for (; cursor < textLength; ++cursor)
    {
        unsigned short character = textBuffer[cursor];
        if (character == '\n' || !font)
            break;
        if (character > ' ' && character != 0x3000)
        {
            font->LayoutText(&character, 1, nullptr, nullptr, nullptr, nullptr, classification, 2);
            if (classification[0] != SeparatorClass)
                break;
        }
    }
    return cursor;
}

__declspec(noinline) int CUITextW::GetTextPositionMetrics(unsigned int index, int* xOut, int* lineOut, int* columnOut,
                                     int* glyphRightOut, int* edgeOut)
{
    struct LayoutWorkspace
    {
        float glyphBounds[4];
        unsigned short characters[LayoutCapacity];
        unsigned int edges[LayoutCapacity];
        unsigned int positions[LayoutCapacity];
        int indices[LayoutCapacity];
    } work;
    if (index > textLength)
        index = textLength;
    unsigned int nextLine = 1;
    for (; nextLine < lineCount && lineStarts[nextLine] <= index; ++nextLine)
    {
    }
    unsigned int start = lineStarts && nextLine - 1 < lineCount ? lineStarts[nextLine - 1] : textLength;
    unsigned int end = lineStarts && nextLine < lineCount ? lineStarts[nextLine] : textLength;
    unsigned short* lineText = textBuffer + start;
    int length = (textBuffer + end) - lineText;
    start = lineText - textBuffer;
    LayoutText(textBuffer + start, length, work.characters, work.indices, work.positions, work.edges, 0, LayoutCapacity);
    unsigned int alignment = 0;
    if (HasFlags(CenteredText))
        alignment = (textWidth - work.positions[length]) >> 1;
    else if (HasFlags(RightAlignedText))
        alignment = textWidth - work.positions[length];
    unsigned int column = index - start;
    int x = work.positions[column] + alignment;
    if (xOut)
        *xOut = x;
    if (columnOut)
        *columnOut = column;
    if (lineOut)
    {
        unsigned int line = 1;
        for (; line < lineCount && lineStarts[line] <= start; ++line)
        {
        }
        *lineOut = line - 1;
    }
    if (glyphRightOut)
    {
        *glyphRightOut = x;
        if (font && index < textLength && textBuffer[index] != '\n')
        {
            font->CopyResolvedRecordBounds(work.glyphBounds, textBuffer[index]);
            *glyphRightOut += static_cast<int>(work.glyphBounds[2] - work.glyphBounds[0] + kUnitFloat);
        }
    }
    if (edgeOut)
        *edgeOut = work.edges[column] + alignment;
    return 0;
}

void CUITextW::EnsureTextPositionVisible(unsigned int position, unsigned int update)
{
    if (static_cast<short>(bounds[2] - bounds[0] + 1) > 0)
    {
        int left = 0;
        int glyphRight = 0;
        int line = 0;
        GetTextPositionMetrics(position, nullptr, &line, nullptr, &glyphRight, &left);

        unsigned int right = glyphRight;
        unsigned int requiredRight = static_cast<unsigned int>(
            static_cast<short>(caretBounds.right - caretBounds.left + 1)) + left;
        if (right < requiredRight)
            right = requiredRight;

        unsigned int visibleRowsMinusOne = static_cast<unsigned int>(
            static_cast<short>(bounds[3] - bounds[1] + 1)) / lineHeight - 1;
        unsigned int row = line;
        if (row < firstVisibleLine)
            firstVisibleLine = row;
        else if (row > firstVisibleLine + visibleRowsMinusOne)
            firstVisibleLine = row - visibleRowsMinusOne;

        if (left < static_cast<int>(horizontalScrollOffset))
        {
            horizontalScrollOffset = left;
            UpdateScrollbars(update);
            return;
        }

        int width = static_cast<short>(bounds[2] - bounds[0] + 1);
        if (static_cast<int>(right) > static_cast<int>(width + horizontalScrollOffset))
        {
            int newScroll = right - static_cast<unsigned int>(width);
            horizontalScrollOffset = newScroll > 0 ? newScroll : 0;
        }
    }

    UpdateScrollbars(update);
}

void CUITextW::UpdateScrollbars(int update)
{
    unsigned int previousFirstLine = firstVisibleLine;
    int horizontalPosition = static_cast<int>(horizontalScrollOffset);
    if (horizontalPosition <= 0)
        horizontalPosition = 0;

    if (horizontalScrollBar)
    {
        int minimum = 0;
        int maximum;
        if (HasFlags(HorizontalPageRange))
        {
            int width = static_cast<short>(bounds[2] - bounds[0] + 1);
            maximum = maximumLineWidth - static_cast<unsigned int>(width);
        }
        else if (HasFlags(CenteredText))
        {
            maximum = textWidth;
            minimum = 0u - textWidth;
        }
        else if (HasFlags(RightAlignedText))
        {
            maximum = textWidth;
        }
        else
        {
            maximum = maximumLineWidth;
        }
        horizontalScrollBar->SetRange(minimum, maximum, HorizontalScrollStep, 1, update);
    }
    if (horizontalScrollBar)
        horizontalScrollBar->SetValue(horizontalPosition, update);

    unsigned int pageSize = static_cast<unsigned int>(
        static_cast<short>(bounds[3] - bounds[1] + 1)) / lineHeight;
    if (pageSize == 0)
        pageSize = 1;

    int maximum = lineCount;
    if (verticalScrollBar)
    {
        maximum = HasFlags(VerticalPageRange) ? lineCount - pageSize : lineCount - 1;
        verticalScrollBar->SetRange(0, maximum, pageSize, 1, update);
    }
    if (verticalScrollBar)
        verticalScrollBar->SetValue(firstVisibleLine, update);
    if (previousFirstLine != firstVisibleLine)
        NotifyControl(targetId, ScrollPositionChanged, 0, 0, 0);
    if (update)
        Invalidate(nullptr, 1);
    UpdateCaretBounds();
}

// Compiler gap: not proven equal to the original (different: 171 of 172 trials agree. First difference: return value: original 0x44709a, rebuilt 0x61c4000a). The game runs the original machine code for this function.
unsigned int CUITextW::MeasureMaximumLineWidth()
{
    LineLayout layout;
    unsigned int widest = 0;
    unsigned int lineEnd = 0;
    for (unsigned int lineStart = 0; lineStart < textLength; lineStart = lineEnd)
    {
        do
        {
            ++lineEnd;
        } while (lineEnd < textLength && textBuffer[lineEnd - 1] != '\n');

        unsigned int lineLength = stl::min(lineEnd - lineStart, kLineLayoutCapacity - 1);
        LayoutText(textBuffer + lineStart, lineLength, layout.characters, nullptr, layout.positions, nullptr, nullptr,
                   kLineLayoutCapacity);
        widest = stl::max(widest, layout.positions[lineLength]);
    }
    maximumLineWidth = widest;
    return widest;
}

int CUITextW::GetTextIndexAtPoint(const Point16* point, int* rowOut)
{
    unsigned short characters[TextLayoutCapacity];
    unsigned int positions[TextLayoutCapacity];
    int indices[TextLayoutCapacity];
    int row = point->y / static_cast<int>(lineHeight);
    if (static_cast<int>(firstVisibleLine) < -row)
    {
        if (rowOut)
            *rowOut = 0;
        return 0;
    }
    if (static_cast<int>(firstVisibleLine + row) >= static_cast<int>(lineCount))
    {
        if (rowOut)
            *rowOut = lineCount - 1;
        return textLength;
    }
    if (rowOut)
        *rowOut = row;

    unsigned int absoluteRow = row + firstVisibleLine;
    unsigned int first = lineStarts && absoluteRow < lineCount ? lineStarts[absoluteRow] : textLength;
    ++absoluteRow;
    unsigned int last = lineStarts && absoluteRow < lineCount ? lineStarts[absoluteRow] : textLength;
    unsigned int count = stl::min(last - first, TextLayoutCapacity - 1);
    LayoutText(textBuffer + first, count, characters, indices, nullptr, positions, 0, TextLayoutCapacity);
    int origin = 0u - horizontalScrollOffset;
    if (HasFlags(CenteredText))
        origin += (textWidth - positions[count]) >> 1;
    else if (HasFlags(RightAlignedText))
        origin += textWidth - positions[count];

    unsigned int selected = 0;
    for (; selected < count; ++selected)
    {
        int x = point->x;
        if (static_cast<int>(positions[selected] + origin) > x)
        {
            if (selected != 0 &&
                static_cast<int>(x - positions[selected - 1] - origin) <
                    static_cast<int>(origin - x + positions[selected]))
                --selected;
            return first + indices[selected];
        }
    }
    if (selected != 0 && first + count < textLength)
        --selected;
    return first + indices[selected];
}

unsigned int CUITextW::GetRowCount()
{
    return lineCount;
}

void CUITextW::LayoutText(unsigned short* text, int count, unsigned short* characters, int* indices,
                         unsigned int* positions, unsigned int* indexedPositions, int* characterClasses, int layoutOption)
{
    if (!font || !characters || (!indices && indexedPositions))
        return;
    if (count == -1)
        count = GetWideStringLength(reinterpret_cast<const short*>(text));
    font->LayoutText(text, count, characters, reinterpret_cast<unsigned int*>(indices), positions, indexedPositions,
                     characterClasses, layoutOption);
    if (!positions && !indexedPositions)
        return;

    unsigned int displacement = 0;
    unsigned int characterIndex = 0;
    for (; characters[characterIndex]; ++characterIndex)
    {
        if (positions)
            positions[characterIndex] += displacement;
        if (characters[characterIndex] != '\t')
            continue;
        displacement += tabWidth;
        if (indexedPositions && characterIndex + 1 <= static_cast<unsigned int>(count))
        {
            for (unsigned int index = characterIndex + 1; index <= static_cast<unsigned int>(count); ++index)
            {
                unsigned int& position = indexedPositions[indices[index]];
                if (position < MaximumUnmarkedPosition)
                    position += tabWidth + PositionVisited;
            }
            for (unsigned int index = characterIndex + 1; index <= static_cast<unsigned int>(count); ++index)
            {
                unsigned int& position = indexedPositions[indices[index]];
                if (position > MaximumUnmarkedPosition)
                    position += PositionVisited;
            }
        }
    }
    if (positions)
        positions[characterIndex] += displacement;
}

const char* CUITextW::CopyTextRange(unsigned short* destination, unsigned int capacity,
                                 unsigned int start, unsigned int end)
{
    end = stl::min(end, textLength);
    unsigned int written = 0;
    for (unsigned int index = start; index < end && written < capacity; ++index)
    {
        unsigned short character = textBuffer[index];
        if (character == '\n')
        {
            destination[written++] = '\r';
            if (written < capacity)
                destination[written++] = character;
        }
        else
        {
            destination[written++] = character;
        }
    }
    if (written < capacity)
    {
        destination[written] = 0;
        return nullptr;
    }
    if (capacity)
        destination[capacity - 1] = 0;
    return g_pathTooLongError;
}

const char* CUITextW::CopyTextBytes(unsigned char* destination, unsigned int capacity)
{
    if (capacity <= textLength)
        return g_textConversionError;
    for (unsigned int index = 0; index <= textLength; ++index)
        destination[index] = static_cast<unsigned char>(textBuffer[index]);
    return nullptr;
}

const char* CUITextW::CopyText(char* destination, unsigned int capacity)
{
    WideTextCopy copy(textBuffer);
    int converted = EncodeUcs2ToUtf8(reinterpret_cast<unsigned char*>(destination), capacity,
                                   copy.characters, textLength + 1);
    return converted ? nullptr : g_textConversionError;
}

const char* CUITextW::CutSelection(unsigned short* destination, unsigned int capacity)
{
    if (selectionStart >= selectionEnd)
        return nullptr;
    const char* error = CopyTextRange(destination, capacity, selectionStart, selectionEnd);
    if (error)
        return error;
    unsigned int start = selectionStart;
    error = ReplaceTextRange(start, selectionEnd, nullptr, 0, 0);
    if (!error)
        SetCaretPosition(start, true, false);
    return error;
}

const char* CUITextW::CopySelection(unsigned short* destination, unsigned int capacity)
{
    if (selectionStart < selectionEnd)
        return CopyTextRange(destination, capacity, selectionStart, selectionEnd);
    return nullptr;
}

const char* CUITextW::InsertText(unsigned short* text)
{
    unsigned int position = selectionStart;
    unsigned int end = selectionEnd;
    unsigned int previousLength;
    const char* error;
    if (position < end)
    {
        previousLength = position - end + textLength;
        error = ReplaceTextRange(position, end, text, -1, 1);
    }
    else
    {
        position = caretPosition;
        previousLength = textLength;
        error = ReplaceTextRange(position, position, text, -1, 1);
    }
    position += textLength - previousLength;
    if (!error)
    {
        SetCaretPosition(position, true, false);
        EnsureTextPositionVisible(position, true);
    }
    return error;
}

const char* CUITextW::SetText(const unsigned char* text, unsigned int option)
{
    unsigned int length = CountUtf8Characters(text);
    if (length > textLimit)
        return g_textConversionError;
    if (textLength == 0 && length == 0)
        return nullptr;

    if (conversionBufferCapacity <= length)
    {
        CPtrPool* pool = GetMemoryPool();
        unsigned int capacity = length + kConversionBufferGrowth;
        unsigned short* buffer = static_cast<unsigned short*>(
            pool->Reallocate(conversionBuffer, capacity * sizeof(unsigned short)));
        if (!buffer)
            return g_textAllocationError;
        conversionBuffer = buffer;
        conversionBufferCapacity = capacity;
    }

    DecodeUtf8ToUcs2(conversionBuffer, textLimit, text, length);
    ReplaceTextRange(0, textLength, conversionBuffer, length, 0);
    undoBufferEnd = undoBuffer;
    redoRecord = undoBuffer;
    currentUndoRecord = undoBuffer;
    SetCaretPosition(0, false, false);
    EnsureTextPositionVisible(0, option);
    return nullptr;
}

void CUITextW::SetCaretRowColumn(unsigned int row, unsigned int column,
                               unsigned int selectionOption, unsigned int caretUpdateOption)
{
    unsigned int start = lineStarts && row < lineCount ? lineStarts[row] : textLength;
    unsigned int nextRow = row + 1;
    unsigned int end = lineStarts && nextRow < lineCount ? lineStarts[nextRow] : textLength;
    const unsigned short* rowBegin = textBuffer + start;
    const unsigned short* rowEnd = textBuffer + end;
    unsigned int length = static_cast<unsigned int>(rowEnd - rowBegin);
    unsigned int position = length < column ? static_cast<unsigned int>(rowEnd - textBuffer)
        : static_cast<unsigned int>(rowBegin - textBuffer) + column;
    SetCaretPosition(position, selectionOption, caretUpdateOption);
    EnsureTextPositionVisible(caretPosition, 1);
}

void CUITextW::UpdateOptionalTextSettings(const unsigned int* firstSetting,
                                        const unsigned int* secondSetting, const unsigned int* thirdSetting)
{
    if (firstSetting)
        textColor = *firstSetting;
    if (secondSetting)
        selectedTextColor = *secondSetting;
    if (thirdSetting)
        selectionBackgroundColor = *thirdSetting;
    flags |= RedrawRequired;
}

int InstallFallbackEditCharacterSet(CUITextW* editor)
{
    if (editor->characterFilter)
        return 0;
    editor->characterFilter = reinterpret_cast<unsigned short*>(const_cast<wchar_t*>(kFallbackEditCharacterSequence));
    return 1;
}

int CUITextW::ClampNumericValue()
{
    if (!HasFlags(NumericTextFlag))
        return -1;

    char buffer[128];
    CopyText(buffer, sizeof(buffer));
    int value = atol(buffer);
    if (value < minNumber)
        value = minNumber;
    else if (value > maxNumber)
        value = maxNumber;

    _ltoa(value, buffer, 10);
    SetText(reinterpret_cast<const unsigned char*>(buffer), 1);
    return value;
}

void CUITextW::NotifyCaretPosition()
{
    if (!pendingFocusNotification || !desktop || !desktop->owner)
        return;

    Point16 position;
    position.x = caretBounds.left;
    position.y = caretBounds.top;
    if (position.x >= bounds[2])
    {
        position.x = bounds[0];
        position.y = static_cast<short>(caretBounds.bottom + 1);
    }

    CaretPositionMessage message = {bounds, &position};
    desktop->owner->SetProperty(CaretPositionProperty, &message);
}

IndexedTextControl::IndexedTextControl(int argument, int option, unsigned int style, int initialIndex)
    : CUITextW(argument, option, style, 0, 0),
      allowedPlayerMask(UnrestrictedPlayerMask),
      entryIndex(initialIndex),
      requiredSelectionFlags(~0u)
{
}

int IndexedTextControl::HitTest(const void* point)
{
    if (!g_userInput)
        return 0;

    const ScriptClassDefinition* display = g_userInput->GetSelectionDisplayClass();
    if (!display || !HasRequiredFlags(*display, requiredSelectionFlags))
        return 0;

    unsigned int playerMask =
        entryIndex == kNoEntryIndex ? allowedPlayerMask : display->resourceStorage[entryIndex].playerMask;
    const CVXScriptObj* selected = g_userInput->GetFirstSelectedObject();
    if (!IsPlayerPermitted(selected, playerMask))
    {
        if (!selected || !(selected->dwFlags & kBuildingObjectFlag))
            return 0;
        if (CanSettlementBeCaptured(*static_cast<const CVXBuilding*>(selected)))
            return 0;
    }

    return CWindow::HitTest(point);
}

// Compiler gap: not proven equal to the original (different: 180 of 183 trials agree. First difference: call #2 to 005f92d0: stack argument 2 is 0x1000c000 in the original, 0x1 in the rebuilt). The game runs the original machine code for this function.
void IndexedTextControl::Draw(void* renderer, Rect16* bounds)
{
    if (g_editorMode || !g_userInput)
    {
        return;
    }

    const ScriptClassDefinition* display = GetSelectionDisplay();
    if (!display || !HasRequiredFlagsForDrawing(*display, requiredSelectionFlags))
    {
        return;
    }

    unsigned int playerMask =
        entryIndex == kNoEntryIndex ? allowedPlayerMask : display->resourceStorage[entryIndex].playerMask;
    CVXScriptObj* selected = g_userInput->GetFirstSelectedObject();
    if (!IsOwnerPermitted(selected, playerMask) && !(playerMask & kUnrestrictedPlayerMask))
    {
        if (!selected->AsBuilding() || !IsSettlementUnflagged(selected->AsBuilding()))
        {
            return;
        }
    }

    const ScriptBytecodeHeader* textScript = FindTextScript(GetSelectionDisplay(), entryIndex);
    if (textScript)
    {
        const CVXScriptObj* subject = g_userInput->GetFirstSelectedObject();
        ScriptObjectArgument subjectArgument;
        subjectArgument.handle = subject ? subject->Handle : kInvalidObjectHandle;
        subjectArgument.payload = 0;

        unsigned char scriptText[256];
        ScriptInterpreter interpreter(textScript, kEmptyTextLiteral, subjectArgument);
        interpreter.Execute(kTextScriptInstructionLimit, nullptr, 0);
        interpreter.DecodeFirstOutputParameter(scriptText);
        SetText(scriptText, 0);
    }
    else
    {
        SetText(kEmptyTextLiteral, 0);
    }

    CUITextW::Draw(renderer, reinterpret_cast<Rect16*>(CWindow::bounds));
}

void IndexedTextControl::HandleInputMessage(unsigned int message, unsigned int argument)
{
    if (message == 0x122)
    {
        ScriptClassDefinition* first = g_userInput->GetSelectionDisplayClass();
        ScriptClassDefinition* selected = first;
        for (ScriptClassDefinition* current = first; current; current = current->parent)
        {
            const PackedScriptStorage& entry = current->resourceStorage[entryIndex];
            if (entry.state == 2 && entry.textScript)
            {
                selected = current;
                break;
            }
        }

        const PackedScriptStorage& entry = selected->resourceStorage[entryIndex];
        stl::string help(entry.help.begin(), entry.help.end());
        if (parent)
        {
            CVXInterfaceWnd* interfaceWindow =
                static_cast<CVXInterfaceWnd*>(parent->CastTo(g_cvxInterfaceWndClassName));
            if (interfaceWindow && interfaceWindow->IsInputIdle())
                ShowHelp(help.c_str(), nullptr);
        }
    }

    CUITextW::HandleInputMessage(message, argument);
}
