#include "ui/SpecialsControl.h"

#include "base/Geometry.h"
#include "base/Object.h"
#include "editor/BuildingImportDialog.h"
#include "editor/ObjectProperties.h"
#include "game/PlayerProfile.h"
#include "game/ScriptAI.h"
#include "game/ScriptClass.h"
#include "game/ScriptEnvironment.h"
#include "game/Unit.h"
#include "graphics/VXImage.h"
#include "resource/IniConfiguration.h"
#include "resource/TemplatePropertyReader.h"
#include "ui/Button.h"
#include "ui/Control.h"
#include "ui/ControlDefinitionLoader.h"
#include "ui/HelpViewer.h"
#include "ui/MultiplayerLobby.h"
#include "ui/SelectionController.h"
#include "ui/TextControl.h"
#include "ui/Window.h"

#include "stl/algorithm.h"
#include "stl/memory.h"
#include "stl/string.h"

namespace
{
const unsigned int kVisibleFlag = 2;
const unsigned int kSpecialFlagMask = 0xffff;
const unsigned int kSpecialFlagCount = 13;
const unsigned int kFeedingSpecialId = 14;
const unsigned int kSpecialImageResourceType = 9;
const unsigned int kHelpDelay = 500;
const int kFallbackFaction = 5;

enum SpecialInputMessage
{
    BeginHelpTiming = 1,
    CancelHelpTrigger = 2,
    ArmHelpTrigger = 0x121,
    CheckHelpTrigger = 0x122
};

bool ContainsSpecialPoint(const Rect16& bounds, const Point16& point)
{
    return point.x >= bounds.left && point.x <= bounds.right &&
        point.y >= bounds.top && point.y <= bounds.bottom;
}

void SetSpecialChildrenVisible(CWindow* control, bool visible)
{
    const unsigned int setBits = visible ? kVisibleFlag : 0;
    const unsigned int clearBits = visible ? 0 : kVisibleFlag;
    control->ModifyFlags(setBits, clearBits, 1);
    for (CWindow* child = control->lastChild; child; child = child->previousSibling)
    {
        child->ModifyFlags(setBits, clearBits, 1);
    }
}

const unsigned int WindowVisible = 2;

// Releases the reader's template resources on every way out.
struct ScopedPropertyReader : TemplatePropertyReader
{
    ScopedPropertyReader(IniFile* source, const char* parameterSection)
        : TemplatePropertyReader(source, parameterSection, nullptr)
    {
    }

    ~ScopedPropertyReader()
    {
        ReleaseResources();
    }
};

// IniConfiguration is the lookup view of a loaded IniFile.
const IniSectionKey* FindSection(IniFile& file, const char* name)
{
    return reinterpret_cast<IniConfiguration&>(file).FindSection(name);
}

IniRecord* GetFirstRecord(const IniSectionKey* section)
{
    return reinterpret_cast<IniRecord*>(ReadOptionalRecordResultWord(reinterpret_cast<const IniRecord*>(section)));
}

IniRecord* GetNextRecord(const IniRecord* record)
{
    return reinterpret_cast<IniRecord*>(ReadOptionalRecordLeadingWord(record));
}

const Rect16& GetControlBounds(const CWindow& control)
{
    return reinterpret_cast<const Rect16&>(control.bounds);
}

bool HasArea(const Rect16& bounds)
{
    return bounds.left <= bounds.right && bounds.top <= bounds.bottom;
}

void WidenBounds(Rect16& area, const Rect16& added)
{
    area.left = stl::min(area.left, added.left);
    area.top = stl::min(area.top, added.top);
    area.right = stl::max(area.right, added.right);
    area.bottom = stl::max(area.bottom, added.bottom);
}

void IncludeBounds(Rect16& area, const Rect16& added)
{
    if (!HasArea(added))
        return;
    if (HasArea(area))
        WidenBounds(area, added);
    else
        area = added;
}

enum SpecialsControlId
{
    SpecialHelpTextId = 0x83f,
    PrimarySpecialIconId = 0x840,
    SecondarySpecialIconId = 0x841,
    PrimarySpecialTextId = 0x842,
    SecondarySpecialTextId = 0x843
};

const unsigned int SectionIndexSize = 10;
const unsigned int EntryIndexSize = 150;

template <class ControlType>
static ControlType* FindControl(CWindow& parent, int id, const char* className)
{
    CObject* child = parent.FindChildById(id);
    return child ? static_cast<ControlType*>(child->CastTo(className)) : nullptr;
}

void MergeBounds(Rect16& area, const Rect16& added, bool areaIsEmpty)
{
    if (areaIsEmpty)
    {
        area = added;
        return;
    }
    area.left = stl::min(area.left, added.left);
    area.top = stl::min(area.top, added.top);
    area.right = stl::max(area.right, added.right);
    area.bottom = stl::max(area.bottom, added.bottom);
}

void IncludeButton(Rect16& area, const CUIButton* button)
{
    if (button && HasArea(GetControlBounds(*button)))
    {
        MergeBounds(area, GetControlBounds(*button), !HasArea(area));
    }
}
}

