#include "editor/ItemDefinitionEditor.h"

#include "base/Geometry.h"
#include "base/Memory.h"
#include "base/Object.h"
#include "base/StringUtilities.h"
#include "base/Strings.h"
#include "base/TextLexer.h"
#include "base/TextParsing.h"
#include "editor/BuildingImportDialog.h"
#include "editor/ConversationEditor.h"
#include "editor/DefaultTool.h"
#include "editor/MapEditorGame.h"
#include "editor/MapValidation.h"
#include "editor/ObjectProperties.h"
#include "engine/ScriptCompiler.h"
#include "game/Item.h"
#include "game/ItemDefinitionLibrary.h"
#include "game/ItemHolder.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptExecution.h"
#include "game/ScriptMap.h"
#include "game/ScriptObjects.h"
#include "game/Unit.h"
#include "graphics/VXImage.h"
#include "resource/Browseable.h"
#include "resource/TranslationTable.h"
#include "ui/Browser.h"
#include "ui/Button.h"
#include "ui/ComboBox.h"
#include "ui/Control.h"
#include "ui/Dialog.h"
#include "ui/MultiplayerLobby.h"
#include "ui/PropertyDialog.h"
#include "ui/ScriptInterface.h"
#include "ui/StatisticsWindow.h"
#include "ui/TextControl.h"
#include "ui/Window.h"
#include "world/Area.h"
#include "world/MapObject.h"
#include "world/MapResourceData.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/hash_set.h"
#include "stl/list.h"
#include "stl/memory.h"
#include "stl/string.h"

