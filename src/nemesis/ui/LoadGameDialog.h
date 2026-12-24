#pragma once
#include "stl/string.h"
#include "ui/GameFileDialog.h"

class CVXUIMainMenu;
class LoadGameDialog;

#pragma pack(push, 2)
class LoadGameDialog : public GameFileDialog
{
public:
    virtual ~LoadGameDialog();
    virtual int HandleEvent(void* event);
    virtual int InvokeDialogActionAndReturnZero();
    virtual const char* LoadSelectedFile();
    LoadGameDialog(stl::string directory, int category, int mode);
};
#pragma pack(pop)

void StoreMenuDialogArgument(LoadGameDialog* dialog);
void Quickload();
const char* ShowLoadGameDialog(int category, unsigned int mode);

extern CVXUIMainMenu* g_menuButtonLookupOwner;
extern LoadGameDialog* g_loadGameDialog;
