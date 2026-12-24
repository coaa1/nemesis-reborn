#include "game/SimulationCommand.h"

#include "base/Object.h"
#include "editor/DefaultTool.h"
#include "game/Command.h"
#include "game/CommandSubmission.h"
#include "game/Item.h"
#include "game/ItemHolder.h"
#include "game/ScriptAI.h"
#include "game/ScriptObjects.h"
#include "resource/HandleObject.h"
#include "resource/PersistStream.h"
#include "resource/XmlParser.h"
#include "ui/BasicGame.h"
#include "ui/ScriptInterface.h"
#include "ui/UserInput.h"
#include "world/MapObject.h"

namespace
{
const unsigned int kItemRecipientFlag = 0x400000;
const unsigned int kRefreshSelectionAfterCommandFlag = 0x10000;
const int kItemAndObjectSignature = 3;
const int kItemAndPositionSignature = 4;
const int kMinimumGameSpeed = 1;
const int kMaximumGameSpeed = 100000;
}

void RegisterEmptyTerminationCallback()
{
    atexit(ReturnWithoutCleanup);
}

void ReturnWithoutCleanup()
{
}

const char* CVXCmdCancelCmd::GetClassName()
{
    return g_cvxCmdCancelCmdClassName;
}

void* CVXCmdCancelCmd::CastTo(const char* className)
{
    if (className == g_cvxCmdCancelCmdClassName)
    {
        return this;
    }
    return CVXCmdBase::CastTo(className);
}

void CVXCmdCancelCmd::Execute()
{
    CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(target));
    int commandIndex = object->FindCommandIndexById(cmdid);
    if (commandIndex != -1)
    {
        object->RemoveCommand(commandIndex);
    }
}

void CVXCmdCancelCmd::Serialize(CVXPersistStream* stream)
{
    CVXCmdBase::Serialize(stream);
    XmlTagScope scope(stream, "CVXCmdCancelCmd");
    stream->SerializeUShort(&target, "target");
    stream->SerializeInt(&cmdid, "cmdid");
}

const char* CVXCmdSetSpeed::GetClassName()
{
    return kSetSpeedCommandClassName;
}

void* CVXCmdSetSpeed::CastTo(const char* className)
{
    if (className == kSetSpeedCommandClassName)
        return this;
    return CVXCmdBase::CastTo(className);
}

void CVXCmdSetSpeed::Execute()
{
    int clampedSpeed = speed;
    if (clampedSpeed < kMinimumGameSpeed)
        clampedSpeed = kMinimumGameSpeed;
    else if (clampedSpeed > kMaximumGameSpeed)
        clampedSpeed = kMaximumGameSpeed;
    g_game->speed = clampedSpeed;
}

void CVXCmdSetSpeed::Serialize(CVXPersistStream* stream)
{
    CVXCmdBase::Serialize(stream);
    XmlTagScope scope(stream, "CmdSetSpeed");
    stream->SerializeLong(&speed, "speed");
}

const char* CVXCmdGiveItem::GetClassName()
{
    return g_cvxCmdGiveItemClassName;
}

void* CVXCmdGiveItem::CastTo(const char* className)
{
    if (className == g_cvxCmdGiveItemClassName)
    {
        return this;
    }
    return CVXCmdBase::CastTo(className);
}