namespace
{
enum ItemDefinitionOrigin
{
    StandardItemDefinition = 0,
    CustomizedItemDefinition = 1,
    CustomItemDefinition = 2
};

enum TreePlacement
{
    ItemGroupPlacement = 2,
    ItemEntryPlacement = 3
};

const int ItemTypeSortContext = 1;

// A browser that is itself a window: the browsing interface comes first, the window after it.
class BrowserWindow : public CBrowser, public CWindow
{
public:
    virtual const char* GetClassName() = 0;
    virtual void* CastTo(const char* className) = 0;
};

const char* GetOriginName(int origin)
{
    switch (origin)
    {
    case CustomItemDefinition:
        return kCustomOriginName;
    case StandardItemDefinition:
        return kStandardOriginName;
    default:
        return kCustomizedOriginName;
    }
}

void ComposeItemTypeLabel(
    stl::string& label, const ItemDefinition& item, TranslationTable* translations, const stl::string& suffix)
{
    if (item.id.empty())
    {
        label = stl::string(GetTranslatedStringData(
            g_gameLocalization->TranslateNoteText(kUnnamedCaption, kEmptyTextLiteral))) + suffix;
    }
    else if (translations)
    {
        label = translations->TranslateNoteText(item.id, kEmptyTextLiteral) + suffix;
    }
    else
    {
        label = item.id + suffix;
    }
}

stl::string GetItemTypeLabel(const ItemDefinition& item, int origin)
{
    TranslationTable* translations =
        origin == CustomItemDefinition ? g_customItemDefinitions->translations : g_gameLocalization;

    stl::string label;
    ComposeItemTypeLabel(label, item, translations, FormatItemTypeOriginSuffix(origin));
    return label;
}

bool IsReplacedByCustomDefinition(const ItemDefinition& item)
{
    const int customIndex = g_customItemDefinitions->FindIndexById(item.id.c_str());
    return customIndex != -1 && !g_customItemDefinitions->GetDefinition(customIndex)->absentFromOtherLibrary;
}

const char* FormatItemTypeSection(char* section, unsigned int id, int origin)
{
    sprintf(section, "%citemtype%u", origin == StandardItemDefinition ? 's' : 'c', id);
    return section;
}

void InsertItemType(CBrowser* tree, CUITreeBrowseable* group, ItemTypeBrowseable* entry)
{
    RegisterEditorObject(entry);
    tree->InsertNode(entry, group, ItemEntryPlacement);
}

enum
{
    UnassignedOriginItemDefinition = 2
};

const stl::string& GetItemScript(const ItemScripts& scripts, unsigned int scriptType)
{
    static const stl::string ItemScripts::* const members[] =
    {
        &ItemScripts::use,
        &ItemScripts::useAtPoint,
        &ItemScripts::useOnObject,
        &ItemScripts::target,
        &ItemScripts::ownerDeath,
        &ItemScripts::twoObjects,
        &ItemScripts::targetedUse,
        &ItemScripts::add,
        &ItemScripts::remove
    };
    return scripts.*members[scriptType];
}

enum BrowseableItemDefinitionOrigin
{
    DefaultItemDefinition = 0,
    BrowseableCustomItemDefinition = 1,
    UnassignedItemDefinition = 2
};

enum
{
    ItemScriptCount = 9,
    HiddenControlFlag = 2,
    ItemNameEditFlags = 0x580000
};

void SetNumericRange(CUITextW* control, int minimum, int maximum)
{
    control->minNumber = minimum;
    control->maxNumber = maximum;
}

enum ItemEditorControl
{
    ItemIdControl = 0x1000600,
    ItemDescriptionControl = 0x1000602,
    ItemImageControl = 0x1000603,
    ItemSoundControl = 0x1000402,
    RetainedWhenDroppedControl = 0x1000605,
    MinAttackBonusControl = 0x2000608,
    MaxAttackBonusControl = 0x2000658,
    MeleeDefenseBonusControl = 0x2000609,
    RangedDefenseBonusControl = 0x200060b,
    LevelBonusControl = 0x200060e,
    ExperienceBonusControl = 0x2000611,
    HealthBonusControl = 0x2000614,
    InitialUsesControl = 0x3000802,
    ScriptTextControl = 0x3000805,
    ScriptTargetControl = 0x300080e,
    ScriptPositionControl = 0x3000901,
    ScriptSignatureControl = 0x3000905
};

enum ItemEditorShortcut
{
    KeyReleaseMessage = 0x202,
    CompileScriptAction = 0x19,
    ScriptTab = 3
};

void ReadItemEditorString(ItemTypePropertiesDialog& dialog, int controlId,
    stl::string& value, char* buffer)
{
    CUITextW* control = static_cast<CUITextW*>(dialog.FindChildOfClass(controlId, g_cUITextWClassName));
    control->CopyText(buffer, 65535);
    value.assign(buffer, buffer + strlen(buffer));
}

int ReadItemEditorNumber(ItemTypePropertiesDialog& dialog, int controlId, char* buffer)
{
    CUITextW* control = static_cast<CUITextW*>(dialog.FindChildOfClass(controlId, g_cUITextWClassName));
    control->CopyText(buffer, 65536);
    return ParseDecimalTextInteger(reinterpret_cast<const unsigned char*>(buffer));
}

enum ItemPropertyControl
{
    ItemSoundPropertyControl = 0x1000402,
    ItemIdPropertyControl = 0x1000600,
    ItemDescriptionPropertyControl = 0x1000602,
    ItemImagePropertyControl = 0x1000603,
    RetainedWhenDroppedPropertyControl = 0x1000605,
    MinAttackBonusPropertyControl = 0x2000608,
    MeleeDefenseBonusPropertyControl = 0x2000609,
    RangedDefenseBonusPropertyControl = 0x200060b,
    LevelBonusPropertyControl = 0x200060e,
    ExperienceBonusPropertyControl = 0x2000611,
    HealthBonusPropertyControl = 0x2000614,
    MaxAttackBonusPropertyControl = 0x2000658,
    InitialUsesPropertyControl = 0x3000802,
    ScriptTextPropertyControl = 0x3000805,
    ScriptTargetPropertyControl = 0x300080e,
    ItemPropertyScriptSignatureControl = 0x3000905
};

const unsigned int NewItemTypeId = 0;
const int ItemPropertyScriptCount = 9;
const unsigned int AppendToList = 0xffffffff;

bool IsNewItemType(const ItemTypePropertiesDialog& dialog)
{
    return dialog.definitionOrigin == CustomItemDefinition && dialog.itemTypeId == NewItemTypeId;
}

CUITextW* FindTextControl(ItemTypePropertiesDialog& dialog, unsigned int controlId)
{
    return static_cast<CUITextW*>(dialog.FindChildOfClass(controlId, g_cUITextWClassName));
}

void SetControlText(ItemTypePropertiesDialog& dialog, unsigned int controlId, const char* text)
{
    FindTextControl(dialog, controlId)->SetText(text, 1);
}

void SetControlNumber(ItemTypePropertiesDialog& dialog, unsigned int controlId, int number)
{
    CUITextW* control = FindTextControl(dialog, controlId);
    char text[128];
    sprintf(text, "%d", number);
    control->SetText(text, 1);
}

void ShowScriptSignature(ItemTypePropertiesDialog& dialog, int target)
{
    CUITextW* control = FindTextControl(dialog, ItemPropertyScriptSignatureControl);
    control->SetText(IsNewItemType(dialog) ? "" : GetItemScriptTypeSignature(target), 1);
}

void FillScriptTargetList(CUIComboBox& targetCombo)
{
    static const char* const targetLabels[ItemPropertyScriptCount] = {
        "No Target", "Location", "Object", "On Kill", "On Die",
        "On Attached Kill", "On Attached Die", "On Equip", "On Remove"
    };
    for (const char* label : targetLabels)
    {
        targetCombo.listControl->InsertItem(
            AllocateStringCopy(g_gameLocalization->TranslateNoteText(label, "").c_str()), nullptr, 0, 0, AppendToList, 1);
    }
    targetCombo.listControl->destroyItemCallback = ReleaseAllocatedValue;
}

int FirstScriptTarget(unsigned int targetMask)
{
    int target = 0;
    for (; targetMask && !(targetMask & 1); targetMask >>= 1)
        ++target;
    return target;
}

enum
{
    ItemEditorTextSize = 65536
};

CUITextW* FindTextControl(CUIDialog& dialog, unsigned int controlId)
{
    return static_cast<CUITextW*>(dialog.FindChildOfClass(controlId, g_cUITextWClassName));
}

void ReadItemEditorString(CUIDialog& dialog, unsigned int controlId, stl::string& value, char* buffer)
{
    FindTextControl(dialog, controlId)->CopyText(buffer, ItemEditorTextSize - 1);
    value = buffer;
}

int ReadItemEditorNumber(CUIDialog& dialog, unsigned int controlId, char* buffer)
{
    FindTextControl(dialog, controlId)->CopyText(buffer, ItemEditorTextSize);
    return ParseDecimalTextInteger(reinterpret_cast<const unsigned char*>(buffer));
}

stl::string CustomItemLabel(const stl::string& itemId)
{
    const stl::string suffix = FormatItemTypeOriginSuffix(CustomItemDefinition);
    if (!itemId.empty())
        return itemId + suffix;

    return GetTranslatedStringData(g_gameLocalization->TranslateNoteText("Unnamed", "")) + suffix;
}

enum
{
    OverriddenItemDefinition = 1
};

enum
{
    RestoreDefinitionControl = 0x01000606,
    DeleteDefinitionControl = 0x01000607,
    CompileScriptControl = 0x0300080a,
    ScriptStatusControl = 0x0300080c
};

enum ItemEditorConstants
{
    ScriptTargetCount = 9,
    ItemEditorScriptTab = 3,
    ItemEditorKeyReleaseMessage = 0x202,
    ItemEditorCompileScriptAction = 0x19,
    TextChangedNotification = 0x02babde1,
    ButtonClickedNotification = 0x12345604,
    SelectionChangedNotification = 0x1a000004,
    RestoreButtonFlag = 2,
    DisabledWindowFlag = 0x200,
    ItemTextBufferSize = 65536
};

void* CastItemEventSource(CWindow* source, const char* className)
{
    CObject* object = source;
    return object ? object->CastTo(className) : nullptr;
}

stl::string& GetEditableItemScript(ItemScripts& scripts, unsigned int target)
{
    switch (target)
    {
    case 0: return scripts.use;
    case 1: return scripts.useAtPoint;
    case 2: return scripts.useOnObject;
    case 3: return scripts.target;
    case 4: return scripts.ownerDeath;
    case 5: return scripts.twoObjects;
    case 6: return scripts.targetedUse;
    case 7: return scripts.add;
    default: return scripts.remove;
    }
}

void UpdateItemScriptPosition(ItemTypePropertiesDialog& dialog)
{
    CUITextW* position = FindTextControl(dialog, ScriptPositionControl);
    CUITextW* script = FindTextControl(dialog, ScriptTextControl);
    int line;
    int column;
    char coordinates[256];
    script->GetTextPositionMetrics(script->caretPosition, 0, &line, &column, 0, 0);
    sprintf(coordinates, "%d,%d", line + 1, column + 1);
    position->SetText(coordinates, 1);
}

enum
{
    customItemDefinitionOrigin = 2,
    itemNameControlId = 0x1000600,
    scriptSignatureControlId = 0x3000905,
    scriptPositionControlId = 0x3000901,
    scriptTextControlId = 0x3000805,
    noItemScript = 9,
    insertItemPlaceholder = 3
};

stl::string PrepareItemPlaceholderName(char* section)
{
    sprintf(section, "%citemtype%u", 'c', 0);
    return g_gameLocalization->TranslateNoteText("New item type", "");
}

enum ItemTypeControlId
{
    kScriptEditorControl = 0x3000805,
    kScriptStatusControl = 0x300080c,
    kScriptSelectionControl = 0x300080e
};

const unsigned int kItemScriptCount = 9;

__forceinline void ShowTranslated(CUITextW* control, const char* message)
{
    control->SetText(GetTranslatedStringData(g_gameLocalization->TranslateNoteText(message, kEmptyTextLiteral)), 1);
}

// Compiler diagnostics read "<location>: <message>".
const char* SkipDiagnosticLocation(const char* diagnostic)
{
    while (*diagnostic && *diagnostic != ':')
        ++diagnostic;
    return *diagnostic ? diagnostic + 2 : diagnostic;
}

enum CellLayout
{
    cellSize = 256,
    cellsPerRow = 128
};

enum RectangleOverlap
{
    partialOverlap = 1,
    fullyCovered = 2
};

const unsigned int anyObject = ~0u;

// Returns false when the collector asks to stop the search.
bool CollectFromCell(const SpatialObjectCell& cell, const Rect32& cellBounds, RectangleArea& area,
    ItemDefinitionReferenceCollector& collector)
{
    if (!(cell.objectFlags & collector.objectMask))
    {
        return true;
    }

    const int overlap = area.ClassifyRectangleOverlap(&cellBounds);
    if (overlap != partialOverlap && overlap != fullyCovered)
    {
        return true;
    }

    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
    {
        if (overlap == partialOverlap && !object->position.IsInside(&area.bounds))
        {
            continue;
        }
        if ((object->dwFlags & collector.objectMask) && !collector.CollectReferences(object))
        {
            return false;
        }
    }
    return true;
}

void CollectFromWorld(RectangleArea& area, ItemDefinitionReferenceCollector& collector)
{
    Rect32 searchBounds;
    area.CopyViewBounds(&searchBounds);
    searchBounds.Intersect(&g_world->bounds);

    const int firstColumn = searchBounds.left / cellSize;
    const int lastColumn = searchBounds.right / cellSize;
    const unsigned int firstRow = searchBounds.top / cellSize;
    const unsigned int lastRow = searchBounds.bottom / cellSize;
    for (unsigned int row = firstRow; row <= lastRow; ++row)
    {
        const SpatialObjectCell* rowCells = g_world->cells + row * cellsPerRow;
        Rect32 cellBounds(firstColumn * cellSize, row * cellSize, (firstColumn + 1) * cellSize, (row + 1) * cellSize);
        for (int column = firstColumn; column <= lastColumn; ++column)
        {
            if (!CollectFromCell(rowCells[column], cellBounds, area, collector))
            {
                return;
            }
            cellBounds.Offset(cellSize, 0);
        }
    }
}

void CollectItemDefinitionReferences(ItemDefinition* definition,
    stl::list<stl::pair<CVXUnit*, unsigned int>>& unitReferences,
    stl::list<stl::pair<CVXItemHolder*, unsigned int>>& itemHolderReferences)
{
    ItemDefinitionReferenceCollector collector;
    collector.objectMask = anyObject;
    collector.unitReferences = &unitReferences;
    collector.itemHolderReferences = &itemHolderReferences;
    collector.definition = definition;
    collector.firstMatchPerObject = true;

    RectangleArea wholeWorld(g_world->bounds);
    CollectFromWorld(wholeWorld, collector);
}

void EraseItemDefinition(ItemDefinitionLibrary& library, ItemDefinition** position)
{
    stl::copy(position + 1, library.definitionsEnd, position);
    --library.definitionsEnd;
}

enum
{
    kStandardItemDefinition = 0,
    kCustomItemDefinition = 2,
    kItemScriptType = 9,
    kScriptSignatureControlId = 0x3000905,
    kScriptCoordinatesControlId = 0x3000901,
    kScriptTextControlId = 0x3000805,
    kSpatialCellSize = 256,
    kSpatialRowWidth = 128,
    kPartialRectangleOverlap = 1,
    kFullRectangleOverlap = 2
};

typedef stl::list<stl::pair<CVXUnit*, unsigned int>> UnitItemReferences;
typedef stl::list<stl::pair<CVXItemHolder*, unsigned int>> HolderItemReferences;

template <class Owner>
static void RedirectItemReferences(stl::list<stl::pair<Owner*, unsigned int>>& references,
    ItemDefinition* replacement)
{
    for (typename stl::list<stl::pair<Owner*, unsigned int>>::iterator reference = references.begin();
        reference != references.end(); ++reference)
    {
        reference->first->GetItem(reference->second)->definition = replacement;
    }
}

void CollectItemReferences(ItemDefinition* definition, UnitItemReferences& unitReferences,
    HolderItemReferences& holderReferences)
{
    ItemDefinitionReferenceCollector collector;
    collector.objectMask = ~0u;
    collector.unitReferences = &unitReferences;
    collector.itemHolderReferences = &holderReferences;
    collector.definition = definition;
    collector.firstMatchPerObject = false;

    RectangleArea area(g_world->bounds);
    World* world = g_world;
    Rect32 queryBounds;
    area.CopyViewBounds(&queryBounds);
    queryBounds.Intersect(&world->bounds);

    const unsigned int mask = collector.objectMask;
    const int firstColumn = queryBounds.left / kSpatialCellSize;
    const int lastColumn = queryBounds.right / kSpatialCellSize;
    const unsigned int lastRow = queryBounds.bottom / kSpatialCellSize;
    for (unsigned int row = queryBounds.top / kSpatialCellSize; row <= lastRow; ++row)
    {
        Rect32 cellBounds(firstColumn * kSpatialCellSize, row * kSpatialCellSize,
            (firstColumn + 1) * kSpatialCellSize, (row + 1) * kSpatialCellSize);
        for (int column = firstColumn; column <= lastColumn; ++column)
        {
            SpatialObjectCell& cell = world->cells[row * kSpatialRowWidth + column];
            if (cell.objectFlags & mask)
            {
                const int overlap = area.ClassifyRectangleOverlap(&cellBounds);
                if (overlap == kPartialRectangleOverlap || overlap == kFullRectangleOverlap)
                {
                    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
                    {
                        if (overlap == kPartialRectangleOverlap && !object->position.IsInside(&area.bounds))
                        {
                            continue;
                        }
                        if ((object->dwFlags & mask) && !collector.CollectReferences(object))
                        {
                            return;
                        }
                    }
                }
            }
            cellBounds.Offset(kSpatialCellSize, 0);
        }
    }
}

void JoinTranslatedItemTypeLabel(stl::string& label, const stl::string& translation,
    const stl::string& suffix, bool unnamed)
{
    if (unnamed)
    {
        label = stl::string(GetTranslatedStringData(translation)) + suffix;
        return;
    }
    label = GetTranslatedStringData(translation) + suffix;
}

void FormatItemTypeLabelWithSuffix(stl::string& label, const stl::string& id, const stl::string& suffix)
{
    if (id.empty())
    {
        JoinTranslatedItemTypeLabel(label,
            g_gameLocalization->TranslateNoteText(stl::string("Unnamed"), stl::string("")), suffix, true);
        return;
    }
    JoinTranslatedItemTypeLabel(label, g_gameLocalization->TranslateNoteText(id, stl::string("")), suffix, false);
}

void FormatItemTypeLabel(stl::string& label, const stl::string& id, int origin)
{
    FormatItemTypeLabelWithSuffix(label, id, FormatItemTypeOriginSuffix(origin));
}

enum EditedItemDefinitionOrigin
{
    EditedDefaultItemDefinition = 0,
    EditedCustomItemDefinition = 1,
    EditedUnassignedItemDefinition = 2
};

enum
{
    PartialOverlap = 1,
    FullOverlap = 2
};

const int CellSize = 256;
const int CellsPerRow = 128;
const unsigned int AllObjects = ~0u;

ItemDefinitionLibrary* LibraryForOrigin(int origin)
{
    return origin == EditedDefaultItemDefinition ? g_defaultItemDefinitions : g_customItemDefinitions;
}

bool CollectReferencesInCell(const SpatialObjectCell& cell, RectangleArea& area, int overlap,
    ItemDefinitionReferenceCollector& collector)
{
    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
    {
        if (overlap == PartialOverlap && !object->position.IsInside(&area.bounds))
            continue;
        if ((object->dwFlags & collector.objectMask) && !collector.CollectReferences(object))
            return false;
    }
    return true;
}

void CollectReferencesInArea(World& world, RectangleArea& area, ItemDefinitionReferenceCollector& collector)
{
    Rect32 searchBounds;
    area.CopyViewBounds(&searchBounds);
    searchBounds.Intersect(&world.bounds);

    const int firstColumn = searchBounds.left / CellSize;
    const int lastColumn = searchBounds.right / CellSize;
    const unsigned int firstRow = searchBounds.top / CellSize;
    const unsigned int lastRow = searchBounds.bottom / CellSize;
    for (unsigned int row = firstRow; row <= lastRow; ++row)
    {
        Rect32 cellBounds(firstColumn * CellSize, row * CellSize, (firstColumn + 1) * CellSize, (row + 1) * CellSize);
        for (int column = firstColumn; column <= lastColumn; ++column)
        {
            const SpatialObjectCell& cell = world.cells[row * CellsPerRow + column];
            if (cell.objectFlags & collector.objectMask)
            {
                const int overlap = area.ClassifyRectangleOverlap(&cellBounds);
                if ((overlap == PartialOverlap || overlap == FullOverlap) &&
                    !CollectReferencesInCell(cell, area, overlap, collector))
                    return;
            }
            cellBounds.Offset(CellSize, 0);
        }
    }
}

template <typename Holder>
static void ReplaceDefinitions(const stl::list<stl::pair<Holder*, unsigned int>>& references,
    ItemDefinition* replacement)
{
    for (const auto& reference : references)
        reference.first->GetItem(reference.second)->definition = replacement;
}

void ReplaceDefinitionReferences(ItemDefinition* original, ItemDefinition* replacement)
{
    stl::list<stl::pair<CVXUnit*, unsigned int>> unitReferences;
    stl::list<stl::pair<CVXItemHolder*, unsigned int>> itemHolderReferences;
    ItemDefinitionReferenceCollector collector;
    collector.objectMask = AllObjects;
    collector.unitReferences = &unitReferences;
    collector.itemHolderReferences = &itemHolderReferences;
    collector.definition = original;
    collector.firstMatchPerObject = false;

    {
        RectangleArea worldArea(g_world->bounds);
        CollectReferencesInArea(*g_world, worldArea, collector);
    }

    ReplaceDefinitions(unitReferences, replacement);
    ReplaceDefinitions(itemHolderReferences, replacement);
}

int FindDefinitionPosition(ItemDefinitionLibrary& library, unsigned int itemTypeId)
{
    const int count = library.GetDefinitionCount();
    int position = 0;
    while (position < count && library.GetDefinition(position)->index != itemTypeId)
        ++position;
    return position;
}

unsigned int AddCustomCopy(ItemDefinitionLibrary& sourceLibrary, int sourcePosition)
{
    ItemDefinition* copy = new ItemDefinition;
    copy->Assign(sourceLibrary.GetDefinition(sourcePosition));
    copy->absentFromOtherLibrary = 0;
    copy->index = g_customItemDefinitions->GetLastDefinitionIndex() + 1;
    g_customItemDefinitions->AddDefinition(copy);
    return copy->index;
}

stl::string TranslateDefinitionId(const ItemDefinition& definition)
{
    return GetTranslatedStringData(g_gameLocalization->TranslateNoteText(definition.id, ""));
}

stl::string GetCustomDisplayName(const ItemDefinition& definition)
{
    stl::string originSuffix;
    const stl::string translatedId = TranslateDefinitionId(definition);
    originSuffix = FormatItemTypeOriginSuffix(EditedCustomItemDefinition);
    return translatedId + originSuffix;
}
}

