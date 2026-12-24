// Reads what all controls of a dialog have in common from its .ini file: how it stretches, its help text and numbers.
#include "ui/ControlDefinitionLoader.h"

#include "base/Object.h"
#include "platform/CRuntime.h"
#include "resource/TemplatePropertyReader.h"
#include "ui/Control.h"
#include "ui/Window.h"
#include "world/MapResourceData.h"

namespace
{
const int PropertyTextCapacity = 512;
const unsigned int InvertedWindowStyle = 2;
const int OriginalBarWidth = 1600;                  // backgrounds of the bars were made this wide, for the widest screen of the time

bool IsBlank(char c)
{
    return c == ' ' || c == '\t';
}

bool IsSeparator(char c)
{
    return c == ',' || c == ';';
}

// "HAlign" or "VAlign": three weights, for the part before the control, the control itself and the part after it.
void ReadAlignment(TemplatePropertyReader* reader, const char* key, short* before, short* size, short* after)
{
    char value[PropertyTextCapacity];
    char token[PropertyTextCapacity];
    short parsed;
    if (reader->ReadString(key, value, PropertyTextCapacity))
        return;
    short* weights[3] = {before, size, after};
    char* remaining = value;
    for (int component = 0; component != 3; ++component) {
        const char* text;
        if (component != 2) {
            char* out = token;
            if (remaining) {
                while (IsBlank(*remaining))
                    ++remaining;
                while (!IsSeparator(*remaining) && *remaining)
                    *out++ = *remaining++;
                if (IsSeparator(*remaining))
                    ++remaining;
                while (IsBlank(*remaining))
                    ++remaining;
            }
            *out = 0;
            text = token;
        } else {
            text = remaining;
        }
        if (text && (sscanf(text, "0x%hx", &parsed) > 0 || sscanf(text, "%hd", &parsed) > 0))
            *weights[component] = parsed;
    }
    if (int(*before) + int(*size) + int(*after) == 0)
        *before = short(*before + 1);
}
}

// Reads what all controls of a dialog have in common from its .ini file: how it stretches, its help text and numbers.
const char* LoadControlProperties(CWindow** control, CWindow* parent, TemplatePropertyReader* reader)
{
    if (!*control)
        *control = new CUIControl(parent, nullptr, InvertedWindowStyle, 0, 0, nullptr);
    const char* error = LoadWindowProperties(control, parent, reader);
    if (error)
        return error;
    CWindow* window = *control;
    CUIControl* target = window
        ? static_cast<CUIControl*>(static_cast<CObject*>(window)->CastTo(g_uiControlClassName))
        : nullptr;

    target->cleanupCallback = reader->handler->cleanup;
    char text[PropertyTextCapacity];
    reader->ReadString("Break", text, PropertyTextCapacity);
    ReadAlignment(reader, "HAlign", &target->leftResizeWeight, &target->widthResizeWeight, &target->rightResizeWeight);
    ReadAlignment(reader, "VAlign", &target->topResizeWeight, &target->heightResizeWeight, &target->bottomResizeWeight);

    // Let the bars' backgrounds grow with the bar.
    if (target->bounds[0] == 0 && target->bounds[2] == OriginalBarWidth - 1) {
        target->leftResizeWeight = target->rightResizeWeight = 0;
        target->widthResizeWeight = 1;
    }

    char helpText[PropertyTextCapacity];
    if (!reader->ReadString("HelpText", helpText, PropertyTextCapacity))
        target->SetText(helpText);
    ReadUnsignedLongProperty(reader, "Id", &target->controlId);
    ReadPropertyId(reader, "TargetId", &target->targetId);
    ReadUnsignedLongProperty(reader, "UserData", &target->userData);
    return nullptr;
}
