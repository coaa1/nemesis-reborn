#include "editor/BuildingImportDialog.h"

#include "base/Geometry.h"
#include "base/Object.h"
#include "base/StringUtilities.h"
#include "base/Strings.h"
#include "editor/AdventureExplorer.h"
#include "editor/ConversationEditor.h"
#include "editor/DecorImportDialog.h"
#include "editor/EntityImport.h"
#include "editor/MapToolsDialog.h"
#include "editor/SettlementProperties.h"
#include "editor/ToolWindow.h"
#include "engine/ScriptObjectList.h"
#include "game/Game.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/ScriptAI.h"
#include "game/ScriptClass.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptMap.h"
#include "game/ScriptQueries.h"
#include "graphics/Bitmap.h"
#include "graphics/CursorManager.h"
#include "graphics/Image.h"
#include "graphics/VXImage.h"
#include "resource/File.h"
#include "resource/FileCopy.h"
#include "resource/FileService.h"
#include "resource/HandleObject.h"
#include "resource/NativeFile.h"
#include "ui/ChooseDialog.h"
#include "ui/Control.h"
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

#include "stl/deque.h"
#include "stl/map.h"
#include "stl/string.h"

namespace
{
enum
{
    importTextCapacity = 2048,
    importCopyBufferSize = 0x40000,
    importSourcePathCapacity = 2044,
    sequenceDetailsCapacity = 128,
    shadowReplacementColor = 0x00ff00,
    shadowPreservedColor = 0xff00ff,
    sourcePathControlId = 0x200,
    buildingNameControlId = 0x201,
    tertiaryTextControlId = 0x202,
    firstImageStatusControlId = 0x400,
    imageStatusControlCount = 6,
    firstAuxiliaryTextControlId = 0x500,
    auxiliaryTextControlCount = 4,
    firstImportActionControlId = 0x101,
    secondImportActionControlId = 0x102,
    lastImportActionControlId = 0x103,
    importActionFlag = 0x200,
    regularImageDrawMode = 2,
    alternateImageDrawMode = 4,
    animationFileOpenMode = 0x0e
};

void CopyImportFileWithBuffer(const char* sourceDirectory, const char* filename, unsigned char* buffer)
{
    char destination[importTextCapacity];
    char source[importSourcePathCapacity];
    CopyString(destination, "import_temp/");
    AppendString(destination, filename);
    if (!g_fileExists(destination))
        return;

    CopyString(source, sourceDirectory);
    AppendString(source, filename);
    FileCopy* copy = new FileCopy(source, destination, importCopyBufferSize, buffer, 0);
    while (copy->CopyNextChunk())
    {
    }
    delete copy;
}

enum BuildingImportControl
{
    kFirstActionControl = 0x101,
    kLastActionControl = 0x103,
    kImportPathControl = 0x200,
    kFirstLayerStatusControl = 0x400,
    kImportStatusControl = kFirstLayerStatusControl,
    kShadowStatusControl = 0x405
};

enum
{
    kActionControlFlag = 0x200,
    kImportLayerCount = 5,
    kLayerPriorityStep = 100,
    kBuildingStateCount = 4,
    kNoImage = -1
};

Point16 GetCenter(const Rect16& bounds)
{
    Point16 center;
    center.x = static_cast<short>((bounds.left + bounds.right) / 2);
    center.y = static_cast<short>((bounds.top + bounds.bottom) / 2);
    return center;
}

EntityResource* CreateTemporaryEntity()
{
    EntityResource* entity = reinterpret_cast<EntityResource*>(new MapResourceData);
    CopyString(entity->name, "temp_entity");
    CopyString(entity->type, "vx/building");
    entity->variationCount = -1;
    entity->passFile = nullptr;
    entity->highestImageIndex = 0;
    entity->pointCount = 0;
    entity->stateCount = 1;
    return entity;
}

void AppendLayer(EntityResource& entity, const char* name, int centerX, int centerY, int hitPriority)
{
    EntityLayer& layer = entity.layers[entity.layerCount];
    CopyString(layer.name, name);
    layer.imageIndex = entity.layerCount;
    layer.hitPriority = hitPriority;
    layer.offsetX = -centerX;
    layer.offsetY = -centerY;
    layer.sortOffsetX = 0;
    layer.sortOffsetY = 0;
    ++entity.layerCount;
}

void ResetStates(EntityResource& entity)
{
    entity.stateCount = kBuildingStateCount;
    for (int stateIndex = 0; stateIndex < kBuildingStateCount; ++stateIndex)
    {
        EntityState& state = entity.states[stateIndex];
        state.imageIndex = kNoImage;
        state.imageRow = kNoImage;
        state.offsetX = 0;
        state.offsetY = 0;

        char stateName[16];
        sprintf(stateName, "%d", stateIndex);
        CopyString(state.name, stateName);
    }
}

enum BuildingImportSettings
{
    ImportPathControlId = 0x200,
    AnimationFileOpenMode = 14,
    ImportPathCapacity = 2048,
    SequenceDetailsCapacity = 128,
    LongSequenceDetailsCapacity = 1024
};

enum ImportMaskColor
{
    ShadowReplacementColor = 0x00ff00,
    TransparentMaskColor = 0xff00ff
};

CVXRLEImage* RejectImage(CVXRLEImage* image, CUITextW* status, const char* message)
{
    status->SetText(message, 1);
    delete image;
    return nullptr;
}

// Returns the message to show when the animation could not be written.
const char* SaveTemporaryAnimation(CVXRLEImage* image, const char* name)
{
    char path[ImportPathCapacity];
    CopyString(path, "import_temp/");
    AppendString(path, name);
    AppendString(path, ".rle");

    const char* error = nullptr;
    CFile* file = g_openFile(path, AnimationFileOpenMode, &error);
    if (error)
        return "Cannot create animation file ";

    error = image->SaveToStream(file, 0);
    delete file;
    return error ? "Cannot write to the temp folder (import_temp/)" : nullptr;
}

// Stores the finished image in the temporary folder and reports the outcome; a failed image is discarded.
CVXRLEImage* FinishImport(CVXRLEImage* image, const char* name, CUITextW* status, int variations, int frames)
{
    if (const char* error = SaveTemporaryAnimation(image, name))
    {
        delete image;
        status->SetText(error, 1);
        return nullptr;
    }

    char summary[ImportPathCapacity];
    sprintf(summary, "Ok, %d variations, %d frames", variations, frames);
    status->SetText(summary, 1);
    return image;
}

// Leaves the path of the file in `path`.
bool FindLayerFile(char* path, const char* directory, const char* file)
{
    CopyString(path, directory);
    AppendString(path, file);
    return g_fileExists(path) != 0;
}

const char* LoadSingleImage(const char* filename, CVXRLEImage** imageOut)
{
    CVXRLEImage* image = new CVXRLEImage;
    *imageOut = image;
    return image->LoadFromFile(filename, 1, 1, 1);
}

bool ImportImageSequence(
    const char* directory, CUITextW* status, int* variations, int* frames, CVXRLEImage** imageOut)
{
    char path[ImportPathCapacity];
    char sequenceDetails[LongSequenceDetailsCapacity];
    CopyString(path, directory);
    CopyString(sequenceDetails, kEmptyTextLiteral);
    CBitmap* sequence = LoadTiledBitmap(variations, frames, path, sequenceDetails);
    if (!sequence)
    {
        status->SetText("Cannot load state sequence", 1);
        return false;
    }

    SaveBitmapToFile("import_temp//single.bmp", sequence, -1);
    CVXRLEImage* image = new CVXRLEImage;
    const char* error = image->QuantizeAndEncodeBitmapCells(sequence, *variations, *frames);
    delete sequence;
    *imageOut = error ? RejectImage(image, status, "Cannot create RLE image") : image;
    return !error;
}

CBitmap* LoadColorSequence(const char* directory, const char* colorDirectory, int* variations, int* frames)
{
    char path[ImportPathCapacity];
    char sequenceDetails[SequenceDetailsCapacity];
    CopyString(path, directory);
    AppendString(path, colorDirectory);
    CopyString(sequenceDetails, kEmptyTextLiteral);
    return LoadTiledBitmap(variations, frames, path, sequenceDetails);
}

void SaveColorSequences(CBitmap* red, CBitmap* green, CBitmap* blue)
{
    SaveBitmapToFile("import_temp//red.bmp", red, -1);
    SaveBitmapToFile("import_temp//green.bmp", green, -1);
    SaveBitmapToFile("import_temp//blue.bmp", blue, -1);
}

bool ImportColorVariants(const char* directory, CBitmap* mask, CUITextW* status, int* variations, int* frames,
    CVXRLEImage** imageOut)
{
    CBitmap* red = LoadColorSequence(directory, "red/", variations, frames);
    CBitmap* green = LoadColorSequence(directory, "green/", variations, frames);
    CBitmap* blue = LoadColorSequence(directory, "blue/", variations, frames);
    SaveColorSequences(red, green, blue);

    ApplyColorMask24(red, mask, ShadowReplacementColor, TransparentMaskColor);
    ApplyColorMask24(green, mask, ShadowReplacementColor, TransparentMaskColor);
    ApplyColorMask24(blue, mask, ShadowReplacementColor, TransparentMaskColor);
    SaveColorSequences(red, green, blue);

    CVXRLEImage* image = new CVXRLEImage;
    const char* error = image->EncodeColorVariantBitmapCells(red, green, blue, *variations, *frames);
    *imageOut = error ? RejectImage(image, status, "Cannot create RLE image") : image;

    delete blue;
    delete green;
    delete red;
    return !error;
}

enum BuildingImportNotification
{
    kDialogCommandNotification = 0x12345604,
    kTextChangedNotification = 0x2babde1,
    kDialogRefreshNotification = 0x1a000004
};

enum
{
    kBrowseDirectoryButton = 0x100,
    kProcessButton = 0x101,
    kImportButton = 0x102,
    kExportButton = 0x103,
    kDirectoryText = 0x200,
    kBuildingNameText = 0x201,
    kAnimationDurationText = 0x500,
    kAnimationRateText = 0x501,
    kSequenceDurationText = 0x502,
    kSequenceRateText = 0x503,
    kMessageText = 0x1002,
    kSaveImportStateCommand = 0x10082
};

const unsigned int kControlDisabled = 0x200;
const int kMillisecondsPerSecond = 1000;
const int kNumberTextCapacity = 128;

CUITextW* FindText(BuildingImportDialog& dialog, unsigned int controlId)
{
    return static_cast<CUITextW*>(dialog.FindChildOfClass(controlId, g_cUITextWClassName));
}

void EnableControl(BuildingImportDialog& dialog, unsigned int controlId, bool enabled)
{
    CWindow* control = static_cast<CUIControl*>(dialog.FindChildOfClass(controlId, g_uiControlClassName));
    if (control)
    {
        control->ModifyFlags(enabled ? 0 : kControlDisabled, enabled ? kControlDisabled : 0, 1);
    }
}

void DiscardEntity(BuildingImportDialog& dialog)
{
    if (dialog.entity)
    {
        dialog.entity->GetMapResource()->ReleaseResources();
        delete dialog.entity;
        dialog.entity = nullptr;
    }
    dialog.ResetImportControls();
}

void ProcessBuilding(BuildingImportDialog& dialog)
{
    SelectCursor("wait");
    if (dialog.BuildTemporaryEntity())
    {
        EnableControl(dialog, kImportButton, true);
        EnableControl(dialog, kProcessButton, false);
    }
    SelectCursor("default");
}

void ImportProcessedBuilding(BuildingImportDialog& dialog)
{
    if (!dialog.ImportBuilding())
    {
        RunModalTextDialog(g_keyboardInput, "editorini/OkMsgBox.ini",
            "The fields marked with ?? are not filled correctly", kMessageText, nullptr,
            kSharedDialogArgumentBlock, nullptr);
        return;
    }
    EnableControl(dialog, kExportButton, true);
    EnableControl(dialog, kImportButton, false);
}

void ExportImportedBuilding(BuildingImportDialog& dialog)
{
    SelectCursor("wait");
    if (dialog.ExportBuilding())
    {
        EnableControl(dialog, kExportButton, false);
    }
    SelectCursor("default");
}

// Duration and rate are reciprocal, so the same division converts either one into the other.
bool SynchronizeTimingTexts(BuildingImportDialog& dialog, unsigned int editedId)
{
    CUITextW* rateText = FindText(dialog, editedId | 1);
    CUITextW* durationText = FindText(dialog, editedId & ~1u);
    bool rateEdited = (editedId & 1) != 0;
    CUITextW* editedText = rateEdited ? rateText : durationText;
    CUITextW* dependentText = rateEdited ? durationText : rateText;

    char number[kNumberTextCapacity];
    editedText->CopyText(number, sizeof(number));
    int divisor = atoi(number);
    if (!divisor)
    {
        return true;
    }

    int converted;
    if (editedId == kAnimationDurationText || editedId == kAnimationRateText)
    {
        if (!dialog.entity || !dialog.entity->animations[0])
        {
            return false;
        }
        converted = (dialog.entity->animations[0]->maxFrameIndex - 2) * kMillisecondsPerSecond / divisor;
    }
    else
    {
        if (!dialog.importSequence)
        {
            return false;
        }
        converted = dialog.importSequence * kMillisecondsPerSecond / divisor;
    }

    sprintf(number, "%d", converted);
    g_propertyDialogUpdateInProgress = 1;
    dependentText->SetText(number, 1);
    g_propertyDialogUpdateInProgress = 0;
    return true;
}

enum
{
    kImportNameControl = 0x201,
    kImportRadiusControl = 0x202,
    kMessageTextControl = 0x1002,
    kConfirmButton = 0x1000,
    kRadiusTextCapacity = 1024,
    kCreateClassFileMode = 0x0e,
    kSpatialCellSize = 256,
    kSpatialRowWidth = 128,
    kPartialOverlap = 1,
    kFullOverlap = 2,
    kImportCopyBufferSize = 262144
};

bool ReadRequiredField(CUITextW* control, char* text, unsigned int capacity)
{
    control->CopyText(text, capacity);
    if (text[0] && text[0] != '?')
        return true;
    control->SetText("??", 1);
    return false;
}

void CollectInstancesInWorld(RectangleArea& area, World* world, ClassInstanceCollector& collector)
{
    Rect32 searchBounds;
    area.CopyViewBounds(&searchBounds);
    searchBounds.Intersect(&world->bounds);
    const unsigned int objectMask = collector.objectMask;
    const int left = searchBounds.left / kSpatialCellSize;
    const int right = searchBounds.right / kSpatialCellSize;
    const unsigned int bottom = searchBounds.bottom / kSpatialCellSize;
    for (unsigned int row = searchBounds.top / kSpatialCellSize; row <= bottom; ++row)
    {
        Rect32 cellBounds(left * kSpatialCellSize, row * kSpatialCellSize,
            (left + 1) * kSpatialCellSize, (row + 1) * kSpatialCellSize);
        for (int column = left; column <= right; ++column)
        {
            SpatialObjectCell& cell = world->cells[row * kSpatialRowWidth + column];
            if (cell.objectFlags & objectMask)
            {
                const int overlap = area.ClassifyRectangleOverlap(&cellBounds);
                if (overlap == kPartialOverlap || overlap == kFullOverlap)
                {
                    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
                    {
                        if (overlap == kPartialOverlap && !object->position.IsInside(&area.bounds))
                            continue;
                        if ((object->dwFlags & objectMask) && !collector.CollectObject(object))
                            return;
                    }
                }
            }
            cellBounds.Offset(kSpatialCellSize, 0);
        }
    }
}

void DestroyInstancesOfClass(const char* className)
{
    ScriptClassDefinition* oldClass;
    {
        stl::string key(className);
        stl::map<stl::string, ScriptClassDefinition*>::iterator found = g_objectClassRegistry->classes.find(key);
        oldClass = found == g_objectClassRegistry->classes.end() ? nullptr : found->second;
    }
    ScriptObjectList removals(0);
    ClassInstanceCollector collector;
    collector.objectMask = ~0u;
    collector.classDefinition = oldClass;
    collector.results = &removals;
    {
        RectangleArea area(&g_world->bounds);
        CollectInstancesInWorld(area, g_world, collector);
    }
    for (stl::deque<unsigned short>::const_iterator current = removals.objectIds.begin();
        current != removals.objectIds.end(); ++current)
    {
        CVXMapObj* object = static_cast<CVXMapObj*>(ResolveHandle(*current));
        if (!object)
            continue;
        CObject* base = object;
        CVXScriptObj* scriptObject = base ? static_cast<CVXScriptObj*>(base->CastTo(g_scriptObjClassName)) : nullptr;
        if (scriptObject)
            scriptObject->Destroy();
        else
            delete object;
    }
}

bool CreateClassFile(const char* path, CFile*& file)
{
    const char* error;
    file = g_openFile(path, kCreateClassFileMode, &error);
    if (error)
    {
        RunModalTextDialog(g_keyboardInput, "editorini/OkMsgBox.ini",
            "Cannot create a script class file.", kMessageTextControl, nullptr, kSharedDialogArgumentBlock, nullptr);
        return false;
    }
    return true;
}

void WriteBuildingClass(CFile* file, const char* name, int radius)
{
    char radiusText[32];
    sprintf(radiusText, "%d", radius);
    char xml[4096];
    CopyString(xml, "<class id=\"");
    AppendString(xml, name);
    AppendString(xml, "\" cpp_class=\"CVXBuilding\" parent=\"Building\" entity=\"uildings/");
    AppendString(xml, name);
    AppendString(xml, kDirectorySlashSuffix);
    AppendString(xml, name);
    AppendString(xml, ".ent.xml\">\n");
    AppendString(xml, "\n<properties radius=\"");
    AppendString(xml, radiusText);
    AppendString(xml, "\" selection_radius=\"");
    AppendString(xml, radiusText);
    AppendString(xml, "\"/>\n<properties edittree_pos=\"Structures/");
    AppendString(xml, name);
    AppendString(xml, "\"/>\n</class>");
    file->Write(xml, StringLength(xml), nullptr);
}

void CopyImportedFile(const char* destinationDirectory, const char* filename)
{
    char source[2048];
    CopyString(source, "import_temp/");
    AppendString(source, filename);
    if (!g_fileExists(source))
        return;
    char destination[2048];
    CopyString(destination, destinationDirectory);
    AppendString(destination, filename);
    BuildingFileCopy transfer(new FileCopy(destination, source, kImportCopyBufferSize, g_buildingImportCopyBuffer, 0));
    while (transfer.copy->CopyNextChunk())
    {
    }
}

enum
{
    BuildingNameControlId = 0x201,
    ImportStatusControlId = 0x400,
    ShadowStatusControlId = 0x405,
    MessageTextControlId = 0x1002,
    BuildingLayerCount = 5,
    LayerPriorityStep = 100,
    ImportFramesPerSecond = 15,
    MillisecondsPerSecond = 1000,
    ExportCopyBufferSize = 0x40000,
    FinalFrameDurationIndex = 66
};

void CopyBuildingExportFile(const char* destination, const char* source, void* buffer)
{
    FileCopy* copy = new FileCopy(destination, source, ExportCopyBufferSize, buffer, 0);
    while (copy->CopyNextChunk())
    {
    }
    delete copy;
}

enum
{
    kBuildingNameControl = 0x201,
    kBuildingRadiusControl = 0x202,
    kAnimationDurationControl = 0x500,
    kAnimationOptionControl = 0x501,
    kYesDialogResult = 0x1000,
    kCreateScriptFileMode = 0xe,
    kSpatialRowCells = 128,
    kPartialRectangleOverlap = 1,
    kFullRectangleOverlap = 2,
    kAnimationExcludedFrames = 2
};

struct BuildingFileCopyHandle
{
    FileCopy* copy;