stl::string FormatItemTypeOriginSuffix(int origin)
{
    char suffix[256];
    sprintf(suffix, kOriginSuffixFormat,
        g_gameLocalization->TranslateNoteText(GetOriginName(origin), kEmptyTextLiteral).c_str());
    return stl::string(suffix);
}

__declspec(noinline) char* FormatItemTypeNotificationName(char* destination, int customLibrary, unsigned int itemType)
{
    sprintf(destination, "%citemtype%u", customLibrary ? 'c' : 's', itemType);
    return destination;
}

int ItemTypePropertiesDialog::Initialize()
{
    if (definitionOrigin != UnassignedItemDefinition || itemTypeId != 0)
    {
        ItemDefinitionLibrary* library = definitionOrigin ? g_customItemDefinitions : g_defaultItemDefinitions;
        definitionIndex = 0;
        for (; definitionIndex < static_cast<int>((library->definitionsEnd - library->definitionsBegin)); ++definitionIndex)
        {
            if (library->GetDefinition(definitionIndex)->index == itemTypeId)
            {
                break;
            }
        }
    }
    UpdateActionButtons();
    CUITextW* scriptSignature = static_cast<CUITextW*>(FindChildOfClass(0x3000905, g_cUITextWClassName));
    scriptSignature->SetText(
        definitionOrigin == UnassignedItemDefinition && itemTypeId == 0 ? kEmptyTextLiteral : GetItemScriptTypeSignature(ItemScriptCount),
        1);
    CUITextW* firstSignedField = static_cast<CUITextW*>(FindChildOfClass(0x2000608, g_cUITextWClassName));
    CUITextW* secondSignedField = static_cast<CUITextW*>(FindChildOfClass(0x2000658, g_cUITextWClassName));
    CUITextW* thirdSignedField = static_cast<CUITextW*>(FindChildOfClass(0x2000609, g_cUITextWClassName));
    CUITextW* numeric60b = static_cast<CUITextW*>(FindChildOfClass(0x200060b, g_cUITextWClassName));
    CUITextW* numeric60e = static_cast<CUITextW*>(FindChildOfClass(0x200060e, g_cUITextWClassName));
    CUITextW* thousandLimitField = static_cast<CUITextW*>(FindChildOfClass(0x2000611, g_cUITextWClassName));
    CUITextW* lastSignedField = static_cast<CUITextW*>(FindChildOfClass(0x2000614, g_cUITextWClassName));
    CUITextW* percentField = static_cast<CUITextW*>(FindChildOfClass(0x3000802, g_cUITextWClassName));
    SetNumericRange(firstSignedField, -100, 100);
    SetNumericRange(secondSignedField, -100, 100);
    SetNumericRange(thirdSignedField, -100, 100);
    SetNumericRange(numeric60b, -100, 100);
    SetNumericRange(numeric60e, 0, 10);
    SetNumericRange(thousandLimitField, 0, 1000);
    SetNumericRange(lastSignedField, -100, 100);
    SetNumericRange(percentField, 0, 100);
    CWindow* unassignedItemBackground = static_cast<CWindow*>(FindChildOfClass(0x1000501, g_cUIBkgndClassName));
    CWindow* assignedItemBackground = static_cast<CWindow*>(FindChildOfClass(0x1000800, g_cUIBkgndClassName));
    if (definitionOrigin != UnassignedItemDefinition)
    {
        CUITextW* itemName = static_cast<CUITextW*>(FindChildOfClass(0x1000600, g_cUITextWClassName));
        itemName->ModifyFlags(0, ItemNameEditFlags, 1);
        unassignedItemBackground->ModifyFlags(0, HiddenControlFlag, 1);
    }
    else
    {
        assignedItemBackground->ModifyFlags(0, HiddenControlFlag, 1);
    }
    int initialized = UpdatingPropertyDialog::Initialize();
    CWindow* parentWindow = GetParentWindow();
    CObject* root = parentWindow;
    CUIAdvPropertyDlg* properties = root
        ? static_cast<CUIAdvPropertyDlg*>(root->CastTo(g_cuiAdvPropertyDlgClassName)) : nullptr;
    SelectTab(properties->verticalLayoutMode);
    return initialized;
}

