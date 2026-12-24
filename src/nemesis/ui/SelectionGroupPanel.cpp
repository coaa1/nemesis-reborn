#include "ui/SelectionGroupPanel.h"

#include "engine/ScriptArguments.h"
#include "engine/ScriptObjectList.h"
#include "game/CommandRegistry.h"
#include "game/CommandSubmission.h"
#include "game/Hero.h"
#include "game/Item.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/ObjectSelection.h"
#include "game/ScriptAI.h"
#include "game/Unit.h"
#include "graphics/Bitmap.h"
#include "resource/HandleObject.h"
#include "resource/TranslationTable.h"
#include "ui/Control.h"
#include "ui/GameConsole.h"
#include "ui/GlobalSpellsVisible.h"
#include "ui/HelpViewer.h"
#include "ui/InterfaceCommand.h"
#include "ui/InterfaceWindow.h"
#include "ui/MultiplayerLobby.h"
#include "ui/QueuedActionControl.h"
#include "ui/ScriptInterface.h"
#include "ui/SelectionController.h"
#include "ui/Window.h"
#include "world/MapObject.h"
#include "world/RandomMapGenerator.h"

#include "stl/algorithm.h"
#include "stl/deque.h"
#include "stl/hash_map.h"
#include "stl/list.h"
#include "stl/string.h"