void CVXCmdGiveItem::Execute()
{
    CVXScriptObj* giver = static_cast<CVXScriptObj*>(ResolveHandle(hGiver));
    CVXItem* item = static_cast<CVXItem*>(ResolveHandle(hItem));
    CVXScriptObj* taker = static_cast<CVXScriptObj*>(ResolveHandle(hTaker));
    CVXScriptObj* recipient = taker && (taker->dwFlags & kItemRecipientFlag) ? taker : nullptr;
    CObject* takerObject = taker;
    CVXItemHolder* takerHolder = takerObject
        ? static_cast<CVXItemHolder*>(takerObject->CastTo(g_cvxItemHolderClassName)) : nullptr;
    CObject* giverObject = giver;
    CVXItemHolder* giverHolder = giverObject
        ? static_cast<CVXItemHolder*>(giverObject->CastTo(g_cvxItemHolderClassName)) : nullptr;

    if (!IsNullOrDead(giverHolder) && !IsNullOrDead(recipient))
    {
        CVXCmd* command = DispatchCommandBySignatureType(
            recipient, "getitem", kItemAndObjectSignature,
            static_cast<unsigned int>(hItem), static_cast<unsigned int>(hGiver));
        recipient->GiveCommand(command, true);
        return;
    }

    const char* operation = nullptr;
    if (!IsNullOrDead(recipient) && !IsNullOrDead(giver) &&
        !recipient->IsEnemy(giver) && item && item->owner == giver)
    {
        operation = "giveitem";
    }
    else if (takerHolder && !IsNullOrDead(giver) && item && item->owner == giver)
    {
        operation = "putitem";
    }

    CVXCmd* command;
    if (operation)
    {
        command = DispatchCommandBySignatureType(
            giver, operation, kItemAndObjectSignature,
            static_cast<unsigned int>(hItem), static_cast<unsigned int>(hTaker));
    }
    else
    {
        command = DispatchCommandBySignatureType(
            giver, "dropitem", kItemAndPositionSignature,
            static_cast<unsigned int>(hItem), destination.x, destination.y);
    }
    giver->GiveCommand(command, true);
    if (giver->dwFlags & kRefreshSelectionAfterCommandFlag)
    {
        g_userInput->UpdateSelection(1);
    }
}

void CVXCmdGiveItem::Serialize(CVXPersistStream* stream)
{
    CVXCmdBase::Serialize(stream);
    XmlTagScope scope(stream, "CmdGiveItem");
    stream->SerializeUShort(&hGiver, "hGiver");
    stream->SerializeUShort(&hItem, "hItem");
    stream->SerializeUShort(&hTaker, "hTaker");
    stream->SerializeIntPair(&destination.x, "Dest");
}

const char* CVXCmdToggleFog::GetClassName()
{
    return g_cvxCmdToggleFogClassName;
}

void* CVXCmdToggleFog::CastTo(const char* className)
{
    if (className == g_cvxCmdToggleFogClassName)
        return this;
    return CVXCmdBase::CastTo(className);
}

void CVXCmdToggleFog::Execute()
{
    if (g_game->IsFogEnabled())
        g_game->ApplyFogDisable();
    else
        g_game->EnableFog();
}

const char* CVXCmdSetFog::GetClassName()
{
    return g_cvxCmdSetFogClassName;
}

void* CVXCmdSetFog::CastTo(const char* className)
{
    if (className == g_cvxCmdSetFogClassName)
    {
        return this;
    }
    return CVXCmdBase::CastTo(className);
}

void CVXCmdSetFog::Execute()
{
    if (fogEnabled)
    {
        g_game->EnableFog();
    }
    else
    {
        g_game->ApplyFogDisable();
    }
}

void CVXCmdSetFog::Serialize(CVXPersistStream* stream)
{
    CVXCmdBase::Serialize(stream);
    stream->SerializeUnsignedInt(&fogEnabled, "fog");
}

const char* CVXCmdSummonObject::GetClassName()
{
    return g_cvxCmdSummonObjectClassName;
}

void* CVXCmdSummonObject::CastTo(const char* className)
{
    if (className == g_cvxCmdSummonObjectClassName)
        return this;
    return CVXCmdBase::CastTo(className);
}

void CVXCmdSummonObject::Execute()
{
    unsigned short objectId;
    CreateAndPlaceObject(&objectId, playerIndex, position.x, position.y, className.c_str());
}

void CVXCmdSummonObject::Serialize(CVXPersistStream* stream)
{
    CVXCmdBase::Serialize(stream);
    stream->SerializeLong(&playerIndex, "player");
    stream->SerializeIntPair(&position.x, "point");
    stream->SerializeString(&className, "class");
}