void ItemTypePropertiesDialog::HandlePropertyNotification(const char* notification)
{
    char itemNotification[128];
    sprintf(itemNotification, "%citemtype%u", definitionOrigin == DefaultItemDefinition ? 's' : 'c', itemTypeId);
    if (strcmp(notification, itemNotification) == 0)
    {
        Refresh();
    }
    else if (strcmp(notification, kReindexItemsNotification) == 0 &&
        (definitionOrigin != UnassignedOriginItemDefinition || itemTypeId != 0))
    {
        ItemDefinitionLibrary* library = definitionOrigin == DefaultItemDefinition
            ? g_defaultItemDefinitions : g_customItemDefinitions;
        definitionIndex = 0;
        for (; definitionIndex < static_cast<int>(library->definitionsEnd - library->definitionsBegin); ++definitionIndex)
        {
            if (library->GetDefinition(definitionIndex)->index == itemTypeId)
                break;
        }
    }

    if (strcmp(notification, kSortItemTypesNotification) == 0)
        SortBrowseableChildren(browseable->GetParentBrowseable(1), nullptr);
}

// Compiler gap: not proven equal to the original (different: 201 of 206 trials agree. First difference: call #7: original calls 00000000, rebuilt calls 00000016). The game runs the original machine code for this function.
void ItemTypePropertiesDialog::Refresh()
{
    if (!IsNewItemType(*this))
    {
        ItemDefinitionLibrary* library =
            definitionOrigin == StandardItemDefinition ? g_defaultItemDefinitions : g_customItemDefinitions;
        ItemDefinition* definition = library->GetDefinition(definitionIndex);
        int target = 0;
        auto* targetCombo = static_cast<CVXUIPlayerComboBox*>(
            FindChildOfClass(ScriptTargetPropertyControl, g_itemSelectionComboClassName));
        if (targetCombo)
        {
            FillScriptTargetList(*targetCombo);
            target = FirstScriptTarget(definition->flags);
            selectedTarget = target;
            targetCombo->SetSelectedIndex(target, 1);
        }

        ShowScriptSignature(*this, target);
        SetControlText(*this, ItemIdPropertyControl, definition->id.c_str());
        SetControlText(*this, ItemDescriptionPropertyControl, definition->description.c_str());
        SetControlText(*this, ItemImagePropertyControl, definition->image.c_str());
        SetControlText(*this, ItemSoundPropertyControl, definition->sound.c_str());
        auto* retainedButton = static_cast<CUIButton*>(
            FindChildOfClass(RetainedWhenDroppedPropertyControl, g_cUIButtonClassName));
        retainedButton->SetValue(static_cast<short>(definition->retainedWhenDropped), 1);

        SetControlNumber(*this, MinAttackBonusPropertyControl, definition->minAttackBonus);
        SetControlNumber(*this, MaxAttackBonusPropertyControl, definition->maxAttackBonus);
        SetControlNumber(*this, MeleeDefenseBonusPropertyControl, definition->meleeDefenseBonus);
        SetControlNumber(*this, RangedDefenseBonusPropertyControl, definition->rangedDefenseBonus);
        SetControlNumber(*this, LevelBonusPropertyControl, definition->levelBonus);
        SetControlNumber(*this, ExperienceBonusPropertyControl, definition->experienceBonus);
        SetControlNumber(*this, HealthBonusPropertyControl, definition->healthBonus);
        SetControlNumber(*this, InitialUsesPropertyControl, definition->initialUses);
        SetControlText(*this, ScriptTextPropertyControl, definition->scripts.ForTarget(target).c_str());
    }
    modified = 0;
    ClearQueuedDialogAndComboEvents();
}

