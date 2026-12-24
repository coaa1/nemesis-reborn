#include "ui/ControlDefinitionLoader.h"

#include "base/Geometry.h"
#include "base/Logger.h"
#include "base/Memory.h"
#include "base/NoiseGenerator.h"
#include "base/Object.h"
#include "base/StringUtilities.h"
#include "base/Strings.h"
#include "base/TextParsing.h"
#include "editor/BuildingImportDialog.h"
#include "editor/ObjectProperties.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/NamedQuery.h"
#include "game/ScriptAI.h"
#include "game/Unit.h"
#include "graphics/Bitmap.h"
#include "graphics/Font.h"
#include "graphics/Image.h"
#include "graphics/TextImage.h"
#include "resource/IndexedHandlePool.h"
#include "resource/IndexedResourceReader.h"
#include "resource/IniConfiguration.h"
#include "resource/TemplatePropertyReader.h"
#include "ui/Button.h"
#include "ui/ComboBox.h"
#include "ui/Control.h"
#include "ui/Dialog.h"
#include "ui/Frame.h"
#include "ui/GameControlLoader.h"
#include "ui/List.h"
#include "ui/MultiplayerLobby.h"
#include "ui/OptionsDialog.h"
#include "ui/ProfileMenu.h"
#include "ui/ScrollControl.h"
#include "ui/TextControl.h"
#include "ui/Window.h"
#include "world/MapResourceData.h"

#include "stl/algorithm.h"

