#include "editor/UnitImportDialog.h"

#include "base/Geometry.h"
#include "base/Memory.h"
#include "base/StringUtilities.h"
#include "base/Strings.h"
#include "editor/AdventureExplorer.h"
#include "editor/BuildingImportDialog.h"
#include "editor/ConversationEditor.h"
#include "editor/DecorImportDialog.h"
#include "editor/EntityImport.h"
#include "editor/MapToolsDialog.h"
#include "editor/SettlementProperties.h"
#include "editor/ToolWindow.h"
#include "engine/ScriptObjectList.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/ScriptAI.h"
#include "game/ScriptClass.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptMap.h"
#include "game/ScriptQueries.h"
#include "graphics/Bitmap.h"
#include "graphics/CursorManager.h"
#include "graphics/VXImage.h"
#include "platform/DirectoryEnumerator.h"
#include "resource/File.h"
#include "resource/FileCopy.h"
#include "resource/FileService.h"
#include "resource/HandleObject.h"
#include "resource/NativeFile.h"
#include "ui/ChooseDialog.h"
#include "ui/Dialog.h"
#include "ui/MultiplayerLobby.h"
#include "ui/ScriptInterface.h"
#include "ui/SelectionController.h"
#include "ui/TextControl.h"
#include "ui/Window.h"
#include "world/Area.h"
#include "world/EntityResource.h"
#include "world/MapFileCodec.h"
#include "world/MapObject.h"
#include "world/MapResourceData.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/deque.h"
#include "stl/map.h"
#include "stl/string.h"

namespace
{
enum ImportTextControlId
{
    ImportPathControlId = 0x20,
    ImportNameControlId = 0x21,
    ImportSecondaryTextControlId = 0x22,
    AnimationTextGroupStride = 0x100,
    AnimationFirstTextControlId = 1,
    AnimationSecondTextControlId = 3,
    AnimationOptionalTextControlId = 4,
    AnimationTextGroupCount = 6
};

enum
{
    disabledControlFlag = 0x200,
    chooseFolderControl = 0x10,
    importAnimationsControl = 0x11,
    prepareSaveControl = 0x12,
    copyFilesControl = 0x13,
    importPathControl = 0x20,
    unitNameControl = 0x21,
    secondaryTextControl = 0x22,
    firstAnimationGroup = 0x100,
    lastAnimationGroup = 0x600,
    animationGroupStep = 0x100,
    animationGroupMask = 0x1f00,
    animationControlMask = 0xf,
    commandNotification = 0x12345604,
    textChangedNotification = 0x2babde1,
    saveImportStateCommand = 0x10082,
    messageTextControl = 0x1002,
    copyBufferSize = 0x40000,
    controlTextCapacity = 1024,
    entityAnimationCapacity = 28,
    firstEditableAnimationControl = 2,
    lastEditableAnimationControl = 4,
    millisecondsPerSecond = 1000,
    excludedAnimationFrames = 2,
    variantAnimationIndexBase = 20
};

CUITextW* FindImportText(CUIDialog& dialog, unsigned int id)
{
    return static_cast<CUITextW*>(dialog.FindChildOfClass(id, g_cUITextWClassName));
}

void SetImportControlEnabled(CWindow* control, bool enabled)
{
    if (control)
        control->ModifyFlags(enabled ? 0 : disabledControlFlag, enabled ? disabledControlFlag : 0, 1);
}

void CopyIncomingFile(const char* destinationPath, const char* sourcePath, void* buffer)
{
    FileCopy* copy = new FileCopy(destinationPath, sourcePath, copyBufferSize, buffer, 0);
    while (copy->CopyNextChunk())
    {
    }
    delete copy;
}

// Every animation has a group of controls; the low bits of a control id select the control within its group.
enum AnimationControl
{
    animationFolderControl = 1,
    animationTimingControl = 2,
    reciprocalTimingControl = 3,
    OtherAnimationControl = 0,
    WalkAnimationControl = 256,
    IdleAnimationControl = 512,
    DeathAnimationControl = 768,
    ToAttackAnimationControl = 1024,
    AttackAnimationControl = 1280,
    TauntAnimationControl = 1536,
    SecondAnimationControl = 4864,
    AnimationControlMask = 7936,
    AnimationControlStride = 256
};

const unsigned int disabledWindowFlag = 0x200;

CUITextW* FindImportText(UnitImportDialog& dialog, unsigned int controlId)
{
    return static_cast<CUITextW*>(dialog.FindChildOfClass(controlId, g_cUITextWClassName));
}

void EnableImportControl(UnitImportDialog& dialog, unsigned int controlId, bool enabled)
{
    CWindow* control = static_cast<CWindow*>(dialog.FindChildOfClass(controlId, g_uiControlClassName));
    if (!control)
        return;
    if (enabled)
        control->ModifyFlags(0, disabledWindowFlag, 1);
    else
        control->ModifyFlags(disabledWindowFlag, 0, 1);
}

Point16 CenterOf(const Rect16& bounds)
{
    return Point16(static_cast<short>((bounds.left + bounds.right) / 2),
        static_cast<short>((bounds.top + bounds.bottom) / 2));
}

enum AnimationControlGroup
{
    OtherAnimationControls = 0x0000,
    IdleAnimationControls = 0x0100,
    MoveAnimationControls = 0x0200,
    DeathAnimationControls = 0x0300,
    AttackTransitionControls = 0x0400,
    AttackAnimationControls = 0x0500,
    AdditionalAnimationControls = 0x0600,
    ReturnTransitionControls = 0x1300,
    AnimationGroupMask = 0x1f00
};

enum AnimationIndex
{
    IdleAnimationIndex = 0,
    ReturnTransitionIndex = 1,
    AttackTransitionIndex = 2,
    AttackAnimationIndex = 4,
    DeathAnimationIndex = 8,
    MoveAnimationIndex = 12,
    AdditionalAnimationIndex = 19,
    FirstOtherAnimationIndex = 20
};

#include <commdlg.h>

enum ImportControlId
{
    SourceFolderControl = 0x10,
    ImportAnimationsButton = 0x11,
    ValidateUnitButton = 0x12,
    CopyUnitFilesButton = 0x13,
    FolderPathControl = 0x20,
    UnitNameControl = 0x21,
    SaveStateCommand = 0x10082
};

enum AnimationControlLayout
{
    AnimationSubControlMask = 0x0f,
    AnimationNameControl = 1,
    FrameDurationControl = 2,
    TotalDurationControl = 3,
    FirstAnimationGroup = 0x100,
    LastAnimationGroup = 0x600,
    AnimationGroupStep = 0x100
};

const unsigned int kControlCommandNotification = 0x12345604;
const unsigned int kTextChangedNotification = 0x02babde1;
const unsigned int kDisabledFlag = 0x200;
const unsigned int kFolderTextLimit = 0x1000;
const unsigned int kNameTextLimit = 0x80;
const unsigned int kPathCapacity = 0x800;
const int kFirstPlayedFrame = 2;
const int kMillisecondsPerSecond = 1000;
const int kMessageTextControl = 0x1002;

void SetControlDisabled(CWindow* control, bool disabled)
{
    if (control)
        control->ModifyFlags(disabled ? kDisabledFlag : 0, disabled ? 0 : kDisabledFlag, 1);
}

enum AnimationGroup
{
    OtherAnimationGroup = 0x0000,
    IdleAnimationGroup = 0x0100,
    MoveAnimationGroup = 0x0200,
    DeathAnimationGroup = 0x0300,
    AttackTransitionGroup = 0x0400,
    AttackAnimationGroup = 0x0500,
    AdditionalAnimationGroup = 0x0600,
    ReturnTransitionGroup = 0x1300
};

enum AnimationSlot
{
    IdleAnimationSlot = 0,
    ReturnTransitionSlot = 1,
    AttackTransitionSlot = 2,
    AttackAnimationSlot = 4,
    DeathAnimationSlot = 8,
    MoveAnimationSlot = 12,
    AdditionalAnimationSlot = 19,
    FirstOtherAnimationSlot = 20
};

// The mapping of UnitImportDialog::GetAnimationIndex, which the original expands in place here.
int AnimationSlotOfGroup(int otherAnimationCount, unsigned int group)
{
    switch (group)
    {
    case OtherAnimationGroup: return otherAnimationCount + FirstOtherAnimationSlot;
    case IdleAnimationGroup: return IdleAnimationSlot;
    case MoveAnimationGroup: return MoveAnimationSlot;
    case DeathAnimationGroup: return DeathAnimationSlot;
    case AttackTransitionGroup: return AttackTransitionSlot;
    case AttackAnimationGroup: return AttackAnimationSlot;
    case AdditionalAnimationGroup: return AdditionalAnimationSlot;
    case ReturnTransitionGroup: return ReturnTransitionSlot;
    default: return IdleAnimationSlot;
    }
}

enum ImportControlGroup
{
    extendedControls = 0,
    idleControls = 0x200,
    cappedFrameControls = 0x300,
    attackControls = 0x500,
    controlGroupMask = 0x1f00
};

enum ImportControlOffset
{
    statusTextOffset = 1,
    frameRateTextOffset = 3,
    frameCountTextOffset = 4
};

enum
{
    mainStatusTextId = 0x51,
    secondarySlot = 1,
    firstExtendedSlot = 20,
    importFrameRate = 15,
    maxDisplayedFrames = 6,
    pathCapacity = 0x800,
    createForWriting = 0xe,
    colorDrawMode = 2,
    shadowDrawMode = 4
};

const unsigned int unshadedColor = 0x00ff00;
const unsigned int shadowColor = 0xff00ff;

// Deletes the object it holds when an import step returns early.
template <class T>
class Owned
{
public:
    explicit Owned(T* object) : object(object)
    {
    }
    ~Owned()
    {
        delete object;
    }
    operator T*() const
    {
        return object;
    }
    T* operator->() const
    {
        return object;
    }

private:
    Owned(const Owned&);
    Owned& operator=(const Owned&);