int ItemTypePropertiesDialog::ApplyChanges()
{
    CUITextW* position = FindTextControl(*this, ScriptPositionControl);
    CUITextW* script = FindTextControl(*this, ScriptTextControl);
    int column;
    int line;
    script->GetTextPositionMetrics(script->caretPosition, nullptr, &line, &column, nullptr, nullptr);
    char coordinates[256];
    sprintf(coordinates, "%d,%d", line + 1, column + 1);
    position->SetText(coordinates, 1);

    ItemDefinitionLibrary* library = definitionOrigin == DefaultItemDefinition
        ? g_defaultItemDefinitions : g_customItemDefinitions;
    ItemDefinition* definition = library->GetDefinition(definitionIndex);
    const stl::string oldId = definition->id;
    char text[ItemEditorTextSize];
    ReadItemEditorString(*this, ItemIdControl, definition->id, text);
    ReadItemEditorString(*this, ItemDescriptionControl, definition->description, text);
    ReadItemEditorString(*this, ItemImageControl, definition->image, text);
    ReadItemEditorString(*this, ItemSoundControl, definition->sound, text);
    CUIButton* retainedButton = static_cast<CUIButton*>(
        FindChildOfClass(RetainedWhenDroppedControl, g_cUIButtonClassName));
    definition->retainedWhenDropped = retainedButton->value;
    definition->minAttackBonus = ReadItemEditorNumber(*this, MinAttackBonusControl, text);
    definition->maxAttackBonus = ReadItemEditorNumber(*this, MaxAttackBonusControl, text);
    definition->meleeDefenseBonus = ReadItemEditorNumber(*this, MeleeDefenseBonusControl, text);
    definition->rangedDefenseBonus = ReadItemEditorNumber(*this, RangedDefenseBonusControl, text);
    definition->levelBonus = ReadItemEditorNumber(*this, LevelBonusControl, text);
    definition->experienceBonus = ReadItemEditorNumber(*this, ExperienceBonusControl, text);
    definition->healthBonus = ReadItemEditorNumber(*this, HealthBonusControl, text);
    definition->initialUses = ReadItemEditorNumber(*this, InitialUsesControl, text);
    ReadItemEditorString(*this, ScriptTextControl, definition->scripts.ForTarget(selectedTarget), text);

    if (definitionOrigin == CustomItemDefinition && oldId != definition->id)
    {
        const stl::string label = CustomItemLabel(definition->id);
        sprintf(text, "items/%citemtype%u", 'c', itemTypeId);
        SetPropertyBrowserEntryText(text, label.c_str());
        SortBrowseableChildren(browseable->GetParentBrowseable(), nullptr);
    }
    modified = 0;
    return 0;
}

void ItemTypePropertiesDialog::HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData)
{
    if (g_actionShortcuts.FindActionForKeyEvent(KeyReleaseMessage, key, keyData) == CompileScriptAction)
    {
        if (interfaceState != ScriptTab)
            SelectTab(ScriptTab);
        CompileSelectedScript();
        return;
    }
    HandleTabNavigation(message, key, keyData);
}

int ItemTypePropertiesDialog::HandleEvent(void* event)
{
    LayoutNotification* notification = static_cast<LayoutNotification*>(event);
    if (notification->code == TextChangedNotification)
    {
        if (notification->source->GetId() == ScriptTextControl)
        {
            FindTextControl(*this, ScriptStatusControl)->SetText(kEmptyTextLiteral, 1);
        }
        CUIControl* control = static_cast<CUIControl*>(CastItemEventSource(notification->source, g_uiControlClassName));
        if (!control || (control->controlId != ScriptPositionControl && control->controlId != ScriptStatusControl))
        {
            EditSelectedItemDefinition();
        }
    }
    else if (notification->code == ButtonClickedNotification)
    {
        CUIControl* control = static_cast<CUIControl*>(CastItemEventSource(notification->source, g_uiControlClassName));
        if (control)
        {
            switch (control->controlId)
            {
            case RetainedWhenDroppedControl:
                EditSelectedItemDefinition();
                break;
            case RestoreDefinitionControl:
                RestoreDefaultItemDefinition();
                break;
            case DeleteDefinitionControl:
                DeleteSelectedItemDefinition();
                return 0;
            case CompileScriptControl:
                CompileSelectedScript();
                break;
            }
        }
    }
    else if (notification->code == SelectionChangedNotification)
    {
        CUIControl* control = static_cast<CUIControl*>(CastItemEventSource(notification->source, g_uiControlClassName));
        if (control->controlId == ScriptTargetControl)
        {
            CUIComboBox* targets = static_cast<CUIComboBox*>(CastItemEventSource(notification->source, g_itemSelectionComboClassName));
            if (targets)
            {
                unsigned int target = targets->GetSelectedIndex();
                if (target >= ScriptTargetCount)
                {
                    target = 0;
                }
                CUITextW* signature = FindTextControl(*this, ScriptSignatureControl);
                const char* signatureText = definitionOrigin == UnassignedOriginItemDefinition && itemTypeId == 0
                    ? kEmptyTextLiteral : GetItemScriptTypeSignature(target);
                signature->SetText(signatureText, 1);
                CUITextW* script = FindTextControl(*this, ScriptTextControl);
                ItemDefinitionLibrary* library = definitionOrigin == DefaultItemDefinition
                    ? g_defaultItemDefinitions : g_customItemDefinitions;
                ItemDefinition* definition = library->GetDefinition(definitionIndex);
                if (script && definition)
                {
                    script->SetText(GetEditableItemScript(definition->scripts, target).data(), 1);
                }
                selectedTarget = target;
                ClearQueuedDialogAndComboEvents();
            }
        }
    }
    else
    {
        UpdateItemScriptPosition(*this);
    }
    return UpdatingPropertyDialog::HandleEvent(event);
}