namespace
{
enum PopupInputMessage
{
    MousePress = 0x111,
    MouseRelease = 0x112,
    MouseRepeat = 0x113,
    KeyPress = 0x201,
    KeyRelease = 0x202,
    MouseSelectionMove = 0x8101,
    ForwardedMousePress = 0x8111,
    ForwardedMouseRelease = 0x8112,
    ForwardedMouseRepeat = 0x8113,
    ForwardedKeyPress = 0x8201,
    ForwardedKeyRelease = 0x8202
};

enum PopupWindowFlags
{
    InputDisabled = 0x100,
    NotificationsDisabled = 0x200,
    TextHandlesPress = 0x580000,
    PreserveFocusOnPress = 0x1000000
};

enum PopupNotification
{
    ForwardSelectionNotification = 0x02babde1,
    ForwardActivationNotification = 0x02babde4,
    ConsumePopupNotification = 0x02dfbdfa,
    ResetListInputNotification = 0x02dfbdfb,
    SelectionNotification = 0x1a000003,
    ActivationNotification = 0x1a000005,
    ForwardedTabKey = 0x90000
};

enum
{
    PropertyTextCapacity = 512,
    InvertedWindowStyle = 2,
    ImageResourceType = 25,
    OptionalResourceType = 9,
    DefinitionResourceType = 7
};

char* CopyDefinitionToken(const char* source, char* destination)
{
    if (!source)
    {
        *destination = '\0';
        return nullptr;
    }
    while (*source == ' ' || *source == '\t')
        ++source;
    while (*source && *source != ',' && *source != ';')
        *destination++ = *source++;
    if (*source == ',' || *source == ';')
        ++source;
    while (*source == ' ' || *source == '\t')
        ++source;
    *destination = '\0';
    return const_cast<char*>(source);
}

bool ParseDefinitionShort(const char* text, short* value)
{
    return text && (sscanf(text, "0x%hx", value) > 0 || sscanf(text, "%hd", value) > 0);
}

__forceinline bool ParseDefinitionRect(char* text, char* token, char*& remaining, Rect16& bounds)
{
    ParseDelimitedToken(text, token, &remaining);
    int leftParsed = ParseShort(token, &bounds.left);
    ParseDelimitedToken(remaining, token, &remaining);
    bool originParsed = leftParsed && ParseShort(token, &bounds.top);
    ParseDelimitedToken(remaining, token, &remaining);
    return originParsed && ParseShort(token, &bounds.right) && ParseShort(remaining, &bounds.bottom);
}

const char* CreateDefinitionWindow(CWindow** window, CWindow* parent,
                                          TemplatePropertyReader* reader,
                                          const ControlDefinitionHandler* handlers)
{
    if (!reader->database || !reader->section || !handlers)
        return g_invalidCompressionArgumentError;
    char typeName[PropertyTextCapacity];
    if (reader->ReadString("Type", typeName, sizeof(typeName)))
        return g_iniKeyNotFoundError;
    const ControlDefinitionHandler* handler = handlers;
    for (; handler->name; ++handler)
    {
        if (CompareStringsIgnoreAsciiCase(reinterpret_cast<const unsigned char*>(handler->name),
                reinterpret_cast<const unsigned char*>(typeName)) == 0)
            break;
    }
    if (!handler->name)
        return g_iniKeyNotFoundError;
    reader->handler = handler;
    return handler->create(window, parent, reader);
}

void ReadDefinitionAlignment(TemplatePropertyReader* reader, const char* property,
                                    char* text, char* token, short& value,
                                    short& leading, short& extent, short& trailing)
{
    if (reader->ReadString(property, text, PropertyTextCapacity))
        return;
    char* remaining = CopyDefinitionToken(text, token);
    if (ParseDefinitionShort(token, &value))
        leading = value;
    remaining = CopyDefinitionToken(remaining, token);
    if (ParseDefinitionShort(token, &value))
        extent = value;
    if (ParseDefinitionShort(remaining, &value))
        trailing = value;
    if (int(leading) + int(extent) + int(trailing) == 0)
        leading = short(leading + 1);
}

constexpr int PropertyBufferSize = 512;
constexpr int ButtonStateCount = 10;
constexpr int DisabledButtonState = 3;
constexpr int RequiredImageTypeLength = 4;
constexpr unsigned int ByteColorLimit = 256;
constexpr unsigned int InitialControlFlags = 2;
constexpr unsigned int NamedBitmapResource = 25;
constexpr unsigned int FontResource = 13;
constexpr unsigned int AutomaticTextPlacementFlag = 0x20000000;

Logger* GetControlLoaderLogger()
{
    if (!g_logger)
    {
        g_logger = new Logger;
    }
    return g_logger;
}

bool ParseButtonRow(const char* text, short& row)
{
    return sscanf(text, "0x%hx", &row) > 0 || sscanf(text, "%hd", &row) > 0;
}

char* SplitFirstPropertyToken(char* source, char* destination)
{
    while (*source == ' ' || *source == '\t')
    {
        ++source;
    }
    while (*source && *source != ',' && *source != ';')
    {
        *destination++ = *source++;
    }
    if (*source == ',' || *source == ';')
    {
        ++source;
    }
    while (*source == ' ' || *source == '\t')
    {
        ++source;
    }
    *destination = 0;
    return source;
}

bool ReadDefaultColor(char* source, char* token, PropertyColor& color, char*& remainder)
{
    color.alpha = 0;
    remainder = SplitFirstPropertyToken(source, token);
    bool redParsed = ParseByte(token, &color.red) != 0;
    ParseDelimitedToken(remainder, token, &remainder);
    return redParsed && ParseByte(token, &color.green) && ParseByte(remainder, &color.blue);
}

void ReadStateColorWithInlineRed(char* source, char* token, PropertyColor& color,
    char*& remainder, unsigned short& component)
{
    color.alpha = 0;
    ParseDelimitedToken(source, token, &remainder);
    bool redParsed = false;
    if (sscanf(token, "0x%hx", &component) > 0 || sscanf(token, "%hu", &component) != 0)
    {
        if (component < ByteColorLimit)
        {
            color.red = static_cast<unsigned char>(component);
            redParsed = true;
        }
    }
    ParseDelimitedToken(remainder, token, &remainder);
    if (redParsed && ParseByte(token, &color.green))
    {
        ParseByte(remainder, &color.blue);
    }
}

enum
{
    BitmapResource = 9,
    Category10Resource = 10
};

template <class Resource>
static void ReleaseControlResource(unsigned int category, Resource* slot)
{
    g_resourceManager->ReleaseResource(category, reinterpret_cast<unsigned int*>(slot));
}

char* SkipResourceName(char* text, char* name)
{
    while (*text == ' ' || *text == '\t')
    {
        ++text;
    }
    while (*text != ',' && *text != ';' && *text != '\0')
    {
        *name++ = *text++;
    }
    if (*text == ',' || *text == ';')
    {
        ++text;
    }
    while (*text == ' ' || *text == '\t')
    {
        ++text;
    }
    *name = '\0';
    return text;
}

enum
{
    kFontResource = 13,
    kBitmapResource = 25,
    kImageStateCount = 3,
    kPropertyCapacity = 512,
    kComboHeaderId = 8,
    kComboListFrameId = 7,
    kComboTextId = 2,
    kComboListId = 1,
    kComboScrollId = 3,
    kComboScrollUpId = 4,
    kComboScrollDownId = 5,
    kComboTrackId = 9,
    kReadOnlyTextFlag = 0x400000,
    kReadOnlyTextFlags = 0x580000,
    kHeaderStyle = 0x32,
    kTextStyle = 0x33,
    kListFrameStyle = 0x132,
    kListStyle = 0x22b0033,
    kScrollStyle = 0x190002,
    kDefaultPlayerCount = 16,
    kHeaderPadding = 4,
    kTextInset = 3,
    kEditCapacity = 256,
    kUndoBytes = 2048,
    kDefaultListGrowth = 32,
    kListColorStateCount = 8,
    kDefaultListSpacing = 2
};

const char* ReportMissingComboResource(const char* message)
{
    if (GetControlLoaderLogger()->reportInvalidThread)
    {
        LogFormatted(GetControlLoaderLogger(), "\r\n ");
        LogFormattedWithContinuationPrefix(GetControlLoaderLogger(), message);
    }
    return g_iniInvalidIntegerError;
}

unsigned int PackControlColor(const IniColor& color)
{
    return color.blue | (color.green << 8) | (color.red << 16) | (color.reserved << 24);
}

IniColor UnpackControlColor(unsigned int color)
{
    IniColor components;
    components.blue = static_cast<unsigned char>(color);
    components.green = static_cast<unsigned char>(color >> 8);
    components.red = static_cast<unsigned char>(color >> 16);
    components.reserved = static_cast<unsigned char>(color >> 24);
    return components;
}

void ReadComboColor(TemplatePropertyReader* properties, const char* key,
    char* value, unsigned int& color)
{
    if (!properties->ReadString(key, value, kPropertyCapacity))
    {
        IniColor components = UnpackControlColor(color);
        ParseRgbColor(value, &components);
        color = PackControlColor(components);
    }
}

void SetComboHorizontalLayout(CUIControl* control, bool rightAligned)
{
    control->leftResizeWeight = rightAligned ? 1 : 0;
    control->widthResizeWeight = rightAligned ? 0 : 1;
    control->rightResizeWeight = 0;
}

Rect16 ComboBounds(const CUIComboBox* combo)
{
    Rect16 bounds;
    bounds.left = combo->bounds[0];
    bounds.top = combo->bounds[1];
    bounds.right = combo->bounds[2];
    bounds.bottom = combo->bounds[3];
    return bounds;
}

void SkipComboResourceName(const char* source, char* token, const char*& remaining)
{
    if (source)
    {
        while (*source == ' ' || *source == '\t')
        {
            ++source;
        }
        while (*source && *source != ',' && *source != ';')
        {
            *token++ = *source++;
        }
        if (*source == ',' || *source == ';')
        {
            ++source;
        }
        while (*source == ' ' || *source == '\t')
        {
            ++source;
        }
    }
    *token = 0;
    remaining = source;
}

void ReadComboButtonImage(TemplatePropertyReader* properties, const char* key,
    char* resourceValue, char* value, char* discardedToken, CBitmap** image, short* sample)
{
    if (properties->ReadString(key, resourceValue, kPropertyCapacity))
    {
        return;
    }
    char* cursor = resourceValue;
    if (g_resourceManager->AcquireResource(kBitmapResource, resourceValue, image, ~0u))
    {
        return;
    }
    ParseDelimitedToken(cursor, discardedToken, &cursor);
    if (!cursor)
    {
        return;
    }
    char* remaining;
    ParseDelimitedToken(cursor, value, &remaining);
    if (ParseShort(value, &sample[0]))
    {
        ParseShort(remaining, &sample[1]);
    }
}

int PackComboSampleCoordinates(short lowCoordinate, short highCoordinate)
{
    return static_cast<unsigned short>(lowCoordinate) |
        (static_cast<unsigned int>(static_cast<unsigned short>(highCoordinate)) << 16);
}

constexpr unsigned int TransparentControlFlag = 1;

void MakeStatePropertyKey(char* key, const char* name, int state)
{
    strcpy(key, name);
    FormatLong(state, key + strlen(key));
}

enum
{
    kBackgroundFlags = 0x30,
    kBitmapResourceType = 25,
    kFontResourceType = 13,
    kAutomaticTextPlacement = 0x20000000
};

bool ParseInlineByte(const char* text, unsigned char& value)
{
    unsigned short component;
    if (sscanf(text, "0x%hx", &component) > 0 || sscanf(text, "%hu", &component) != 0)
    {
        if (component < 256)
        {
            value = static_cast<unsigned char>(component);
            return true;
        }
    }
    return false;
}

bool ParsePropertyColor(char* source, PropertyColor& color, bool splitInline, bool redInline)
{
    char token[kPropertyCapacity];
    char* remainder;
    color.alpha = 0;
    if (splitInline)
        remainder = SplitFirstPropertyToken(source, token);
    else
        ParseDelimitedToken(source, token, &remainder);
    bool redValid = redInline ? ParseInlineByte(token, color.red) : ParseByte(token, &color.red) != 0;
    ParseDelimitedToken(remainder, token, &remainder);
    return redValid && ParseByte(token, &color.green) && ParseByte(remainder, &color.blue);
}

const int kPropertyBufferSize = 512;
const unsigned int kInitialControlFlags = 2;

enum
{
    BackgroundControlStyle = 2,
    BackgroundFrameFlags = 0x30,
    PropertyCapacity = 512,
    ByteValueLimit = 256,
    BackgroundBorderCount = 4
};

struct PropertyColorParser
{
    char* remainder;
    bool valid;
    unsigned short component;
    IniColor outerBorderEnd;
    IniColor innerBorderStart;
    IniColor innerBorderEnd;
    IniColor fill;
    IniColor outerBorderStart;
    char token[PropertyCapacity];
    char value[PropertyCapacity];
};

bool ParsePropertyColor(PropertyColorParser& parser, IniColor& color, bool callRedParser)
{
    color.reserved = 0;
    ParseDelimitedToken(parser.value, parser.token, &parser.remainder);
    parser.valid = false;
    if (callRedParser)
    {
        parser.valid = ParseByte(parser.token, &color.red) != 0;
    }
    else if (sscanf(parser.token, "0x%hx", &parser.component) > 0 ||
        sscanf(parser.token, "%hu", &parser.component) != 0)
    {
        if (parser.component < ByteValueLimit)
        {
            color.red = static_cast<unsigned char>(parser.component);
            parser.valid = true;
        }
    }
    ParseDelimitedToken(parser.remainder, parser.token, &parser.remainder);
    return parser.valid && ParseByte(parser.token, &color.green) && ParseByte(parser.remainder, &color.blue);
}

enum
{
    ScrollThumbBitmapResource = 0x19
};

// Window flags the scroll bar loader applies.
enum LoadedScrollFlags
{
    LoadedScrollFlag = 0x1
};

// Accepts decimal numbers and hexadecimal ones with a "0x" prefix.
bool ScanControlId(const char* text, unsigned long* id)
{
    unsigned long number;
    if (sscanf(text, "0x%lx", &number) <= 0 && sscanf(text, "%lu", &number) == 0)
        return false;

    *id = number;
    return true;
}

// Looks up the id of a control that is referred to by the name of its entry.
void ReadNamedControlId(TemplatePropertyReader* properties, const char* controlName, unsigned long* id)
{
    TemplatePropertyReader control(properties->database, properties->entry, controlName);
    char text[PropertyCapacity];
    if (!control.ReadString("Id", text, PropertyCapacity))
        ParseUnsignedLong(text, id);
    control.ReleaseResources();
}

enum
{
    ThumbResource = 25,
    ScrollControlStyle = 2,
    ListControlStyle = 0x32,
    WideTextControlStyle = 0x33,
    DefaultListExtent = 12,
    DefaultTextCapacity = 128,
    DefaultUndoCapacity = 4096,
    WindowEnabled = 1,
    ListFillWidth = 0x10000,
    ListFontHeight = 0x80000,
    ListCenteredText = 0x10000000,
    WindowLayoutMask = 0x03000000,
    TextAutomaticWidth = 0x08000000,
    TextControlFlags = 0x31,
    SelectedListState = 4,
    RolloverListState = 2,
    FocusedListState = 1,
    ListStateCount = 8,
    EditableWideTextFlags = 0x580000
};

bool ScanUnsignedProperty(const char* text, unsigned long* value)
{
    return sscanf(text, "0x%lx", value) > 0 || sscanf(text, "%lu", value) != 0;
}

void ReadInlineListColor(char* text, char* token, char*& remaining, IniColor& color)
{
    color.reserved = 0;
    ParseDelimitedToken(text, token, &remaining);
    bool redParsed = ParseByte(token, &color.red) != 0;
    ParseDelimitedToken(remaining, token, &remaining);
    if (redParsed && ParseByte(token, &color.green))
        ParseByte(remaining, &color.blue);
}

enum
{
    FocusListState = 1
};

void BuildListStateProperty(char* key, unsigned int state, const char* suffix)
{
    key[0] = '\0';
    if (state & SelectedListState)
        strcat(key, "Selected");
    if (state & RolloverListState)
        strcat(key, "Rollover");
    if (state & FocusListState)
        strcat(key, "Focus");
    strcat(key, suffix);
}

constexpr int kPropertyBufferCapacity = 512;
constexpr unsigned int kTextAlignmentMask = 0x03000000;
constexpr unsigned int kTextLoaderFlags = 0x31;
constexpr unsigned int kTextAutomaticWidthFlag = 0x08000000;
constexpr unsigned int kEditableWideTextFlags = 0x00580000;
constexpr unsigned int kTextLoaderStyle = 0x33;
constexpr unsigned int kDefaultTextCapacity = 128;
constexpr unsigned int kDefaultUndoCapacity = 4096;

struct PropertyReaderResources
{
    TemplatePropertyReader& reader;

    ~PropertyReaderResources()
    {
        reader.ReleaseResources();
    }
};

template<class Control>
static const char* LoadCommonControlProperties(Control** output, CWindow* parent,
    TemplatePropertyReader* properties)
{
    return LoadControlProperties(reinterpret_cast<CWindow**>(output), parent, properties);
}

bool ScanSignedProperty(const char* text, unsigned long* value)
{
    if (sscanf(text, "0x%lx", value) > 0)
    {
        return true;
    }
    long signedValue = static_cast<long>(*value);
    if (sscanf(text, "%ld", &signedValue) <= 0)
    {
        return false;
    }
    *value = static_cast<unsigned long>(signedValue);
    return true;
}

const unsigned char* UnsignedText(const char* text)
{
    return static_cast<const unsigned char*>(static_cast<const void*>(text));
}

void ReadReferencedUnsigned(TemplatePropertyReader* properties, const char* referenceName,
    unsigned long* value)
{
    TemplatePropertyReader reference(properties->database, properties->entry, referenceName);
    PropertyReaderResources resources = {reference};
    ReadUnsignedLongProperty(&reference, "Id", value);
}

IniColor* PackedTextColor(unsigned int& color)
{
    return reinterpret_cast<IniColor*>(&color);
}
}

