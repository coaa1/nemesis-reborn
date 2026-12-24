#pragma once
#include "ui/Dialog.h"
#include "ui/List.h"
#include "ui/Window.h"

class CUISList;
class CWindow;

#pragma pack(push, 2)
class ChooseDialog : public InterfaceDialog
{
public:
    virtual ~ChooseDialog();
    virtual int HandleEvent(void* event);
    ChooseDialog(CWindow* parent, const char* firstText, const char* secondText);
    int Initialize(const char* title, const char* text);

    CUISList* choiceList;
    const char* selectedText;
};
#pragma pack(pop)

extern const unsigned char kDefaultDialogLoadArgument[];