    T* object;
};

// Shows the progress of one import in a text control, optionally prefixed with the animation name.
class ImportStatus
{
public:
    ImportStatus(CUITextW* textControl, const char* messagePrefix) : text(textControl)
    {
        strcpy(prefix, messagePrefix);
    }
    void Report(const char* status)
    {
        strcpy(message, prefix);
        if (prefix[0])
            strcat(message, ": ");
        strcat(message, status);
        text->SetText(message, 1);
    }

private:
    CUITextW* text;
    char message[0x800];
    char prefix[0x200];
};

unsigned int GetAnimationSlot(unsigned int controlId, unsigned int extendedIndex)
{
    switch (controlId & controlGroupMask)
    {
    case extendedControls: return firstExtendedSlot + extendedIndex;
    case idleControls: return 12;
    case cappedFrameControls: return 8;
    case 0x400: return 2;
    case attackControls: return 4;
    case 0x600: return 19;
    case 0x1300: return secondarySlot;
    default: return 0;
    }
}

// The first and last frames only mark the ends of the animation and take no time.
void DistributeDuration(AnimationConfig& animation, unsigned int duration)
{
    const int interiorFrames = animation.maxFrameIndex - 2;
    animation.frameDurations[0] = 0;
    for (int frame = 1; frame <= interiorFrames; ++frame)
        animation.frameDurations[frame] = duration / static_cast<unsigned int>(interiorFrames);
    animation.frameDurations[interiorFrames + 1] = 0;
}

Point32 FindAnimationCenter(const char* root, const char* name)
{
    char path[pathCapacity];
    Point32 center;
    CopyString(path, root);
    AppendString(path, name);
    center = FindImportCenter(path);
    if (!center.x && !center.y)
    {
        CopyString(path, root);
        center = FindImportCenter(path);
    }
    return center;
}

bool CreateTemporaryFolder(ImportStatus& status)
{
    const char* error = g_createDirectory(kEmptyTextLiteral, "import_temp/");
    if (!error || error == g_errorAlreadyExists)
        return true;
    status.Report("Cannot create the temp folder (import_temp/)");
    return false;
}

CBitmap* LoadChannel(const char* root, const char* name, const char* channel, int* variations, int* frames)
{
    char path[pathCapacity];
    CopyString(path, root);
    AppendString(path, name);
    AppendString(path, channel);
    char filePrefix[1] = "";
    return LoadTiledBitmap(variations, frames, path, filePrefix);
}

// Loads a channel that must have the same grid as the red one; reports the problem and returns null otherwise.
CBitmap* LoadMatchingChannel(ImportStatus& status, const char* root, const char* name, const char* channel,
    int expectedVariations, int expectedFrames, const char* loadError, const char* sizeError)
{
    int variations;
    int frames;
    CBitmap* bitmap = LoadChannel(root, name, channel, &variations, &frames);
    if (!bitmap)
    {
        status.Report(loadError);
        return nullptr;
    }
    if (variations != expectedVariations || frames != expectedFrames)
    {
        status.Report(sizeError);
        delete bitmap;
        return nullptr;
    }
    return bitmap;
}

// Returns the message to report, or null on success.
const char* SaveTemporaryImage(CVXRLEImage* image, const char* name, const char* suffix, const char* openError)
{
    char path[pathCapacity];
    CopyString(path, "import_temp/");
    AppendString(path, name);
    AppendString(path, suffix);
    const char* error;
    CFile* file = g_openFile(path, createForWriting, &error);
    if (error)
        return openError;
    error = image->SaveToStream(file, 0);
    delete file;
    return error ? "Cannot write to the temp folder (import_temp/)" : nullptr;
}

void AddImage(EntityResource& entity, CVXRLEImage* image, const char* name, const char* suffix,
    int variations, int frames, int drawMode)
{
    entity.images[entity.highestImageIndex] = image;
    EntityImageInfo& info = entity.imageInfo[entity.highestImageIndex];
    CopyString(info.filename, name);
    AppendString(info.filename, suffix);
    info.columns = variations;
    info.rows = frames;
    info.drawMode = drawMode;
    info.remapMode = 0;
    ++entity.highestImageIndex;
}

// The shadow image always follows the color image it belongs to.
void UseImages(AnimationConfig& animation, int colorImageIndex)
{
    animation.layerImageReplacements[0] = colorImageIndex;
    animation.layerImageReplacements[1] = colorImageIndex + 1;
}

AnimationConfig* CreateAnimation(const char* name, int frames, int colorImageIndex, const Point32& offset)
{
    AnimationConfig* animation = new AnimationConfig;
    CopyString(animation->name, name);
    animation->firstFrame = 0;
    animation->lastFrame = 0;
    animation->maxFrameIndex = frames + 2;
    animation->totalDuration = frames * 1000 / importFrameRate;
    animation->durationOverride = 0;
    UseImages(*animation, colorImageIndex);
    animation->layerOffsets[0] = offset;
    animation->layerOffsets[1] = offset;
    animation->pathMovementTiming = 0;
    DistributeDuration(*animation, animation->totalDuration);
    return animation;
}

enum ImportControl
{
    SourcePathControl = 0x20,
    MessageTextControl = 0x1002
};

enum AnimationDurationSlot
{
    WalkAnimationSlot = 0,
    SecondAnimationSlot = 1,
    ToAttackAnimationSlot = 2,
    AttackDurationSlot = 4,
    DeathDurationSlot = 8,
    IdleDurationSlot = 12,
    TauntAnimationSlot = 19,
    FirstOtherDurationSlot = 20
};

enum UnitLayer
{
    UnitImageIndex = 0,
    ShadowImageIndex = 1,
    UnitHitPriority = 1000,
    ShadowHitPriority = 800
};

int SelectAnimationSlot(unsigned int controlId, int otherAnimationCount)
{
    switch (controlId & AnimationControlMask)
    {
    case OtherAnimationControl:
        return FirstOtherDurationSlot + otherAnimationCount;
    case IdleAnimationControl:
        return IdleDurationSlot;
    case DeathAnimationControl:
        return DeathDurationSlot;
    case ToAttackAnimationControl:
        return ToAttackAnimationSlot;
    case AttackAnimationControl:
        return AttackDurationSlot;
    case TauntAnimationControl:
        return TauntAnimationSlot;
    case SecondAnimationControl:
        return SecondAnimationSlot;
    default:
        return WalkAnimationSlot;
    }
}

bool IsOrigin(const Point32& point)
{
    return point.x == 0 && point.y == 0;
}

void ShowImportMessage(const char* resourcePath, const char* text)
{
    SelectCursor("default");
    RunModalTextDialog(g_keyboardInput, resourcePath, text, MessageTextControl, nullptr,
        kSharedDialogArgumentBlock, nullptr);
}

enum ImportControls
{
    ImportPathCapacity = 0x800,
    IdleStateAnimationIndex = 12
};

void ShowImportMessage(const char* message)
{
    SelectCursor("default");
    RunModalTextDialog(g_keyboardInput, "editorini/OkMsgBox.ini", message, MessageTextControl,
        nullptr, kSharedDialogArgumentBlock, nullptr);
}

void DestroyEntity(EntityResource*& entity)
{
    if (entity)
    {
        MapResourceData* discarded = entity->GetMapResource();
        discarded->ReleaseResources();
        delete discarded;
        entity = nullptr;
    }
}

void InitializeState(EntityState& state, const char* name, unsigned short animationIndex)
{
    CopyString(state.name, name);
    state.animationIndex = animationIndex;
    state.animationFrame = 0;
}

void InitializeLayer(EntityLayer& layer, const char* name, int imageIndex, int hitPriority)
{
    CopyString(layer.name, name);
    layer.offsetX = 0;
    layer.sortOffsetX = 0;
    layer.imageIndex = imageIndex;
    layer.hitPriority = hitPriority;
    layer.offsetY = 0;
    layer.sortOffsetY = 0;
}

bool IsAnimationFolder(const char* name, const char* expected)
{
    return CompareStringsIgnoreAsciiCase(reinterpret_cast<const unsigned char*>(name),
        reinterpret_cast<const unsigned char*>(expected)) == 0;
}

int FindAnimationControl(const char* name)
{
    if (IsAnimationFolder(name, "walk"))
        return WalkAnimationControl;
    if (IsAnimationFolder(name, "idle"))
        return IdleAnimationControl;
    if (IsAnimationFolder(name, "death") || IsAnimationFolder(name, "die"))
        return DeathAnimationControl;
    if (IsAnimationFolder(name, "toattack"))
        return ToAttackAnimationControl;
    if (IsAnimationFolder(name, "attack") || IsAnimationFolder(name, "fight") || IsAnimationFolder(name, "defend"))
        return AttackAnimationControl;
    if (IsAnimationFolder(name, "taunt"))
        return TauntAnimationControl;
    return 0;
}

enum
{
    UnitRadiusControl = 0x22,
    DialogMessageControl = 0x1002,
    DialogYes = 0x1000,
    AnimationSlotCount = 28,
    SpatialCellSize = 256,
    SpatialRowCellCount = 128,
    PartialCellOverlap = 1,
    FullCellOverlap = 2,
    CopyBufferSize = 0x40000,
    CreateScriptFileMode = 0xe
};

CUITextW* FindImportTextControl(UnitImportDialog& dialog, unsigned int controlId)
{
    return static_cast<CUITextW*>(dialog.FindChildOfClass(controlId, g_cUITextWClassName));
}

bool IsImportTextMissing(UnitImportDialog& dialog, unsigned int controlId)
{
    CUITextW* control = FindImportTextControl(dialog, controlId);
    if (!control)
        return true;

    char text[0x800];
    control->CopyText(text, sizeof(text));
    if (text[0] && text[0] != '?')
        return false;

    control->SetText("??", 1);
    return true;
}

int ReadImportNumber(UnitImportDialog& dialog, unsigned int controlId)
{
    CUITextW* control = FindImportTextControl(dialog, controlId);
    if (!control)
        return 0;

    char text[0x400];
    control->CopyText(text, sizeof(text));
    return atoi(text);
}

void DistributeImportDuration(UnitImportDialog& dialog, unsigned int controlId, unsigned int totalDuration)
{
    AnimationConfig* animation = dialog.entity->animations[dialog.GetAnimationIndex(controlId)];
    if (!animation)
        return;

    int frameCount = animation->maxFrameIndex - 2;
    animation->frameDurations[0] = 0;
    if (frameCount >= 1)
    {
        unsigned int frameDuration = totalDuration / static_cast<unsigned int>(frameCount);
        for (int frame = 0; frame < frameCount; ++frame)
            animation->frameDurations[frame + 1] = frameDuration;
    }
    animation->frameDurations[frameCount + 1] = 0;
}

void CollectImportClassInstances(RectangleArea& area, ClassInstanceCollector& collector)
{
    World* world = g_world;
    Rect32 clipped = area.bounds;
    clipped.Intersect(&world->bounds);

    unsigned int objectMask = collector.objectMask;
    int left = clipped.left / SpatialCellSize;
    int right = clipped.right / SpatialCellSize;
    unsigned int bottom = clipped.bottom / SpatialCellSize;
    unsigned int firstRow = clipped.top / SpatialCellSize;
    bool keepGoing = true;
    for (unsigned int row = firstRow; row <= bottom && keepGoing; ++row)
    {
        int y = row * SpatialCellSize;
        Rect32 cellBounds(left * SpatialCellSize, y, (left + 1) * SpatialCellSize, y + SpatialCellSize);
        for (int column = left; column <= right && keepGoing; ++column)
        {
            SpatialObjectCell& cell = world->cells[row * SpatialRowCellCount + column];
            if (cell.objectFlags & objectMask)
            {
                int overlap = area.ClassifyRectangleOverlap(&cellBounds);
                if (overlap == PartialCellOverlap || overlap == FullCellOverlap)
                {
                    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
                    {
                        if (overlap == PartialCellOverlap && !object->position.IsInside(&area.bounds))
                            continue;
                        if ((object->dwFlags & objectMask) && !collector.CollectObject(object))
                        {
                            keepGoing = false;
                            break;
                        }
                    }
                }
            }
            if (keepGoing)
                cellBounds.Offset(SpatialCellSize, 0);
        }
    }
}

void BuildImportedEntityPath(char* path, const char* unitName)
{
    CopyString(path, "units/");
    AppendString(path, unitName);
    AppendString(path, kDirectorySlashSuffix);
    AppendString(path, unitName);
    AppendString(path, ".ent.xml");
}

void CopyImportedFile(const char* destination, const char* source, char* buffer)
{
    FileCopy* copy = new FileCopy(destination, source, CopyBufferSize, buffer, 0);
    while (copy->CopyNextChunk())
    {
    }
    delete copy;
}

void CopyImportedAnimation(const char* unitName, const char* animationName, const char* suffix, char* buffer)
{
    char destination[0x800];
    char source[0x800];
    CopyString(destination, "units/");
    AppendString(destination, unitName);
    AppendString(destination, kDirectorySlashSuffix);
    AppendString(destination, animationName);
    AppendString(destination, suffix);
    CopyString(source, "import_temp/");
    AppendString(source, animationName);
    AppendString(source, suffix);
    CopyImportedFile(destination, source, buffer);
}
}