const char* ComboBoxPopupDialog::GetClassName()
{
    return g_comboBoxPopupClassName;
}

void* ComboBoxPopupDialog::CastTo(const char* className)
{
    if (className == g_comboBoxPopupClassName)
        return this;
    return CUIDialog::CastTo(className);
}

void ComboBoxPopupDialog::SetBounds(const void* newBounds, int redraw, int moveChildren)
{
    CUIDialog::SetBounds(comboBox->bounds, redraw, moveChildren);
}

void ComboBoxPopupDialog::HandleInputMessage(unsigned int message, unsigned int argument)
{
    if (HasFlags(InputDisabled))
        return;

    bool isText = false;
    bool isList = false;
    bool isToggle = false;
    bool isScroll = false;
    CWindow* control = FindMatchingChild(static_cast<int>(argument));
    CObject* controlType = control;
    if ((controlType ? controlType->CastTo(g_cUITextWClassName) : nullptr))
        isText = true;
    else if ((controlType ? controlType->CastTo(g_cUISListClassName) : nullptr))
        isList = true;
    else if ((controlType ? controlType->CastTo(g_cUIScrollClassName) : nullptr))
        isScroll = true;
    else
    {
        void* button = (controlType ? controlType->CastTo(g_cUIButtonClassName) : nullptr);
        if (button)
        {
            if (button == comboBox->dropDownButton)
                isToggle = true;
            else if (button == comboBox->auxiliaryControlId || button == comboBox->movingControl)
                isScroll = true;
        }
    }

    switch (message)
    {
    case MouseSelectionMove:
    {
        if (!comboBox->droppedDown || !isList || suppressRelease)
            return;
        unsigned int index = comboBox->listControl->FindItemAtPoint(
            *reinterpret_cast<const Point16*>(argument), nullptr);
        CUISList* list = comboBox->listControl;
        if (index < list->itemCount && index != static_cast<unsigned int>(list->hoveredIndex))
            comboBox->SetSelectedIndex(index);
        openedOnPress = false;
        return;
    }
    case MouseRepeat:
    case ForwardedMouseRepeat:
        if (isScroll)
            suppressRelease = true;
        return;
    case MouseRelease:
    case ForwardedMouseRelease:
        if (suppressRelease)
        {
            suppressRelease = false;
            return;
        }
        if (!comboBox->droppedDown)
            return;
        if (isList)
        {
            unsigned int index = comboBox->listControl->hoveredIndex;
            if (index < comboBox->listControl->itemCount)
                static_cast<CVXUIPlayerComboBox*>(comboBox)->SetSelectedIndex(index, 1);
            comboBox->SetDroppedDown(0);
            openedOnPress = false;
        }
        else
        {
            if (!openedOnPress)
                comboBox->SetDroppedDown(0);
            openedOnPress = false;
        }
        return;
    case MousePress:
    case ForwardedMousePress:
        suppressRelease = false;
        openedOnPress = false;
        if (isToggle || (isText && !comboBox->textControl->HasFlags(TextHandlesPress)))
        {
            if (!comboBox->HasFlags(PreserveFocusOnPress))
                desktop->SetFocus(comboBox->textControl);
            if (comboBox->droppedDown)
                comboBox->SetDroppedDown(0);
            else
            {
                unsigned int index = comboBox->selectedIndex;
                if (index < comboBox->listControl->itemCount)
                    comboBox->SetSelectedIndex(index);
                comboBox->SetDroppedDown(1);
                openedOnPress = true;
            }
        }
        else if (isScroll)
            suppressRelease = true;
        else if (!isList)
            comboBox->SetDroppedDown(0);
        return;
    default:
        return;
    }
}

void ComboBoxPopupDialog::HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData)
{
    unsigned int virtualKey = key & 0xffff;
    if (message == ForwardedKeyPress || message == KeyPress)
    {
        switch (virtualKey)
        {
        case VK_RETURN:
        case VK_SPACE:
        {
            if (!comboBox->droppedDown)
                return;
            unsigned int index = comboBox->listControl->hoveredIndex;
            if (index < comboBox->listControl->itemCount && index != comboBox->selectedIndex)
                static_cast<CVXUIPlayerComboBox*>(comboBox)->SetSelectedIndex(index, 1);
            suppressRelease = false;
            openedOnPress = false;
            comboBox->SetDroppedDown(0);
            return;
        }
        case VK_UP:
        case VK_DOWN:
        {
            if (!comboBox->droppedDown)
                return;
            unsigned int index = comboBox->listControl->hoveredIndex;
            if (index < comboBox->listControl->itemCount)
                static_cast<CVXUIPlayerComboBox*>(comboBox)->SetSelectedIndex(index, 1);
            return;
        }
        default:
            return;
        }
    }
    if (message != KeyRelease && message != ForwardedKeyRelease)
        return;
    if (virtualKey == VK_TAB)
    {
        if (!desktop->inputDispatcher->IsKeyDown(VK_CONTROL))
            SubmitTimedEvent(reinterpret_cast<unsigned int>(parent), ForwardedKeyRelease, ForwardedTabKey, 0, 0);
    }
    else if (virtualKey == VK_ESCAPE)
    {
        comboBox->SetDroppedDown(0);
        suppressRelease = false;
        openedOnPress = false;
    }
}

int ComboBoxPopupDialog::HandleEvent(void* event)
{
    const WindowEvent* notification = static_cast<const WindowEvent*>(event);
    if (notification->notificationCode == ResetListInputNotification)
        comboBox->listControl->ModifyFlags(reinterpret_cast<unsigned int>(&kWindowInputModeMask), 0, 0);

    if (!HasFlags(InputDisabled) && !HasFlags(NotificationsDisabled))
    {
        switch (notification->notificationCode)
        {
        case ForwardSelectionNotification:
            comboBox->NotifyControl(comboBox->targetId, SelectionNotification, 0, 0, 0);
            break;
        case ForwardActivationNotification:
            comboBox->NotifyControl(comboBox->targetId, ActivationNotification, 0, 0, 0);
            break;
        case ConsumePopupNotification:
            return 1;
        }
    }
    return InterfaceDialog::HandleEvent(event);
}

int ParseStyleFlags(const char* text, unsigned int* styles, const StyleEntry* entries)
{
    if (!text)
        return 0;
    char token[PropertyTextCapacity];
    unsigned long parsed;
    while (*text)
    {
        text = CopyDefinitionToken(text, token);
        bool remove = token[0] == '!';
        const char* name = token + (remove ? 1 : 0);
        unsigned int mask = 0;
        for (const StyleEntry* entry = entries; entry->name; ++entry)
        {
            if (CompareStringsIgnoreAsciiCase(reinterpret_cast<const unsigned char*>(name),
                    reinterpret_cast<const unsigned char*>(entry->name)) == 0)
                mask = entry->mask;
        }
        if (!mask)
        {
            if ((sscanf(name, "0x%lx", &parsed) > 0 || sscanf(name, "%lu", &parsed) != 0) && parsed)
                mask = parsed;
            else
            {
                FormatSharedString("Unknown style: %s\n", token);
                continue;
            }
        }
        if (remove)
            *styles &= ~mask;
        else
            *styles |= mask;
    }
    return 1;
}

int LoadPropertyResource(TemplatePropertyReader* reader, const char* name,
                         unsigned int resourceType, unsigned int* result)
{
    char text[PropertyTextCapacity];
    *result = 0;
    if (reader->ReadString(name, text, sizeof(text)))
        return 0;
    return g_resourceManager->AcquireResource(resourceType, text, result, -1) == 0;
}

int LoadPropertyImageWithCoordinates(TemplatePropertyReader* reader, const char* name,
                                     unsigned int* image, short* coordinates)
{
    char text[PropertyTextCapacity];
    char token[PropertyTextCapacity];
    *image = 0;
    if (reader->ReadString(name, text, sizeof(text)))
        return 0;
    if (g_resourceManager->AcquireResource(ImageResourceType, text, image, -1))
        return 0;
    char* remaining = CopyDefinitionToken(text, token);
    remaining = CopyDefinitionToken(remaining, token);
    short value;
    if (ParseDefinitionShort(token, &value))
    {
        coordinates[0] = value;
        if (ParseDefinitionShort(remaining, &value))
            coordinates[1] = value;
    }
    return 1;
}

const char* LoadWindowAndChildObjects(CWindow* window, TemplatePropertyReader* reader,
                                      void (*callback)(CWindow*, TemplatePropertyReader*, const char*),
                                      const ControlDefinitionHandler* handlers)
{
    if (!window)
        return g_invalidCompressionArgumentError;
    CWindow* parent = window->parent;
    int savedLogging = g_logExpandedProperties;
    const char* error = CreateDefinitionWindow(&window, parent, reader, handlers);
    if (error)
        return error;

    const unsigned int maximumSectionNameLength = 55;
    char sectionName[64];
    strncpy(sectionName, reader->section, maximumSectionNameLength + 1);
    sectionName[maximumSectionNameLength] = '\0';
    strcat(sectionName, " Objects");
    const char* lastError = nullptr;
    IniConfiguration* configuration = static_cast<IniConfiguration*>(static_cast<void*>(reader->database));
    for (IniRecord* record = reinterpret_cast<IniRecord*>(configuration->FindSectionResultWord(sectionName));
         record; record = reinterpret_cast<IniRecord*>(ReadOptionalRecordLeadingWord(record)))
    {
        if (!*GetOptionalRecordKeyMember(record))
            continue;
        const char* name = GetOptionalRecordKeyMember(record);
        if (reader->SelectSection(name))
            continue;
        CWindow* child = nullptr;
        const char* childError = CreateDefinitionWindow(&child, window, reader, handlers);
        if (callback)
            callback(child, reader, childError);
        if (childError)
            lastError = childError;
    }
    g_logExpandedProperties = savedLogging;
    return lastError;
}