namespace
{
const unsigned int kIndividualGroupUnit = 0x01000000;

enum SelectionGroupFlags
{
    GroupSelected = 1u,
    GroupRepresentsHero = 2u,
    SelectWholeGroup = 0x10000u,
    HeroObjectFlag = 0x01000000u,
    SelectionDiplomacyMask = 0x21u
};

bool IsHeroGroupUnit(const CVXUnit* unit)
{
    return unit && (unit->dwFlags & HeroObjectFlag) != 0;
}

unsigned int GetSelectionGroupKey(const QueueDisplayItem& item)
{
    return reinterpret_cast<unsigned int>(item.command);
}

bool IsSelectionGroupHero(const QueueDisplayItem& item, const CVXUnit* hero)
{
    return hero && static_cast<const void*>(hero) == static_cast<const void*>(item.command);
}

void ClearSelectionGroups(SelectionGroupPanel& panel)
{
    panel.items.clear();
    panel.groups.clear();
}

bool AttachSelectionGroupHero(SelectionGroupPanel& panel, unsigned int index)
{
    unsigned int position = 0;
    for (auto& item : panel.items)
    {
        if (position++ != index)
            continue;
        if (!(item.commandId & GroupRepresentsHero))
            break;

        auto group = panel.groups.find(GetSelectionGroupKey(item));
        if (group == panel.groups.end())
            continue;

        ScriptObjectList previousSelection;
        g_userInput->GetSelection()->CopySelectedObjectIds(&previousSelection);
        panel.ApplyGroupSelection();

        if (!g_userInput->currentSelection.unitHandles.empty())
        {
            if (g_userInput->GetSelection()->CanControl())
            {
                g_userInput->SynchronizeSelectionCommands();
                CVXCmdUI* command = new CVXCmdUI;
                command->Submit(g_game->currentPlayer);
                command->commandDefinition = g_commandCatalog->FindCommandByName("attach");

                CVXUnit* hero = group->second.representativeUnit;
                if (!IsSelectionGroupHero(item, hero))
                {
                    ClearSelectionGroups(panel);
                    return true;
                }

                command->handle = hero->Handle;
                g_game->EnqueueLocalCommand(reinterpret_cast<CVXCmdBase*>(command));
                g_userInput->ClearSelection(0u);
            }
        }

        CVXScriptObj* lastObject = nullptr;
        for (unsigned short handle : previousSelection.objectIds)
        {
            lastObject = static_cast<CVXScriptObj*>(ResolveHandle(handle));
            if (lastObject)
                g_userInput->AddToSelection(lastObject, 0);
        }
        if (lastObject)
            g_userInput->AddToSelection(lastObject, 0);
        break;
    }
    return false;
}

bool ShowSelectionGroupHelp(SelectionGroupPanel& panel, unsigned int index)
{
    QueueDisplayItem* item = panel.GetItem(index);
    stl::string help;
    auto group = panel.groups.find(GetSelectionGroupKey(*item));
    if (group == panel.groups.end())
    {
        ClearSelectionGroups(panel);
        return true;
    }

    if (item->commandId & GroupRepresentsHero)
    {
        if (group->second.representativeUnit)
            help = group->second.representativeUnit->definition->help;
    }
    else if (group->second.definition)
    {
        help = group->second.definition->help;
    }

    if (!help.empty())
    {
        ShowHelp(help.c_str(), nullptr);
        return false;
    }

    stl::string fallback;
    const char* configuredHelp = g_gameplayConfiguration->GetString("GamePlay", "UpperInterfaceHelp");
    if (configuredHelp)
    {
        fallback = configuredHelp;
        if (panel.parent)
        {
            CVXInterfaceWnd* interfaceWindow =
                static_cast<CVXInterfaceWnd*>(panel.parent->CastTo(g_cvxInterfaceWndClassName));
            if (interfaceWindow && interfaceWindow->IsInputIdle())
                ShowHelp(fallback.c_str(), nullptr);
        }
    }
    return false;
}

bool UpdateSelectionGroupLabel(SelectionGroupPanel& panel, unsigned int index)
{
    if (index == static_cast<unsigned int>(-1) || index >= static_cast<unsigned int>(panel.GetItemCount()))
    {
        panel.selectionChanged[0] = 0;
        return false;
    }

    QueueDisplayItem* item = panel.GetItem(index);
    auto group = panel.groups.find(GetSelectionGroupKey(*item));
    if (group == panel.groups.end())
    {
        PrintConsoleFormatted(g_game->console, "Cant find the key");
        ClearSelectionGroups(panel);
        return true;
    }

    if (item->commandId & GroupRepresentsHero)
    {
        CVXUnit* hero = group->second.representativeUnit;
        if (!IsSelectionGroupHero(*item, hero))
        {
            PrintConsoleFormatted(g_game->console, "pHero == NULL");
            ClearSelectionGroups(panel);
            return true;
        }

        stl::string name = hero->GetDisplayName();
        unsigned int level = hero->GetLevel();
        TranslateFormat(g_gameLocalization, panel.selectionChanged, "%s1 (level %d2)", name.c_str(), level);
        return false;
    }

    ScriptClassDefinition* definition = group->second.definition;
    if (!definition)
    {
        PrintConsoleFormatted(g_game->console, "pClass == NULL");
        ClearSelectionGroups(panel);
        return true;
    }

    if (item->displayCount == 1)
    {
        TranslateFormat(g_gameLocalization, panel.selectionChanged, "One %s1", definition->mapName.c_str());
    }
    else
    {
        stl::string generatedPlural;
        const stl::string* plural = &definition->alternateMapName;
        if (plural->empty())
        {
            generatedPlural = definition->mapName + kTimeAndPluralSuffix;
            plural = &generatedPlural;
        }
        TranslateFormat(g_gameLocalization, panel.selectionChanged, "%d1 %s2", item->displayCount, plural->c_str());
    }
    return false;
}

const unsigned int GroupCollectionFlag = 0x01000000u;

enum SelectionNotification
{
    kSelectionChanged = 0x17050001,
    kSelectionReset = 0x17050002
};

enum
{
    kHeroGroup = 2,
    kHeroSelected = 4
};

const unsigned int kHiddenWindow = 0x100;
const unsigned int kHeroUnit = 0x1000000;
const unsigned short kNoHero = 0xffff;

// A hero without soldiers: a count of zero would mark the group as empty.
const int kHeroWithoutSoldiers = -1;

// A hero and the soldiers attached to it share the group identified by the hero object.
unsigned int HeroGroupKey(const CVXUnit* hero)
{
    return reinterpret_cast<unsigned int>(hero);
}

// Other units are grouped by definition and owner.
unsigned int DefinitionGroupKey(const CVXUnit* unit)
{
    return reinterpret_cast<unsigned int>(unit->definition) + unit->player->playerIndex;
}

void ResetGroupTotals(stl::list<QueueDisplayItem>& groups)
{
    for (QueueDisplayItem& group : groups)
    {
        group.displayCount = 0;
        group.progressValue = 0;
        group.progressMaximum = 0;
    }
}

void AddUnitToTotals(QueueDisplayItem& group, const CVXUnit* unit)
{
    ++group.displayCount;
    group.progressValue += unit->health;
    group.progressMaximum += unit->maxhealth;
}

bool IsSingleHeroSelected()
{
    ObjectSelection& selection = g_userInput->currentSelection;
    const CVXScriptObj* firstSelected = selection.GetFirstObject();
    return firstSelected && (firstSelected->dwFlags & kHeroUnit) && selection.GetObjectCount() == 1;
}

bool IsHeroAmongMembers(const CVXUnit* unit, stl::deque<unsigned short>& memberIds)
{
    return stl::find(memberIds.begin(), memberIds.end(), unit->attachedHeroId) != memberIds.end();
}

void AddHeroToGroups(SelectionGroupPanel& panel, CVXUnit* hero)
{
    const unsigned int key = HeroGroupKey(hero);
    auto found = panel.groups.find(key);
    if (found == panel.groups.end())
    {
        panel.AddGroup(hero, kHeroGroup | kHeroSelected, key);
        return;
    }

    QueueDisplayItem& group = *found->second.groupNode;
    AddUnitToTotals(group, hero);
    group.commandId |= kHeroSelected;
}

void AddSoldierToGroups(SelectionGroupPanel& panel, CVXUnit* unit, bool joinHeroGroup)
{
    CVXUnit* representative = unit;
    unsigned int groupFlags = 0;
    unsigned int key;
    if (joinHeroGroup)
    {
        representative = static_cast<CVXUnit*>(ResolveHandle(unit->attachedHeroId));
        groupFlags = kHeroGroup;
        key = HeroGroupKey(representative);
    }
    else
    {
        key = DefinitionGroupKey(unit);
    }

    auto found = panel.groups.find(key);
    if (found == panel.groups.end())
    {
        panel.AddGroup(representative, groupFlags, key);
    }
    else
    {
        AddUnitToTotals(*found->second.groupNode, unit);
    }
}

void AddMembersToGroups(SelectionGroupPanel& panel, stl::deque<unsigned short>& memberIds, bool ignoreHeroes)
{
    for (unsigned short memberId : memberIds)
    {
        CVXUnit* unit = static_cast<CVXUnit*>(ResolveHandle(memberId));
        if (!unit)
        {
            continue;
        }

        if (unit->dwFlags & kHeroUnit)
        {
            AddHeroToGroups(panel, unit);
            continue;
        }

        const bool joinHeroGroup =
            unit->attachedHeroId != kNoHero && !ignoreHeroes && IsHeroAmongMembers(unit, memberIds);
        AddSoldierToGroups(panel, unit, joinHeroGroup);
    }
}

void RemoveEmptyGroups(SelectionGroupPanel& panel)
{
    for (auto group = panel.items.begin(); group != panel.items.end();)
    {
        if (group->displayCount == 0)
        {
            panel.groups.erase(GetSelectionGroupKey(*group));
            group = panel.items.erase(group);
        }
        else
        {
            ++group;
        }
    }
}

// The number shown next to a selected hero counts only the soldiers.
void ExcludeHeroesFromCounts(stl::list<QueueDisplayItem>& groups)
{
    for (QueueDisplayItem& group : groups)
    {
        if ((group.commandId & kHeroGroup) && (group.commandId & kHeroSelected))
        {
            const int soldierCount = group.displayCount - 1;
            group.displayCount = soldierCount ? soldierCount : kHeroWithoutSoldiers;
        }
    }
}

typedef stl::hash_map<unsigned int, SelectionGroupEntry> SelectionGroupMap;
const unsigned int kHeroObjectFlag = 0x1000000;
const unsigned short kNoAttachedHero = 0xffff;

// A group's display item keeps the group state in commandId and the member quota in its first additional value.
enum
{
    kGroupMarked = 1,
    kGroupRejectsRegularUnits = 4
};

bool IsHero(const CVXScriptObj* object)
{
    return (object->dwFlags & kHeroObjectFlag) != 0;
}

unsigned int OwnerFirstDefinitionGroupKey(const CVXUnit* unit)
{
    return unit->player->playerIndex + reinterpret_cast<unsigned int>(unit->definition);
}

int& RemainingMembers(QueueDisplayItem& group)
{
    return group.additionalDisplayValues[0];
}

// A regular unit belongs to the group of its attached hero if there is one, otherwise to the group of its definition.
SelectionGroupMap::iterator FindRegularUnitGroup(SelectionGroupMap& groups, const CVXUnit* unit,
                                                        bool ignoreAttachedHero)
{
    if (unit->attachedHeroId != kNoAttachedHero && !ignoreAttachedHero)
    {
        const CVXUnit* hero = static_cast<CVXUnit*>(ResolveHandle(unit->attachedHeroId));
        SelectionGroupMap::iterator heroGroup = groups.find(HeroGroupKey(hero));
        if (heroGroup != groups.end())
        {
            return heroGroup;
        }
    }
    return groups.find(OwnerFirstDefinitionGroupKey(unit));
}

// Returns the display item of the marked group that the unit may be selected through, or null.
QueueDisplayItem* FindMarkedGroup(SelectionGroupMap& groups, const CVXUnit* unit, bool ignoreAttachedHero)
{
    const bool isHero = IsHero(unit);
    SelectionGroupMap::iterator found =
        isHero ? groups.find(HeroGroupKey(unit)) : FindRegularUnitGroup(groups, unit, ignoreAttachedHero);
    if (found == groups.end())
    {
        return nullptr;
    }

    QueueDisplayItem& group = *found->second.groupNode;
    if (!isHero && (group.commandId & kGroupRejectsRegularUnits))
    {
        return nullptr;
    }
    return (group.commandId & kGroupMarked) ? &group : nullptr;
}

const unsigned int kKeyReleased = 0x202;
const unsigned short kShiftKey = 0x10;

#pragma pack(push, 1)
struct SelectionImageOptions
    {
        TaggedArgumentList arguments;
        unsigned char reservedByte;
        unsigned char opacity;
        unsigned int reservedWord;
    };
#pragma pack(pop)

const unsigned char OpaqueQueueFrameOpacity = 100;
const unsigned int QueueFramePlayerArgument = 0;

#pragma pack(push, 1)
struct QueueSelectionFrameOptions
{
    TaggedArgumentList arguments;
    unsigned char flags;
    unsigned char opacity;
    unsigned int renderingParameter;
};
#pragma pack(pop)
}