void UnitImportDialog::SaveImportState()
{
    g_hasSavedUnitImportState = 1;
    if (entity)
    {
        entity->SaveToFile("import_temp/temp.ent.xml");
    }

    CUITextW* pathControl = static_cast<CUITextW*>(FindChildOfClass(ImportPathControlId, g_cUITextWClassName));
    CUITextW* nameControl = static_cast<CUITextW*>(FindChildOfClass(ImportNameControlId, g_cUITextWClassName));
    CUITextW* secondaryTextControl =
        static_cast<CUITextW*>(FindChildOfClass(ImportSecondaryTextControlId, g_cUITextWClassName));

    g_savedUnitImportAttackStateIndex = attackStateIndex;
    g_savedUnitImportExtendedState = extendedState;
    g_savedUnitImportIdleStateIndex = idleStateIndex;
    pathControl->CopyText(g_savedUnitImportPath, sizeof(g_savedUnitImportPath));
    nameControl->CopyText(g_savedUnitImportName, sizeof(g_savedUnitImportName));
    secondaryTextControl->CopyText(g_savedUnitImportSecondaryText, sizeof(g_savedUnitImportSecondaryText));

    unsigned int savedTextIndex = 0;
    for (unsigned int group = 1; group <= AnimationTextGroupCount; ++group)
    {
        unsigned int baseId = group * AnimationTextGroupStride;
        CUITextW* firstTextControl =
            static_cast<CUITextW*>(FindChildOfClass(baseId + AnimationFirstTextControlId, g_cUITextWClassName));
        CUITextW* secondTextControl =
            static_cast<CUITextW*>(FindChildOfClass(baseId + AnimationSecondTextControlId, g_cUITextWClassName));
        CUITextW* optionalTextControl =
            static_cast<CUITextW*>(FindChildOfClass(baseId + AnimationOptionalTextControlId, g_cUITextWClassName));

        firstTextControl->CopyText(g_savedUnitImportAnimationTexts[savedTextIndex++],
                                  sizeof(g_savedUnitImportAnimationTexts[0]));
        secondTextControl->CopyText(g_savedUnitImportAnimationTexts[savedTextIndex++],
                                   sizeof(g_savedUnitImportAnimationTexts[0]));
        if (optionalTextControl)
        {
            optionalTextControl->CopyText(g_savedUnitImportAnimationTexts[savedTextIndex++],
                                         sizeof(g_savedUnitImportAnimationTexts[0]));
        }
    }
}

