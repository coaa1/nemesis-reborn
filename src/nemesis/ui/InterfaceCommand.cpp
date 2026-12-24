#include "ui/InterfaceCommand.h"

#include "base/Geometry.h"
#include "base/Object.h"
#include "engine/ScriptInterpreter.h"
#include "engine/ScriptObjectList.h"
#include "game/CommandPump.h"
#include "game/CommandRegistry.h"
#include "game/PlayerState.h"
#include "game/UserCommand.h"
#include "resource/HandleObject.h"
#include "resource/PersistStream.h"
#include "resource/XmlParser.h"
#include "ui/ScriptInterface.h"
#include "ui/UserInput.h"
#include "world/MapObject.h"

#include "stl/list.h"

const char* CVXCmdUIMultiple::GetClassName()
{
    return g_cvxCmdUIMultipleClassName;
}

void* CVXCmdUIMultiple::CastTo(const char* className)
{
    if (className == g_cvxCmdUIMultipleClassName)
        return this;
    return CVXCmdUI::CastTo(className);
}

void CVXCmdUIMultiple::Execute()
{
    for (int iteration = 0; iteration < count; ++iteration)
        CVXCmdUI::Execute();
}

void CVXCmdUIMultiple::Serialize(CVXPersistStream* archive)
{
    CVXCmdUI::Serialize(archive);
    archive->SerializeUChar(&count, "count");
}

const char* CVXCmdUI::GetClassName()
{
    return g_cmdUIClassName;
}

__declspec(noinline) void* CVXCmdUI::CastTo(const char* className)
{
    if (className == g_cmdUIClassName || className == g_cmdUserClassName)
        return this;
    return CObject::CastTo(className);
}

void CVXCmdUI::Execute()
{
    if (g_userInput)
    {
        g_userInput->ResetRegisteredCommandFromArgument(commandDefinition);
    }

    PlayerSelection& selection = player->selection;
    selection.Revalidate();
    if (selection.unitHandles.empty())
    {
        return;
    }

    ScriptObjectList selectedObjects;
    for (unsigned short objectId : selection.unitHandles)
    {
        selectedObjects.objectIds.push_back(objectId);
    }

    stl::list<ScriptObjectList> groups;
    if (commandDefinition->targetlessSubmissionEnabled == nullptr)
    {
        SubdivideScriptObjectList(&selectedObjects, &groups);
    }
    else
    {
        groups.push_front(selectedObjects);
    }

    while (!groups.empty())
    {
        ScriptObjectList& group = groups.front();
        unsigned int objectCount = group.objectIds.size();
        g_commandObjectCenterX = 0;
        g_commandObjectCenterY = 0;

        for (unsigned short objectId : group.objectIds)
        {
            CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(objectId));
            if (!object)
            {
                --objectCount;
                continue;
            }

            Point32 position;
            Point32* targetPosition = object->GetTargetPosition(&position);
            Point32 center(g_commandObjectCenterX, g_commandObjectCenterY);
            Point32 sum;
            center.Add(&sum, targetPosition);
            g_commandObjectCenterX = sum.x;
            g_commandObjectCenterY = sum.y;
        }

        if (objectCount != 0)
        {
            g_commandObjectCenterX /= objectCount;
            g_commandObjectCenterY /= objectCount;
        }

        unsigned int queueFlags = modifier1;
        unsigned char scriptFlag = modifier0;
        unsigned int depth = player->playerIndex;
        ExecuteObjectListCommand(&group, commandDefinition, &x, &handle, &queueFlags, &scriptFlag, depth);
        ReportScriptError(&group, this, 0);
        groups.pop_front();
    }

    g_userInput->UpdateSelection(1);
}

void CVXCmdUI::Serialize(CVXPersistStream* archive)
{
    CVXCmdUser::Serialize(archive);
    XmlTagScope scope(archive, "CmdUI");
    unsigned short commandIndex;
    if (!archive->loading)
        commandIndex = static_cast<unsigned short>(commandDefinition->index);
    archive->SerializeUShort(&commandIndex, "UIIdx");
    if (archive->loading)
        commandDefinition = g_commandCatalog->GetCommandByIndex(commandIndex);
}