const char* CVXUISpecials::GetClassName()
{
    return g_cvxUISpecialsClassName;
}

void* CVXUISpecials::CastTo(const char* className)
{
    if (className == g_cvxUISpecialsClassName)
    {
        return this;
    }
    return CUIControl::CastTo(className);
}

CVXUISpecials::CVXUISpecials(CWindow* parentWindow, const void* initialBounds,
    unsigned int initialFlags, int id, unsigned long notificationTargetId, void (__cdecl *cleanup)(CUIControl*))
    : CUIControl(parentWindow, initialBounds, initialFlags, id, notificationTargetId, cleanup),
      specialEntries(stl::less<int>()), primaryIconButton(nullptr), secondaryIconButton(nullptr), primaryText(nullptr),
      secondaryText(nullptr), displayState(0), primaryDisplayBounds{0, 0, -1, -1},
      secondaryDisplayBounds{0, 0, -1, -1}, primarySpecial(nullptr), secondarySpecial(nullptr)
{
}

CVXUISpecials::~CVXUISpecials()
{
    if (primaryIconButton)
    {
        primaryIconButton->SetImage(nullptr, 0, 0, nullptr, 0);
    }
    if (secondaryIconButton)
    {
        secondaryIconButton->SetImage(nullptr, 0, 0, nullptr, 0);
    }
    for (const auto& special : specialEntries)
    {
        SpecialDisplayEntry resource = special.second;
        if (resource.imageResource)
        {
            g_resourceManager->ReleaseResource(kSpecialImageResourceType, &resource);
        }
    }
}

void CVXUISpecials::HandleInputMessage(unsigned int message, unsigned int argument)
{
    if (message == BeginHelpTiming)
    {
        g_specialHelpStartTime = g_keyboardInput->GetEventStamp();
        g_specialHelpTriggerArmed = 0;
    }
    else if (message == CancelHelpTrigger)
    {
        g_specialHelpTriggerArmed = 0;
    }
    else if (message == ArmHelpTrigger)
    {
        g_specialHelpTriggerArmed = 1;
    }
    else if (message == CheckHelpTrigger && g_specialHelpTriggerArmed)
    {
        const unsigned int now = g_keyboardInput->GetEventStamp();
        if (now - g_specialHelpStartTime >= kHelpDelay)
        {
            const Point16& position = *reinterpret_cast<const Point16*>(argument);
            SpecialDisplayEntry* special = nullptr;
            if (primarySpecial && primaryIconButton && ContainsSpecialPoint(primaryDisplayBounds, position))
            {
                special = primarySpecial;
            }
            else if (secondarySpecial && secondaryIconButton &&
                ContainsSpecialPoint(secondaryDisplayBounds, position))
            {
                special = secondarySpecial;
            }
            if (special && special->helpTopic.data())
            {
                ShowHelp(special->helpTopic.data(), nullptr);
            }
        }
    }
    CUIControl::HandleInputMessage(message, argument);
}