const char* LoadWindowProperties(CWindow** window, CWindow* parent, TemplatePropertyReader* reader)
{
    if (!reader->database || !reader->section)
        return g_invalidCompressionArgumentError;
    if (!*window)
        *window = new CWindow(parent, nullptr, InvertedWindowStyle);
    char* remaining;
    Rect16 bounds;
    unsigned int styles = (*window)->flags ^ InvertedWindowStyle;
    Rect16 checkedBounds;
    char token[PropertyTextCapacity];
    char text[PropertyTextCapacity];
    if (!reader->ReadString("Style", text, sizeof(text)) &&
        ParseStyleFlags(text, &styles, reader->handler->styles))
        (*window)->SetFlags(styles ^ InvertedWindowStyle, 0);
    bool haveBounds = false;
    if (!reader->ReadString("RectWH", text, sizeof(text)) && ParseDefinitionRect(text, token, remaining, bounds))
    {
        bounds.right = short(bounds.right + bounds.left - 1);
        bounds.bottom = short(bounds.bottom + bounds.top - 1);
        if (g_logExpandedProperties && !reader->ReadString("Rect", text, sizeof(text)))
        {
            ParseDefinitionRect(text, token, remaining, checkedBounds);
        }
        haveBounds = true;
    }
    else
        haveBounds = !reader->ReadString("Rect", text, sizeof(text)) && ParseDefinitionRect(text, token, remaining, bounds);
    if (haveBounds)
    {
        CWindow* owner = (*window)->parent;
        if (owner)
        {
            short x = owner->bounds[0];
            short y = owner->bounds[1];
            bounds.left = short(bounds.left + x);
            bounds.top = short(bounds.top + y);
            bounds.right = short(bounds.right + x);
            bounds.bottom = short(bounds.bottom + y);
        }
        (*window)->SetBounds(&bounds, 0, 0);
    }
    return nullptr;
}

const char* LoadControlProperties(CWindow** control, CWindow* parent, TemplatePropertyReader* reader)
{
    if (!*control)
        *control = new CUIControl(parent, nullptr, InvertedWindowStyle, 0, 0, nullptr);
    const char* error = LoadWindowProperties(control, parent, reader);
    CWindow* window = *control;
    if (error)
        return error;
    CUIControl* target = window
        ? static_cast<CUIControl*>(static_cast<CObject*>(window)->CastTo(g_uiControlClassName))
        : nullptr;
    target->cleanupCallback = reader->handler->cleanup;
    char text[PropertyTextCapacity];
    char token[PropertyTextCapacity];
    short parsed;
    reader->ReadString("Break", text, sizeof(text));
    ReadDefinitionAlignment(reader, "HAlign", text, token, parsed, target->leftResizeWeight,
                            target->widthResizeWeight, target->rightResizeWeight);
    ReadDefinitionAlignment(reader, "VAlign", text, token, parsed, target->topResizeWeight,
                            target->heightResizeWeight, target->bottomResizeWeight);
    if (!reader->ReadString("HelpText", token, sizeof(token)))
        target->SetText(token);
    ReadUnsignedLongProperty(reader, "Id", &target->controlId);
    ReadPropertyId(reader, "TargetId", &target->targetId);
    ReadUnsignedLongProperty(reader, "UserData", &target->userData);
    return nullptr;
}

const char* LoadDialogProperties(CWindow** dialog, CWindow* parent, TemplatePropertyReader* reader)
{
    if (!*dialog)
        *dialog = new CUIDialog(parent, 0, 0);
    const char* error = LoadWindowProperties(dialog, parent, reader);
    CWindow* window = *dialog;
    if (error)
        return error;
    CUIDialog* target = window
        ? static_cast<CUIDialog*>(static_cast<CObject*>(window)->CastTo(kUpdatingPropertyDialogClassName))
        : nullptr;

    char text[PropertyTextCapacity];
    char token[PropertyTextCapacity];
    char* remaining;
    short size;
    unsigned long id;
    if (!reader->ReadString("MinSize", text, sizeof(text)))
    {
        ParseDelimitedToken(text, token, &remaining);
        if (ParseDefinitionShort(token, &size))
        {
            target->minWidth = size;
            ParseShort(remaining, &target->minHeight);
        }
    }
    if (!reader->ReadString("MaxSize", text, sizeof(text)))
    {
        ParseDelimitedToken(text, token, &remaining);
        if (ParseDefinitionShort(token, &size))
        {
            target->maxWidth = size;
            ParseShort(remaining, &target->maxHeight);
        }
    }
    if (!reader->ReadString("Focus", token, sizeof(token)))
    {
        if (sscanf(token, "0x%lx", &id) > 0 || sscanf(token, "%lu", &id) != 0)
            target->initialFocusControlId = id;
        else
        {
            TemplatePropertyReader reference(reader->database, reader->entry, token);
            if (!reference.ReadString("Id", text, sizeof(text)))
                ParseUnsignedLong(text, &target->initialFocusControlId);
            g_resourceManager->ReleaseResource(DefinitionResourceType, &reference.parameterResource);
            g_resourceManager->ReleaseResource(DefinitionResourceType, &reference.templateResource);
        }
    }
    if (!reader->ReadString("Esc", token, sizeof(token)))
    {
        if (sscanf(token, "0x%lx", &id) > 0 || sscanf(token, "%lu", &id) != 0)
            target->cancelButtonId = id;
        else
        {
            TemplatePropertyReader reference(reader->database, reader->entry, token);
            if (!reference.ReadString("Id", text, sizeof(text)))
                ParseUnsignedLong(text, &target->cancelButtonId);
            reference.ReleaseResources();
        }
    }
    if (!reader->ReadString("Enter", text, sizeof(text)) &&
        !ParseUnsignedLong(text, &target->defaultButtonId))
    {
        TemplatePropertyReader reference(reader->database, reader->entry, text);
        ReadUnsignedLongProperty(&reference, "Id", &target->defaultButtonId);
        reference.ReleaseResources();
    }
    char debug[9];
    if (!reader->ReadString("Debug", debug, sizeof(debug)))
        g_logExpandedProperties = 1;
    return nullptr;
}

void VisitOptionalResourceSlot(CUIButton* button)
{
    if (button->image)
        g_resourceManager->ReleaseResource(OptionalResourceType, &button->image);
}

const char* LoadButtonProperties(CUIButton** button, CWindow* parent, TemplatePropertyReader* reader)
{
    if (!*button)
    {
        *button = new CUIButton(parent, nullptr, InitialControlFlags, 0, 0);
    }
    const char* error = LoadControlProperties(reinterpret_cast<CWindow**>(button), parent, reader);
    CObject* object = *button;
    CUIButton* imageButton = object ? static_cast<CUIButton*>(object->CastTo(g_cUIButtonClassName)) : nullptr;
    short sampleX = -1;
    short sampleY = -1;
    CBitmap* bitmap = nullptr;
    short rows = 1;
    char text[PropertyBufferSize];
    char imageType[PropertyBufferSize];
    char token[PropertyBufferSize];
    char imageName[PropertyBufferSize];
    if (!reader->ReadString("Image", text, PropertyBufferSize))
    {
        char* remaining = text;
        if (!g_resourceManager->AcquireResource(NamedBitmapResource, text, &bitmap, -1))
        {
            ParseDelimitedToken(remaining, imageName, &remaining);
            if (remaining)
            {
                char* secondToken;
                ParseDelimitedToken(remaining, token, &secondToken);
                if (ParseShort(token, &sampleX))
                {
                    ParseShort(secondToken, &sampleY);
                }
            }
        }
    }
    if (!reader->ReadString("Rows", text, PropertyBufferSize))
    {
        short parsedRows;
        if (ParseButtonRow(text, parsedRows))
        {
            rows = parsedRows;
        }
    }
    if (!reader->ReadString("ImageType", imageType, PropertyBufferSize) && StringLength(imageType) >= RequiredImageTypeLength)
    {
        imageButton->SetImage(bitmap, sampleX, sampleY, imageType, rows);
        if (!reader->ReadString("InitialRow", text, PropertyBufferSize))
        {
            short initialRow;
            if (ParseButtonRow(text, initialRow))
            {
                imageButton->value = initialRow;
            }
        }
        return error;
    }
    delete *button;
    *button = nullptr;
    if (GetControlLoaderLogger()->reportInvalidThread)
    {
        LogFormatted(GetControlLoaderLogger(), "\r\n ");
        LogFormattedWithContinuationPrefix(GetControlLoaderLogger(), "No ImageType specified");
    }
    return g_iniInvalidIntegerError;
}

void VisitAdjacentResourceSlots(RepeatingScrollControl* control)
{
    ReleaseControlResource(BitmapResource, &control->buttonsImage);
    ReleaseControlResource(BitmapResource, &control->upButtonPressedImage);
    ReleaseControlResource(BitmapResource, &control->downButtonPressedImage);
}