void ItemTypePropertiesDialog::UpdateActionButtons()
{
    CUIButton* restore = static_cast<CUIButton*>(FindChildOfClass(RestoreDefinitionControl, g_cUIButtonClassName));
    CUIButton* remove = static_cast<CUIButton*>(FindChildOfClass(DeleteDefinitionControl, g_cUIButtonClassName));
    CUIButton* compile = static_cast<CUIButton*>(FindChildOfClass(CompileScriptControl, g_cUIButtonClassName));

    if (definitionOrigin == OverriddenItemDefinition)
    {
        restore->ModifyFlags(RestoreButtonFlag, 0, 1);
    }
    else
    {
        restore->ModifyFlags(0, RestoreButtonFlag, 1);
    }
    if (definitionOrigin == UnassignedOriginItemDefinition && itemTypeId != 0)
    {
        remove->ModifyFlags(0, DisabledWindowFlag, 1);
    }
    else
    {
        remove->ModifyFlags(DisabledWindowFlag, 0, 1);
    }
    if (definitionOrigin == UnassignedOriginItemDefinition && itemTypeId == 0)
    {
        compile->ModifyFlags(DisabledWindowFlag, 0, 1);
    }
    else
    {
        compile->ModifyFlags(0, DisabledWindowFlag, 1);
    }

    restore->Invalidate(nullptr, 1);
    remove->Invalidate(nullptr, 1);
    compile->Invalidate(nullptr, 1);
}

// Compiler gap: not proven equal to the original (different: 51 of 136 trials agree. First difference: original: return ; rebuilt: fault access to 0xff707400 (after 19 calls)). The game runs the original machine code for this function.
void ItemTypePropertiesDialog::CreateCustomItemDefinition()
{
    ItemDefinition* definition = new ItemDefinition;
    definition->index = g_customItemDefinitions->GetLastDefinitionIndex() + 1;
    definition->absentFromOtherLibrary = 1;
    g_customItemDefinitions->AddDefinition(definition);

    ItemTypeBrowseableUpdater updater;
    stl::string displayName;
    stl::string section;
    ItemTypeBrowseable* entry = static_cast<ItemTypeBrowseable*>(browseable);
    char text[4096];
    CUITextW* nameControl = static_cast<CUITextW*>(FindChildOfClass(itemNameControlId, g_cUITextWClassName));
    nameControl->CopyText(text, 0xffff);
    displayName = text;
    if (displayName.empty())
    {
        displayName = g_gameLocalization->TranslateNoteText("Unnamed", "").c_str();
    }
    else if (g_customItemDefinitions->translations)
    {
        displayName = g_customItemDefinitions->translations->TranslateNoteText(displayName, "");
    }

    itemTypeId = definition->index;
    definitionOrigin = customItemDefinitionOrigin;
    if (itemTypeId)
    {
        ItemDefinitionLibrary* library = g_customItemDefinitions;
        definitionIndex = 0;
        for (; definitionIndex < library->GetDefinitionCount(); ++definitionIndex)
        {
            if (library->GetDefinition(definitionIndex)->index == itemTypeId)
            {
                break;
            }
        }
    }

    displayName += FormatItemTypeOriginSuffix(customItemDefinitionOrigin);
    sprintf(text, "%citemtype%u", definitionOrigin ? 'c' : 's', itemTypeId);
    section = text;
    entry->SetText(displayName.c_str());
    entry->ReplaceStoredText(section.c_str());
    entry->itemTypeId = itemTypeId;
    entry->definitionKind = definitionOrigin;

    CBrowser* browser = entry->GetBrowseToken();
    ItemTypeBrowseable* placeholder = new ItemTypeBrowseable(
        GetTranslatedStringData(PrepareItemPlaceholderName(text)), static_cast<const char*>(text),
        0, customItemDefinitionOrigin);
    CBrowseable* parentEntry = entry->GetParentBrowseable();
    CBrowseable* registered = RegisterEditorObject(placeholder);
    browser->InsertNode(static_cast<CUITreeBrowseable*>(registered),
        static_cast<CUITreeBrowseable*>(parentEntry), insertItemPlaceholder);

    ItemTypeBrowseableFactory factory(entry->GetBrowseToken(), definition, itemTypeId, definitionOrigin);
    InsertPropertyBrowserEntry("items", &factory, insertItemPlaceholder);
    ApplyChanges();
    UpdateActionButtons();

    CUITextW* signature = static_cast<CUITextW*>(
        FindChildOfClass(scriptSignatureControlId, g_cUITextWClassName));
    signature->SetText(definitionOrigin == customItemDefinitionOrigin && itemTypeId == 0
        ? "" : GetItemScriptTypeSignature(noItemScript), 1);
    CUITextW* position = static_cast<CUITextW*>(
        FindChildOfClass(scriptPositionControlId, g_cUITextWClassName));
    CUITextW* script = static_cast<CUITextW*>(FindChildOfClass(scriptTextControlId, g_cUITextWClassName));
    int column;
    int line;
    script->GetTextPositionMetrics(script->caretPosition, nullptr, &column, &line, nullptr, nullptr);
    char positionText[256];
    sprintf(positionText, "%d,%d", column + 1, line + 1);
    position->SetText(positionText, 1);
    Refresh();
    ClearQueuedDialogAndComboEvents();
}

int __stdcall ReturnTrueForCallback(int unused)
{
    return 1;
}

void ItemTypeBrowseable::CreatePropertyDialog()
{
    propertyDialog = new ItemTypePropertiesDialog(
        reinterpret_cast<unsigned int>(static_cast<BrowserWindow&>(*GetBrowseToken()).GetParentWindow()),
        this, itemTypeId, definitionKind);
    CUIAdvBrowseable::CreatePropertyDialog();
}

int ItemTypeBrowseableUpdater::UpdateBrowseable(ItemTypeBrowseable* target)
{
    char section[256];
    target->SetText(displayName.c_str());
    sprintf(section, "%citemtype%u", definitionKind ? 'c' : 's', itemTypeId);
    target->ReplaceStoredText(section);
    target->definitionKind = definitionKind;
    target->itemTypeId = itemTypeId;
    return 1;
}