void CVXUISpecials::Hide()
{
    SetSpecialChildrenVisible(this, false);
}

unsigned int __stdcall GetUnitSpecialIds(CVXUnit* unit)
{
    if (!unit)
    {
        return 0;
    }
    const unsigned int flags = unit->GetUnitFlags(kSpecialFlagMask);
    unsigned int index = 0;
    unsigned int first = kFeedingSpecialId;
    if (unit->definition->feedingEntries <= 1)
    {
        while (index < kSpecialFlagCount && !(g_specialUnitFlagMasks[index] & flags))
        {
            ++index;
        }
        if (index == kSpecialFlagCount)
        {
            return 0;
        }
        first = ++index;
        if (index >= kSpecialFlagCount)
        {
            return first;
        }
    }
    for (; index < kSpecialFlagCount; ++index)
    {
        if (g_specialUnitFlagMasks[index] & flags)
        {
            return ((index + 1) << 16) | first;
        }
    }
    return first;
}

void __stdcall ConfigureSpecialDisplay(CUIButton* icon, CUITextW* text, Rect16* bounds,
                                       const SpecialDisplayEntry* entry)
{
    *bounds = {0, 0, -1, -1};

    if (icon)
    {
        icon->SetImage(entry->imageResource, 0, 0, "AAAAA", 1);
        icon->ModifyFlags(WindowVisible, 0, 1);
        *bounds = GetControlBounds(*icon);
    }

    if (text)
    {
        text->SetText(GetTranslatedStringData(g_gameLocalization->TranslateNoteText(entry->textKey, kEmptyTextLiteral)), 1);
        text->ModifyFlags(WindowVisible, 0, 1);

        Rect16 textBounds = GetControlBounds(*text);
        textBounds.right = static_cast<short>(textBounds.left + text->MeasureMaximumLineWidth() - 1);
        IncludeBounds(*bounds, textBounds);
    }
}

void CVXUISpecials::SetUnit(CVXUnit* unit)
{
    primarySpecial = nullptr;
    secondarySpecial = nullptr;
    if (unit)
    {
        const unsigned int specialIds = GetUnitSpecialIds(unit);
        const int primaryId = specialIds & kSpecialFlagMask;
        if (primaryId)
        {
            const auto found = specialEntries.find(primaryId);
            if (found != specialEntries.end())
            {
                primarySpecial = &found->second;
            }
        }
        const int secondaryId = specialIds >> 16;
        if (secondaryId)
        {
            const auto found = specialEntries.find(secondaryId);
            if (found != specialEntries.end())
            {
                secondarySpecial = &found->second;
            }
        }
    }
    SetSpecialChildrenVisible(this, primarySpecial != nullptr);
    if (!primarySpecial)
    {
        return;
    }
    ConfigureSpecialDisplay(primaryIconButton, primaryText, &primaryDisplayBounds, primarySpecial);
    if (secondarySpecial)
    {
        ConfigureSpecialDisplay(secondaryIconButton, secondaryText, &secondaryDisplayBounds, secondarySpecial);
        return;
    }
    if (secondaryIconButton)
    {
        secondaryIconButton->ModifyFlags(0, kVisibleFlag, 1);
    }
    if (secondaryText)
    {
        secondaryText->ModifyFlags(0, kVisibleFlag, 1);
    }
}