const char* LoadScrollProperties(RepeatingScrollControl** control, CWindow* parent, TemplatePropertyReader* reader)
{
    if (!*control)
    {
        *control = new RepeatingScrollControl(parent);
    }
    LoadControlProperties(reinterpret_cast<CWindow**>(control), parent, reader);
    RepeatingScrollControl* scroll = *control;
    short coordinates[2] = {-1, -1};
    char buffer[PropertyBufferSize];
    char token[PropertyBufferSize];
    unsigned int transparentColor = -1;
    for (int index = 0; index != 3; ++index)
    {
        const char* key;
        CBitmap** image;
        if (index == 0)
        {
            key = "Buttons";
            image = &scroll->buttonsImage;
        }
        else if (index == 1)
        {
            key = "UpButtonPressed";
            image = &scroll->upButtonPressedImage;
        }
        else
        {
            key = "DownButtonPressed";
            image = &scroll->downButtonPressedImage;
        }
        *image = nullptr;
        if (!reader->ReadString(key, buffer, PropertyBufferSize) &&
            !g_resourceManager->AcquireResource(NamedBitmapResource, buffer,
                                                reinterpret_cast<unsigned int*>(image), -1))
        {
            char* coordinateText = SkipResourceName(buffer, token);
            if (index == 0)
            {
                char* remaining;
                ParseDelimitedToken(coordinateText, token, &remaining);
                if (ParseShort(token, &coordinates[0]))
                {
                    ParseShort(remaining, &coordinates[1]);
                }
            }
            else
            {
                ParseShortPair(coordinateText, coordinates);
            }
        }
        if (index == 0 || transparentColor == static_cast<unsigned int>(-1))
        {
            transparentColor = (*image)->GetPixel(coordinates[0], coordinates[1]);
        }
    }
    scroll->transparentColor = transparentColor;
    return nullptr;
}

void VisitMixedCategoryResourceSlots(CUIComboBox* control)
{
    if (&control->font)
    {
        ReleaseControlResource(FontResource, &control->font);
    }
    if (&control->fontOptions)
    {
        ReleaseControlResource(Category10Resource, &control->fontOptions);
    }
    if (&control->buttonImage)
    {
        ReleaseControlResource(BitmapResource, &control->buttonImage);
    }
    if (&control->imageOptions[2])
    {
        ReleaseControlResource(BitmapResource, &control->imageOptions[2]);
    }
    if (&control->imageOptions[0])
    {
        ReleaseControlResource(BitmapResource, &control->imageOptions[0]);
    }
    if (&control->imageOptions[1])
    {
        ReleaseControlResource(BitmapResource, &control->imageOptions[1]);
    }
    if (&control->imageOptions[3])
    {
        ReleaseControlResource(BitmapResource, &control->imageOptions[3]);
    }
}

const char* LoadUIComboBoxFromProperties(CWindow** output, CWindow* parent,
    TemplatePropertyReader* properties)
{
    if (!*output)
    {
        *output = new CUIComboBox(parent);
    }
    CUIComboBox* combo = static_cast<CUIComboBox*>(*output);
    LoadControlProperties(output, parent, properties);

    unsigned int background;
    unsigned int textColor = 0;
    unsigned int selectedColor = 0x00ffffff;
    unsigned int selectedBackground = 0;
    char value[kPropertyCapacity];
    char resourceValue[kPropertyCapacity];
    char discardedToken[kPropertyCapacity];
    short sample[3];

    ReadComboColor(properties, "BkColor", value, background);
    ReadComboColor(properties, "TextColor", value, textColor);
    ReadComboColor(properties, "SelColor", value, selectedColor);
    ReadComboColor(properties, "SelBgColor", value, selectedBackground);
    unsigned int firstFrameColor = background;
    unsigned int secondFrameColor = background;
    ReadComboColor(properties, "FrameColor1", value, firstFrameColor);
    ReadComboColor(properties, "FrameColor2", value, secondFrameColor);
    unsigned int fourthFrameColor = secondFrameColor;
    unsigned int thirdFrameColor = firstFrameColor;
    ReadComboColor(properties, "FrameColor3", value, thirdFrameColor);
    ReadComboColor(properties, "FrameColor4", value, fourthFrameColor);

    combo->font = nullptr;
    if (!properties->ReadString("Font", value, kPropertyCapacity))
    {
        g_resourceManager->AcquireResource(kFontResource, value, &combo->font, ~0u);
    }
    if (!combo->font)
    {
        return ReportMissingComboResource("Font not found");
    }

    combo->buttonImage = nullptr;
    ReadComboButtonImage(properties, "ButtonImage", resourceValue, value, discardedToken,
        &combo->buttonImage, sample);
    if (!combo->buttonImage)
    {
        return ReportMissingComboResource("ButtonImage not found");
    }

    combo->popupDialog = new ComboBoxPopupDialog(parent, combo);
    combo->popupDialog->ModifyFlags(3, 0, 0);
    combo->popupDialog->SetBounds(combo->bounds, 0, 0);

    ListFontMetrics metrics;
    int fontHeight = static_cast<int>(combo->font->GetListMetrics(&metrics)->height);
    int headerHeight = combo->buttonImage->height;
    if (headerHeight <= fontHeight)
    {
        headerHeight = static_cast<int>(combo->font->GetListMetrics(&metrics)->height);
    }
    headerHeight += kHeaderPadding;

    Rect16 bounds = ComboBounds(combo);
    bounds.bottom = static_cast<short>(bounds.top + headerHeight - 1);
    combo->layoutOptions = new CUIBkgnd(combo->popupDialog, &bounds, kHeaderStyle, kComboHeaderId, 0);
    SetComboHorizontalLayout(combo->layoutOptions, false);
    combo->layoutOptions->InitializeColors(&background, &firstFrameColor, &secondFrameColor, &thirdFrameColor, &fourthFrameColor);

    fontHeight = static_cast<int>(combo->font->GetListMetrics(&metrics)->height);
    int verticalInset = (headerHeight - fontHeight) / 2;
    int buttonWidth = combo->buttonImage->width / kImageStateCount;
    bounds.left += kTextInset;
    bounds.top += static_cast<short>(verticalInset);
    bounds.bottom -= static_cast<short>(verticalInset);
    bounds.right += static_cast<short>(-kTextInset - buttonWidth);
    combo->textControl = new CUITextW(combo->popupDialog, &bounds, kTextStyle,
        kComboTextId, combo->controlId);
    SetComboHorizontalLayout(combo->textControl, false);
    if (combo->GetFlags() & kReadOnlyTextFlag)
    {
        combo->textControl->ModifyFlags(kReadOnlyTextFlags, 0, 1);
    }
    combo->textControl->InitializeTextBuffer(combo->colorTable, kEditCapacity,
        reinterpret_cast<IndexedResourceReader*>(combo->font), nullptr, kUndoBytes);
    combo->textControl->UpdateOptionalTextSettings(&textColor, &selectedColor, &selectedBackground);

    Rect16 listBounds = ComboBounds(combo);
    listBounds.left = static_cast<short>(combo->bounds[2] - combo->buttonImage->width / kImageStateCount);
    listBounds.top += static_cast<short>((headerHeight - combo->buttonImage->height) / 2);
    listBounds.bottom = static_cast<short>(listBounds.top + combo->buttonImage->height - 1);
    combo->dropDownButton = new CUIButton(combo->popupDialog, &listBounds, 3, kComboTextId, combo->controlId);
    SetComboHorizontalLayout(combo->dropDownButton, true);
    combo->dropDownButton->SetImage(combo->buttonImage, PackComboSampleCoordinates(sample[0], sample[1]),
        PackComboSampleCoordinates(sample[1], sample[2]), "AABBC", 1);

    listBounds = ComboBounds(combo);
    listBounds.top += static_cast<short>(headerHeight);
    combo->listFrame = new CUIBkgnd(combo->popupDialog, &listBounds, kListFrameStyle, kComboListFrameId, 0);
    SetComboHorizontalLayout(combo->listFrame, false);
    combo->listFrame->InitializeColors(&background, &firstFrameColor, &secondFrameColor, &thirdFrameColor, &fourthFrameColor);

    unsigned int listWidth = static_cast<unsigned short>(combo->bounds[2] - combo->bounds[0]);
    ++listWidth;
    int lineHeight = static_cast<int>(combo->font->GetListMetrics(&metrics)->height + kUnitFloat);
    combo->listControl = new CUISList(combo->popupDialog, &listBounds, kListStyle, kComboListId,
        combo->controlId, kComboScrollId, listWidth, lineHeight);
    CUISList* list = combo->listControl;
    list->drawRowCallback = DrawListItem;
    list->measureItemCallback = MeasureListItem;
    list->font = combo->font;
    list->textSpacing = 0;
    SetComboHorizontalLayout(list, false);
    list->fontColors[0] = UnpackControlColor(textColor);
    list->itemBackgroundColors[0].reserved = 1;
    list->fontColors[4] = UnpackControlColor(selectedColor);
    list->itemBackgroundColors[4] = UnpackControlColor(selectedBackground);
    for (int index = 1; index < 4; ++index)
    {
        list->fontColors[index] = list->fontColors[index - 1];
    }
    for (int index = 1; index < 4; ++index)
    {
        list->itemBackgroundColors[index] = list->itemBackgroundColors[index - 1];
    }
    for (int index = 5; index < 8; ++index)
    {
        list->fontColors[index] = list->fontColors[index - 1];
    }
    for (int index = 5; index < 8; ++index)
    {
        list->itemBackgroundColors[index] = list->itemBackgroundColors[index - 1];
    }

    CBitmap* image = nullptr;
    ReadComboButtonImage(properties, "ScrollUpImage", resourceValue, value, discardedToken, &image, sample);
    int scrollWidth = image->width / kImageStateCount;
    if (!image)
    {
        return ReportMissingComboResource("ScrollUpImage not found");
    }
    bounds = listBounds;
    bounds.left = static_cast<short>(listBounds.right - scrollWidth);
    ++bounds.top;
    bounds.bottom = static_cast<short>(bounds.top + image->height);
    combo->auxiliaryControlId = new CUIButton(combo->popupDialog, &bounds, 2, kComboScrollUpId, kComboScrollId);
    SetComboHorizontalLayout(combo->auxiliaryControlId, true);
    combo->auxiliaryControlId->SetImage(image, sample[0], sample[1], "AABBC", 1);
    combo->imageOptions[0] = image;

    image = nullptr;
    char* downRemaining;
    if (!properties->ReadString("ScrollDownImage", value, kPropertyCapacity))
    {
        char* cursor = value;
        if (!g_resourceManager->AcquireResource(kBitmapResource, value, &image, ~0u))
        {
            ParseDelimitedToken(cursor, discardedToken, &cursor);
            if (cursor)
            {
                ParseDelimitedToken(cursor, resourceValue, &downRemaining);
                short coordinate;
                if (sscanf(resourceValue, "0x%hx", &coordinate) > 0 ||
                    sscanf(resourceValue, "%hd", &coordinate) > 0)
                {
                    sample[0] = coordinate;
                    ParseShort(downRemaining, &sample[1]);
                }
            }
        }
    }
    if (!image)
    {
        return ReportMissingComboResource("ScrollDownImage not found");
    }
    bounds = listBounds;
    bounds.left = static_cast<short>(listBounds.right - scrollWidth);
    bounds.top = static_cast<short>(bounds.bottom - image->height - 1);
    --bounds.bottom;
    combo->movingControl = new CUIButton(combo->popupDialog, &bounds, 2, kComboScrollDownId, kComboScrollId);
    SetComboHorizontalLayout(combo->movingControl, true);
    combo->movingControl->SetImage(image, sample[0], sample[1], "AABBC", 1);
    combo->imageOptions[1] = image;

    image = nullptr;
    if (!properties->ReadString("ScrollBack", resourceValue, kPropertyCapacity))
    {
        if (!g_resourceManager->AcquireResource(kBitmapResource, resourceValue, &image, ~0u))
        {
            const char* remaining;
            SkipComboResourceName(resourceValue, discardedToken, remaining);
            ParseShortPair(remaining, sample);
        }
    }
    unsigned int tileStart = reinterpret_cast<unsigned int>(downRemaining);
    unsigned int tileEnd = tileStart;
    unsigned int numericValue;
    if (!properties->ReadString("TileY1", resourceValue, kPropertyCapacity))
    {
        if (sscanf(resourceValue, "0x%lx", &numericValue) > 0 ||
            sscanf(resourceValue, "%lu", &numericValue) != 0)
        {
            tileStart = numericValue;
        }
    }
    if (!properties->ReadString("TileY2", resourceValue, kPropertyCapacity))
    {
        if (sscanf(resourceValue, "0x%lx", &numericValue) > 0 ||
            sscanf(resourceValue, "%lu", &numericValue) != 0)
        {
            tileEnd = numericValue;
        }
    }
    if (!image)
    {
        return ReportMissingComboResource("ScrollBack not found");
    }
    bounds = listBounds;
    bounds.left = static_cast<short>(listBounds.right - scrollWidth);
    bounds.right = static_cast<short>(bounds.left + image->width - 1);
    bounds.top = static_cast<short>(combo->auxiliaryControlId->bounds[3] + 1);
    bounds.bottom = static_cast<short>(combo->movingControl->bounds[1] - 1);
    combo->secondaryStretchControl = new CUIFrame(combo->popupDialog, &bounds, 2, kComboTrackId, 0);
    SetComboHorizontalLayout(combo->secondaryStretchControl, true);
    combo->secondaryStretchControl->InitializeImage(image, sample[0], sample[1], 1, 0,
        static_cast<unsigned short>(image->width - 1), tileStart, tileEnd);
    combo->imageOptions[3] = image;

    image = nullptr;
    if (!properties->ReadString("ThumbImage", resourceValue, kPropertyCapacity))
    {
        if (!g_resourceManager->AcquireResource(kBitmapResource, resourceValue, &image, ~0u))
        {
            const char* remaining;
            SkipComboResourceName(resourceValue, discardedToken, remaining);
            ParseShortPair(remaining, sample);
        }
    }
    if (!image)
    {
        return ReportMissingComboResource("ThumbImage not found");
    }
    bounds = listBounds;
    bounds.left = static_cast<short>(listBounds.right - scrollWidth);
    bounds.top = combo->auxiliaryControlId->bounds[3];
    bounds.bottom = combo->movingControl->bounds[1];
    combo->stretchControl = new CUIScroll(combo->popupDialog, &bounds, kScrollStyle, kComboScrollId, kComboListId);
    SetComboHorizontalLayout(combo->stretchControl, true);
    combo->stretchControl->ConfigureThumb(combo->auxiliaryControlId->controlId, combo->movingControl->controlId,
        image, sample[0], sample[1], "AABBC");
    combo->imageOptions[2] = image;
    combo->stretchControl->backgroundId = combo->secondaryStretchControl->controlId;
    parent->BringChildToFront(combo->popupDialog, 1);

    short expandedHeight = static_cast<short>(combo->bounds[3] - combo->bounds[1] + 1);
    combo->bounds[3] = static_cast<short>(combo->bounds[1] + headerHeight - 1);
    combo->expandedHeight = expandedHeight;
    if (!combo->listFrame || !combo->listControl || !combo->textControl || !combo->dropDownButton)
    {
        return g_iniInvalidIntegerError;
    }
    return nullptr;
}

