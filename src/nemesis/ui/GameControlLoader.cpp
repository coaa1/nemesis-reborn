#include "ui/GameControlLoader.h"

#include "base/Geometry.h"
#include "base/Logger.h"
#include "engine/ScriptArguments.h"
#include "engine/ScriptObjectList.h"
#include "game/ScriptAI.h"
#include "game/ScriptClass.h"
#include "game/Unit.h"
#include "graphics/Bitmap.h"
#include "graphics/MemoryDC.h"
#include "graphics/VXImage.h"
#include "resource/HandleObject.h"
#include "resource/IniConfiguration.h"
#include "resource/TemplatePropertyReader.h"
#include "ui/Button.h"
#include "ui/ComboBox.h"
#include "ui/Control.h"
#include "ui/ControlDefinitionLoader.h"
#include "ui/HelpViewer.h"
#include "ui/IconControl.h"
#include "ui/InterfaceWindow.h"
#include "ui/Menu.h"
#include "ui/MultiplayerLobby.h"
#include "ui/QueuedActionControl.h"
#include "ui/ScriptInterface.h"
#include "ui/ScrollControl.h"
#include "ui/SelectionGroupPanel.h"
#include "ui/SelectionHealthControl.h"
#include "ui/SelectionRequirement.h"
#include "ui/SelectionText.h"
#include "ui/TextControl.h"
#include "ui/UserInput.h"
#include "ui/Window.h"
#include "world/MapObject.h"

#include "stl/string.h"

