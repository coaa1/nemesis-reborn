#pragma once
#include "stl/string.h"
#include "stl/vector.h"
#include "ui/Dialog.h"



#pragma pack(push, 2)
class EditorRandomMapDialog : public InterfaceDialog
{
public:
    virtual ~EditorRandomMapDialog();
    virtual int HandleEvent(void* event);
    virtual int Initialize();
    EditorRandomMapDialog();
    void InitializeControls();

    stl::vector<stl::string> strings;
    bool optionsInitialized;
    unsigned char alignment;   // alignment byte of the original's 2-byte packing
};
#pragma pack(pop)

extern char g_randomMapPlayerOptionLabels[][64];