void ComboBoxPopupDialog::Draw(void* renderer, Rect16* bounds)
{
    CUIDialog::Draw(renderer, bounds);
}

// Compiler gap: not proven equal to the original (different: 166 of 289 trials agree. First difference: call #37 to 0043ab90: stack argument 1 is 0x1001e500 in the original, 0x0 in the rebuilt). The game runs the original machine code for this function.
const char* LoadUIImgButtonFromProperties(CUIImgButton** output, CWindow* parent,
    TemplatePropertyReader* properties)
{
    if (!*output)
    {
        *output = new CUIImgButton(parent, nullptr, InitialControlFlags, 0, 0);
    }
    const char* error = LoadButtonProperties(reinterpret_cast<CUIButton**>(output), parent, properties);
    CUIImgButton* button =
        *output ? static_cast<CUIImgButton*>((*output)->CastTo(g_classNameCUIImgButton)) : nullptr;
    if (error)
    {
        return error;
    }

    char text[PropertyBufferSize] = "";
    char valueText[PropertyBufferSize];
    char defaultText[PropertyBufferSize];
    char colorToken[PropertyBufferSize];
    char leftProperty[PropertyBufferSize];
    char rightProperty[PropertyBufferSize];
    char fillProperty[PropertyBufferSize];
    char leftToken[PropertyBufferSize];
    char key[32];
    CFont* font = nullptr;
    int columns = 1;
    int rows = 1;
    long parsedFrames;
    unsigned short colorComponent;
    char* textRemainder;
    char* colorRemainder;
    char* rightColorRemainder;
    PropertyColor color;

    if (!properties->ReadString("XFrames", valueText, PropertyBufferSize))
    {
        if (sscanf(valueText, "0x%lx", &parsedFrames) > 0 ||
            sscanf(valueText, "%ld", &parsedFrames) > 0)
        {
            columns = parsedFrames;
        }
    }
    if (!properties->ReadString("YFrames", valueText, PropertyBufferSize))
    {
        if (sscanf(valueText, "0x%lx", &parsedFrames) > 0 ||
            sscanf(valueText, "%ld", &parsedFrames) > 0)
        {
            rows = parsedFrames;
        }
    }
    if (columns <= 0)
    {
        columns = 1;
    }
    if (rows <= 0)
    {
        rows = 1;
    }

    CImage* face;
    if (button->image)
    {
        CBitmapImage* image = new CBitmapImage;
        image->SetBitmap(button->image, columns, rows, 1);
        button->image = nullptr;
        image->transparentColor = button->transparentColor;
        face = image;
    }
    else
    {
        CButtonImage* rectangle = new CButtonImage;
        CUIImgButton* window = *output;
        unsigned int height = static_cast<unsigned short>(window->bounds[3] - window->bounds[1]) + 1;
        unsigned int width = static_cast<unsigned short>(window->bounds[2] - window->bounds[0]) + 1;
        rectangle->ConfigureImageDimensionsAndRows(width, height, columns, rows);
        face = static_cast<CImage*>(static_cast<CObject*>(rectangle));

        if (!properties->ReadString("ColorLeft", defaultText, PropertyBufferSize) &&
            ReadDefaultColor(defaultText, valueText, color, colorRemainder))
        {
            stl::fill_n(rectangle->lightColors, ButtonStateCount, color);
        }
        if (!properties->ReadString("ColorRight", defaultText, PropertyBufferSize) &&
            ReadDefaultColor(defaultText, valueText, color, colorRemainder))
        {
            stl::fill_n(rectangle->darkColors, ButtonStateCount, color);
        }
        if (!properties->ReadString("ColorFill", defaultText, PropertyBufferSize) &&
            ReadDefaultColor(defaultText, valueText, color, colorRemainder))
        {
            stl::fill_n(rectangle->fillColors, ButtonStateCount, color);
        }
        for (int state = 0; state < ButtonStateCount; ++state)
        {
            MakeStatePropertyKey(key, "ColorLeft", state);
            if (!properties->ReadString(key, leftProperty, PropertyBufferSize))
            {
                PropertyColor& stateColor = rectangle->lightColors[state];
                stateColor.alpha = 0;
                ParseDelimitedToken(leftProperty, leftToken, &colorRemainder);
                bool redParsed = ParseByte(leftToken, &stateColor.red) != 0;
                ParseDelimitedToken(colorRemainder, leftToken, &colorRemainder);
                if (redParsed && ParseByte(leftToken, &stateColor.green))
                {
                    ParseByte(colorRemainder, &stateColor.blue);
                }
            }
            MakeStatePropertyKey(key, "ColorRight", state);
            if (!properties->ReadString(key, rightProperty, PropertyBufferSize))
            {
                ReadStateColorWithInlineRed(rightProperty, valueText, rectangle->darkColors[state],
                    rightColorRemainder, colorComponent);
            }
            MakeStatePropertyKey(key, "ColorFill", state);
            if (!properties->ReadString(key, fillProperty, PropertyBufferSize))
            {
                PropertyColor& stateColor = rectangle->fillColors[state];
                stateColor.alpha = 0;
                ParseDelimitedToken(fillProperty, colorToken, &textRemainder);
                bool redParsed = ParseByte(colorToken, &stateColor.red) != 0;
                ParseDelimitedToken(textRemainder, colorToken, &textRemainder);
                if (redParsed && ParseByte(colorToken, &stateColor.green))
                {
                    ParseByte(textRemainder, &stateColor.blue);
                }
            }
        }
    }

    if (properties->ReadString("Font", fillProperty, PropertyBufferSize) ||
        g_resourceManager->AcquireResource(FontResource, fillProperty, &font, -1))
    {
        delete *output;
        *output = nullptr;
        return g_iniInvalidIntegerError;
    }

    if (!properties->ReadString("Text", text, PropertyBufferSize))
    {
        CTextImage* label = new CTextImage;
        label->Initialize(text, font, face);
        label->ownsFont = 0;
        face = static_cast<CImage*>(static_cast<CObject*>(label));

        if (!properties->ReadString("FontColor", defaultText, PropertyBufferSize) &&
            ReadDefaultColor(defaultText, colorToken, color, textRemainder))
        {
            stl::fill_n(label->textColors, ButtonStateCount, color);
        }
        if (!properties->ReadString("DisabledFontColor", defaultText, PropertyBufferSize) &&
            ReadDefaultColor(defaultText, colorToken, color, textRemainder))
        {
            label->textColors[button->stateFrameMap[DisabledButtonState]] = color;
        }

        if (!properties->ReadString("TextOffset", defaultText, PropertyBufferSize))
        {
            short offset[2];
            char* remainder = SplitFirstPropertyToken(defaultText, fillProperty);
            if (ParseShort(fillProperty, &offset[0]))
            {
                ParseShort(remainder, &offset[1]);
            }
            for (int state = 0; state < ButtonStateCount; ++state)
            {
                label->textOffsets[state][0] = offset[0];
                label->textOffsets[state][1] = offset[1];
            }
        }
        else
        {
            button->ModifyFlags(AutomaticTextPlacementFlag, 0, 1);
        }
        for (int state = 0; state < ButtonStateCount; ++state)
        {
            MakeStatePropertyKey(key, "FontColor", state);
            if (!properties->ReadString(key, fillProperty, PropertyBufferSize))
            {
                ReadStateColorWithInlineRed(fillProperty, valueText, label->textColors[state],
                    textRemainder, colorComponent);
            }
            MakeStatePropertyKey(key, "TextOffset", state);
            if (!properties->ReadString(key, rightProperty, PropertyBufferSize))
            {
                char* remainder = SplitFirstPropertyToken(rightProperty, leftProperty);
                if (ParseShort(leftProperty, &label->textOffsets[state][0]))
                {
                    ParseShort(remainder, &label->textOffsets[state][1]);
                }
            }
        }
    }

    if (face)
    {
        button->valueCount = face->GetCellHeight();
        button->frameWidth = face->GetWidth();
        button->frameHeight = face->GetRows();
        button->contentImage = static_cast<CTextImage*>(static_cast<CObject*>(face));
        bool transparent = face->HasTransparency() != 0;
        button->ModifyFlags(transparent ? TransparentControlFlag : 0,
            transparent ? 0 : TransparentControlFlag, 0);
    }

    *output = button;
    return nullptr;
}