__declspec(noinline) void UnitImportDialog::RestoreImportState()
{
    if (!g_hasSavedUnitImportState)
        return;

    CUITextW* path = FindImportText(*this, importPathControl);
    CUITextW* name = FindImportText(*this, unitNameControl);
    CUITextW* secondaryText = FindImportText(*this, secondaryTextControl);

    attackStateIndex = g_savedUnitImportAttackStateIndex;
    extendedState = g_savedUnitImportExtendedState;
    idleStateIndex = g_savedUnitImportIdleStateIndex;

    path->SetText(g_savedUnitImportPath, 1);
    g_keyboardInput->ProcessEvents();
    name->SetText(g_savedUnitImportName, 1);
    secondaryText->SetText(g_savedUnitImportSecondaryText, 1);

    if (LoadEntityResource("import_temp/temp.ent.xml", &entity))
        entity = nullptr;

    g_deleteFile("import_temp/temp.ent.xml");
    EraseStringTableEntry("import_temp/temp.ent.xml");

    unsigned int savedTextIndex = 0;
    for (unsigned int group = firstAnimationGroup; group <= lastAnimationGroup; group += animationGroupStep)
    {
        CUITextW* label = FindImportText(*this, group + 1);
        CUITextW* value = FindImportText(*this, group + 3);
        CUITextW* extra = FindImportText(*this, group + 4);

        if (g_savedUnitImportAnimationTexts[savedTextIndex][0])
            SetAnimationControlsEnabled(group, 1);

        label->SetText(g_savedUnitImportAnimationTexts[savedTextIndex++], 1);
        value->SetText(g_savedUnitImportAnimationTexts[savedTextIndex++], 1);
        if (extra)
            extra->SetText(g_savedUnitImportAnimationTexts[savedTextIndex++], 1);
    }

    const bool entityMissing = entity == nullptr;
    SetImportControlEnabled(
        static_cast<CWindow*>(FindChildOfClass(importAnimationsControl, g_uiControlClassName)), entityMissing);
    const bool entityPresent = entity != nullptr;
    SetImportControlEnabled(
        static_cast<CWindow*>(FindChildOfClass(prepareSaveControl, g_uiControlClassName)), entityPresent);
    g_keyboardInput->ProcessEvents();
}

// Compiler gap: not proven equal to the original (different: 10 of 269 trials agree. First difference: memory at this+0x74 or 0x10040074: original leaves 0x00000000, rebuilt leaves 0x00000004). The game runs the original machine code for this function.
UnitImportDialog::UnitImportDialog() : InterfaceDialog(g_uiRootWindow), entity(nullptr), fileCopyPending(0)
{
    InterfaceDialog::LoadFromFile("editorini/UnitImport.ini", nullptr, nullptr, kDefaultDialogLoadArgument);
    InterfaceDialog::Initialize();

    Rect16 dialogBounds;
    CWindow::GetBounds(&dialogBounds);
    Rect16 rootBounds;
    g_uiRootWindow->GetBounds(&rootBounds);
    const Point16 rootCenter = CenterOf(rootBounds);
    dialogBounds.CenterOnPoint16(&rootCenter);
    CUIDialog::SetBounds(&dialogBounds, 1, 1);

    EnableImportControl(*this, importAnimationsControl, false);
    EnableImportControl(*this, prepareSaveControl, false);
    EnableImportControl(*this, copyFilesControl, false);

    RestoreImportState();
}

int UnitImportDialog::GetAnimationIndex(unsigned int controlId)
{
    switch (controlId & AnimationGroupMask)
    {
    case OtherAnimationControls:
        return otherAnimationCount + FirstOtherAnimationIndex;
    case IdleAnimationControls:
        return IdleAnimationIndex;
    case MoveAnimationControls:
        return MoveAnimationIndex;
    case DeathAnimationControls:
        return DeathAnimationIndex;
    case AttackTransitionControls:
        return AttackTransitionIndex;
    case AttackAnimationControls:
        return AttackAnimationIndex;
    case AdditionalAnimationControls:
        return AdditionalAnimationIndex;
    case ReturnTransitionControls:
        return ReturnTransitionIndex;
    default:
        return IdleAnimationIndex;
    }
}