// Compiler gap: not proven equal to the original (different: 7 of 146 trials agree. First difference: memory at this+0x1b8 or 0x100401b8: original leaves 0x421d1d1d, rebuilt leaves 0x42400000). The game runs the original machine code for this function.
SelectionGroupPanel::SelectionGroupPanel(CWindow* parent)
    : QueuedActionControl(parent), displaySettings()
{
    backImage = nullptr;
    selectionChanged[0] = '\0';
}

void SelectionGroupPanel::HandleItemEvent(unsigned int index, unsigned int event)
{
    if (!displaySettings.MatchesSelection())
        return;
    if (!g_userInput->GetSelectionDisplayClass())
        return;

    PlayerState* player = g_game->currentPlayer;
    CVXScriptObj* firstObject = g_userInput->GetSelection()->GetFirstObject();
    if (firstObject->player->diplomacyFlags[player->playerIndex] & SelectionDiplomacyMask)
    {
        switch (event)
        {
        case 0:
        case 1:
        case 2:
        case 3:
        case 4:
        case 5:
        case 8:
        {
            unsigned int position = 0;
            for (auto& item : items)
            {
                if (position++ != index)
                    continue;

                if (g_keyboardInput->IsKeyDown(VK_CONTROL))
                {
                    item.commandId |= GroupSelected;
                    ++item.additionalDisplayValues[0];
                }
                else
                {
                    item.commandId ^= GroupSelected;
                    item.additionalDisplayValues[0] = item.commandId & GroupSelected ? SelectWholeGroup : 0;
                }
                item.overlayBitmap = item.commandId & GroupSelected ? selectionFrameImage : noSelectionFrameImage;
                break;
            }
            if (!g_keyboardInput->IsKeyDown(VK_SHIFT))
                ApplyGroupSelection();
            break;
        }
        case 7:
            if (g_keyboardInput->IsKeyDown(VK_SHIFT))
            {
                if (AttachSelectionGroupHero(*this, index))
                    return;
            }
            else if (ShowSelectionGroupHelp(*this, index))
            {
                return;
            }
            break;
        }
    }

    if (UpdateSelectionGroupLabel(*this, index))
        return;
    if (strcmp(g_game->helpText->text, selectionChanged) != 0)
        g_game->helpText->SetText(selectionChanged);
}

