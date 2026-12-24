#include "editor/ScenarioProperties.h"

#include "base/Strings.h"
#include "editor/BuildingImportDialog.h"
#include "editor/GameProperties.h"
#include "editor/MinimapLabelEditor.h"
#include "editor/NoteProperties.h"
#include "editor/ObjectProperties.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/ScriptAI.h"
#include "graphics/VXImage.h"
#include "ui/Browser.h"
#include "ui/Button.h"
#include "ui/ComboBox.h"
#include "ui/Dialog.h"
#include "ui/GameSettingsDialog.h"
#include "ui/List.h"
#include "ui/MapView.h"
#include "ui/MultiplayerLobby.h"
#include "ui/PropertyDialog.h"
#include "ui/ScriptInterface.h"
#include "ui/TextControl.h"

#include "stl/string.h"

namespace
{
constexpr unsigned int kScenarioTextControl = 0x01007005;
constexpr unsigned int kMapNameControl = 0x01007002;
constexpr unsigned int kMapDisplayNameControl = 0x01007032;
constexpr unsigned int kMapDescriptionControl = 0x01007005;
constexpr unsigned int kMapExploredArtControl = 0x01007008;
constexpr unsigned int kMapNoFogControl = 0x0100700a;
constexpr unsigned int kMapNoExploreControl = 0x0100700c;
constexpr unsigned int kMapStartPositionControl = 0x0100700f;
constexpr unsigned int kScenarioControlPrefix = 0x01000000;
constexpr unsigned int kMapLabelControlBase = 0x03000000;
constexpr unsigned int kTextCopyCapacity = 4095;

bool IsPropertySection(const char* notification, const char* section)
{
    return CompareStrings(reinterpret_cast<const unsigned char*>(notification),
        reinterpret_cast<const unsigned char*>(section)) == 0;
}

void SetPropertyText(CUIDialog& dialog, unsigned int id, const char* value)
{
    auto* control = static_cast<CUITextW*>(dialog.FindChildOfClass(id, g_cUITextWClassName));
    if (control)
    {
        control->SetText(value, 1);
    }
}

void SetPropertyToggle(CUIDialog& dialog, unsigned int id, bool value)
{
    auto* control = static_cast<CUIButton*>(dialog.FindChildOfClass(id, g_cUIButtonClassName));
    if (control)
    {
        control->SetValue(value, 1);
    }
}

void ReadPropertyText(CUIDialog& dialog, unsigned int id, stl::string& value, char* buffer)
{
    auto* control = static_cast<CUITextW*>(dialog.FindChildOfClass(id, g_cUITextWClassName));
    if (control)
    {
        control->CopyText(buffer, kTextCopyCapacity);
        value = buffer;
    }
}

void UpdatePositionText(CUIDialog& dialog, int x, int y)
{
    auto* control = static_cast<CUITextW*>(
        dialog.FindChildOfClass(kMapStartPositionControl, g_cUITextWClassName));
    if (control)
    {
        char coordinates[32];
        sprintf(coordinates, "%d, %d", x, y);
        control->SetText(coordinates, 1);
    }
}

constexpr unsigned int kCommandNotification = 0x12345604;
constexpr unsigned int kPropertyNotification = 0x02babde1;
constexpr unsigned int kSelectionNotification = 0x1a000004;
constexpr unsigned int kControlPrefixMask = 0xff000000;
constexpr unsigned int kScenarioDetailsControl = 0x01007008;
constexpr unsigned int kMapSettingChanged = 0x0100700a;
constexpr unsigned int kMapSettingControl = 0x0100700b;
constexpr unsigned int kVariantChanged = 0x0100700c;
constexpr unsigned int kVariantControl = 0x0100700d;
constexpr unsigned int kCoordinateControl = 0x0100700f;
constexpr unsigned int kCaptureCoordinates = 0x01007010;
constexpr unsigned int kCenterOnCoordinates = 0x01007011;
constexpr unsigned int kHeightEditToggle = 0x0100700f;
constexpr unsigned int kNoFogControl = 0x01007011;
constexpr unsigned int kNoExploreControl = 0x01007013;
constexpr unsigned int kExploredArtControl = 0x01007016;
constexpr unsigned int kDefaultSettingFlag = 0x200;
constexpr unsigned int kNoSelection = static_cast<unsigned int>(-1);
}

