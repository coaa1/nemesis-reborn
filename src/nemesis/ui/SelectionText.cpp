#include "ui/SelectionText.h"

#include "base/Geometry.h"
#include "engine/ScriptObjectList.h"
#include "game/CommandRegistry.h"
#include "game/Hero.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/ObjectSelection.h"
#include "game/ScriptAI.h"
#include "game/ScriptClass.h"
#include "game/ScriptEnvironment.h"
#include "graphics/Bitmap.h"
#include "graphics/MemoryDC.h"
#include "graphics/VXImage.h"
#include "resource/HandleObject.h"
#include "resource/TranslationTable.h"
#include "ui/Control.h"
#include "ui/MultiplayerLobby.h"
#include "ui/ScriptInterface.h"
#include "ui/SelectionRequirement.h"
#include "ui/TextControl.h"
#include "ui/Window.h"
#include "world/MapObject.h"

#include "stl/string.h"

namespace
{
const unsigned int kSelectionTextStyle = 0x33;
const unsigned int kSelectionBarStyle = 2;
const unsigned int kWhiteTextColor = 0x00ffffff;
const unsigned int kSelectionChanged = 0x17050002;
const unsigned int kHeroObjectFlag = 0x01000000;
const unsigned int kUnitSelectionKind = 3;

DisplaySettings MakeDefaultSelectionDisplaySettings()
{
    SelectionRequirement requirement;
    DisplaySettings settings;
    settings.flags = requirement.selectionMask;
    settings.value = requirement.selectionMaskIndex;
    settings.categoryMask = requirement.requiredSelectionFlags;
    return settings;
}

constexpr unsigned int SelectionRefresh = 0x17050001u;
constexpr unsigned int SelectionChanged = 0x17050002u;
constexpr unsigned int SelectedUnitAdded = 0x17050005u;
constexpr unsigned int SelectedUnitRemoved = 0x17050006u;
constexpr unsigned int HeroObjectFlag = 0x01000000u;
constexpr int IndicatorCopyExtent = 32000;
constexpr unsigned int IndicatorDrawOptions = ~0u;

CVXHero* GetSelectedHero(ObjectSelection& selection)
{
    CVXScriptObj* object = selection.GetFirstObject();
    if (!object || !(object->dwFlags & HeroObjectFlag))
        return nullptr;

    return static_cast<CVXHero*>(object);
}

const unsigned int kSelectionContentsChanged = 0x17050001;

CVXHero* AsHero(CVXScriptObj* object)
{
    return object->dwFlags & kHeroObjectFlag ? static_cast<CVXHero*>(object) : nullptr;
}
}

SelectionValueBar::SelectionValueBar(CWindow* parent)
    : CUIControl(parent, nullptr, kSelectionBarStyle, 0, 0, nullptr), displaySettings(MakeDefaultSelectionDisplaySettings())
{
}

int SelectionValueBar::HandleEvent(void* event)
{
    const WindowEvent& notification = *static_cast<const WindowEvent*>(event);
    CVXScriptObj* unit = reinterpret_cast<CVXScriptObj*>(notification.firstParameter);

    switch (notification.notificationCode)
    {
    case SelectedUnitAdded:
        if (unit && useSelectedObjectUnits)
        {
            totalMaximumValue += unit->maxhealth;
            Invalidate(nullptr, 1);
        }
        break;

    case SelectedUnitRemoved:
    {
        if (!unit || !useSelectedObjectUnits)
            break;

        ObjectSelection* selection = g_userInput->GetSelection();
        if (!selection)
            break;

        CVXHero* hero = GetSelectedHero(*selection);
        if (!hero)
            return 0;

        if (hero->army.objectIds.empty())
            totalMaximumValue = 0;
        else
            totalMaximumValue -= unit->maxhealth;

        Invalidate(nullptr, 1);
        break;
    }

    case SelectionRefresh:
        Invalidate(nullptr, 1);
        break;

    case SelectionChanged:
    {
        if (unit)
            break;

        totalMaximumValue = 0;
        ObjectSelection* selection = g_userInput->GetSelection();
        if (!selection)
            break;

        if (!useSelectedObjectUnits)
        {
            for (unsigned short objectId : selection->objectIds)
            {
                CVXScriptObj* selectedUnit = static_cast<CVXScriptObj*>(ResolveHandle(objectId));
                if (selectedUnit)
                    totalMaximumValue += selectedUnit->maxhealth;
            }
        }
        else
        {
            CVXHero* hero = GetSelectedHero(*selection);
            if (!hero)
                break;

            for (unsigned short objectId : hero->army.objectIds)
            {
                CVXScriptObj* armyUnit = static_cast<CVXScriptObj*>(ResolveHandle(objectId));
                if (armyUnit)
                    totalMaximumValue += armyUnit->maxhealth;
            }
        }

        Invalidate(nullptr, 1);
        break;
    }
    }

    return CUIControl::HandleEvent(event);
}

