#pragma once
#include "base/Geometry.h"
#include "ui/Dialog.h"
#include "world/EntityResource.h"

class EntityResource;
class Point32;

#pragma pack(push, 2)
class DecorImportDialog : public InterfaceDialog
{
public:
    virtual ~DecorImportDialog();
    virtual int HandleEvent(void* event);
    void SaveSession();
    void RestoreSession();
    DecorImportDialog();

    EntityResource* entityResource;
    Point32 imageCenter;
    unsigned int selectedImportKind;
    Point32 importCenter;
};
#pragma pack(pop)

Point32 __stdcall FindImportCenter(const char* directory);

extern char g_savedDecorImportDirectory[2048];
extern char g_savedDecorImportName[2048];
extern char g_savedDecorImportText[2048];
extern char g_savedDecorImportLayerTexts[6][2048];
extern char g_secondaryImportAuxiliaryTexts[2][2048];
extern int g_decorImportSessionSaved;