void VisitOptionalExtendedResourceSlot(CUIFrame* frame)
{
    if (frame->image)
        g_resourceManager->ReleaseResource(9, reinterpret_cast<unsigned int*>(&frame->image));
}

const char* LoadUIFrameFromProperties(CUIFrame** output, CWindow* parent, TemplatePropertyReader* properties)
{
    if (!*output)
        *output = new CUIFrame(parent, nullptr, kInitialControlFlags, 0, 0);

    CUIFrame* frame = *output;
    const char* error = LoadControlProperties(reinterpret_cast<CWindow**>(output), parent, properties);

    char value[kPropertyBufferSize];
    char token[kPropertyBufferSize];
    CBitmap* bitmap = nullptr;
    if (properties->ReadString("Image", value, kPropertyBufferSize) ||
        g_resourceManager->AcquireResource(kBitmapResourceType, value, &bitmap, -1))
    {
        frame->cleanupCallback = nullptr;
        delete *output;
        *output = nullptr;
        return g_iniInvalidIntegerError;
    }

    short colorKeyX = -1;
    short colorKeyY = -1;
    {
        char imageName[kPropertyBufferSize];
        char* remainder = value;
        ParseDelimitedToken(remainder, imageName, &remainder);
        if (remainder)
        {
            char* colorKeyYText;
            ParseDelimitedToken(remainder, token, &colorKeyYText);
            if (ParseShort(token, &colorKeyX))
                ParseShort(colorKeyYText, &colorKeyY);
        }
    }

    short leftInset = 0;
    short rightInset = 0;
    short topInset = 0;
    short bottomInset = 0;
    if (!properties->ReadString("Dividers", token, kPropertyBufferSize))
    {
        char* remainder;
        ParseDelimitedToken(token, value, &remainder);
        bool isValid = ParseShort(value, &leftInset) != 0;
        ParseDelimitedToken(remainder, value, &remainder);
        isValid = isValid && ParseShort(value, &rightInset);
        ParseDelimitedToken(remainder, value, &remainder);
        if (isValid && ParseShort(value, &topInset))
            ParseShort(remainder, &bottomInset);
    }

    short rows = 1;
    if (!properties->ReadString("Rows", value, kPropertyBufferSize))
    {
        short parsedRows;
        if (sscanf(value, "0x%hx", &parsedRows) > 0 || sscanf(value, "%hd", &parsedRows) > 0)
            rows = parsedRows;
    }
    frame->InitializeImage(bitmap, colorKeyX, colorKeyY, rows, leftInset, rightInset, topInset, bottomInset);

    if (!properties->ReadString("InitialRow", value, kPropertyBufferSize))
    {
        short initialRow;
        if (sscanf(value, "0x%hx", &initialRow) > 0 || sscanf(value, "%hd", &initialRow) > 0)
            frame->frameIndex = initialRow;
    }
    return error;
}

void LoadUIBkgndFromProperties(CUIBkgnd** output, CWindow* parent, TemplatePropertyReader* properties)
{
    if (!*output)
    {
        *output = new CUIBkgnd(parent, nullptr, BackgroundControlStyle, 0, 0);
    }
    CUIBkgnd* background = *output;
    if (LoadControlProperties(reinterpret_cast<CWindow**>(output), parent, properties))
    {
        return;
    }

    background->flags |= BackgroundFrameFlags;
    PropertyColorParser parser;
    unsigned int fillColor;
    const unsigned int* selectedFill = nullptr;
    unsigned int borderColors[BackgroundBorderCount];
    const unsigned int* selectedBorders[BackgroundBorderCount] = {};
    if (!properties->ReadString("BkColor", parser.value, PropertyCapacity))
    {
        if (ParsePropertyColor(parser, parser.fill, false))
        {
            fillColor = PackControlColor(parser.fill);
            selectedFill = &fillColor;
        }
    }

    const char* borderKeys[] = { "FrameColor1", "FrameColor2", "FrameColor3", "FrameColor4" };
    IniColor* borders[] =
    {
        &parser.outerBorderStart,
        &parser.outerBorderEnd,
        &parser.innerBorderStart,
        &parser.innerBorderEnd
    };
    for (int border = 0; border < BackgroundBorderCount; ++border)
    {
        if (!properties->ReadString(borderKeys[border], parser.value, PropertyCapacity) &&
            ParsePropertyColor(parser, *borders[border], border == 1 || border == 2))
        {
            borderColors[border] = PackControlColor(*borders[border]);
            selectedBorders[border] = &borderColors[border];
        }
    }
    background->InitializeColors(
        selectedFill, selectedBorders[0], selectedBorders[1], selectedBorders[2], selectedBorders[3]);
}

const char* LoadUIDarkFrameFromProperties(CUIDarkFrame** output, CWindow* parent,
                                        TemplatePropertyReader* properties)
{
    if (!*output)
        *output = new CUIDarkFrame(parent, nullptr, 2, 0, 0);
    return LoadControlProperties(reinterpret_cast<CWindow**>(output), parent, properties);
}

void VisitOptionalUnalignedResourceSlot(CUIScroll* scroll)
{
    if (scroll->thumbImage)
        g_resourceManager->ReleaseResource(9, &scroll->thumbImage);
}

