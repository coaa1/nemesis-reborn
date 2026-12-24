#include "game/SelectionCommand.h"

#include "game/CommandSubmission.h"
#include "game/Hero.h"
#include "game/ScriptAI.h"
#include "resource/HandleObject.h"
#include "resource/PersistStream.h"
#include "resource/XmlParser.h"
#include "ui/BasicGame.h"
#include "world/MapObject.h"

namespace
{
const unsigned int kSelectionTransferFlag = 0x00400000;
const unsigned int kSelectionHasArmyFlag = 0x01000000;
const unsigned int kSelectionTransferPermission = 0x20;
const unsigned short kInvalidSelectionHandle = 0xffff;
}

const char* CVXCmdSelFilter::GetClassName()
{
    return kSelectionFilterCommandClassName;
}

void* CVXCmdSelFilter::CastTo(const char* className)
{
    if (className == kSelectionFilterCommandClassName)
        return this;
    return CVXCmdBase::CastTo(className);
}

void CVXCmdSelFilter::Execute()
{
    player->selection.Revalidate();
}

const char* CVXCmdSelAdd::GetClassName()
{
    return kSelectionAddCommandClassName;
}

void* CVXCmdSelAdd::CastTo(const char* className)
{
    if (className == kSelectionAddCommandClassName)
        return this;
    return CVXCmdBase::CastTo(className);
}

void CVXCmdSelAdd::Execute()
{
    for (unsigned short handle : handles)
    {
        CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(handle));
        if (!object)
            continue;

        player->selection.AddObject(&handle);
        if (!g_game->colorize || !(object->dwFlags & kSelectionTransferFlag))
            continue;
        if (static_cast<void*>(player) == static_cast<void*>(object->player))
            continue;

        int playerIndex = player->playerIndex;
        if (!(object->player->diplomacyFlags[playerIndex] & kSelectionTransferPermission))
            continue;

        object->SetPlayer(playerIndex);
        object->UpdateVisibleObject();
        object->RefreshVisibleObject();

        if (!(object->dwFlags & kSelectionHasArmyFlag))
            continue;

        CVXHero* hero = static_cast<CVXHero*>(object);
        for (auto child = hero->army.objectIds.begin(); child != hero->army.objectIds.end(); ++child)
        {
            CVXScriptObj* childObject = static_cast<CVXScriptObj*>(ResolveHandle(*child));
            if (!childObject)
                continue;
            childObject->SetPlayer(player->playerIndex);
            childObject->UpdateVisibleObject();
            childObject->RefreshVisibleObject();
        }
    }
}

void CVXCmdSelAdd::Serialize(CVXPersistStream* stream)
{
    CVXCmdBase::Serialize(stream);
    XmlTagScope scope(stream, "CmdSelAdd");
    unsigned short handleCount = static_cast<unsigned short>(handles.size());
    stream->SerializeUShort(&handleCount, "num_handles");
    if (stream->loading == 1)
        handles.assign(handleCount, kInvalidSelectionHandle);
    for (unsigned short index = 0; index < handleCount; ++index)
        stream->SerializeHandle(&handles[index], kSelectionObjectXmlTag);
}

const char* CVXCmdSelRemove::GetClassName()
{
    return g_classNameCVXCmdSelRemove;
}

void* CVXCmdSelRemove::CastTo(const char* className)
{
    if (className == g_classNameCVXCmdSelRemove)
        return this;
    return CVXCmdBase::CastTo(className);
}

void CVXCmdSelRemove::Execute()
{
    for (unsigned short handle : handles)
        player->selection.RemoveObject(&handle);
}

void CVXCmdSelRemove::Serialize(CVXPersistStream* stream)
{
    CVXCmdBase::Serialize(stream);
    XmlTagScope scope(stream, "CmdSelRemove");
    unsigned short handleCount = static_cast<unsigned short>(handles.size());
    stream->SerializeUShort(&handleCount, "num_handles");
    if (stream->loading == 1)
        handles.assign(handleCount, kInvalidSelectionHandle);
    for (unsigned short index = 0; index < handleCount; ++index)
        stream->SerializeHandle(&handles[index], kSelectionObjectXmlTag);
}

const char* CVXCmdSelShortcut::GetClassName()
{
    return g_classNameCVXCmdSelShortcut;
}

void* CVXCmdSelShortcut::CastTo(const char* className)
{
    if (className == g_classNameCVXCmdSelShortcut)
    {
        return this;
    }
    return CVXCmdBase::CastTo(className);
}

void CVXCmdSelShortcut::Execute()
{
    player->RecallSelectionShortcut(number, add);
}

void CVXCmdSelShortcut::Serialize(CVXPersistStream* stream)
{
    CVXCmdBase::Serialize(stream);
    XmlTagScope scope(stream, "CmdSelShortcut");
    stream->SerializeUChar(&number, "number");
    stream->SerializeUChar(&add, "add");
}

const char* CVXCmdSelSetNum::GetClassName()
{
    return g_classNameCVXCmdSelSetNum;
}

void* CVXCmdSelSetNum::CastTo(const char* className)
{
    if (className == g_classNameCVXCmdSelSetNum)
        return this;
    return CVXCmdBase::CastTo(className);
}

void CVXCmdSelSetNum::Execute()
{
    player->selectionShortcuts[static_cast<unsigned char>(number)].Assign(&player->selection);
}

void CVXCmdSelSetNum::Serialize(CVXPersistStream* stream)
{
    CVXCmdBase::Serialize(stream);
    XmlTagScope scope(stream, "CmdSelSetNum");
    stream->SerializeUChar(&number, "number");
}