__declspec(noinline) void UnitImportDialog::SetAnimationControlsEnabled(unsigned int baseId, int enabled)
{
    for (unsigned int relativeId = firstEditableAnimationControl;
        relativeId <= lastEditableAnimationControl; ++relativeId)
    {
        CWindow* control = static_cast<CWindow*>(FindChildOfClass(baseId + relativeId, g_uiControlClassName));
        SetImportControlEnabled(control, enabled != 0);
    }
}

int UnitImportDialog::HandleEvent(void* event)
{
    const WindowEvent& notification = *static_cast<const WindowEvent*>(event);
    union
    {
        OPENFILENAMEA dialog;
        char number[128];
    } scratch;
    char unitName[128];
    char path[4096];
    char previousDirectory[2048];

    if (notification.notificationCode == kControlCommandNotification)
    {
        if (notification.firstParameter == SourceFolderControl)
        {
            GetCurrentDirectoryA(sizeof(previousDirectory), previousDirectory);
            FillMemory(&scratch.dialog, 0, sizeof(scratch.dialog));
            path[0] = 0;
            CopyString(path, "center.bmp");
            scratch.dialog.lStructSize = sizeof(scratch.dialog);
            scratch.dialog.hwndOwner = nullptr;
            scratch.dialog.hInstance = nullptr;
            scratch.dialog.lpstrFilter = "center.bmp";
            scratch.dialog.lpstrCustomFilter = nullptr;
            scratch.dialog.nMaxCustFilter = 0;
            scratch.dialog.nFilterIndex = 1;
            scratch.dialog.lpstrFile = path;
            scratch.dialog.nMaxFile = kPathCapacity;
            scratch.dialog.lpstrFileTitle = nullptr;
            scratch.dialog.nMaxFileTitle = 0;
            scratch.dialog.lpstrInitialDir = nullptr;
            scratch.dialog.lpstrTitle = nullptr;
            scratch.dialog.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST;
            scratch.dialog.nFileOffset = 0;
            scratch.dialog.nFileExtension = 0;
            scratch.dialog.lpstrDefExt = nullptr;
            scratch.dialog.lCustData = 0;
            scratch.dialog.lpfnHook = nullptr;
            scratch.dialog.lpTemplateName = nullptr;

            if (GetOpenFileNameA(&scratch.dialog))
            {
                CUITextW* folder = static_cast<CUITextW*>(FindChildOfClass(FolderPathControl, g_cUITextWClassName));
                path[scratch.dialog.nFileOffset] = 0;
                folder->SetText(reinterpret_cast<const unsigned char*>(path), kFolderTextLimit);

                path[strlen(path) - 1] = 0;
                char* separator = strrchr(path, '\\');
                if (!separator)
                    separator = strrchr(path, '/');
                if (separator)
                {
                    CopyString(unitName, separator + 1);
                    CUITextW* name = static_cast<CUITextW*>(FindChildOfClass(UnitNameControl, g_cUITextWClassName));
                    name->SetText(reinterpret_cast<const unsigned char*>(unitName), kNameTextLimit);
                }
            }
            else
            {
                CommDlgExtendedError();
            }
            SetCurrentDirectoryA(previousDirectory);
            return 0;
        }

        if (notification.firstParameter == SaveStateCommand)
            SaveImportState();

        if (notification.firstParameter == ImportAnimationsButton)
        {
            SelectCursor("wait");
            if (ImportAnimationFolders())
            {
                SetControlDisabled(static_cast<CWindow*>(FindChildOfClass(ImportAnimationsButton, g_uiControlClassName)), true);
                SetControlDisabled(static_cast<CWindow*>(FindChildOfClass(ValidateUnitButton, g_uiControlClassName)), false);
            }
            SelectCursor("default");
            return 0;
        }

        if (notification.firstParameter == ValidateUnitButton)
        {
            if (ValidateAndPrepareUnitSave())
            {
                SetControlDisabled(static_cast<CWindow*>(FindChildOfClass(CopyUnitFilesButton, g_uiControlClassName)), false);
                SetControlDisabled(static_cast<CWindow*>(FindChildOfClass(ValidateUnitButton, g_uiControlClassName)), true);
            }
            else
            {
                RunModalTextDialog(g_keyboardInput, "editorini/OkMsgBox.ini",
                    "The fields marked with ?? are not filled correctly", kMessageTextControl, nullptr,
                    kSharedDialogArgumentBlock, nullptr);
            }
            return 0;
        }

        if (notification.firstParameter == CopyUnitFilesButton)
        {
            SelectCursor("wait");
            CopyIncomingUnitFiles();
            SetControlDisabled(static_cast<CWindow*>(FindChildOfClass(CopyUnitFilesButton, g_uiControlClassName)), true);
            SelectCursor("default");
            return 0;
        }
    }

    if (notification.notificationCode == kTextChangedNotification)
    {
        if (notification.source)
        {
            const unsigned int controlId = notification.source->GetId();
            if (controlId >= FirstAnimationGroup)
            {
                const unsigned int group = controlId & AnimationGroupMask;
                CUITextW* frameDuration = static_cast<CUITextW*>(FindChildOfClass(group + FrameDurationControl, g_cUITextWClassName));
                CUITextW* totalDuration = static_cast<CUITextW*>(FindChildOfClass(group + TotalDurationControl, g_cUITextWClassName));
                if (!entity || !entity->animations[AnimationSlotOfGroup(otherAnimationCount, group)])
                    return 0;

                const unsigned int part = controlId & AnimationSubControlMask;
                if (part == FrameDurationControl || part == TotalDurationControl)
                {
                    (part == FrameDurationControl ? frameDuration : totalDuration)->CopyText(scratch.number, sizeof(scratch.number));
                    const int value = atoi(scratch.number);
                    if (value)
                    {
                        const AnimationConfig* animation = entity->animations[AnimationSlotOfGroup(otherAnimationCount, group)];
                        const int scaled = static_cast<int>((static_cast<unsigned int>(animation->maxFrameIndex) - kFirstPlayedFrame) * kMillisecondsPerSecond);
                        sprintf(scratch.number, "%d", scaled / value);
                        g_propertyDialogUpdateInProgress = 1;
                        (part == FrameDurationControl ? totalDuration : frameDuration)->SetText(
                            reinterpret_cast<const unsigned char*>(scratch.number), 1);
                        g_propertyDialogUpdateInProgress = 0;
                    }
                }
            }

            if (controlId == FolderPathControl)
            {
                if (entity)
                {
                    entity->GetMapResource()->ReleaseResources();
                    delete entity;
                    entity = nullptr;
                }

                CUITextW* folder = static_cast<CUITextW*>(FindChildOfClass(FolderPathControl, g_cUITextWClassName));
                const bool hasFolder = folder->textLength > 0;
                SetControlDisabled(static_cast<CWindow*>(FindChildOfClass(ImportAnimationsButton, g_uiControlClassName)), !hasFolder);
                SetControlDisabled(static_cast<CWindow*>(FindChildOfClass(ValidateUnitButton, g_uiControlClassName)), true);
                SetControlDisabled(static_cast<CWindow*>(FindChildOfClass(CopyUnitFilesButton, g_uiControlClassName)), true);

                for (unsigned int group = FirstAnimationGroup; group <= LastAnimationGroup; group += AnimationGroupStep)
                {
                    SetAnimationControlsEnabled(group, 0);
                    CUITextW* name = static_cast<CUITextW*>(FindChildOfClass(group + AnimationNameControl, g_cUITextWClassName));
                    name->SetText(reinterpret_cast<const unsigned char*>(kEmptyTextLiteral), 1);
                }
                g_keyboardInput->ProcessEvents();
                return InterfaceDialog::HandleEvent(event);
            }
        }

        if (entity)
        {
            SetControlDisabled(static_cast<CWindow*>(FindChildOfClass(ValidateUnitButton, g_uiControlClassName)), false);
            SetControlDisabled(static_cast<CWindow*>(FindChildOfClass(CopyUnitFilesButton, g_uiControlClassName)), true);
        }
    }

    return InterfaceDialog::HandleEvent(event);
}