void* ItemTypeBrowseableFactory::CreateBrowseable(CBrowseable* object)
{
    if (object->GetBrowseToken() == currentBrowser)
    {
        return nullptr;
    }
    char section[32];
    return RegisterEditorObject(new ItemTypeBrowseable(displayName, section, itemTypeId, definitionKind));
}

void ItemTypePropertiesDialog::CompileSelectedScript()
{
    ApplyChanges();
    auto* statusControl = static_cast<CUITextW*>(FindChildOfClass(kScriptStatusControl, g_cUITextWClassName));
    auto* scriptEditor = static_cast<CUITextW*>(FindChildOfClass(kScriptEditorControl, g_cUITextWClassName));
    auto* scriptSelection =
        static_cast<CUIComboBox*>(FindChildOfClass(kScriptSelectionControl, g_itemSelectionComboClassName));
    unsigned int scriptType = scriptSelection ? scriptSelection->GetSelectedIndex() : 0;
    if (scriptType >= kItemScriptCount)
        scriptType = 0;

    ItemDefinitionLibrary* library = definitionOrigin ? g_customItemDefinitions : g_defaultItemDefinitions;
    ItemDefinition* definition = library->GetDefinition(definitionIndex);
    TextLexer lexer(const_cast<char*>(definition->scripts.ForTarget(scriptType).c_str()), 0, 1);
    unsigned int compiledSize;
    void* compiled = g_scriptCompilerDiagnostics->CompileWithParameterString(
        &lexer, &compiledSize, g_scriptCompilationOutput, GetItemScriptTypeSignature(scriptType));

    unsigned int line;
    unsigned int column;
    if (compiled)
        GetMemoryPool()->Free(compiled);
    else
        lexer.GetTokenLocation(&line, &column);
    ShowTranslated(statusControl, compiled ? kScriptCompiledCaption :
        SkipDiagnosticLocation(g_scriptCompilerDiagnostics->diagnosticBuffer));
    if (compiled)
        return;

    scriptEditor->SetCaretRowColumn(line - 1, column - 1, 1, 0);
    static_cast<CDesktop*>(g_uiRootWindow)->SetFocus(scriptEditor);
}

void ItemTypePropertiesDialog::DeleteSelectedItemDefinition()
{
    ItemDefinitionLibrary* library = definitionOrigin ? g_customItemDefinitions : g_defaultItemDefinitions;
    char path[512] = "items/";
    FormatItemTypeNotificationName(path + strlen(path), definitionOrigin, itemTypeId);
    RemovePropertyBrowserEntry(path, 1);

    ItemDefinition** position = library->definitionsBegin;
    while (position != library->definitionsEnd && (*position)->index != itemTypeId)
    {
        ++position;
    }

    if (position != library->definitionsEnd)
    {
        ItemDefinition* removed = *position;
        stl::list<stl::pair<CVXUnit*, unsigned int>> unitReferences;
        stl::list<stl::pair<CVXItemHolder*, unsigned int>> itemHolderReferences;
        CollectItemDefinitionReferences(removed, unitReferences, itemHolderReferences);

        for (const auto& reference : unitReferences)
        {
            reference.first->RemoveItemAt(reference.second, 0);
        }
        for (const auto& reference : itemHolderReferences)
        {
            reference.first->RemoveItemAt(reference.second, 0);
        }

        delete removed;
        EraseItemDefinition(*library, position);
    }

    BroadcastChange("reind_items");
    ApplyAndNotifyPropertyChange("ItemTypes");
    ApplyAndNotifyPropertyChange("ItemsLocator");
}

bool ItemDefinitionReferenceCollector::CollectReferences(CVXMapObj* object)
{
    CObject* root = object;
    CVXUnit* unit = root ? static_cast<CVXUnit*>(root->CastTo(g_unitClassName)) : nullptr;
    if (unit)
    {
        for (int index = 0; index < static_cast<int>(unit->GetItemCount()); ++index)
        {
            CVXItem* item = unit->GetItem(index);
            if (item && item->definition == definition)
            {
                unitReferences->push_back(stl::make_pair(unit, static_cast<unsigned int>(index)));
                if (firstMatchPerObject)
                {
                    return true;
                }
            }
        }
        return true;
    }
    root = object;
    CVXItemHolder* holder = root ? static_cast<CVXItemHolder*>(root->CastTo(g_cvxItemHolderClassName)) : nullptr;
    if (holder)
    {
        for (unsigned int index = 0; index < holder->GetItemCount(); ++index)
        {
            CVXItem* item = holder->GetItem(index);
            if (item && item->definition == definition)
            {
                itemHolderReferences->push_back(stl::make_pair(holder, index));
                if (firstMatchPerObject)
                {
                    return true;
                }
            }
        }
    }
    return true;
}

// Compiler gap: not proven equal to the original (different: 192 of 258 trials agree. First difference: call #17 to 0070ab57: stack argument 4 is 0xb in the original, 0x1 in the rebuilt). The game runs the original machine code for this function.
void ItemTypePropertiesDialog::RestoreDefaultItemDefinition()
{
    ItemDefinitionLibrary* source = definitionOrigin == kStandardItemDefinition
        ? g_defaultItemDefinitions : g_customItemDefinitions;
    stl::string name;
    UnitItemReferences unitReferences;
    HolderItemReferences holderReferences;
    ItemDefinition* removed = nullptr;

    for (ItemDefinition** position = source->definitionsBegin; position != source->definitionsEnd; ++position)
    {
        if ((*position)->index == itemTypeId)
        {
            removed = *position;
            CollectItemReferences(removed, unitReferences, holderReferences);
            name = removed->id;
            EraseItemDefinition(*source, position);
            break;
        }
    }

    ItemDefinition** defaultPosition = g_defaultItemDefinitions->definitionsBegin;
    ItemDefinition** const defaultsEnd = g_defaultItemDefinitions->definitionsEnd;
    while (defaultPosition != defaultsEnd && (*defaultPosition)->id != name)
    {
        ++defaultPosition;
    }
    ItemDefinition* replacement = *defaultPosition;
    RedirectItemReferences(unitReferences, replacement);
    RedirectItemReferences(holderReferences, replacement);
    delete removed;

    ItemDefinitionLibrary* custom = g_customItemDefinitions;
    for (ItemDefinition** position = custom->definitionsBegin; position < custom->definitionsEnd; ++position)
    {
        if ((*position)->index == itemTypeId)
        {
            EraseItemDefinition(*custom, position);
        }
    }

    char path[4096];
    CopyString(path, "items/");
    FormatItemTypeNotificationName(path + StringLength(path), definitionOrigin, itemTypeId);

    definitionOrigin = kStandardItemDefinition;
    itemTypeId = (*defaultPosition)->index;
    definitionIndex = 0;
    ItemDefinitionLibrary* defaults = g_defaultItemDefinitions;
    while (definitionIndex < defaults->GetDefinitionCount() &&
        defaults->GetDefinition(definitionIndex)->index != itemTypeId)
    {
        ++definitionIndex;
    }

    Refresh();

    FormatItemTypeLabel(name, (*defaultPosition)->id, kStandardItemDefinition);
    ItemTypeBrowseableUpdater updater(name, itemTypeId, definitionOrigin);
    VisitPropertyBrowserEntries(path, &updater);

    BroadcastChange("reind_items");
    ApplyAndNotifyPropertyChange("ItemTypes");
    ApplyAndNotifyPropertyChange("ItemsLocator");

    CUITextW* signature = static_cast<CUITextW*>(FindChildOfClass(kScriptSignatureControlId, g_cUITextWClassName));
    if (definitionOrigin == kCustomItemDefinition && itemTypeId == 0)
    {
        signature->SetText("", 1);
    }
    else
    {
        signature->SetText(GetItemScriptTypeSignature(kItemScriptType), 1);
    }
    UpdateActionButtons();

    CUITextW* coordinates = static_cast<CUITextW*>(
        FindChildOfClass(kScriptCoordinatesControlId, g_cUITextWClassName));
    CUITextW* scriptText = static_cast<CUITextW*>(FindChildOfClass(kScriptTextControlId, g_cUITextWClassName));
    int line;
    int column;
    scriptText->GetTextPositionMetrics(scriptText->caretPosition, nullptr, &line, &column, nullptr, nullptr);

    char coordinateText[256];
    sprintf(coordinateText, "%d,%d", line + 1, column + 1);
    coordinates->SetText(coordinateText, 1);
    ClearQueuedDialogAndComboEvents();
}

