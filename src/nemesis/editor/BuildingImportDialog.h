#pragma once
#include "graphics/Bitmap.h"
#include "graphics/Image.h"
#include "graphics/VXImage.h"
#include "ui/Dialog.h"
#include "world/EntityResource.h"

class CBitmap;
class CImage;
class CVXRLEImage;
class EntityResource;

#pragma pack(push, 2)
class BuildingImportDialog : public InterfaceDialog
{
public:
    virtual ~BuildingImportDialog();
    virtual int HandleEvent(void* event);
    void SaveImportState();
    void RestoreImportState();
    BuildingImportDialog();
    void AddImageResource(CImage* image, const char* name, int variations, int frames, int alternate, int unused);
    CVXRLEImage* ImportShadowImages(const char* name, int statusControlId, int* variations, int* frames, CBitmap** sequenceOut);
    CVXRLEImage* ImportLayerImages(const char* name, int statusControlId, int* variations, int* frames, CBitmap* mask);
    int BuildTemporaryEntity();
    int ImportBuilding();
    int ExportBuilding();
    int ImportBuildingImages();
    int SaveImportedBuilding();
    int SynchronizeBuildingFilesWithIncomingDirectory();

    EntityResource* entity;
    int centerX;
    int centerY;
    CVXRLEImage* importImage;
    unsigned int importSequence;
    int exportPending;
};
#pragma pack(pop)

void CopyBuildingImportFileToTemp(const char* sourceDirectory, const char* filename);
void CopyFileToImportTemp(const char* sourceDirectory, const char* filename);

extern const char* (__cdecl *g_createDirectory)(const char*, const char*);
extern int (__cdecl *g_fileExists)(const char*);
extern const char* g_cUITextWClassName;
extern char g_buildingImportSourcePath[2048];
extern char g_buildingImportName[2048];
extern char g_entityImportTertiaryText[2048];
extern char g_buildingImportImageStatusText[6][2048];
extern char g_entityImportAuxiliaryTexts[4][2048];
extern unsigned char g_buildingImportCopyBuffer[262144];
extern int g_buildingImportRestorePending;
extern unsigned char g_secondaryImportCopyBuffer[262144];