ScenarioPropertiesDialog::ScenarioPropertiesDialog(unsigned int context, CUIAdvBrowseable* owner)
    : GameMapsPropertyDialog(2, context, owner),
      labelEditor(new MinimapLabelEditor(kMapLabelControlBase, this))
{
}

void ScenarioPropertiesDialog::HandlePropertyNotification(const char* notification)
{
    if (IsPropertySection(notification, "MapsList") || IsPropertySection(notification, "MapProps"))
    {
        Refresh();
    }
    labelEditor->OnPropertyChanged(notification);
}

void ScenarioPropertiesDialog::Refresh()
{
    GameMapsPropertyDialog::Refresh();
    labelEditor->RefreshProperties();
    SetPropertyText(*this, kMapNameControl, g_game->mapName.c_str());
    SetPropertyText(*this, kMapDisplayNameControl, g_game->mapDisplayName.c_str());
    SetPropertyText(*this, kMapDescriptionControl, g_game->mapDescription.c_str());
    SetPropertyText(*this, kMapExploredArtControl, g_game->mapExploredArt.c_str());
    SetPropertyToggle(*this, kMapNoFogControl, g_game->mapNoFog != 0);
    SetPropertyToggle(*this, kMapNoExploreControl, g_game->mapNoExplore != 0);
    startX = g_game->initialCameraPosition.x;
    startY = g_game->initialCameraPosition.y;
    UpdatePositionText(*this, startX, startY);
    ClearQueuedDialogAndComboEvents();
}

int ScenarioPropertiesDialog::ApplyChanges()
{
    modified = 0;
    labelEditor->SaveProperties();
    char buffer[4096];
    stl::string oldName = g_game->mapName;
    ReadPropertyText(*this, kMapNameControl, g_game->mapName, buffer);
    ReplaceNoteDefinitionText(oldName, g_game->mapName);
    ReadPropertyText(*this, kMapDisplayNameControl, g_game->mapDisplayName, buffer);
    ReadPropertyText(*this, kMapDescriptionControl, g_game->mapDescription, buffer);
    ReadPropertyText(*this, kMapExploredArtControl, g_game->mapExploredArt, buffer);

    auto* noFog = static_cast<CUIButton*>(FindChildOfClass(kMapNoFogControl, g_cUIButtonClassName));
    if (noFog)
    {
        g_game->mapNoFog = noFog->value;
    }
    auto* noExplore = static_cast<CUIButton*>(FindChildOfClass(kMapNoExploreControl, g_cUIButtonClassName));
    if (noExplore)
    {
        g_game->mapNoExplore = noExplore->value;
    }
    g_game->initialCameraPosition.x = startX;
    g_game->initialCameraPosition.y = startY;
    return 0;
}

int ScenarioPropertiesDialog::HandleEvent(void* event)
{
    WindowEvent* notification = static_cast<WindowEvent*>(event);
    if (notification->notificationCode == kCommandNotification)
    {
        switch (notification->firstParameter)
        {
        case kCaptureCoordinates:
        {
            int horizontalSum = static_cast<int>(static_cast<unsigned int>(g_mapView->viewport.right)
                + static_cast<unsigned int>(g_mapView->viewport.left));
            int verticalSum = static_cast<int>(static_cast<unsigned int>(g_mapView->viewport.bottom)
                + static_cast<unsigned int>(g_mapView->viewport.top));
            startX = horizontalSum / 2;
            startY = verticalSum / 2;
            CUITextW* coordinates = static_cast<CUITextW*>(
                FindChildOfClass(kCoordinateControl, g_cUITextWClassName));
            if (coordinates)
            {
                char text[32];
                sprintf(text, "%d, %d", startX, startY);
                coordinates->SetText(text, 1);
            }
        }
        case kMapSettingChanged:
        case kVariantChanged:
            ApplyAndNotifyPropertyChange("MapProps");
            return 0;
        case kCenterOnCoordinates:
            g_mapView->CenterOn(startX, startY, 0);
            return 0;
        }
    }
    else if (notification->notificationCode == kPropertyNotification
        || notification->notificationCode == kSelectionNotification)
    {
        if (notification->source)
        {
            int applied = 0;
            unsigned int controlId = notification->source->GetId();
            if ((controlId & kControlPrefixMask) == kScenarioControlPrefix)
            {
                ApplyAndNotifyPropertyChange("MapProps");
            }
            if (controlId == kMapNameControl)
            {
                applied = ApplyChanges();
                g_game->mapLoadParameters.WriteXmlFile("CurrentMap/map.xml");
                ReloadMaps();
            }
            return applied;
        }
    }
    labelEditor->HandleEvent(event);
    return GameMapsPropertyDialog::HandleEvent(event);
}