// Compiler gap: not proven equal to the original (different: 258 of 275 trials agree. First difference: memory at 0x10308030: original leaves 0x0000009b, rebuilt leaves 0x00000000). The game runs the original machine code for this function.
int UnitImportDialog::ImportAnimation(int controlId, const char* root, const char* name, int* outVariations,
    int* outFrames, int splitWithPrevious)
{
    CUITextW* statusText = FindImportText(*this, controlId ? controlId + statusTextOffset : mainStatusTextId);
    Owned<ImportStatus> status(new ImportStatus(statusText, controlId ? "" : name));
    status->Report("Processing...");
    g_keyboardInput->ProcessEvents();

    const Point32 center = FindAnimationCenter(root, name);
    const Point32 offset(-center.x, -center.y);
    if (controlId == idleControls || controlId == attackControls)
    {
        EntityState& state = entity->states[controlId == idleControls ? idleStateIndex : attackStateIndex];
        state.offsetX = offset.x;
        state.offsetY = offset.y;
    }
    if (!entity->layers[0].offsetX && !entity->layers[0].offsetY)
    {
        for (int layer = 0; layer < 2; ++layer)
        {
            entity->layers[layer].offsetX = offset.x;
            entity->layers[layer].offsetY = offset.y;
        }
    }

    if (!CreateTemporaryFolder(*status))
        return 0;

    int variations;
    int frames;
    Owned<CBitmap> red(LoadChannel(root, name, "/red", &variations, &frames));
    if (!red)
    {
        status->Report("Cannot create red animation bitmap");
        return 0;
    }
    if (entity->variationCount == -1)
        entity->variationCount = variations;
    else if (variations != entity->variationCount)
        status->Report("Different number of variations!");

    Owned<CBitmap> green(LoadMatchingChannel(*status, root, name, "/green", variations, frames,
        "Cannot create green animation bitmap", "Green: wrong number of frames or variations"));
    if (!green)
        return 0;
    Owned<CBitmap> blue(LoadMatchingChannel(*status, root, name, "/blue", variations, frames,
        "Cannot create blue animation bitmap", "Blue: wrong number of frames or variations"));
    if (!blue)
        return 0;
    Owned<CBitmap> shadow(LoadMatchingChannel(*status, root, name, "/shadow", variations, frames,
        "Cannot create shadow animation bitmap", "Shadow: wrong number of frames or variations"));
    if (!shadow)
        return 0;

    ApplyColorMask24(red, shadow, unshadedColor, shadowColor);
    ApplyColorMask24(green, shadow, unshadedColor, shadowColor);
    ApplyColorMask24(blue, shadow, unshadedColor, shadowColor);
    ReplaceColorsExcept24(shadow, unshadedColor, shadowColor);

    CVXRLEImage* colorImage = new CVXRLEImage;
    const char* error = colorImage->EncodeColorVariantBitmapCells(red, green, blue, variations, frames)
        ? "Cannot create the animation RLE image."
        : SaveTemporaryImage(colorImage, name, ".rle", "Cannot create animation file ");
    if (error)
    {
        delete colorImage;
        status->Report(error);
        return 0;
    }
    AddImage(*entity, colorImage, name, ".rle", variations, frames, colorDrawMode);

    CVXRLEImage* shadowImage = new CVXRLEImage;
    error = shadowImage->EncodeBitmapCells(shadow, variations, frames)
        ? "Cannot create the shadow RLE image."
        : SaveTemporaryImage(shadowImage, name, "_shadow.rle", "Cannot create file (import_temp/temp.rle)");
    if (error)
    {
        delete shadowImage;
        status->Report(error);
        return 0;
    }
    AddImage(*entity, shadowImage, name, "_shadow.rle", variations, frames, shadowDrawMode);

    char summary[128];
    sprintf(summary, "OK, %d variations, %d frames", variations, frames);
    status->Report(summary);
    *outVariations = variations;
    *outFrames = frames;
    if (controlId)
    {
        SetAnimationControlsEnabled(controlId, 1);
        FindImportText(*this, controlId + frameRateTextOffset)->SetText("15", 1);
    }

    const int colorImageIndex = entity->highestImageIndex - 2;
    AnimationConfig* animation = CreateAnimation(name, frames, colorImageIndex, offset);
    ++entity->animationCount;
    entity->animations[GetAnimationSlot(controlId, extendedState)] = animation;
    if (splitWithPrevious)
    {
        // The images of the previous import belong to the main animation, the new ones to the secondary.
        UseImages(*animation, colorImageIndex - 2);
        entity->animations[secondarySlot] = CreateAnimation(name, frames, colorImageIndex, offset);
        ++entity->animationCount;
    }

    if (controlId == cappedFrameControls)
    {
        char frameCount[16];
        sprintf(frameCount, "%d", stl::min<int>(frames, maxDisplayedFrames));
        FindImportText(*this, controlId + frameCountTextOffset)->SetText(frameCount, 1);
    }
    return 1;
}

void UnitImportDialog::SetAnimationDuration(unsigned int controlId, unsigned int duration)
{
    AnimationConfig* animation = entity->animations[SelectAnimationSlot(controlId, otherAnimationCount)];
    if (!animation)
        return;

    // The first and last frames only lead in and out, so the time is shared by the frames between them.
    const int interiorFrameCount = animation->maxFrameIndex - 2;
    int* interiorDurations = &animation->frameDurations[1];
    animation->frameDurations[0] = 0;
    for (int frame = 0; frame < interiorFrameCount; ++frame)
        interiorDurations[frame] = duration / interiorFrameCount;
    interiorDurations[interiorFrameCount] = 0;
}