void ItemTypePropertiesDialog::EditSelectedItemDefinition()
{
    char path[512];

    if (definitionOrigin == EditedUnassignedItemDefinition && itemTypeId == 0)
        CreateCustomItemDefinition();

    if (definitionOrigin == EditedDefaultItemDefinition)
    {
        const unsigned int customTypeId = AddCustomCopy(*LibraryForOrigin(definitionOrigin), definitionIndex);
        ItemDefinition* original = LibraryForOrigin(definitionOrigin)->GetDefinition(definitionIndex);
        if (!original)
            return;

        ItemTypeBrowseableUpdater updater(GetCustomDisplayName(*original), customTypeId, EditedCustomItemDefinition);
        strcpy(path, "items/");
        FormatItemTypeNotificationName(path + strlen(path), definitionOrigin, itemTypeId);
        VisitPropertyBrowserEntries(path, &updater);

        itemTypeId = updater.itemTypeId;
        definitionOrigin = updater.definitionKind;
        if (definitionOrigin != EditedUnassignedItemDefinition || itemTypeId != 0)
            definitionIndex = FindDefinitionPosition(*LibraryForOrigin(definitionOrigin), itemTypeId);
        UpdateActionButtons();

        ReplaceDefinitionReferences(original, LibraryForOrigin(definitionOrigin)->GetDefinition(definitionIndex));
    }

    sprintf(path, "%citemtype%u", definitionOrigin == EditedDefaultItemDefinition ? 's' : 'c', itemTypeId);
    ApplyAndNotifyPropertyChange(path);
    SortBrowseableChildren(browseable->GetParentBrowseable(), reinterpret_cast<void*>(1));
    ApplyAndNotifyPropertyChange("SortItemTypes");
    ApplyAndNotifyPropertyChange("ItemTypes");
    ApplyAndNotifyPropertyChange("ItemsLocator");
    FlushPendingChanges();
}

void PopulateItemTypesTree(CBrowser* tree, CUITreeBrowseable* parent)
{
    CUIAdvBrowseable* group = new CUIAdvBrowseable("Item types", kEmptyTextLiteral, "items", 0);
    RegisterEditorObject(group);
    tree->InsertNode(group, parent, ItemGroupPlacement);

    char section[256];
    const ItemDefinitionLibrary* defaults = g_defaultItemDefinitions;
    for (ItemDefinition** current = defaults->definitionsBegin; current != defaults->definitionsEnd; ++current)
    {
        const ItemDefinition& item = **current;
        const stl::string label = GetItemTypeLabel(item, StandardItemDefinition);
        if (!IsReplacedByCustomDefinition(item))
        {
            InsertItemType(tree, group, new ItemTypeBrowseable(label.c_str(),
                FormatItemTypeSection(section, item.index, StandardItemDefinition), item.index,
                StandardItemDefinition));
        }
    }

    const ItemDefinitionLibrary* customs = g_customItemDefinitions;
    for (ItemDefinition** current = customs->definitionsBegin; current != customs->definitionsEnd; ++current)
    {
        const ItemDefinition& item = **current;
        const int origin = item.absentFromOtherLibrary ? CustomItemDefinition : CustomizedItemDefinition;
        const stl::string label = GetItemTypeLabel(item, origin);
        InsertItemType(tree, group, new ItemTypeBrowseable(label.c_str(),
            FormatItemTypeSection(section, item.index, origin), item.index, origin));
    }

    ItemTypeBrowseable* newItemType = new ItemTypeBrowseable(
        GetTranslatedStringData(g_gameLocalization->TranslateNoteText(kNewItemTypeCaption, kEmptyTextLiteral)),
        FormatItemTypeSection(section, 0, CustomItemDefinition), 0, CustomItemDefinition);
    InsertItemType(tree, group, newItemType);
    SortBrowseableChildren(group, reinterpret_cast<void*>(ItemTypeSortContext));
}

unsigned int ValidateItemDefinitions(int* errors, void (*report)(const stl::string*, const char*, int))
{
    ItemDefinitionLibrary standard;
    ItemDefinitionLibrary custom;
    stl::string message;
    stl::hash_set<stl::string> identifiers(100);
    bool success = true;
    void* standardLoadError = standard.LoadXml("data/items.xml");
    void* customLoadError = custom.LoadXml("CurrentGame/itemsCustom.xml");
    if (standardLoadError && customLoadError)
    {
        return 1;
    }

    ItemDefinitionLibrary* library = &standard;
    const char* registryName = "standart";
    char buffer[1024];
    const unsigned int scriptCount = 9;
    for (int pass = 0; pass < 2; ++pass)
    {
        for (int index = 0; index < library->definitionsEnd - library->definitionsBegin; ++index)
        {
            ItemDefinition* item = library->definitionsBegin[index];
            if (pass == 0 && custom.FindIndexById(item->id.c_str()) >= 0)
            {
                continue;
            }

            if (identifiers.find(item->id) != identifiers.end())
            {
                success = false;
                sprintf(buffer, "[IType] item type id '%s' used more than once in %s registry",
                    item->id.c_str(), registryName);
                message = buffer;
                if (errors)
                {
                    ++*errors;
                }
                if (report)
                {
                    report(&message, "p3w", 0);
                }
            }
            identifiers.insert(item->id);

            if (item->initialUses < 0)
            {
                success = false;
                sprintf(buffer, "[IType] item type '%s' located in %s registry has negative use count",
                    item->id.c_str(), registryName);
                message = buffer;
                if (errors)
                {
                    ++*errors;
                }
                if (report)
                {
                    report(&message, kItemPrecompileFailureDiagnostic, 0);
                }
            }

            stl::string diagnostic;
            unsigned int line;
            unsigned int column;
            for (unsigned int scriptType = 0; scriptType < scriptCount; ++scriptType)
            {
                const char* source = GetItemScript(item->scripts, scriptType).c_str();
                const char* signature = GetItemScriptTypeSignature(scriptType);
                if (CompileScriptForValidation(source, signature, &line, &column, &diagnostic))
                {
                    continue;
                }

                success = false;
                const char* scriptName = GetItemScriptTypeName(scriptType);
                sprintf(buffer,
                    "[IType] unable to compile script for item type '%s' located in %s registry: (%s: %d, %d) %s",
                    item->id.c_str(), registryName, scriptName, line, column, diagnostic.c_str());
                message = buffer;
                if (errors)
                {
                    ++*errors;
                }
                if (report)
                {
                    report(&message, kItemScriptFailureDiagnostic, 0);
                }
            }
        }
        library = &custom;
        registryName = "custom";
        identifiers.clear();
    }
    identifiers.clear();
    return success;
}