const char* SelectionGroupPanel::GetText(int unused)
{
    return selectionChanged;
}

bool CollectSelectionGroupMembers(ScriptObjectList* members)
{
    CVXScriptObj* selected = g_userInput->GetFirstSelectedObject();
    if (!selected)
    {
        return false;
    }

    if (static_cast<unsigned int>(g_userInput->GetSelectionCount()) <= 1)
    {
        const ScriptObjectList* source;
        if (selected->dwFlags & kIndividualGroupUnit)
        {
            source = &static_cast<CVXHero*>(selected)->army;
        }
        else
        {
            CVXHolder* holder = static_cast<CVXHolder*>(selected->ResolveContainingObject());
            if (!holder)
            {
                return false;
            }
            source = &holder->containedUnits;
        }

        members->objectIds = source->objectIds;
        return true;
    }

    g_userInput->GetSelection()->CopySelectedObjectIds(members);
    CVXMapObj* first = static_cast<CVXMapObj*>(ResolveHandle(members->objectIds.front()));
    ScriptClassDefinition* firstDefinition = first ? first->definition : nullptr;
    bool differentDefinitions = false;
    ScriptObjectList selectedMembers(*members);

    for (unsigned short handle : selectedMembers.objectIds)
    {
        CVXMapObj* object = static_cast<CVXMapObj*>(ResolveHandle(handle));
        if (!object)
        {
            continue;
        }

        if (object->definition != firstDefinition)
        {
            differentDefinitions = true;
        }

        if (object->dwFlags & kIndividualGroupUnit)
        {
            CVXHero* endHero = static_cast<CVXHero*>(FilterObjectByGroupMembershipBit(object));
            auto last = endHero->army.objectIds.end();
            CVXHero* beginHero = static_cast<CVXHero*>(FilterObjectByGroupMembershipBit(object));
            members->objectIds.insert(members->objectIds.end(), beginHero->army.objectIds.begin(), last);
        }
    }

    if (!differentDefinitions)
    {
        members->objectIds.clear();
    }
    return differentDefinitions;
}