ScenarioBrowseable::ScenarioBrowseable()
    : CUIAdvBrowseable("Scenario", "EditorIni/AdvScenario.ini", "Scenario", 0)
{
}

void ScenarioBrowseable::CreatePropertyDialog()
{
    CUITreeBrowser& browser = *static_cast<CUITreeBrowser*>(GetBrowseToken());
    unsigned int dialogContext = reinterpret_cast<unsigned int>(browser.GetParentWindow());
    propertyDialog = new GamePropertiesDialog(dialogContext, this);
    CUIAdvBrowseable::CreatePropertyDialog();
}

void GamePropertiesDialog::Refresh()
{
    modified = 0;
    ClearQueuedDialogAndComboEvents();
    labelEditor->RefreshProperties();

    CUITextW* text = static_cast<CUITextW*>(FindChildOfClass(kMapNameControl, g_cUITextWClassName));
    if (text)
    {
        text->SetText(g_game->adventureName.c_str(), 1);
    }
    text = static_cast<CUITextW*>(FindChildOfClass(kScenarioTextControl, g_cUITextWClassName));
    if (text)
    {
        text->SetText(g_game->scenarioText.c_str(), 1);
    }
    text = static_cast<CUITextW*>(FindChildOfClass(kScenarioDetailsControl, g_cUITextWClassName));
    if (text)
    {
        text->SetText(g_game->scenarioDetailText.c_str(), 1);
    }
    text = static_cast<CUITextW*>(FindChildOfClass(kExploredArtControl, g_cUITextWClassName));
    if (text)
    {
        text->SetText(g_game->mapExploredArt.c_str(), 1);
    }

    CVXUIPlayerComboBox* map = static_cast<CVXUIPlayerComboBox*>(
        FindChildOfClass(kMapSettingControl, g_itemSelectionComboClassName));
    if (g_game->victoryConditionScript == "Map Default")
    {
        map->ModifyFlags(kDefaultSettingFlag, 0, 1);
        map->textControl->SetText(GetTranslatedStringData(g_gameLocalization->TranslateNoteText("Map Default", "")), 1);
    }
    else
    {
        map->ModifyFlags(0, kDefaultSettingFlag, 1);
        int selected = SelectListItemByDataString(map->listControl, g_game->victoryConditionScript.c_str(), 1, 1);
        map->SetSelectedIndex(selected == -1 ? 0 : selected, 1);
    }

    CVXUIPlayerComboBox* variant = static_cast<CVXUIPlayerComboBox*>(
        FindChildOfClass(kVariantControl, g_itemSelectionComboClassName));
    if (map->GetSelectedIndex() != kNoSelection)
    {
        unsigned int selected = map->GetSelectedIndex();
        PopulateGameSettingOptions(stl::string(reinterpret_cast<const char*>(map->listControl->items[selected].dataString)), variant);
    }
    int selected = SelectListItemByDataString(variant->listControl, g_game->scenarioVariant.c_str(), 1, 1);
    variant->SetSelectedIndex(selected, 1);

    CUIButton* button = static_cast<CUIButton*>(FindChildOfClass(kHeightEditToggle, g_cUIButtonClassName));
    if (button)
    {
        button->SetValue(g_game->scenario.singleOnly != 0, 1);
    }
    button = static_cast<CUIButton*>(FindChildOfClass(kNoFogControl, g_cUIButtonClassName));
    if (button)
    {
        button->SetValue(g_game->mapNoFog != 0, 1);
    }
    button = static_cast<CUIButton*>(FindChildOfClass(kNoExploreControl, g_cUIButtonClassName));
    if (button)
    {
        button->SetValue(g_game->mapNoExplore != 0, 1);
    }
    ClearQueuedDialogAndComboEvents();
}