// Compiler gap: not proven equal to the original (different: 254 of 268 trials agree. First difference: memory at 0x10008844: original leaves 0x100100f8, rebuilt leaves 0x10016700). The game runs the original machine code for this function.
int UnitImportDialog::ImportAnimationFolders()
{
    CUITextW* pathControl = static_cast<CUITextW*>(FindChildOfClass(SourcePathControl, g_cUITextWClassName));
    for (int controlId = WalkAnimationControl; controlId <= TauntAnimationControl; controlId += AnimationControlStride)
    {
        SetAnimationControlsEnabled(controlId, false);
        static_cast<CUITextW*>(FindChildOfClass(controlId + 1, g_cUITextWClassName))->SetText(kEmptyTextLiteral, 1);
    }
    g_keyboardInput->ProcessEvents();

    char path[ImportPathCapacity];
    if (pathControl->CopyText(path, sizeof(path)))
    {
        pathControl->SetText("Path too long", 1);
        return false;
    }
    if (CountUtf8Characters(reinterpret_cast<const unsigned char*>(path)) == 0)
    {
        pathControl->SetText("Please, specify a valid path", 1);
        return false;
    }
    if (IsOrigin(FindImportCenter(path)))
    {
        static_cast<CUITextW*>(FindChildOfClass(WalkAnimationControl + 1, g_cUITextWClassName))
            ->SetText("center.bmp not found", 1);
        ShowImportMessage("The specified folder does not contain a center.bmp, or the file is empty");
        return false;
    }

    DestroyEntity(entity);
    entity = reinterpret_cast<EntityResource*>(new MapResourceData);
    CopyString(entity->name, "temp_entity");
    CopyString(entity->type, "vx/unit");
    entity->variationCount = -1;
    entity->passFile = nullptr;
    entity->highestImageIndex = 0;
    entity->pointCount = 0;

    entity->stateCount = 3;
    idleStateIndex = 0;
    attackStateIndex = 1;
    extendedState = 2;
    InitializeState(entity->states[idleStateIndex], "idle", IdleStateAnimationIndex);
    InitializeState(entity->states[attackStateIndex], "attack", AttackAnimationSlot);

    entity->layerCount = 2;
    InitializeLayer(entity->layers[0], "unit", 0, UnitHitPriority);
    InitializeLayer(entity->layers[1], "unit_shadow", 1, ShadowHitPriority);

    entity->animationCount = 0;
    CopyString(entity->passFilename, kEmptyTextLiteral);

    char searchPath[ImportPathCapacity];
    CopyString(searchPath, path);
    AppendString(searchPath, kDirectorySlashSuffix);

    DialogFileSearch search;
    const char* searchError = g_findFirst(&search, searchPath);
    stl::string unrecognizedFolders;
    if (searchError)
    {
        g_findClose(&search);
        ShowImportMessage("No animation folders in this folder");
        pathControl->SetText("No animation folders in this folder", 1);
        DestroyEntity(entity);
        return false;
    }

    do
    {
        if (search.attributes & FILE_ATTRIBUTE_DIRECTORY)
        {
            const int controlId = FindAnimationControl(search.filename);
            int variations;
            int frames;
            const int imported = ImportAnimation(controlId, searchPath, search.filename, &variations, &frames,
                controlId == ToAttackAnimationControl);
            if (controlId != 0 && imported)
                SetAnimationControlsEnabled(controlId, true);
        }
        g_keyboardInput->ProcessEvents();
    }
    while (!g_findNext(&search));

    if (!unrecognizedFolders.empty())
    {
        SelectCursor("default");
        unrecognizedFolders = "The folowing folders are not recognized as animation folders: " + unrecognizedFolders;
        RunModalTextDialog(g_keyboardInput, "data/interface/editor/OkMsgBox.ini", unrecognizedFolders.c_str(),
            MessageTextControl, nullptr, kSharedDialogArgumentBlock, nullptr);
    }
    g_findClose(&search);
    return true;
}

int UnitImportDialog::MarkMissingTextField(unsigned int controlId)
{
    CUITextW* control = static_cast<CUITextW*>(FindChildOfClass(controlId, g_cUITextWClassName));
    if (!control)
    {
        return 1;
    }

    char text[ImportPathCapacity];
    control->CopyText(text, sizeof(text));
    if (text[0] != '\0' && text[0] != '?')
    {
        return 0;
    }

    control->SetText("??", 1);
    return 1;
}