int SelectionValueBar::GetTotalValue()
{
    unsigned int totalHealth = 0;
    ObjectSelection* selection = g_userInput->GetSelection();
    if (!selection)
        return 0;

    if (!useSelectedObjectUnits)
    {
        for (unsigned short objectId : selection->objectIds)
        {
            CVXScriptObj* unit = static_cast<CVXScriptObj*>(ResolveHandle(objectId));
            if (unit)
                totalHealth += unit->health;
        }
    }
    else
    {
        CVXHero* hero = GetSelectedHero(*selection);
        if (!hero)
            return 0;

        for (unsigned short objectId : hero->army.objectIds)
        {
            CVXScriptObj* unit = static_cast<CVXScriptObj*>(ResolveHandle(objectId));
            if (unit)
                totalHealth += unit->health;
        }
    }

    return static_cast<int>(totalHealth);
}

void SelectionValueBar::Draw(void* renderer, Rect16* bounds)
{
    if (!reinterpret_cast<SelectionRequirement&>(displaySettings).MatchesSelection())
        return;

    Rect16 clip = {CWindow::bounds[0], CWindow::bounds[1], CWindow::bounds[2], CWindow::bounds[3]};
    CBitmap* image = indicatorImage;
    clip.top = static_cast<short>((static_cast<int>(clip.top) + clip.bottom) / 2 - image->height / 2);
    clip.bottom = static_cast<short>(clip.top + image->height - 1);
    int barWidth = static_cast<short>(clip.right - clip.left + 1);
    unsigned int maximumHealth = static_cast<int>(totalMaximumValue) > 1 ? totalMaximumValue : 1u;
    image = indicatorImage;
    unsigned int scaledHealth = static_cast<unsigned int>(GetTotalValue()) * static_cast<unsigned int>(barWidth);
    int indicatorX = static_cast<int>(scaledHealth / maximumHealth) - image->width / 2 + clip.left;

    unsigned int leftColor = image->GetPixel(0, 0);
    unsigned int rightColor = indicatorImage->GetPixel(static_cast<unsigned short>(indicatorImage->width - 1), 0);

    Rect16 leftFill = clip;
    Rect16 rightFill = clip;
    leftFill.right = static_cast<short>(indicatorX - 1);
    rightFill.left = static_cast<short>(indicatorImage->width + static_cast<short>(indicatorX));

    CDC* drawingContext = static_cast<CDC*>(renderer);
    drawingContext->SetClipRect(&clip);
    if (leftFill.left <= leftFill.right && leftFill.top <= leftFill.bottom)
        drawingContext->FillRect(&leftFill, leftColor);
    if (rightFill.left <= rightFill.right && rightFill.top <= rightFill.bottom)
        drawingContext->FillRect(&rightFill, rightColor);

    unsigned int packedY = static_cast<unsigned short>(clip.top)
        | (static_cast<unsigned int>(static_cast<unsigned short>(clip.right)) << 16);
    drawingContext->DrawBitmapRegion(indicatorImage, indicatorX, static_cast<int>(packedY),
        IndicatorCopyExtent, IndicatorCopyExtent, 0, 0, IndicatorDrawOptions, 0);
    drawingContext->SetClipRect(CWindow::bounds);
}

SelectionCaptionControl::SelectionCaptionControl(CWindow* parent)
    : CUITextW(parent, nullptr, kSelectionTextStyle, 0, 0), displaySettings(MakeDefaultSelectionDisplaySettings()), captionCategory()
{
    textColor = kWhiteTextColor;
}