    explicit BuildingFileCopyHandle(FileCopy* copy) : copy(copy)
    {
    }

    ~BuildingFileCopyHandle()
    {
        delete copy;
    }
};

void CopyBuildingFile(const char* destination, const char* source, void* buffer)
{
    BuildingFileCopyHandle transfer(new FileCopy(destination, source, kImportCopyBufferSize, buffer, 0));
    while (transfer.copy->CopyNextChunk())
    {
    }
}

bool ValidateBuildingImportText(BuildingImportDialog& dialog, int controlId, char* text)
{
    CUITextW* control = static_cast<CUITextW*>(dialog.FindChildOfClass(controlId, g_cUITextWClassName));
    if (!control)
    {
        return false;
    }

    control->CopyText(text, 0x800);
    if (text[0] && text[0] != '?')
    {
        return true;
    }

    control->SetText("??", 1);
    return false;
}

unsigned int ReadBuildingImportNumber(BuildingImportDialog& dialog, int controlId, char* text)
{
    CUITextW* control = static_cast<CUITextW*>(dialog.FindChildOfClass(controlId, g_cUITextWClassName));
    if (!control)
    {
        return 0;
    }

    control->CopyText(text, 0x400);
    return atoi(text);
}

void CollectBuildingClassInstances(World& world, RectangleArea& area, ClassInstanceCollector& collector)
{
    Rect32 searchBounds;
    area.CopyViewBounds(&searchBounds);
    searchBounds.Intersect(&world.bounds);

    const unsigned int objectMask = collector.objectMask;
    const int firstColumn = searchBounds.left / kSpatialCellSize;
    const int lastColumn = searchBounds.right / kSpatialCellSize;
    const unsigned int firstRow = searchBounds.top / kSpatialCellSize;
    const unsigned int lastRow = searchBounds.bottom / kSpatialCellSize;

    for (unsigned int row = firstRow; row <= lastRow; ++row)
    {
        Rect32 cellBounds(firstColumn * kSpatialCellSize, row * kSpatialCellSize,
            (firstColumn + 1) * kSpatialCellSize, row * kSpatialCellSize + kSpatialCellSize);
        for (int column = firstColumn; column <= lastColumn; ++column)
        {
            SpatialObjectCell& cell = world.cells[row * kSpatialRowCells + column];
            if (cell.objectFlags & objectMask)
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
                        if ((object->dwFlags & objectMask) && !collector.CollectObject(object))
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
}

void BuildingImportDialog::SaveImportState()
{
    g_buildingImportRestorePending = 1;
    if (entity)
        entity->SaveToFile("import_temp/temp.ent.xml");

    CUITextW* sourcePath = static_cast<CUITextW*>(FindChildOfClass(sourcePathControlId, g_cUITextWClassName));
    CUITextW* buildingName = static_cast<CUITextW*>(FindChildOfClass(buildingNameControlId, g_cUITextWClassName));
    CUITextW* tertiaryText = static_cast<CUITextW*>(FindChildOfClass(tertiaryTextControlId, g_cUITextWClassName));
    sourcePath->CopyText(g_buildingImportSourcePath, importTextCapacity);
    buildingName->CopyText(g_buildingImportName, importTextCapacity);
    tertiaryText->CopyText(g_entityImportTertiaryText, importTextCapacity);
    for (int index = 0; index < imageStatusControlCount; ++index)
    {
        CUITextW* status = static_cast<CUITextW*>(
            FindChildOfClass(firstImageStatusControlId + index, g_cUITextWClassName));
        status->CopyText(g_buildingImportImageStatusText[index], importTextCapacity);
    }
}

void BuildingImportDialog::RestoreImportState()
{
    if (!g_buildingImportRestorePending)
        return;

    g_buildingImportRestorePending = 0;
    CUITextW* sourcePath = static_cast<CUITextW*>(FindChildOfClass(sourcePathControlId, g_cUITextWClassName));
    CUITextW* buildingName = static_cast<CUITextW*>(FindChildOfClass(buildingNameControlId, g_cUITextWClassName));
    CUITextW* tertiaryText = static_cast<CUITextW*>(FindChildOfClass(tertiaryTextControlId, g_cUITextWClassName));
    sourcePath->SetText(g_buildingImportSourcePath, 1);
    g_keyboardInput->ProcessEvents();
    buildingName->SetText(g_buildingImportName, 1);
    tertiaryText->SetText(g_entityImportTertiaryText, 1);
    if (LoadEntityResource("import_temp/temp.ent.xml", &entity))
        entity = nullptr;
    g_deleteFile("import_temp/temp.ent.xml");
    EraseStringTableEntry("import_temp/temp.ent.xml");

    for (int index = 0; index < imageStatusControlCount; ++index)
    {
        CUITextW* status = static_cast<CUITextW*>(
            FindChildOfClass(firstImageStatusControlId + index, g_cUITextWClassName));
        status->SetText(g_buildingImportImageStatusText[index], 1);
    }
    for (int index = 0; index < auxiliaryTextControlCount; ++index)
    {
        CUITextW* text = static_cast<CUITextW*>(
            FindChildOfClass(firstAuxiliaryTextControlId + index, g_cUITextWClassName));
        text->SetText(g_entityImportAuxiliaryTexts[index], 1);
    }

    bool empty = entity == nullptr;
    CWindow* action = static_cast<CWindow*>(FindChildOfClass(firstImportActionControlId, g_uiControlClassName));
    if (action)
        action->ModifyFlags(empty ? 0 : importActionFlag, empty ? importActionFlag : 0, 1);
    bool nonempty = entity != nullptr;
    action = static_cast<CWindow*>(FindChildOfClass(secondImportActionControlId, g_uiControlClassName));
    if (action)
        action->ModifyFlags(nonempty ? 0 : importActionFlag, nonempty ? importActionFlag : 0, 1);
    g_keyboardInput->ProcessEvents();
}

BuildingImportDialog::BuildingImportDialog()
    : InterfaceDialog(g_uiRootWindow), entity(nullptr), importImage(nullptr), importSequence(0), exportPending(0)
{
    InterfaceDialog::LoadFromFile("editorini/BuildingImport.ini", nullptr, nullptr, kDefaultDialogLoadArgument);
    InterfaceDialog::Initialize();

    Rect16 dialogBounds;
    CWindow::GetBounds(&dialogBounds);
    Rect16 rootBounds;
    g_uiRootWindow->GetBounds(&rootBounds);
    Point16 center = GetCenter(rootBounds);
    dialogBounds.CenterOnPoint16(&center);
    CUIDialog::SetBounds(&dialogBounds, 1, 1);

    for (int controlId = kFirstActionControl; controlId <= kLastActionControl; ++controlId)
    {
        CWindow* control = static_cast<CWindow*>(FindChildOfClass(controlId, g_uiControlClassName));
        if (control)
            control->ModifyFlags(kActionControlFlag, 0, 1);
    }
    RestoreImportState();
}

void BuildingImportDialog::AddImageResource(
    CImage* image, const char* name, int variations, int frames, int alternate, int unused)
{
    if (!entity)
        return;

    if (entity->variationCount == -1)
        entity->variationCount = variations;
    int index = entity->highestImageIndex;
    entity->images[index] = static_cast<CVXImage*>(image);
    EntityImageInfo& info = entity->imageInfo[index];
    CopyString(info.filename, name);
    AppendString(info.filename, ".rle");
    info.columns = variations;
    info.rows = frames;
    info.drawMode = alternate ? alternateImageDrawMode : regularImageDrawMode;
    info.remapMode = 0;
    ++entity->highestImageIndex;
}

CVXRLEImage* BuildingImportDialog::ImportShadowImages(
    const char* name, int statusControlId, int* variations, int* frames, CBitmap** sequenceOut)
{
    CUITextW* status = static_cast<CUITextW*>(FindChildOfClass(statusControlId, g_cUITextWClassName));
    *frames = 0;
    *variations = 0;
    status->SetText("Processing...", 1);
    g_keyboardInput->ProcessEvents();

    char path[ImportPathCapacity];
    CUITextW* pathControl = static_cast<CUITextW*>(FindChildOfClass(ImportPathControlId, g_cUITextWClassName));
    pathControl->CopyText(path, sizeof(path));
    AppendString(path, "shadow/state1x0000.bmp");
    if (!g_fileExists(path))
    {
        status->SetText("Cannot create the image", 1);
        return nullptr;
    }

    CVXRLEImage* image = new CVXRLEImage;
    pathControl->CopyText(path, sizeof(path));
    AppendString(path, "shadow/");
    char sequenceDetails[SequenceDetailsCapacity];
    sequenceDetails[0] = '\0';
    CBitmap* sequence = LoadTiledBitmap(variations, frames, path, sequenceDetails);
    if (!sequence)
        return RejectImage(image, status, "Cannot load state sequence");

    ReplaceColorsExcept24(sequence, ShadowReplacementColor, TransparentMaskColor);
    SaveBitmapToFile("import_temp//shadow.bmp", sequence, -1);
    if (image->EncodeBitmapCells(sequence, *variations, *frames))
    {
        status->SetText("Cannot create the image", 1);
        delete sequence;
        delete image;
        return nullptr;
    }

    *frames = 1;
    *variations = 1;
    status->SetText("OK, shadow images found", 1);
    delete sequence;

    // The first copy was recolored for encoding; the caller gets the sequence as it is on disk.
    sequenceDetails[0] = '\0';
    *sequenceOut = LoadTiledBitmap(variations, frames, path, sequenceDetails);
    return FinishImport(image, name, status, *variations, *frames);
}

CVXRLEImage* BuildingImportDialog::ImportLayerImages(
    const char* name, int statusControlId, int* variations, int* frames, CBitmap* mask)
{
    CUITextW* status = static_cast<CUITextW*>(FindChildOfClass(statusControlId, g_cUITextWClassName));
    *frames = 0;
    *variations = 0;
    status->SetText("Processing...", 1);
    g_keyboardInput->ProcessEvents();

    char directory[ImportPathCapacity];
    CUITextW* pathControl = static_cast<CUITextW*>(FindChildOfClass(ImportPathControlId, g_cUITextWClassName));
    pathControl->CopyText(directory, sizeof(directory));
    AppendString(directory, kDirectorySlashSuffix);
    AppendString(directory, name);
    AppendString(directory, kDirectorySlashSuffix);

    char filename[ImportPathCapacity];
    CVXRLEImage* image = nullptr;
    if (FindLayerFile(filename, directory, "state.bmp"))
    {
        if (LoadSingleImage(filename, &image))
            return RejectImage(image, status, "Cannot create the image");

        *frames = 1;
        *variations = 1;
        status->SetText("OK, single image found", 1);
    }
    else if (FindLayerFile(filename, directory, "state1x0000.bmp"))
    {
        if (!ImportImageSequence(directory, status, variations, frames, &image))
            return nullptr;
    }
    else if (FindLayerFile(filename, directory, "red/state1x0001.bmp"))
    {
        if (!ImportColorVariants(directory, mask, status, variations, frames, &image))
            return nullptr;
    }

    if (!image)
    {
        status->SetText("Cannot load images for this layer", 1);
        return nullptr;
    }
    return FinishImport(image, name, status, *variations, *frames);
}

int BuildingImportDialog::HandleEvent(void* event)
{
    const WindowEvent& notification = *static_cast<const WindowEvent*>(event);

    if (notification.notificationCode == kDialogCommandNotification)
    {
        switch (notification.firstParameter)
        {
        case kProcessButton:
            ProcessBuilding(*this);
            return 0;
        case kImportButton:
            ImportProcessedBuilding(*this);
            return 0;
        case kExportButton:
            ExportImportedBuilding(*this);
            return 0;
        }
    }
    else if (notification.notificationCode == kTextChangedNotification)
    {
        unsigned int senderId = notification.source ? notification.source->GetId() : 0;
        if (senderId == kDirectoryText)
        {
            DiscardEntity(*this);
            if (FindText(*this, kDirectoryText)->textLength > 0)
            {
                EnableControl(*this, kProcessButton, true);
            }
        }
        else if (entity)
        {
            EnableControl(*this, kImportButton, true);
            EnableControl(*this, kExportButton, false);
        }

        bool timingEdited = senderId >= kAnimationDurationText && senderId <= kSequenceRateText;
        if (timingEdited && !SynchronizeTimingTexts(*this, senderId))
        {
            return 0;
        }
    }
    else if (notification.notificationCode == kDialogRefreshNotification)
    {
        DiscardEntity(*this);
        CUITextW* directoryText = FindText(*this, kDirectoryText);
        if (importImage && directoryText->textLength > 0)
        {
            EnableControl(*this, kProcessButton, true);
        }
    }

    return InterfaceDialog::HandleEvent(event);
}

// Compiler gap: not proven equal to the original (different: 207 of 211 trials agree. First difference: memory at 0x10004a44: original leaves 0x100100ff, rebuilt leaves 0x10012600). The game runs the original machine code for this function.
int BuildingImportDialog::BuildTemporaryEntity()
{
    ResetImportControls();

    CUITextW* pathControl = static_cast<CUITextW*>(FindChildOfClass(kImportPathControl, g_cUITextWClassName));
    char path[2048];
    if (pathControl->CopyText(path, sizeof(path)))
    {
        pathControl->SetText("Path too long", 1);
        return 0;
    }
    if (!CountUtf8Characters(reinterpret_cast<const unsigned char*>(path)))
    {
        pathControl->SetText("Please, specify a valid path", 1);
        return 0;
    }

    Point32 center;
    center = FindImportCenter(path);
    centerX = center.x;
    centerY = center.y;
    if (!centerX && !centerY)
    {
        CUITextW* status = static_cast<CUITextW*>(FindChildOfClass(kImportStatusControl, g_cUITextWClassName));
        status->SetText("center.tga not found", 1);
        return 0;
    }

    if (entity)
    {
        entity->GetMapResource()->ReleaseResources();
        delete entity;
        entity = nullptr;
    }
    entity = CreateTemporaryEntity();

    CUITextW* status = static_cast<CUITextW*>(FindChildOfClass(kImportStatusControl, g_cUITextWClassName));
    const char* error = g_createDirectory(kEmptyTextLiteral, "import_temp/");
    if (error && error != g_errorAlreadyExists)
    {
        status->SetText("Cannot create the temp folder (import_temp/)", 1);
        return 0;
    }

    entity->layerCount = 0;
    int variations = 0;
    int frames = 0;
    CBitmap* mask = nullptr;
    CVXRLEImage* shadow = ImportShadowImages("shadow", kShadowStatusControl, &variations, &frames, &mask);
    if (shadow)
    {
        AddImageResource(shadow, "shadow", variations, frames, 0, 1);
        AppendLayer(*entity, "shadow", centerX, centerY, 0);
    }

    for (int layerNumber = 1; layerNumber <= kImportLayerCount; ++layerNumber)
    {
        char layerName[8] = {'l', 'a', 'y', 'e', 'r', static_cast<char>('0' + layerNumber)};
        CVXRLEImage* image =
            ImportLayerImages(layerName, kFirstLayerStatusControl + layerNumber - 1, &variations, &frames, mask);
        if (!image)
            continue;

        AddImageResource(image, layerName, variations, frames, 0, 1);
        int previousPriority = entity->layers[entity->layerCount - 1].hitPriority;
        AppendLayer(*entity, layerName, centerX, centerY, previousPriority + kLayerPriorityStep);
    }

    CopyString(entity->passFilename, kEmptyTextLiteral);
    ResetStates(*entity);
    return 1;
}

void CopyBuildingImportFileToTemp(const char* sourceDirectory, const char* filename)
{
    CopyImportFileWithBuffer(sourceDirectory, filename, g_buildingImportCopyBuffer);
}

// Compiler gap: not proven equal to the original (different: 179 of 180 trials agree. First difference: call #10: the local passed by address starts with a stack address in the original, 0x0 in the rebuilt). The game runs the original machine code for this function.
int BuildingImportDialog::ImportBuilding()
{
    if (!entity)
        return 0;

    char fieldText[2048];
    CUITextW* control = static_cast<CUITextW*>(FindChildOfClass(kImportNameControl, g_cUITextWClassName));
    if (!control || !ReadRequiredField(control, fieldText, sizeof(fieldText)))
        return 0;
    control = static_cast<CUITextW*>(FindChildOfClass(kImportRadiusControl, g_cUITextWClassName));
    if (!control || !ReadRequiredField(control, fieldText, sizeof(fieldText)))
        return 0;

    stl::string importedName;
    char path[1024];
    control = static_cast<CUITextW*>(FindChildOfClass(kImportNameControl, g_cUITextWClassName));
    control->CopyText(path, sizeof(path));
    importedName = path;
    CopyString(entity->name, path);

    if (g_objectClassRegistry->HasClass(path))
    {
        if (RunModalTextDialog(g_keyboardInput, "editorini/YesNoMsgBox.ini",
                "A unit with this name already exists, are you sure you want to overwrite it?",
                kMessageTextControl, nullptr, kSharedDialogArgumentBlock, nullptr) != kConfirmButton)
            return 0;
        CVXToolWnd::RefreshSelectedToolInterface();
        DestroyInstancesOfClass(path);
    }

    CopyString(path, "import_temp/");
    AppendString(path, entity->name);
    AppendString(path, ".ent.xml");
    entity->SaveToFile(path);

    CopyString(path, "data/classes/");
    AppendString(path, entity->name);
    AppendString(path, ".sc.xml");
    CFile* classFile;
    if (!CreateClassFile(path, classFile))
        return 0;

    int radius = 0;
    control = static_cast<CUITextW*>(FindChildOfClass(kImportRadiusControl, g_cUITextWClassName));
    if (control)
    {
        control->CopyText(fieldText, kRadiusTextCapacity);
        radius = atoi(fieldText);
    }
    WriteBuildingClass(classFile, entity->name, radius);
    delete classFile;

    g_createDirectory(kEmptyTextLiteral, "Buildings");
    g_createDirectory("Buildings/", entity->name);

    char buildingDirectory[2048];
    CopyString(buildingDirectory, "Buildings/");
    AppendString(buildingDirectory, entity->name);
    AppendString(buildingDirectory, kDirectorySlashSuffix);
    char entityPath[2048];
    CopyString(entityPath, buildingDirectory);
    AppendString(entityPath, entity->name);
    AppendString(entityPath, ".ent.xml");
    EraseStringTableEntry(entityPath);
    g_objectClassRegistry->LoadClassAndResolveNamedInheritance(path, importedName.c_str());
    DestroyExplorerWindow();
    InitializeEditorTools();

    char entityFilename[2048];
    CopyString(entityFilename, entity->name);
    AppendString(entityFilename, ".ent.xml");
    CopyImportedFile(buildingDirectory, entityFilename);
    CopyImportedFile(buildingDirectory, "layer1.rle");
    CopyBuildingImportFileToTemp(buildingDirectory, "layer2.rle");
    CopyBuildingImportFileToTemp(buildingDirectory, "layer3.rle");
    CopyBuildingImportFileToTemp(buildingDirectory, "layer4.rle");
    CopyBuildingImportFileToTemp(buildingDirectory, "layer5.rle");
    CopyBuildingImportFileToTemp(buildingDirectory, "shadow.rle");
    exportPending = 1;
    return 1;
}

int BuildingImportDialog::ExportBuilding()
{
    if (!exportPending)
    {
        return 0;
    }

    exportPending = 0;
    if (!entity)
    {
        return 0;
    }

    if (!DirectoryExists("//gamedev/rtc1/incoming/"))
    {
        RunModalTextDialog(g_keyboardInput, "editorini/OkMsgBox.ini",
            "//gamedev/rtc1/incoming/ does not exist", MessageTextControlId, nullptr,
            kSharedDialogArgumentBlock, nullptr);
        return 0;
    }

    char text[0x400];
    CUITextW* nameControl = static_cast<CUITextW*>(FindChildOfClass(BuildingNameControlId, g_cUITextWClassName));
    nameControl->CopyText(text, sizeof(text));
    CopyString(entity->name, text);

    g_createDirectory("//gamedev/rtc1/incoming/", "buildings");
    g_createDirectory("//gamedev/rtc1/incoming/buildings", entity->name);

    char destination[0x800];
    char source[0x800];
    char buffer[ExportCopyBufferSize];
    CopyString(destination, "//gamedev/rtc1/incoming/buildings/");
    AppendString(destination, entity->name);
    AppendString(destination, kDirectorySlashSuffix);
    AppendString(destination, entity->name);
    AppendString(destination, ".sc.xml");
    CopyString(source, "data/classes/");
    AppendString(source, entity->name);
    AppendString(source, ".sc.xml");
    CopyBuildingExportFile(destination, source, buffer);

    CopyString(destination, "//gamedev/rtc1/incoming/buildings/");
    AppendString(destination, entity->name);
    AppendString(destination, kDirectorySlashSuffix);
    AppendString(destination, entity->name);
    AppendString(destination, ".ent.xml");
    CopyString(source, "import_temp/");
    AppendString(source, entity->name);
    AppendString(source, ".ent.xml");
    CopyBuildingExportFile(destination, source, buffer);

    for (int layer = 1; layer <= BuildingLayerCount; ++layer)
    {
        char layerName[16];
        sprintf(layerName, "layer%d.rle", layer);
        CopyString(source, "import_temp/");
        AppendString(source, layerName);
        if (!g_fileExists(source))
        {
            continue;
        }

        CopyString(destination, "//gamedev/rtc1/incoming/buildings/");
        AppendString(destination, entity->name);
        AppendString(destination, kDirectorySlashSuffix);
        AppendString(destination, layerName);
        CopyBuildingExportFile(destination, source, buffer);
    }

    CopyString(source, "import_temp/");
    AppendString(source, "shadow.rle");
    if (g_fileExists(source))
    {
        CopyString(destination, "//gamedev/rtc1/incoming/buildings/");
        AppendString(destination, entity->name);
        AppendString(destination, "/shadow.rle");
        CopyBuildingExportFile(destination, source, buffer);
    }
    return 1;
}

// Compiler gap: not proven equal to the original (different: 252 of 269 trials agree. First difference: memory at 0x50: original leaves 0x74ff676e, rebuilt leaves 0x0000676e). The game runs the original machine code for this function.
int BuildingImportDialog::ImportBuildingImages()
{
    ResetImportControls();

    CUITextW* pathControl = static_cast<CUITextW*>(FindChildOfClass(ImportPathControlId, g_cUITextWClassName));
    char path[ImportPathCapacity];
    int variations = 0;
    int frames = 0;
    CBitmap* shadowSequence = nullptr;
    if (pathControl->CopyText(path, sizeof(path)))
    {
        pathControl->SetText("Path too long", 1);
        return 0;
    }
    if (!CountUtf8Characters(reinterpret_cast<const unsigned char*>(path)))
    {
        pathControl->SetText("Please, specify a valid path", 1);
        return 0;
    }

    Point32 center;
    center = FindImportCenter(path);
    centerX = center.x;
    centerY = center.y;
    if (center.x == 0 && center.y == 0)
    {
        CUITextW* status = static_cast<CUITextW*>(FindChildOfClass(ImportStatusControlId, g_cUITextWClassName));
        status->SetText("center.bmp not found", 1);
        return 0;
    }

    if (entity)
    {
        entity->GetMapResource()->ReleaseResources();
        delete entity;
        entity = nullptr;
    }
    MapResourceData* mapResource = new MapResourceData;
    entity = reinterpret_cast<EntityResource*>(mapResource);
    CopyString(entity->name, "temp_entity");
    CopyString(entity->type, "vx/building");
    entity->variationCount = -1;
    entity->passFile = nullptr;
    entity->highestImageIndex = 0;
    entity->pointCount = 0;
    entity->stateCount = 1;

    CUITextW* status = static_cast<CUITextW*>(FindChildOfClass(ImportStatusControlId, g_cUITextWClassName));
    const char* error = g_createDirectory(kEmptyTextLiteral, "import_temp/");
    if (error && error != g_errorAlreadyExists)
    {
        status->SetText("Cannot create the temp folder (import_temp/)", 1);
        return 0;
    }

    entity->layerCount = 0;
    CVXRLEImage* shadow = ImportShadowImage("shadow", ShadowStatusControlId, &variations, &frames, &shadowSequence);
    if (shadow)
    {
        AddImageResource(shadow, "shadow", variations, frames, 0, 1);
        EntityLayer& layer = entity->layers[entity->layerCount];
        CopyString(layer.name, "shadow");
        layer.imageIndex = entity->layerCount;
        layer.hitPriority = 0;
        layer.offsetX = -centerX;
        layer.offsetY = -centerY;
        layer.sortOffsetX = 0;
        layer.sortOffsetY = 0;
        ++entity->layerCount;
    }

    for (int layerNumber = 1; layerNumber <= BuildingLayerCount; ++layerNumber)
    {
        char layerName[8] = "layer0";
        layerName[5] = static_cast<char>(layerName[5] + layerNumber);
        const int statusControlId = ImportStatusControlId + layerNumber - 1;
        CVXRLEImage* image =
            ImportLayerImage(layerName, statusControlId, &variations, &frames, shadowSequence);
        if (!image)
        {
            continue;
        }
        AddImageResource(image, layerName, variations, frames, 0, 1);
        EntityLayer& layer = entity->layers[entity->layerCount];
        CopyString(layer.name, layerName);
        layer.imageIndex = entity->layerCount;
        layer.hitPriority = entity->layers[entity->layerCount - 1].hitPriority + LayerPriorityStep;
        layer.offsetX = -centerX;
        layer.offsetY = -centerY;
        layer.sortOffsetX = 0;
        layer.sortOffsetY = 0;
        ++entity->layerCount;
    }

    CopyString(entity->passFilename, kEmptyTextLiteral);
    entity->stateCount = 1;
    entity->states[0].imageIndex = -1;
    entity->states[0].imageRow = -1;
    entity->states[0].offsetX = 0;
    entity->states[0].offsetY = 0;
    CopyString(entity->states[0].name, "idle");

    if (entity->imageInfo[0].rows > 1)
    {
        AnimationConfig* animation = new AnimationConfig;
        CopyString(animation->name, "the_anim");
        animation->firstFrame = 0;
        animation->lastFrame = 0;
        animation->maxFrameIndex = entity->imageInfo[0].rows + 2;
        animation->totalDuration = entity->imageInfo[0].rows * MillisecondsPerSecond / ImportFramesPerSecond;
        animation->durationOverride = 0;
        for (int layerIndex = 0; layerIndex < entity->layerCount; ++layerIndex)
        {
            animation->layerImageReplacements[layerIndex] = layerIndex;
            animation->layerOffsets[layerIndex].x = -centerX;
            animation->layerOffsets[layerIndex].y = -centerY;
        }
        animation->pathMovementTiming = 0;
        entity->animationCount = 1;
        entity->animations[0] = animation;
    }
    return 1;
}

int BuildingImportDialog::SaveImportedBuilding()
{
    char name[0x400];
    char text[0x800];
    char sourcePath[0x800];
    char entityPath[0x800];
    char directory[0x800];
    char xml[0x1000];
    char entityFilename[0x800];
    char radiusText[0x20];

    if (!entity)
    {
        return 0;
    }
    if (!ValidateBuildingImportText(*this, kBuildingNameControl, text) ||
        !ValidateBuildingImportText(*this, kBuildingRadiusControl, text))
    {
        return 0;
    }

    stl::string savedName;
    CUITextW* control = static_cast<CUITextW*>(FindChildOfClass(kBuildingNameControl, g_cUITextWClassName));
    control->CopyText(name, sizeof(name));
    savedName = name;
    CopyString(entity->name, name);

    if (g_objectClassRegistry->HasClass(name))
    {
        const int answer = RunModalTextDialog(g_keyboardInput, "editorini/YesNoMsgBox.ini",
            "A unit with this name already exists, are you sure you want to overwrite it?",
            kMessageTextControl, nullptr, kSharedDialogArgumentBlock, nullptr);
        if (answer != kYesDialogResult)
        {
            return 0;
        }

        CVXToolWnd::RefreshSelectedToolInterface();
        CVXSCRegistry* registry = g_objectClassRegistry;
        const auto found = registry->classes.find(stl::string(name));
        ScriptClassDefinition* oldDefinition = found == registry->classes.end() ? nullptr : found->second;
        ScriptObjectList objects;
        ClassInstanceCollector collector;
        collector.objectMask = ~0u;
        collector.classDefinition = oldDefinition;
        collector.results = &objects;
        {
            RectangleArea area(g_world->bounds);
            World* world = g_world;
            CollectBuildingClassInstances(*world, area, collector);
        }

        for (unsigned short identifier : objects.objectIds)
        {
            CVXMapObj* object = static_cast<CVXMapObj*>(ResolveHandle(identifier));
            if (!object)
            {
                continue;
            }

            CVXScriptObj* scriptObject = static_cast<CVXScriptObj*>(object->CastTo(g_scriptObjClassName));
            if (scriptObject)
            {
                scriptObject->Destroy();
            }
            else
            {
                delete object;
            }
        }
    }

    if (entity->animationCount)
    {
        if (!ValidateBuildingImportText(*this, kAnimationDurationControl, text) ||
            !ValidateBuildingImportText(*this, kAnimationOptionControl, text))
        {
            return 0;
        }

        const unsigned int totalDuration = ReadBuildingImportNumber(*this, kAnimationDurationControl, sourcePath);
        AnimationConfig* animation = entity->animations[0];
        if (animation)
        {
            const int frameCount = animation->maxFrameIndex - kAnimationExcludedFrames;
            animation->frameDurations[0] = 0;
            if (frameCount >= 1)
            {
                const unsigned int duration = totalDuration / static_cast<unsigned int>(frameCount);
                for (int frame = 0; frame < frameCount; ++frame)
                {
                    animation->frameDurations[frame + 1] = duration;
                }
            }
            animation->frameDurations[frameCount + 1] = 0;
        }
    }

    CopyString(name, "import_temp/");
    AppendString(name, entity->name);
    AppendString(name, ".ent.xml");
    entity->SaveToFile(name);
    CopyString(name, "data/classes/");
    AppendString(name, entity->name);
    AppendString(name, ".sc.xml");
    const char* fileError;
    CFile* file = g_openFile(name, kCreateScriptFileMode, &fileError);
    if (fileError)
    {
        RunModalTextDialog(g_keyboardInput, "editorini/OkMsgBox.ini", "Cannot create a script class file.",
            kMessageTextControl, nullptr, kSharedDialogArgumentBlock, nullptr);
        return 0;
    }

    const unsigned int radius = ReadBuildingImportNumber(*this, kBuildingRadiusControl, sourcePath);
    sprintf(radiusText, "%d", radius);
    CopyString(xml, "<class id=\"");
    AppendString(xml, entity->name);
    AppendString(xml, "\" cpp_class=\"CVXDecor\" parent=\"Object\" entity=\"MapObjects/");
    AppendString(xml, entity->name);
    AppendString(xml, kDirectorySlashSuffix);
    AppendString(xml, entity->name);
    AppendString(xml, ".ent.xml\">\n");
    AppendString(xml, "\n<properties radius=\"");
    AppendString(xml, radiusText);
    AppendString(xml, "\" selection_radius=\"");
    AppendString(xml, radiusText);
    AppendString(xml, "\"/>\n<properties edittree_pos=\"Structures/Decors/");
    AppendString(xml, entity->name);
    AppendString(xml, "\"/>\n</class>");

    const int xmlLength = StringLength(xml);
    file->Write(xml, xmlLength, nullptr);
    delete file;
    g_createDirectory(kEmptyTextLiteral, "MapObjects");
    g_createDirectory("MapObjects/", entity->name);
    CopyString(entityPath, "MapObjects/");
    AppendString(entityPath, entity->name);
    AppendString(entityPath, kDirectorySlashSuffix);
    CopyString(directory, entityPath);
    AppendString(entityPath, entity->name);
    AppendString(entityPath, ".ent.xml");
    EraseStringTableEntry(entityPath);
    g_objectClassRegistry->LoadClassAndResolveNamedInheritance(
        name, savedName.c_str());
    DestroyExplorerWindow();
    InitializeEditorTools();
    CopyString(entityFilename, entity->name);
    AppendString(entityFilename, ".ent.xml");
    CopyString(sourcePath, "import_temp/");
    AppendString(sourcePath, entityFilename);
    if (g_fileExists(sourcePath))
    {
        CopyString(text, directory);
        AppendString(text, entityFilename);
        CopyBuildingFile(text, sourcePath, g_secondaryImportCopyBuffer);
    }

    CopyString(sourcePath, "import_temp/");
    AppendString(sourcePath, "layer1.rle");
    if (g_fileExists(sourcePath))
    {
        CopyString(text, directory);
        AppendString(text, "layer1.rle");
        CopyBuildingFile(text, sourcePath, g_secondaryImportCopyBuffer);
    }

    CopyFileToImportTemp(directory, "layer2.rle");
    CopyFileToImportTemp(directory, "layer3.rle");
    CopyFileToImportTemp(directory, "layer4.rle");
    CopyFileToImportTemp(directory, "layer5.rle");
    CopyFileToImportTemp(directory, "shadow.rle");
    exportPending = 1;
    return 1;
}

void CopyFileToImportTemp(const char* sourceDirectory, const char* filename)
{
    CopyImportFileWithBuffer(sourceDirectory, filename, g_secondaryImportCopyBuffer);
}

int BuildingImportDialog::SynchronizeBuildingFilesWithIncomingDirectory()
{
    char layerName[16];
    char destination[0x800];
    char source[0x800];
    char text[0x400];
    char buffer[kImportCopyBufferSize];

    if (!exportPending)
    {
        return 0;
    }

    exportPending = 0;
    if (!entity)
    {
        return 0;
    }

    if (!DirectoryExists("//gamedev/rtc1/incoming/"))
    {
        RunModalTextDialog(g_keyboardInput, "editorini/OkMsgBox.ini",
            "//gamedev/rtc1/incoming/ does not exist",
            kMessageTextControl, nullptr, kSharedDialogArgumentBlock, nullptr);
        return 0;
    }

    CUITextW* control = static_cast<CUITextW*>(FindChildOfClass(kBuildingNameControl, g_cUITextWClassName));
    control->CopyText(text, sizeof(text));
    CopyString(entity->name, text);
    g_createDirectory("//gamedev/rtc1/incoming/", "buildings");
    g_createDirectory("//gamedev/rtc1/incoming/buildings", entity->name);

    CopyString(destination, "//gamedev/rtc1/incoming/buildings/");
    AppendString(destination, entity->name);
    AppendString(destination, kDirectorySlashSuffix);
    AppendString(destination, entity->name);
    AppendString(destination, ".sc.xml");
    CopyString(source, "data/classes/");
    AppendString(source, entity->name);
    AppendString(source, ".sc.xml");
    CopyBuildingFile(destination, source, buffer);

    CopyString(destination, "//gamedev/rtc1/incoming/buildings/");
    AppendString(destination, entity->name);
    AppendString(destination, kDirectorySlashSuffix);
    AppendString(destination, entity->name);
    AppendString(destination, ".ent.xml");
    CopyString(source, "import_temp/");
    AppendString(source, entity->name);
    AppendString(source, ".ent.xml");
    CopyBuildingFile(destination, source, buffer);

    for (int layer = 1; layer <= 5; ++layer)
    {
        sprintf(layerName, "layer%d.rle", layer);
        CopyString(source, "import_temp/");
        AppendString(source, layerName);
        if (g_fileExists(source))
        {
            CopyString(destination, "//gamedev/rtc1/incoming/buildings/");
            AppendString(destination, entity->name);
            AppendString(destination, kDirectorySlashSuffix);
            AppendString(destination, layerName);
            CopyBuildingFile(destination, source, buffer);
        }
    }

    CopyString(source, "import_temp/");
    AppendString(source, "shadow.rle");
    if (g_fileExists(source))
    {
        CopyString(destination, "//gamedev/rtc1/incoming/buildings/");
        AppendString(destination, entity->name);
        AppendString(destination, "/shadow.rle");
        CopyBuildingFile(destination, source, buffer);
    }

    return 1;
}