bool ParseSpecialDisplayEntry(const char* text, SpecialDisplayEntry* entry)
{
    char* storage = _strdup(text);
    if (!storage)
    {
        return false;
    }
    char* firstComma = strchr(storage, ',');
    if (!firstComma)
    {
        return false;
    }
    char* firstNumber = firstComma + 1;
    char* secondComma = strchr(firstNumber, ',');
    if (!secondComma)
    {
        return false;
    }
    char* secondNumber = secondComma + 1;
    char* thirdComma = strchr(secondNumber, ',');
    if (!thirdComma)
    {
        return false;
    }
    char* textKey = thirdComma + 1;
    char* fourthComma = strchr(textKey, ',');
    if (!fourthComma)
    {
        return false;
    }
    *firstComma = '\0';
    *secondComma = '\0';
    *thirdComma = '\0';
    *fourthComma = '\0';
    const char* helpTopic = fourthComma + 1;

    const int faction = g_game->currentPlayer->race;
    const char* raceName = nullptr;
    if (faction != kFallbackFaction)
    {
        raceName = GetRaceName(faction);
    }
    if (!raceName)
    {
        raceName = "Gaul";
    }

    stl::string resourceName;
    const char* remaining = storage;
    while (*remaining)
    {
        const char* marker = strchr(remaining, '%');
        if (!marker || marker[1] != 'r')
        {
            resourceName.append(remaining);
            break;
        }
        resourceName.append(remaining, marker);
        resourceName.append(raceName);
        remaining = marker + 2;
    }
    g_resourceManager->AcquireResource(kSpecialImageResourceType, resourceName.c_str(),
        &entry->imageResource, static_cast<unsigned int>(-1));
    entry->firstConfiguredValue = atoi(firstNumber);
    entry->secondConfiguredValue = atoi(secondNumber);
    entry->textKey = textKey;
    entry->helpTopic = helpTopic;
    free(storage);
    return true;
}

const char* CVXUISpecials::LoadFromFile(const char* filename)
{
    IniFile configuration(SectionIndexSize, EntryIndexSize, g_memoryPointerPool, 0);
    if (const char* error = configuration.LoadFromFile(filename))
    {
        return error;
    }

    ScopedPropertyReader properties(&configuration, "Specials Params");
    if (const char* error = ProcessPropertyEntries(this, &properties, "Specials Objects", nullptr,
            reinterpret_cast<const ControlDefinitionHandler*>(kSharedDialogArgumentBlock)))
    {
        return error;
    }

    const IniSectionKey* section = configuration.GetConfiguration()->FindSection("Specials Map");
    specialEntries.clear();
    if (section)
    {
        for (IniRecord* record = GetFirstRecord(section); record; record = GetNextRecord(record))
        {
            SpecialDisplayEntry special;
            if (ParseSpecialDisplayEntry(GetIniValueText(record), &special))
            {
                specialEntries[atoi(GetOptionalRecordKeyMember(record))] = special;
            }
        }
    }

    primaryIconButton = FindControl<CUIButton>(*this, PrimarySpecialIconId, g_cUIButtonClassName);
    secondaryIconButton = FindControl<CUIButton>(*this, SecondarySpecialIconId, g_cUIButtonClassName);
    primaryText = FindControl<CUITextW>(*this, PrimarySpecialTextId, g_cUITextWClassName);
    secondaryText = FindControl<CUITextW>(*this, SecondarySpecialTextId, g_cUITextWClassName);
    displayState = FindControl<CUITextW>(*this, SpecialHelpTextId, g_cUITextWClassName);

    Rect16 contentBounds = {0, 0, -1, -1};
    IncludeButton(contentBounds, primaryIconButton);
    IncludeButton(contentBounds, secondaryIconButton);
    if (primaryText && HasArea(GetControlBounds(*primaryText)))
    {
        MergeBounds(contentBounds, GetControlBounds(*primaryText), contentBounds.IsEmpty() != 0);
    }
    if (secondaryText)
    {
        contentBounds.ExpandToInclude(&GetControlBounds(*secondaryText));
    }
    if (displayState)
    {
        contentBounds.ExpandToInclude(&GetControlBounds(*displayState));
    }
    SetBounds(&contentBounds, 1, 0);
    return nullptr;
}

SpecialDisplayEntry::SpecialDisplayEntry()
    : imageResource(nullptr), firstConfiguredValue(0), secondConfiguredValue(0)
{
}