const char* LoadUIScrollFromProperties(CUIScroll** output, CWindow* parent, TemplatePropertyReader* properties)
{
    if (!*output)
        *output = new CUIScroll(parent, nullptr, InitialControlFlags, 0, 0);

    CUIScroll* scroll = *output;
    const char* error = LoadControlProperties(reinterpret_cast<CWindow**>(output), parent, properties);
    if (error)
        return error;

    scroll->ModifyFlags(LoadedScrollFlag, 0, true);

    CBitmap* thumbImage = nullptr;
    short sampleX = -1;
    short sampleY = -1;
    char text[PropertyCapacity];
    char token[PropertyCapacity];
    if (!properties->ReadString("Thumb", text, PropertyCapacity))
    {
        // The property is "image, x, y"; the sample point is optional.
        char* remainder = text;
        if (!g_resourceManager->AcquireResource(ScrollThumbBitmapResource, text, &thumbImage, -1))
        {
            ParseDelimitedToken(remainder, token, &remainder);
            if (remainder)
            {
                char* sampleYText;
                ParseDelimitedToken(remainder, token, &sampleYText);
                if (ParseShort(token, &sampleX))
                    ParseShort(sampleYText, &sampleY);
            }
        }
    }

    unsigned long backId;
    if (!properties->ReadString("BackID", text, PropertyCapacity) && !ScanControlId(text, &backId))
        ReadNamedControlId(properties, text, &backId);

    unsigned long forwardId;
    if (!properties->ReadString("ForwardID", text, PropertyCapacity) && !ScanControlId(text, &forwardId))
    {
        TemplatePropertyReader control(properties->database, properties->entry, text);
        ReadUnsignedLongProperty(&control, "Id", &forwardId);
        control.ReleaseResources();
    }

    char imageType[PropertyCapacity];
    error = properties->ReadString("ImageType", imageType, PropertyCapacity);
    if (error)
        return error;

    error = scroll->ConfigureThumb(backId, forwardId, thumbImage, sampleX, sampleY, imageType);
    if (error)
        return error;

    if (!properties->ReadString("BackgroundID", text, PropertyCapacity) && !ScanControlId(text, &scroll->backgroundId))
        ReadNamedControlId(properties, text, &scroll->backgroundId);
    return nullptr;
}

void VisitOptionalPairedResourceSlots(CUISList* list)
{
    if (list->font)
        g_resourceManager->ReleaseResource(FontResource, &list->font);
    if (list->alternateFont)
        g_resourceManager->ReleaseResource(FontResource, &list->alternateFont);
}

const char* LoadUISListFromProperties(CUISList** output, CWindow* parent, TemplatePropertyReader* properties)
{
    if (!*output)
        *output = new CUISList(parent, nullptr, ListControlStyle, 0, 0, 0, DefaultListExtent, DefaultListExtent);

    CUISList* list = *output;
    list->drawRowCallback = DrawCenteredWideListItem;
    list->measureItemCallback = MeasureWideListItem;
    const char* error = LoadControlProperties(reinterpret_cast<CWindow**>(output), parent, properties);

    list->flags |= WindowEnabled;
    if (!(list->flags & WindowLayoutMask))
        list->flags |= WindowLayoutMask;
    if (list->HasFlags(ListFillWidth))
        list->itemWidth = static_cast<short>(
            list->bounds[2] - list->horizontalItemSpacing - list->bounds[0] + 1);

    if (list->HasFlags(ListCenteredText))
    {
        list->ModifyFlags(0, ListCenteredText, 1);
        list->drawRowCallback = DrawCenteredWideListItem;
        list->measureItemCallback = MeasureWideListItem;
    }
    else
    {
        list->drawRowCallback = DrawListItem;
        list->measureItemCallback = MeasureListItem;
    }

    list->destroyItemCallback = nullptr;
    for (unsigned int state = SelectedListState; state < ListStateCount; ++state)
    {
        list->itemBackgroundColors[state] = IniColor{0, 0, 0, 0};
        list->fontColors[state] = IniColor{255, 255, 255, 0};
    }

    char fontValue[PropertyCapacity];
    char backgroundValue[PropertyCapacity];
    char fontToken[PropertyCapacity];
    char smallToken[PropertyCapacity];
    char* fontTail;
    char* backgroundTail;
    for (unsigned int state = 0; state < ListStateCount; ++state)
    {
        char key[52];
        BuildListStateProperty(key, state, "FontColor");
        if (!properties->ReadString(key, fontValue, PropertyCapacity))
            ReadInlineListColor(fontValue, fontToken, fontTail, list->fontColors[state]);

        BuildListStateProperty(key, state, "BkColor");
        if (!properties->ReadString(key, backgroundValue, PropertyCapacity))
            ReadInlineListColor(backgroundValue, smallToken, backgroundTail, list->itemBackgroundColors[state]);
    }

    short spacing = ListStateCount;
    if (!properties->ReadString("TextOffs", smallToken, PropertyCapacity) &&
        (sscanf(smallToken, "0x%hx", &spacing) > 0 || sscanf(smallToken, "%hd", &spacing) > 0))
        list->textSpacing = spacing;
    if (!properties->ReadString("IconOffs", smallToken, PropertyCapacity) &&
        (sscanf(smallToken, "0x%hx", &spacing) > 0 || sscanf(smallToken, "%hd", &spacing) > 0))
        list->imageSpacing = spacing;

    list->font = nullptr;
    bool fontLoaded = false;
    if (!properties->ReadString("Font", backgroundValue, PropertyCapacity))
        fontLoaded = g_resourceManager->AcquireResource(FontResource, backgroundValue, &list->font, -1) == 0;
    if (!fontLoaded)
    {
        delete *output;
        *output = nullptr;
        if (!g_logger)
            g_logger = new Logger();
        if (g_logger->reportInvalidThread)
        {
            if (!g_logger)
                g_logger = new Logger();
            LogFormatted(g_logger, "\r\n ");
            if (!g_logger)
                g_logger = new Logger();
            LogFormattedWithContinuationPrefix(g_logger, "List load Font field missing");
        }
        return g_iniInvalidIntegerError;
    }

    list->alternateFont = nullptr;
    if (!properties->ReadString("BoldFont", backgroundValue, PropertyCapacity))
        g_resourceManager->AcquireResource(FontResource, backgroundValue, &list->alternateFont, -1);

    if (!properties->ReadString("ScrollID", fontToken, PropertyCapacity))
    {
        unsigned long id;
        if (ScanUnsignedProperty(fontToken, &id))
            list->scrollbarId = id;
        else
        {
            TemplatePropertyReader reference(properties->database);
            reference.SelectEntry(properties->entry);
            reference.SelectSection(fontToken);
            ReadUnsignedLongProperty(&reference, "Id", &list->scrollbarId);
            reference.ReleaseResources();
        }
    }

    if (list->HasFlags(ListFontHeight))
    {
        ListFontMetrics metrics;
        list->itemHeight = static_cast<short>(list->font->GetListMetrics(&metrics)->height);
    }
    return error;
}

const char* LoadUITextWFromProperties(CUITextW** output, CWindow* parent, TemplatePropertyReader* properties)
{
    if (!*output)
    {
        *output = new CUITextW(parent, nullptr, kTextLoaderStyle, 0, 0);
    }
    CUITextW* edit = *output;
    const char* error = LoadCommonControlProperties(output, parent, properties);
    edit->flags |= kTextLoaderFlags;

    char value[kPropertyBufferCapacity];
    char text[kPropertyBufferCapacity];
    unsigned long number;
    if (!properties->ReadString("Width", value, kPropertyBufferCapacity) &&
        ScanUnsignedProperty(value, &number))
    {
        edit->textWidth = number;
    }
    else if (edit->flags & kTextAlignmentMask)
    {
        edit->flags |= kTextAutomaticWidthFlag;
    }

    IndexedResourceReader* font = nullptr;
    if (properties->ReadString("Font", value, kPropertyBufferCapacity) ||
        g_resourceManager->AcquireResource(kFontResourceType, value, &font, -1))
    {
        delete *output;
        *output = nullptr;
        return g_iniInvalidIntegerError;
    }

    number = 1;
    if (!properties->ReadString("MinNumber", value, kPropertyBufferCapacity) &&
        ScanSignedProperty(value, &number))
    {
        edit->minNumber = static_cast<int>(number);
    }
    if (!properties->ReadString("MaxNumber", value, kPropertyBufferCapacity) &&
        ScanSignedProperty(value, &number))
    {
        edit->maxNumber = static_cast<int>(number);
    }

    unsigned int bufferCapacity = kDefaultTextCapacity;
    if (!properties->ReadString("BufSize", value, kPropertyBufferCapacity) &&
        ScanUnsignedProperty(value, &number))
    {
        bufferCapacity = number;
    }
    unsigned int undoCapacity = kDefaultUndoCapacity;
    if (!properties->ReadString("UndoBufSize", value, kPropertyBufferCapacity) &&
        ScanUnsignedProperty(value, &number))
    {
        undoCapacity = number;
    }
    unsigned short* buffer = static_cast<unsigned short*>(
        GetMemoryPool()->Allocate(bufferCapacity * sizeof(unsigned short)));
    edit->InitializeTextBuffer(buffer, bufferCapacity, font, nullptr, undoCapacity);

    properties->ReadString("Type", text, kPropertyBufferCapacity);
    if (!CompareStringsIgnoreAsciiCase(
        UnsignedText(text), UnsignedText("EditW")))
    {
        edit->flags |= kEditableWideTextFlags;
    }
    if (!properties->ReadString("TextColor", value, kPropertyBufferCapacity))
    {
        ParseRgbColor(value, PackedTextColor(edit->textColor));
    }
    if (!properties->ReadString("SelTextColor", value, kPropertyBufferCapacity))
    {
        ParseRgbColor(value, PackedTextColor(edit->selectedTextColor));
    }
    if (!properties->ReadString("SelBkColor", value, kPropertyBufferCapacity))
    {
        ParseRgbColor(value, PackedTextColor(edit->selectionBackgroundColor));
    }
    if (!properties->ReadString("HScrollID", value, kPropertyBufferCapacity) &&
        !ParseUnsignedLong(value, &edit->horizontalScrollId))
    {
        ReadReferencedUnsigned(properties, value, &edit->horizontalScrollId);
    }
    ReadPropertyId(properties, "VScrollID", &edit->verticalScrollId);
    if (!properties->ReadString("Text", text, kPropertyBufferCapacity))
    {
        edit->SetText(text, 1);
    }
    return error;
}