int UnitImportDialog::ValidateAndPrepareUnitSave()
{
    if (!entity)
        return 0;

    for (unsigned int controlId = UnitNameControl; controlId <= UnitRadiusControl; ++controlId)
    {
        if (IsImportTextMissing(*this, controlId))
            return 0;
    }

    stl::string className;
    char name[0x400];
    FindImportTextControl(*this, UnitNameControl)->CopyText(name, sizeof(name));
    className = name;
    CopyString(entity->name, name);

    if (g_objectClassRegistry->HasClass(name))
    {
        if (RunModalTextDialog(g_keyboardInput, "editorini/YesNoMsgBox.ini",
            "A unit with this name already exists, are you sure you want to overwrite it?",
            DialogMessageControl, nullptr, kSharedDialogArgumentBlock, nullptr) != DialogYes)
        {
            return 0;
        }

        CVXToolWnd::RefreshSelectedToolInterface();
        CVXSCRegistry* registry = g_objectClassRegistry;
        stl::map<stl::string, ScriptClassDefinition*>::iterator found = registry->classes.find(stl::string(name));
        ScriptClassDefinition* oldClass = found == registry->classes.end() ? nullptr : found->second;
        ScriptObjectList instances;
        ClassInstanceCollector collector = {~0u, oldClass, &instances};
        {
            RectangleArea area(g_world->bounds);
            CollectImportClassInstances(area, collector);
        }
        for (stl::deque<unsigned short>::iterator instance = instances.objectIds.begin();
            instance != instances.objectIds.end(); ++instance)
        {
            CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(*instance));
            if (object)
                object->Destroy();
        }
    }

    AnimationConfig* animation = entity->animations[0];
    if (animation)
    {
        bool missing = IsImportTextMissing(*this, IdleAnimationControls + 2);
        missing = IsImportTextMissing(*this, IdleAnimationControls + 3) | missing;
        missing = IsImportTextMissing(*this, IdleAnimationControls + 4) | missing;
        if (missing)
            return 0;

        DistributeImportDuration(*this, IdleAnimationControls, ReadImportNumber(*this, IdleAnimationControls + 2));
        animation->pathMovementTiming = ReadImportNumber(*this, IdleAnimationControls + 4);
        animation->lastFrame = idleStateIndex;
        animation->firstFrame = idleStateIndex;
    }

    animation = entity->animations[12];
    if (animation)
    {
        bool missing = IsImportTextMissing(*this, MoveAnimationControls + 2);
        missing = IsImportTextMissing(*this, MoveAnimationControls + 3) | missing;
        if (missing)
            return 0;

        DistributeImportDuration(*this, MoveAnimationControls, ReadImportNumber(*this, MoveAnimationControls + 2));
        animation->lastFrame = idleStateIndex;
        animation->firstFrame = idleStateIndex;
    }

    animation = entity->animations[8];
    if (animation)
    {
        const unsigned int tailDurations[] = {500, 1000, 2000};
        const unsigned int extendedTailDuration = 4000;
        bool missing = IsImportTextMissing(*this, DeathAnimationControls + 2);
        missing = IsImportTextMissing(*this, DeathAnimationControls + 3) | missing;
        missing = IsImportTextMissing(*this, DeathAnimationControls + 4) | missing;
        if (missing)
            return 0;

        DistributeImportDuration(*this, DeathAnimationControls, ReadImportNumber(*this, DeathAnimationControls + 2));
        animation->lastFrame = idleStateIndex;
        animation->firstFrame = idleStateIndex;

        int tailCount = ReadImportNumber(*this, DeathAnimationControls + 4);
        if (animation->maxFrameIndex - 2 < tailCount)
            tailCount = animation->maxFrameIndex - 2;
        else
            tailCount = ReadImportNumber(*this, DeathAnimationControls + 4);

        for (int frame = animation->maxFrameIndex - tailCount - 1; frame <= animation->maxFrameIndex - 2; ++frame)
        {
            int tailIndex = tailCount + 1 + frame - animation->maxFrameIndex;
            animation->frameDurations[frame] =
                tailIndex < 3 ? tailDurations[tailIndex] : extendedTailDuration;
        }

        int totalDuration = 0;
        for (int frame = 0; frame < animation->maxFrameIndex; ++frame)
            totalDuration += animation->frameDurations[frame];
        animation->totalDuration = totalDuration;
    }

    animation = entity->animations[2];
    if (animation)
    {
        bool missing = IsImportTextMissing(*this, AttackTransitionControls + 2);
        missing = IsImportTextMissing(*this, AttackTransitionControls + 3) | missing;
        if (missing)
            return 0;

        DistributeImportDuration(*this, AttackTransitionControls, ReadImportNumber(*this, AttackTransitionControls + 2));
        animation->firstFrame = idleStateIndex;
        animation->lastFrame = attackStateIndex;

        animation = entity->animations[1];
        if (animation)
        {
            unsigned int duration = ReadImportNumber(*this, AttackTransitionControls + 2);
            DistributeImportDuration(*this, ReturnTransitionControls, duration);
            animation->firstFrame = attackStateIndex;
            animation->lastFrame = idleStateIndex;
        }
    }

    animation = entity->animations[4];
    if (animation)
    {
        bool missing = IsImportTextMissing(*this, AttackAnimationControls + 2);
        missing = IsImportTextMissing(*this, AttackAnimationControls + 3) | missing;
        missing = IsImportTextMissing(*this, AttackAnimationControls + 4) | missing;
        if (missing)
            return 0;

        DistributeImportDuration(*this, AttackAnimationControls, ReadImportNumber(*this, AttackAnimationControls + 2));
        animation->lastFrame = attackStateIndex;
        animation->firstFrame = attackStateIndex;

        int prefixFrames = ForwardTextControlContents(AttackAnimationControls + 4);
        if (prefixFrames >= animation->maxFrameIndex - 2)
        {
            FindImportTextControl(*this, AttackAnimationControls + 4)->SetText("??", 1);
            return 0;
        }

        animation->durationOverride = 0;
        for (int frame = 0; frame < prefixFrames; ++frame)
            animation->durationOverride += animation->frameDurations[frame + 1];
    }

    animation = entity->animations[GetAnimationIndex(AdditionalAnimationControls)];
    if (animation)
    {
        int missing = MarkMissingTextField(AdditionalAnimationControls + 2);
        missing = MarkMissingTextField(AdditionalAnimationControls + 3) | missing;
        if (missing)
            return 0;

        int duration = ForwardTextControlContents(AdditionalAnimationControls + 2);
        SetAnimationDuration(AdditionalAnimationControls, duration);
        animation->lastFrame = idleStateIndex;
        animation->firstFrame = idleStateIndex;
    }

    CopyString(name, "import_temp/");
    AppendString(name, entity->name);
    AppendString(name, ".ent.xml");
    entity->SaveToFile(name);

    CopyString(name, "data/classes/");
    AppendString(name, entity->name);
    AppendString(name, ".sc.xml");

    const char* error;
    CFile* file = g_openFile(name, CreateScriptFileMode, &error);
    if (error)
    {
        RunModalTextDialog(g_keyboardInput, "editorini/OkMsgBox.ini", "Cannot create a script class file.",
            DialogMessageControl, nullptr, kSharedDialogArgumentBlock, nullptr);
        return 0;
    }

    int radius = ForwardTextControlContents(UnitRadiusControl);
    char number[0x20];
    sprintf(number, "%d", radius);
    animation = entity->animations[GetAnimationIndex(AttackAnimationControls)];

    char xml[0x1000];
    CopyString(xml, "<class id=\"");
    AppendString(xml, entity->name);
    if (animation)
        AppendString(xml, "\" cpp_class=\"CVXUnit\" parent=\"Military\" entity=\"units/");
    else
        AppendString(xml, "\" cpp_class=\"CVXUnit\" parent=\"Peaceful\" entity=\"units/");
    AppendString(xml, entity->name);
    AppendString(xml, kDirectorySlashSuffix);
    AppendString(xml, entity->name);
    AppendString(xml, ".ent.xml\">\n");
    AppendString(xml, "\n\t<properties range=\"17\" min_range=\"2\"/>\t\t\t\n\t<properties radius=\"");
    AppendString(xml, number);
    AppendString(xml, "\" selection_radius=\"");
    AppendString(xml, number);
    AppendString(xml, "\"/>\t\n\t<properties edittree_pos=\"Units/");
    AppendString(xml, entity->name);
    AppendString(xml, "\"/>\t\t\t\t\t\t\t\t\t\t\t\n\t</class>");
    int xmlLength = StringLength(xml);
    file->Write(xml, xmlLength, nullptr);
    delete file;

    g_createDirectory(kEmptyTextLiteral, "units");
    g_createDirectory("units/", entity->name);
    char entityPath[0x800];
    BuildImportedEntityPath(entityPath, entity->name);
    EraseStringTableEntry(entityPath);
    g_objectClassRegistry->LoadClassAndResolveNamedInheritance(name, className.c_str());
    DestroyExplorerWindow();
    InitializeEditorTools();

    char destination[0x800];
    char source[0x800];
    char copyBuffer[CopyBufferSize];
    BuildImportedEntityPath(destination, entity->name);
    CopyString(source, "import_temp/");
    AppendString(source, entity->name);
    AppendString(source, ".ent.xml");
    CopyImportedFile(destination, source, copyBuffer);

    for (int slot = 0; slot < AnimationSlotCount; ++slot)
    {
        AnimationConfig* sprite = entity->animations[slot];
        if (!sprite)
            continue;
        CopyImportedAnimation(entity->name, sprite->name, ".rle", copyBuffer);
        CopyImportedAnimation(entity->name, sprite->name, "_shadow.rle", copyBuffer);
    }

    fileCopyPending = 1;
    return 1;
}

void UnitImportDialog::CopyIncomingUnitFiles()
{
    if (!fileCopyPending)
        return;

    fileCopyPending = 0;
    if (!entity)
        return;

    if (!DirectoryExists("//gamedev/rtc1/incoming/"))
    {
        RunModalTextDialog(g_keyboardInput, "editorini/OkMsgBox.ini",
            "//gamedev/rtc1/incoming/ does not exist", messageTextControl,
            nullptr, kSharedDialogArgumentBlock, nullptr);
        return;
    }

    char unitName[controlTextCapacity];
    FindImportText(*this, unitNameControl)->CopyText(unitName, sizeof(unitName));
    CopyString(entity->name, unitName);
    g_createDirectory("//gamedev/rtc1/incoming/", "units");
    g_createDirectory("//gamedev/rtc1/incoming/units", entity->name);

    char buffer[copyBufferSize];
    stl::string destinationPath = stl::string("//gamedev/rtc1/incoming/units/") +
        entity->name + kDirectorySlashSuffix + entity->name + ".sc.xml";
    stl::string sourcePath = stl::string("data/classes/") + entity->name + ".sc.xml";
    CopyIncomingFile(destinationPath.c_str(), sourcePath.c_str(), buffer);

    destinationPath = stl::string("//gamedev/rtc1/incoming/units/") +
        entity->name + kDirectorySlashSuffix + entity->name + ".ent.xml";
    sourcePath = stl::string("import_temp/") + entity->name + ".ent.xml";
    CopyIncomingFile(destinationPath.c_str(), sourcePath.c_str(), buffer);

    for (int index = 0; index < entityAnimationCapacity; ++index)
    {
        AnimationConfig* animation = entity->animations[index];
        if (!animation)
            continue;

        destinationPath = stl::string("//gamedev/rtc1/incoming/units/") +
            entity->name + kDirectorySlashSuffix + animation->name + ".rle";
        sourcePath = stl::string("import_temp/") + animation->name + ".rle";
        CopyIncomingFile(destinationPath.c_str(), sourcePath.c_str(), buffer);

        destinationPath = stl::string("//gamedev/rtc1/incoming/units/") +
            entity->name + kDirectorySlashSuffix + animation->name + "_shadow.rle";
        sourcePath = stl::string("import_temp/") + animation->name + "_shadow.rle";
        CopyIncomingFile(destinationPath.c_str(), sourcePath.c_str(), buffer);
    }
}