CVXMapObj* __fastcall FilterObjectByGroupMembershipBit(CVXMapObj* object)
{
    return object && (object->dwFlags & GroupCollectionFlag) ? object : nullptr;
}

stl::hash_map<unsigned int, SelectionGroupEntry>::iterator SelectionGroupPanel::AddGroup(
    CVXUnit* unit, unsigned int groupFlags, unsigned int key)
{
    auto item = items.insert(items.end(), QueueDisplayItem());
    SharedBitmap* portrait = unit->icon ? unit->icon->portrait : nullptr;
    if (!portrait)
        portrait = unit->definition->sharedBitmap;

    item->icon = portrait;
    item->displayCount = 1;
    item->progressValue = unit->health;
    item->progressMaximum = unit->maxhealth;
    item->commandId = groupFlags;
    item->additionalDisplayValues[0] = 0;
    item->additionalDisplayValues[1] = unit->player->playerIndex;
    item->command = reinterpret_cast<CommandDefinition*>(key);
    item->overlayBitmap = noSelectionFrameImage;
    item->iconColorKeyEnabled = 1;
    item->overlayParameter = 0;

    groups.resize(groups.size() + 1);
    auto inserted = groups.insert_noresize(
        stl::pair<const unsigned int, SelectionGroupEntry>(key, SelectionGroupEntry()));
    SelectionGroupEntry& group = inserted.first->second;
    group.aggregateValues[0] = reinterpret_cast<unsigned int>(item->icon);
    group.aggregateValues[1] = 0;
    group.aggregateValues[2] = 0;
    group.groupNode = item;
    group.representativeUnit = IsHeroGroupUnit(unit) ? unit : nullptr;
    group.definition = IsHeroGroupUnit(unit) ? nullptr : unit->definition;
    return inserted.first;
}

