#pragma once
#include "editor/GameProperties.h"
#include "editor/MinimapLabelEditor.h"
#include "ui/PropertyDialog.h"

class CUIAdvBrowseable;
class MinimapLabelEditor;

#pragma pack(push, 2)
class ScenarioPropertiesDialog : public GameMapsPropertyDialog
{
public:
    virtual ~ScenarioPropertiesDialog();
    virtual int HandleEvent(void* event);
    virtual void HandlePropertyNotification(const char* notification);
    virtual void Refresh();
    virtual int ApplyChanges();
    ScenarioPropertiesDialog(unsigned int context, CUIAdvBrowseable* owner);

    int startX;
    int startY;
    MinimapLabelEditor* labelEditor;
};

class ScenarioBrowseable : public CUIAdvBrowseable
{
public:
    virtual ~ScenarioBrowseable();
    virtual void CreatePropertyDialog();
    ScenarioBrowseable();
};
#pragma pack(pop)