namespace
{
const unsigned int kSelectionHelpMessage = 0x122;
const unsigned long DefaultScrollUpdateTime = 10;

Logger* GetControlPropertyLogger()
{
    if (!g_logger)
    {
        g_logger = new Logger;
    }
    return g_logger;
}

void LogControlPropertyError(const char* message)
{
    if (GetControlPropertyLogger()->reportInvalidThread)
    {
        LogFormatted(GetControlPropertyLogger(), "\r\n ");
        LogFormattedWithContinuationPrefix(GetControlPropertyLogger(), message);
    }
}

const unsigned int kUnrestricted = ~0u;
const unsigned int kMixedSelectionPlayerIndex = 15;
const unsigned int kPlayerIndexArgumentType = 0;
const unsigned int kActorPortraitFlag = 0x400000;
const int kWholeBitmapExtent = 32000;

#pragma pack(push, 1)
struct PortraitDrawOptions
{
    TaggedArgumentList arguments;
    unsigned char mode;
    unsigned char opacity;
    unsigned int flags;
};
#pragma pack(pop)

unsigned int GetOwnerIndex(unsigned short objectId)
{
    return static_cast<CVXScriptObj*>(ResolveHandle(objectId))->player->playerIndex;
}

// Index of the player owning the whole selection, or the mixed index when owners differ or nothing is selected.
unsigned int FindSelectionOwnerIndex()
{
    if (g_userInput->GetSelectionCount() <= 0)
    {
        return kMixedSelectionPlayerIndex;
    }

    ScriptObjectList selection;
    g_userInput->GetSelection()->CopySelectedObjectIds(&selection);
    unsigned int ownerIndex = GetOwnerIndex(selection.objectIds.front());
    for (unsigned short objectId : selection.objectIds)
    {
        if (GetOwnerIndex(objectId) != ownerIndex)
        {
            return kMixedSelectionPlayerIndex;
        }
    }
    return ownerIndex;
}

SharedBitmap* GetClassPortrait(const ScriptClassDefinition* display)
{
    return display->sharedBitmap;
}

SharedBitmap* FindSelectionPortrait()
{
    if (g_userInput->GetSelectionCount() == 1)
    {
        CVXUnit* unit = static_cast<CVXUnit*>(g_userInput->GetFirstSelectedObject());
        if (unit && (unit->dwFlags & kActorPortraitFlag) && unit->icon && unit->icon->portrait)
        {
            return unit->icon->portrait;
        }
        return g_userInput->GetFirstSelectedObject()->definition->sharedBitmap;
    }

    if (g_userInput->GetSelection()->GetObjectClasses().size() == 1)
    {
        return g_userInput->GetFirstSelectedObject()->definition->sharedBitmap;
    }
    return GetClassPortrait(g_userInput->GetSelectionDisplayClass());
}

enum DisplayCategory
{
    DisplayHolder = 1,
    DisplayQueue = 2,
    DisplayItems = 4,
    DisplayThumbnail = 16,
    DisplayHealth = 32,
    DisplayArmyHealth = 64,
    DisplayEmpty = 128
};

enum ControlResourceType
{
    ImageResource = 9,
    FontResource = 13
};

unsigned int ReadAffirmativeDisplayFlags(TemplatePropertyReader* reader)
{
    char text[256];
    unsigned int flags = 0;
    for (const DisplayFlagDefinition* definition = g_displayFlagDefinitions; definition->name; ++definition)
    {
        if (!reader->ReadString(definition->name, text, sizeof(text)) && !_stricmp(text, "yes"))
        {
            flags += definition->value;
        }
    }
    return flags;
}

enum PropertyResourceType
{
    FontPropertyResource = 13
};

const int ShortPropertyTextCapacity = 256;

enum
{
    ConfiguredControlStyle = 0x33,
    BitmapResourceType = 9,
    FontResourceType = 13,
    DefaultPlayerCount = 16,
    UnspecifiedImageCoordinate = -1
};

const unsigned int UnsampledImagePixel = ~0u;

Logger* GetConfiguredControlLoaderLogger()
{
    if (!g_logger)
    {
        g_logger = new Logger();
    }
    return g_logger;
}

void LogConfiguredControlPropertyError(const char* message)
{
    if (GetConfiguredControlLoaderLogger()->reportInvalidThread)
    {
        LogFormatted(GetConfiguredControlLoaderLogger(), "\r\n ");
        LogFormattedWithContinuationPrefix(GetConfiguredControlLoaderLogger(), message);
    }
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

const unsigned int DefaultScrollControlStyle = 2;

enum
{
    PropertyTextCapacity = 512,
    MenuTextFlags = 0x3000000,
    MenuIconFlags = 0x33,
    MenuContainerFlag = 0x100
};

void LocalizeControlProperty(TemplatePropertyReader* config, const char* property, char* text)
{
    if (config->ReadString(property, text, PropertyTextCapacity))
    {
        return;
    }
    char translationKey[PropertyTextCapacity];
    strcpy(translationKey, config->entry);
    strcat(translationKey, kSymbolAndTranslationKeySeparator);
    strcat(translationKey, config->section);
    g_gameLocalization->TranslateInPlace(text, PropertyTextCapacity, translationKey);
    IniConfiguration* database = reinterpret_cast<IniConfiguration*>(config->database);
    if (!database->SetString(config->section, property, text))
    {
        database->InsertEntry(config->section, property, text, nullptr, nullptr);
    }
}

Rect16 GetControlBounds(const CWindow* control)
{
    Rect16 bounds;
    bounds.left = control->bounds[0];
    bounds.top = control->bounds[1];
    bounds.right = control->bounds[2];
    bounds.bottom = control->bounds[3];
    return bounds;
}

void OffsetMenuBounds(Rect16& bounds, TemplatePropertyReader* properties)
{
    unsigned long offset = 0;
    ReadUnsignedLongProperty(properties, "topOffs", &offset);
    bounds.top += static_cast<short>(offset);
    offset = 0;
    ReadUnsignedLongProperty(properties, "bottomOffs", &offset);
    bounds.bottom += static_cast<short>(offset);
    offset = 0;
    ReadUnsignedLongProperty(properties, "leftOffs", &offset);
    bounds.left += static_cast<short>(offset);
    offset = 0;
    ReadUnsignedLongProperty(properties, "rightOffs", &offset);
    bounds.right += static_cast<short>(offset);
}
}

void SelectionPortraitControl::HandleInputMessage(unsigned int message, unsigned int argument)
{
    if (message == kSelectionHelpMessage)
    {
        stl::string help;
        if (g_userInput->GetSelection()->objectClasses.size() == 1)
        {
            help = g_userInput->GetFirstSelectedObject()->definition->help;
        }
        else
        {
            help = g_userInput->GetSelectionDisplayClass()->help;
        }

        if (parent)
        {
            CVXInterfaceWnd* interfaceWindow =
                static_cast<CVXInterfaceWnd*>(parent->CastTo(g_cvxInterfaceWndClassName));
            if (interfaceWindow && interfaceWindow->IsInputIdle())
            {
                ShowHelp(help.c_str(), nullptr);
            }
        }
    }

    CUIControl::HandleInputMessage(message, argument);
}

void SelectionPortraitControl::Draw(void* renderer, Rect16* clipBounds)
{
    if (!g_userInput)
    {
        return;
    }

    ScriptClassDefinition* display = g_userInput->GetSelectionDisplayClass();
    if (!display)
    {
        return;
    }

    unsigned int requiredFlags = displaySettings.requiredSelectionFlags;
    if (requiredFlags != kUnrestricted && (display->selectionFlags & requiredFlags) != requiredFlags)
    {
        return;
    }

    unsigned int selectionMask = displaySettings.selectionMaskIndex == kUnrestricted
        ? displaySettings.selectionMask
        : display->resourceStorage[displaySettings.selectionMaskIndex].playerMask;
    if (!IsSelectionMaskAllowed(selectionMask))
    {
        return;
    }

    unsigned int ownerIndex = FindSelectionOwnerIndex();
    if (backImage)
    {
        PortraitDrawOptions options = {};
        options.opacity = 100;
        options.arguments.Append(kPlayerIndexArgumentType, ownerIndex + 1);
        backImage->DrawWithOptions(renderer, bounds[0], bounds[1], &options);
    }

    SharedBitmap* portrait = FindSelectionPortrait();
    if (!portrait)
    {
        return;
    }

    unsigned int cornerColor = portrait->GetBitmap()->GetPixel(0, 0);
    static_cast<CDC*>(renderer)->DrawBitmapRegion(portrait->GetBitmap(),
        static_cast<unsigned short>(bounds[0]), static_cast<unsigned short>(bounds[1]),
        kWholeBitmapExtent, kWholeBitmapExtent, 0, 0, cornerColor, 0);
}

__declspec(noinline) unsigned int ReadDisplayFlags(TemplatePropertyReader* reader)
{
    return ReadAffirmativeDisplayFlags(reader);
}

void LoadDisplaySettingsFromProperties(DisplaySettings* settings, TemplatePropertyReader* reader)
{
    char text[256];
    unsigned int categories = 0;
    if (!reader->ReadString("empty", text, sizeof(text)))
    {
        categories = DisplayEmpty;
    }
    if (!reader->ReadString("queue", text, sizeof(text)))
    {
        categories |= DisplayQueue;
    }
    if (!reader->ReadString("items", text, sizeof(text)))
    {
        categories |= DisplayItems;
    }
    if (!reader->ReadString("holder", text, sizeof(text)))
    {
        categories |= DisplayHolder;
    }
    if (!reader->ReadString("thumbnail", text, sizeof(text)))
    {
        categories |= DisplayThumbnail;
    }
    if (!reader->ReadString("health", text, sizeof(text)))
    {
        categories |= DisplayHealth;
    }
    if (!reader->ReadString("armyhealth", text, sizeof(text)))
    {
        categories |= DisplayArmyHealth;
    }
    settings->categoryMask = categories ? categories : ~0u;
    settings->flags = ReadAffirmativeDisplayFlags(reader);
    ReadUnsignedLongProperty(reader, "Value", &settings->value);
}

const char* LoadSelectionHealthFromProperties(
    QueuedActionControl** output, CWindow* parent, TemplatePropertyReader* reader)
{
    if (!*output)
    {
        *output = new QueuedActionControl(parent);
    }
    QueuedActionControl* control = *output;
    if (!LoadPropertyResource(reader, "Font", FontPropertyResource,
                              reinterpret_cast<unsigned int*>(&control->countFont)))
    {
        LogControlPropertyError("'Font' key not found while loading a 'SelectionHealth' control!");
        return g_iniInvalidIntegerError;
    }
    if (!ReadRgbColorProperty(reader, "TextColor", &control->countTextColor))
    {
        LogControlPropertyError("'TextColor' key not found while loading a 'QueueVisualization' control!");
    }
    if (!ReadUnsignedLongProperty(reader, "IconWidth", &control->itemWidth))
    {
        LogControlPropertyError("'IconWidth' key not found while loading a 'QueueVisualization' control!");
        return g_iniInvalidIntegerError;
    }
    if (!ReadUnsignedLongProperty(reader, "IconHeight", &control->hitHeight))
    {
        LogControlPropertyError("'IconHeight' key not found while loading a 'QueueVisualization' control!");
        return g_iniInvalidIntegerError;
    }
    if (!ReadUnsignedLongProperty(reader, "MinIconSpace", &control->minimumGap))
    {
        LogControlPropertyError("'MinIconSpace' key not found while loading a 'QueueVisualization' control!");
        return g_iniInvalidIntegerError;
    }
    if (!ReadUnsignedLongProperty(reader, "MaxIconSpace", &control->maximumGap))
    {
        LogControlPropertyError("'MaxIconSpace' key not found while loading a 'QueueVisualization' control!");
        return g_iniInvalidIntegerError;
    }
    if (!ReadUnsignedLongProperty(reader, "HealthWidth", &control->progressBarWidth) ||
        !ReadUnsignedLongProperty(reader, "IconYPosition", &control->iconYOffset))
    {
        LogControlPropertyError("'IconYPosition' key not found while loading a 'QueueVisualization' control!");
        return g_iniInvalidIntegerError;
    }
    if (!ReadUnsignedLongProperty(reader, "HealthBarYPosition", &control->progressBarYOffset))
    {
        LogControlPropertyError("'HealthBarYPosition' key not found while loading a 'QueueVisualization' control!");
        return g_iniInvalidIntegerError;
    }
    if (!ReadUnsignedLongProperty(reader, "NumberYPosition", &control->countTextYOffset))
    {
        LogControlPropertyError("'NumberYPosition' key not found while loading a 'QueueVisualization' control!");
        return g_iniInvalidIntegerError;
    }
    short imageCoordinates[2];
    if (!LoadPropertyImageWithCoordinates(reader, "GradientImage", &control->progressBarBitmap, imageCoordinates))
    {
        LogControlPropertyError(
            "'GradientImage' key not found or has invalid value while loading a 'QueueVisualization' control!");
        return g_iniInvalidIntegerError;
    }
    char reverseDrawText[ShortPropertyTextCapacity];
    control->drawIconLast = !reader->ReadString("ReverseDraw", reverseDrawText, sizeof(reverseDrawText));
    control->selectionFlags = ReadDisplayFlags(reader);
    return LoadControlProperties(reinterpret_cast<CWindow**>(output), parent, reader);
}

void SubmitDisplayResourceReferences(SelectionBoundActionControl* control)
{
    g_resourceManager->ReleaseResource(ImageResource, &control->firstItemOverlay);
    g_resourceManager->ReleaseResource(ImageResource, &control->queueOverlay);
    g_resourceManager->ReleaseResource(ImageResource, &control->progressBarBitmap);
    g_resourceManager->ReleaseResource(FontResource, &control->countFont);
}

const char* LoadBuildingQueueFromProperties(
    SelectionBoundActionControl** output, CWindow* parent, TemplatePropertyReader* reader)
{
    if (!*output)
    {
        *output = new SelectionBoundActionControl(parent);
    }
    SelectionBoundActionControl* control = *output;
    short coordinates[2];
    if (!LoadPropertyImageWithCoordinates(reader, "TrainFrameImage", &control->firstItemOverlay, coordinates))
    {
        LogControlPropertyError(
            "'TrainFrameImage' key not found or has invalid value while loading a 'BuildingQueue' control!");
        return g_iniInvalidIntegerError;
    }
    if (!LoadPropertyImageWithCoordinates(reader, "WaitFrameImage", &control->queueOverlay, coordinates))
    {
        LogControlPropertyError(
            "'WaitFrameImage' key not found or has invalid value while loading a 'BuildingQueue' control!");
        return g_iniInvalidIntegerError;
    }
    char imageName[256];
    if (!reader->ReadString("BackImage", imageName, sizeof(imageName)) &&
        !LoadRLEImage(imageName, &control->selectionImage))
    {
        LoadDisplaySettingsFromProperties(
            control ? reinterpret_cast<DisplaySettings*>(&control->selectionRequirement) : nullptr, reader);
        return LoadSelectionHealthFromProperties(reinterpret_cast<QueuedActionControl**>(output), parent, reader);
    }
    LogControlPropertyError("'BackImage' key not found or has invalid value while loading a 'UIHolder' control!");
    control->selectionImage = nullptr;
    return g_iniInvalidIntegerError;
}

void SubmitResourceReferencesAndDestroyOwnedObject(SelectionGroupPanel* control)
{
    g_resourceManager->ReleaseResource(ImageResource, &control->selectionFrameImage);
    g_resourceManager->ReleaseResource(ImageResource, &control->noSelectionFrameImage);
    if (control->backImage)
    {
        delete control->backImage;
        control->backImage = nullptr;
    }
    g_resourceManager->ReleaseResource(ImageResource, &control->progressBarBitmap);
    g_resourceManager->ReleaseResource(FontResource, &control->countFont);
}

const char* LoadUIHolderFromProperties(
    SelectionGroupPanel** output, CWindow* parent, TemplatePropertyReader* reader)
{
    if (!*output)
    {
        *output = new SelectionGroupPanel(parent);
    }
    SelectionGroupPanel* control = *output;
    short coordinates[2];
    if (!LoadPropertyImageWithCoordinates(reader, "SelFrameImage", &control->selectionFrameImage, coordinates) ||
        !LoadPropertyImageWithCoordinates(reader, "NoSelFrameImage", &control->noSelectionFrameImage, coordinates))
    {
        LogControlPropertyError("'SelFrameImage' key not found or has invalid value while loading a 'UIHolder' control!");
        return g_iniInvalidIntegerError;
    }
    char imageName[256];
    if (!reader->ReadString("BackImage", imageName, sizeof(imageName)) &&
        !LoadRLEImage(imageName, &control->backImage))
    {
        LoadDisplaySettingsFromProperties(
            control ? reinterpret_cast<DisplaySettings*>(&control->displaySettings) : nullptr, reader);
        return LoadSelectionHealthFromProperties(reinterpret_cast<QueuedActionControl**>(output), parent, reader);
    }
    LogControlPropertyError("'BackImage' key not found or has invalid value while loading a 'UIHolder' control!");
    control->backImage = nullptr;
    return g_iniInvalidIntegerError;
}

const char* LoadIconFromProperties(
    CWindow** output, CWindow* parent, TemplatePropertyReader* reader)
{
    if (!*output)
    {
        *output = new SentinelIndexIconControl(parent, 0, ConfiguredControlStyle, 0, 0);
    }

    SentinelIndexIconControl* volatile control = static_cast<SentinelIndexIconControl*>(*output);
    short coordinates[2] = {UnspecifiedImageCoordinate, UnspecifiedImageCoordinate};
    if (!LoadPropertyImageWithCoordinates(reader, "Image", &control->image, coordinates))
    {
        LogConfiguredControlPropertyError("Icon not found while loading an 'Icon' control!");
        return g_iniInvalidIntegerError;
    }

    control->sampledPixel = coordinates[0] < 0 || coordinates[1] < 0
        ? UnsampledImagePixel : control->image->GetPixel(coordinates[0], coordinates[1]);
    LoadDisplaySettingsFromProperties(control ? &control->displaySettings : nullptr, reader);
    return LoadControlProperties(output, parent, reader);
}

const char* LoadDisplayConfiguredControlFromProperties(
    CWindow** output, CWindow* parent, TemplatePropertyReader* reader)
{
    if (!*output)
    {
        *output = new SentinelIndexControl(parent, 0, ConfiguredControlStyle, 0);
    }
    SentinelIndexControl* control = static_cast<SentinelIndexControl*>(*output);
    LoadDisplaySettingsFromProperties(control ? &control->displaySettings : nullptr, reader);
    return LoadControlProperties(output, parent, reader);
}

const char* LoadDisplayConfiguredTextControlFromProperties(
    CUITextW** output, CWindow* parent, TemplatePropertyReader* reader)
{
    if (!*output)
    {
        *output = new IndexedTextControl(reinterpret_cast<int>(parent), 0, ConfiguredControlStyle, 0);
    }
    IndexedTextControl* control = static_cast<IndexedTextControl*>(*output);
    LoadDisplaySettingsFromProperties(
        control ? reinterpret_cast<DisplaySettings*>(&control->allowedPlayerMask) : nullptr, reader);
    return LoadUITextWFromProperties(output, parent, reader);
}

void SubmitOffsetResourceReference(SentinelIndexIconControl* control)
{
    g_resourceManager->ReleaseResource(BitmapResourceType, &control->image);
}

void DestroyAndClearOwnedObject(SelectionPortraitControl* control)
{
    if (control->backImage)
    {
        delete control->backImage;
        control->backImage = nullptr;
    }
}

const char* LoadSelectionPortraitFromProperties(
    SelectionPortraitControl** output, CWindow* parent, TemplatePropertyReader* reader)
{
    if (!*output)
    {
        *output = new SelectionPortraitControl(parent);
    }
    SelectionPortraitControl* control = *output;
    char imageName[256];
    if (!reader->ReadString("BackImage", imageName, sizeof(imageName)) &&
        !LoadRLEImage(imageName, &control->backImage))
    {
        LoadDisplaySettingsFromProperties(
            control ? reinterpret_cast<DisplaySettings*>(&control->displaySettings) : nullptr, reader);
        return LoadControlProperties(reinterpret_cast<CWindow**>(output), parent, reader);
    }
    LogControlPropertyError("'BackImage' key not found or has invalid value while loading a 'UIHolder' control!");
    control->backImage = nullptr;
    return g_iniInvalidIntegerError;
}

const char* LoadSelectionCaptionProperties(
    CUITextW** output, CWindow* parent, TemplatePropertyReader* reader)
{
    if (!*output)
    {
        *output = new SelectionCaptionControl(parent);
    }
    SelectionCaptionControl* control = static_cast<SelectionCaptionControl*>(*output);
    LoadDisplaySettingsFromProperties(control ? &control->displaySettings : nullptr, reader);
    return LoadUITextWFromProperties(output, parent, reader);
}

const char* LoadSelectionRatioProperties(
    CUITextW** output, CWindow* parent, TemplatePropertyReader* reader)
{
    if (!*output)
    {
        *output = new SelectionRatioText(parent);
    }
    SelectionRatioText* control = static_cast<SelectionRatioText*>(*output);
    LoadDisplaySettingsFromProperties(control ? &control->displaySettings : nullptr, reader);
    return LoadUITextWFromProperties(output, parent, reader);
}

const char* LoadSelectionValueBarFromProperties(
    CWindow** output, CWindow* parent, TemplatePropertyReader* reader)
{
    if (!*output)
    {
        *output = new SelectionValueBar(parent);
    }
    SelectionValueBar* control = static_cast<SelectionValueBar*>(*output);
    LoadDisplaySettingsFromProperties(control ? &control->displaySettings : nullptr, reader);

    short coordinates[2];
    const char* errorMessage;
    if (!LoadPropertyImageWithCoordinates(reader, "GradientImage", &control->indicatorImage, coordinates))
    {
        errorMessage = "'GradientImage' key not found or has invalid value while loading a 'SelectionHealth' control!";
    }
    else if (!ReadLongProperty(reader, "ArmyHealthBar", &control->useSelectedObjectUnits))
    {
        errorMessage = "'ArmyHealthBar' key not found while loading a 'SelectionHealth' control!";
    }
    else if (!LoadPropertyResource(reader, "Font", FontResourceType, &control->fontResource))
    {
        errorMessage = "'Font' key not found while loading a 'SelectionHealth' control!";
    }
    else
    {
        return LoadControlProperties(output, parent, reader);
    }
    LogConfiguredControlPropertyError(errorMessage);
    return g_iniInvalidIntegerError;
}

void SubmitPairedOffsetResourceReferences(SelectionValueBar* control)
{
    g_resourceManager->ReleaseResource(BitmapResourceType, &control->indicatorImage);
    g_resourceManager->ReleaseResource(FontResourceType, &control->fontResource);
}

const char* LoadUIPlayerComboBoxFromProperties(CWindow** output, CWindow* parent,
    TemplatePropertyReader* reader)
{
    if (!*output)
    {
        *output = new CVXUIPlayerComboBox(parent, kDefaultPlayerCount);
    }
    CVXUIPlayerComboBox* control = static_cast<CVXUIPlayerComboBox*>(*output);
    unsigned long numberPlayers;
    if (ReadUnsignedLongProperty(reader, "NumberPlayers", &numberPlayers))
    {
        control->numberPlayers = numberPlayers;
    }
    return LoadUIComboBoxFromProperties(output, parent, reader);
}

// Compiler gap: not proven equal to the original (different: 231 of 269 trials agree. First difference: call #4 to 00000011: stack argument 2 is 0x10006600 in the original, 0x0 in the rebuilt). The game runs the original machine code for this function.
const char* LoadUIBmpScrollCtlFromProperties(
    CVXUIBmpScrollCtl** control, CWindow* parent, TemplatePropertyReader* config)
{
    if (!*control)
    {
        *control = new CVXUIBmpScrollCtl(parent, nullptr, DefaultScrollControlStyle, 0, 0);
    }

    const char* error = LoadControlProperties(reinterpret_cast<CWindow**>(control), parent, config);
    if (error)
    {
        return error;
    }

    CVXUIBmpScrollCtl* scroll = *control;
    CBitmap* image;
    short coordinates[2];
    if (!LoadPropertyImageWithCoordinates(config, "Image", &image, coordinates))
    {
        LogControlPropertyError("Image not found while loading a 'BmpScroll' control!");
        return g_iniInvalidIntegerError;
    }

    short speed;
    if (!ReadShortProperty(config, "Speed", &speed))
    {
        LogControlPropertyError("'Speed' key not found or has invalid value while loading a 'BmpScroll' control!");
        return g_iniInvalidIntegerError;
    }

    unsigned long updateTime = DefaultScrollUpdateTime;
    ReadUnsignedLongProperty(config, "UpdateTime", &updateTime);
    return scroll->StartScrolling(image, static_cast<unsigned short>(speed), updateTime);
}

void SubmitEmbeddedResourceReference(CVXUIBmpScrollCtl* control)
{
    g_resourceManager->ReleaseResource(BitmapResourceType, &control->bitmap);
}

__declspec(noinline) const char* LoadLocalizedUITextWFromProperties(
    CUITextW** control, CWindow* parent, TemplatePropertyReader* config)
{
    char text[PropertyTextCapacity] = {};
    LocalizeControlProperty(config, "Text", text);
    return LoadUITextWFromProperties(control, parent, config);
}

const char* LoadLocalizedUIImgButtonFromProperties(
    CUIImgButton** control, CWindow* parent, TemplatePropertyReader* config)
{
    char text[PropertyTextCapacity];
    LocalizeControlProperty(config, "Text", text);
    return LoadUIImgButtonFromProperties(control, parent, config);
}

const char* LoadLocalizedButtonProperties(
    CUIButton** control, CWindow* parent, TemplatePropertyReader* config)
{
    char text[PropertyTextCapacity];
    LocalizeControlProperty(config, "HelpText", text);
    return LoadButtonProperties(control, parent, config);
}

const char* LoadBuildingQueueControlFromProperties(
    ItemInventoryControl** control, CWindow* parent, TemplatePropertyReader* config)
{
    if (!*control)
    {
        *control = new ItemInventoryControl(parent);
    }
    ItemInventoryControl* buildingQueue = *control;
    short coordinates[2];
    if (!LoadPropertyImageWithCoordinates(config, "BackImage", &buildingQueue->backImage, coordinates))
    {
        LogControlPropertyError(
            "'BackImage' key not found or has invalid value while loading a 'BuildingQueue' control!");
        return g_iniInvalidIntegerError;
    }
    if (!LoadPropertyImageWithCoordinates(config, "BackGlowImage", &buildingQueue->backGlowImage, coordinates))
    {
        LogControlPropertyError(
            "'BackGlowImage' key not found or has invalid value while loading a 'BuildingQueue' control!");
        return g_iniInvalidIntegerError;
    }
    ReadUnsignedLongProperty(config, "GlowInterval", &buildingQueue->glowInterval);
    ReadUnsignedLongProperty(config, "GlowPeriod", &buildingQueue->glowPeriod);
    LoadDisplaySettingsFromProperties(buildingQueue ? &buildingQueue->displaySettings : nullptr, config);
    return LoadSelectionHealthFromProperties(reinterpret_cast<QueuedActionControl**>(control), parent, config);
}

void SubmitAdjacentResourceReferences(ItemInventoryControl* control)
{
    g_resourceManager->ReleaseResource(BitmapResourceType, &control->backImage);
    g_resourceManager->ReleaseResource(BitmapResourceType, &control->backGlowImage);
}

const char* LoadPairedIdDisplayControlProperties(
    SelectionSplitActionControl** control, CWindow* parent, TemplatePropertyReader* config)
{
    if (!*control)
    {
        *control = new SelectionSplitActionControl(parent);
    }
    SelectionSplitActionControl* display = *control;
    ReadPropertyId(config, "Id1", &display->firstControlId);
    ReadPropertyId(config, "Id2", &display->secondControlId);
    LoadDisplaySettingsFromProperties(display ? &display->displaySettings : nullptr, config);
    return LoadControlProperties(reinterpret_cast<CWindow**>(control), parent, config);
}

const char* LoadUIMenuBackFromProperties(
    CVXUIMenuBack** output, CWindow* parent, TemplatePropertyReader* properties)
{
    if (!*output)
    {
        *output = new CVXUIMenuBack(parent);
    }
    CVXUIMenuBack* menu = *output;
    menu->ModifyFlags(0, MenuContainerFlag, 1);
    LoadUIDarkFrameFromProperties(&menu->darkFrame, parent, properties);
    menu->darkFrame->cleanupCallback = nullptr;
    LoadUIFrameFromProperties(&menu->backgroundFrame, parent, properties);
    menu->backgroundFrame->cleanupCallback = VisitOptionalExtendedResourceSlot;
    LoadLocalizedUITextWFromProperties(&menu->layoutAnchor, parent, properties);
    menu->layoutAnchor->cleanupCallback = ReleaseControlFontAndBuffer;
    ReadUnsignedLongProperty(properties, "Id", &menu->controlId);
    ReadUnsignedLongProperty(properties, "TextId", &menu->layoutAnchor->controlId);
    menu->backgroundFrame->controlId = 0;
    menu->darkFrame->controlId = 0;
    Rect16 bounds = GetControlBounds(menu->backgroundFrame);
    OffsetMenuBounds(bounds, properties);
    menu->backgroundFrame->SetBounds(&bounds, 1, 0);
    CUITextW* text = menu->layoutAnchor;
    text->ModifyFlags(MenuTextFlags, 0, 1);
    text->textWidth = static_cast<short>(text->bounds[2] - text->bounds[0] + 1);
    bounds = GetControlBounds(text);
    unsigned long textOffset = 0;
    ReadUnsignedLongProperty(properties, "TextYPos", &textOffset);
    bounds.top += static_cast<short>(textOffset);
    float fontMetrics[4];
    float* metrics = text->font->CopySelectedEntryIntegersAsFloats(fontMetrics);
    bounds.bottom = static_cast<short>(static_cast<int>(metrics[0]) + bounds.top + 2);
    text->SetBounds(&bounds, 1, 0);
    ReadUnsignedLongProperty(properties, "BulletYPos", reinterpret_cast<unsigned long*>(&menu->verticalOffset));
    ReadUnsignedLongProperty(properties, "BulletTextDist", reinterpret_cast<unsigned long*>(&menu->horizontalSpacing));
    for (int side = 0; side < 2; ++side)
    {
        SentinelIndexIconControl*& icon = side == 0 ? menu->leftControl : menu->rightControl;
        icon = new SentinelIndexIconControl(parent, 0, MenuIconFlags, 0, 0);
        icon->sampledPixelEnabled = 1;
        icon->cleanupCallback = SubmitOffsetResourceReference;
        short coordinates[3] = { -1, -1 };
        if (!LoadPropertyImageWithCoordinates(
            properties, side == 0 ? "LeftImage" : "RightImage", &icon->image, coordinates))
        {
            LogControlPropertyError(side == 0
                ? "LeftIcon not found while loading an 'MenuFrame' control!"
                : "RightIcon not found while loading an 'MenuFrame' control!");
            return g_iniInvalidIntegerError;
        }
        icon->sampledPixel = coordinates[0] >= 0 && coordinates[1] >= 0
            ? icon->image->GetPixel(coordinates[0], coordinates[1]) : ~0u;
    }
    menu->LayoutFlankingControls();
    return nullptr;
}