int SelectionGroupPanel::HandleEvent(void* event)
{
    const unsigned int notification = static_cast<const WindowEvent*>(event)->notificationCode;
    if (notification == kSelectionChanged || notification == kSelectionReset)
    {
        if (notification == kSelectionReset)
        {
            ClearSelectionGroups(*this);
        }

        g_userInput->GetSelection()->GetFirstObject();
        if (displaySettings.MatchesSelection())
        {
            ModifyFlags(0, kHiddenWindow, 1);
            if (!g_userInput->GetSelectionDisplayClass())
            {
                return CUIControl::HandleEvent(event);
            }

            ScriptObjectList members;
            if (!CollectSelectionGroupMembers(&members) || members.objectIds.empty())
            {
                ClearSelectionGroups(*this);
                return CUIControl::HandleEvent(event);
            }

            const bool ignoreHeroes = IsSingleHeroSelected();
            ResetGroupTotals(items);
            AddMembersToGroups(*this, members.objectIds, ignoreHeroes);
            RemoveEmptyGroups(*this);
            ExcludeHeroesFromCounts(items);
        }
        else
        {
            ClearSelectionGroups(*this);
            ModifyFlags(kHiddenWindow, 0, 1);
        }
    }

    itemSequence = items.size();
    Invalidate(nullptr, 1);
    return CUIControl::HandleEvent(event);
}

void SelectionGroupPanel::ApplyGroupSelection()
{
    const CVXScriptObj* firstSelected = g_userInput->GetFirstSelectedObject();
    const bool onlyHeroSelected = firstSelected && IsHero(firstSelected) && g_userInput->GetSelectionCount() == 1;

    ScriptObjectList members;
    CollectSelectionGroupMembers(&members);

    bool selectionCleared = false;
    for (unsigned short handle : members.objectIds)
    {
        CVXUnit* unit = static_cast<CVXUnit*>(ResolveHandle(handle));
        if (!unit)
        {
            continue;
        }

        QueueDisplayItem* group = FindMarkedGroup(groups, unit, onlyHeroSelected);
        if (!group)
        {
            continue;
        }

        // The old selection goes as soon as a marked group is met, even if its quota is empty.
        if (!selectionCleared)
        {
            selectionCleared = true;
            g_userInput->ClearSelection(0u);
        }
        if (RemainingMembers(*group) != 0)
        {
            g_userInput->AddToSelection(unit, 0);
            --RemainingMembers(*group);
        }
    }

    for (auto& entry : groups)
    {
        QueueDisplayItem& group = *entry.second.groupNode;
        group.commandId &= ~kGroupMarked;
        RemainingMembers(group) = 0;
    }
}

void SelectionGroupPanel::HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData)
{
    if (!g_userInput || !g_userInput->GetSelectionDisplayClass())
    {
        return;
    }

    if (message == kKeyReleased && static_cast<unsigned short>(key) == kShiftKey &&
        displaySettings.MatchesSelection())
    {
        ApplyGroupSelection();
    }
    CUIControl::HandleKeyEvent(message, key, keyData);
}

void SelectionGroupPanel::DrawItem(void* renderer, const QueueDisplayItem* item, int x)
{
    if (backImage)
    {
        QueueSelectionFrameOptions options = {};
        options.opacity = OpaqueQueueFrameOpacity;
        options.arguments.Append(QueueFramePlayerArgument, static_cast<unsigned int>(item->additionalDisplayValues[1]) + 1);
        backImage->DrawWithOptions(renderer, x, 0, &options);
    }
    QueuedActionControl::DrawItem(renderer, item, x);
}

SelectionGroupEntry::SelectionGroupEntry(const SelectionGroupEntry& source)
    : representativeUnit(source.representativeUnit),
      definition(source.definition),
      aggregateValues{source.aggregateValues[0], source.aggregateValues[1], source.aggregateValues[2]},
      groupNode(source.groupNode)
{
}