int SelectionCaptionControl::HandleEvent(void* event)
{
    const WindowEvent& message = *static_cast<const WindowEvent*>(event);
    if (message.notificationCode == kSelectionContentsChanged)
    {
        SetText(BuildCaption().c_str(), 1);
    }

    if (message.notificationCode == kSelectionChanged && message.firstParameter == 0)
    {
        selectionCount = g_userInput->GetSelectionCount();
        if (selectionCount > 1)
        {
            ObjectSelection* selection = g_userInput->GetSelection();
            if (selection)
            {
                if (selection->objectClasses.size() == 1)
                {
                    captionCategory = selection->objectClasses.front()->alternateMapName;
                }
                else
                {
                    ScriptClassDefinition* commonClass = selection->GetCommonClass();
                    if (commonClass)
                    {
                        captionCategory = commonClass->alternateMapName;
                    }
                    else
                    {
                        const bool units = g_userInput->ReadSelectionCaptionEventToken() == kUnitSelectionKind;
                        captionCategory = g_gameLocalization->TranslateNoteText(units ? "Units" : "Buildings", "selection");
                    }
                }
            }
        }

        SetText(BuildCaption().c_str(), 1);
    }

    return CUIControl::HandleEvent(event);
}

stl::string SelectionCaptionControl::BuildCaption()
{
    ObjectSelection* selection = g_userInput->GetSelection();
    const int count = selection->GetObjectCount();
    if (count == 0)
    {
        return kEmptyTextLiteral;
    }

    char buffer[200];
    if (selectionCount == 1)
    {
        CVXScriptObj* object = g_userInput->GetFirstSelectedObject();
        if (object && (object->dwFlags & kHeroObjectFlag))
        {
            CVXHero* hero = static_cast<CVXHero*>(object);
            if (!hero->army.objectIds.empty())
            {
                const char* label = hero->army.objectIds.size() > 1 ? "Units" : "Unit";
                const stl::string name = object->GetDisplayName();
                TranslateFormat(g_gameLocalization, buffer, "%s1/%d2 %s3",
                                name.c_str(), hero->army.objectIds.size(), label);
                return stl::string(buffer);
            }
        }

        const stl::string name = object->GetDisplayName();
        return g_gameLocalization->TranslateNoteText(name, kEmptyTextLiteral);
    }

    const char* category = GetTranslatedStringData(captionCategory);
    const stl::string localized = g_gameLocalization->TranslateNoteText(category, kEmptyTextLiteral);
    sprintf(buffer, "%d/%d %s", count, selectionCount, localized.c_str());
    return stl::string(buffer);
}

void SelectionCaptionControl::Draw(void* renderer, Rect16* bounds)
{
    if (SelectionRequirement::From(displaySettings).MatchesSelection())
    {
        CUITextW::Draw(renderer, bounds);
    }
}

SelectionRatioText::SelectionRatioText(CWindow* parent)
    : CUITextW(parent, nullptr, kSelectionTextStyle, 0, 0), displaySettings(MakeDefaultSelectionDisplaySettings()), textStorage()
{
    textColor = kWhiteTextColor;
}

int SelectionRatioText::HandleEvent(void* event)
{
    const WindowEvent& message = *static_cast<const WindowEvent*>(event);
    if (message.notificationCode == kSelectionContentsChanged ||
        (message.notificationCode == kSelectionChanged && message.firstParameter == 0))
    {
        selectionCount = g_userInput->GetSelectionCount();
        if (selectionCount == 1)
        {
            char ratio[256] = {};
            CVXScriptObj* object = g_userInput->GetSelection()->GetFirstObject();
            const CVXHero* hero = object ? AsHero(object) : nullptr;
            if (!hero || hero->army.objectIds.empty())
                sprintf(ratio, "%d/%d", object->health, object->maxhealth);
            SetText(ratio, 1);
        }
        else
        {
            SetText(kEmptyTextLiteral, 1);
        }
    }

    return CUIControl::HandleEvent(event);
}

bool ReadLocalizedTextForCopiedObjectSelection(
    CommandDefinition* command, const ScriptObjectList* selection, stl::string* output)
{
    if (command->usesPlayerConditions)
    {
        const unsigned int playerIndex = g_game->currentPlayer - g_game->players;
        return command->ReadLocalizedCommandText(playerIndex, output);
    }

    if (!command->usesSelectionScript)
    {
        return true;
    }

    ScriptObjectList* copiedSelection = new ScriptObjectList();
    for (unsigned int index = 0; index < selection->objectIds.size(); ++index)
    {
        copiedSelection->objectIds.push_back(selection->objectIds[index]);
    }

    // The script reads these texts through the globals, so they are only set while it runs.
    g_commandParameterOverride = command->requirements;
    g_rolloverTextOverride = command->controlText;
    const bool succeeded = command->ReadLocalizedScriptText(copiedSelection, output);
    g_commandParameterOverride = "";
    g_rolloverTextOverride = "";
    return succeeded;
}
