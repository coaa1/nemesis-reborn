#include "resource/XmlParser.h"

#include "base/Object.h"
#include "base/PtrPool.h"
#include "base/TextParsing.h"
#include "engine/ScriptCompiler.h"
#include "engine/ScriptRegistry.h"
#include "game/PlayerProfile.h"
#include "resource/File.h"
#include "resource/PersistStream.h"
#include "world/MapFileCodec.h"

#include "stl/string.h"

namespace
{
enum
{
    XmlFileOpenMode = 0x41
};

__declspec(noinline) static bool IsXmlOutputStream(CObject* object)
{
    return object && object->CastTo(g_classNameCVXPersistStreamSaveXML);
}

const unsigned int kXmlTextBufferQuantum = 2048;
const unsigned int kXmlNamespaceDeclarationLength = 5;
const unsigned int kXmlNamespacePrefixStart = 6;
const unsigned int kXmlNamespaceCombinedStringSavings = 4;
const int kXmlElementClosing = 0;
const int kXmlElementOpening = 1;

void InvokeXmlElementCallback(void* receiver, int usesHandler, XmlParseContext* context,
    XmlElement* element, int opening)
{
    union
    {
        void* address;
        XmlTagHandler* handler;
        void (__cdecl *function)(XmlParseContext*, XmlElement*, int);
    } callback;
    callback.address = receiver;
    if (!callback.address)
        return;
    if (!usesHandler)
        callback.function(context, element, opening);
    else if (opening)
        callback.handler->ParseTag(reinterpret_cast<unsigned int>(context), element);
    else
        callback.handler->EndTag(reinterpret_cast<unsigned int>(context), element);
}

const int MissingColorComponent = 65535;
const int MaximumColorComponent = 255;
const unsigned int RequiredColorAttributeCount = 3;

enum
{
    XmlFileBufferCapacity = 2048
};
}

void EscapeMarkupText(stl::string* text)
{
    stl::string escaped;
    for (char character : *text)
    {
        switch (character)
        {
        case '<': escaped += g_lessThanEntity; break;
        case '>': escaped += g_greaterThanEntity; break;
        case '&': escaped += g_ampersandEntity; break;
        default: escaped += character; break;
        }
    }
    *text = escaped;
}

void XmlStartElementCallback(void* context, const char* name, const char** attributes)
{
    static_cast<XmlParseContext*>(context)->OnStartElement(name, attributes);
}

void XmlEndElementCallback(void* context, const char* name)
{
    static_cast<XmlParseContext*>(context)->OnEndElement(name);
}

void XmlCharacterDataCallback(void* context, const char* text, int length)
{
    static_cast<XmlParseContext*>(context)->AppendCharacterData(text, length);
}

XmlParseContext::XmlParseContext(
    void* callback, void* allocator, int namespacesEnabled)
    : allocator(allocator), namespacesEnabled(namespacesEnabled), currentElement(nullptr), namespaces(nullptr),
      usesHandler(0), callback(callback), disabled(0), textBuffer(nullptr)
{
    parser = XML_ParserCreate(nullptr);
    XML_SetUserData(parser, this);
    XML_SetElementHandler(parser, XmlStartElementCallback, XmlEndElementCallback);
    XML_SetCharacterDataHandler(parser, XmlCharacterDataCallback);
}

XmlParseContext::XmlParseContext(XmlTagHandler* handler, void* allocator, int namespacesEnabled)
    : allocator(allocator), namespacesEnabled(namespacesEnabled), currentElement(nullptr), namespaces(nullptr),
      usesHandler(1), handler(handler), disabled(0), textBuffer(nullptr)
{
    parser = XML_ParserCreate(nullptr);
    XML_SetUserData(parser, this);
    XML_SetElementHandler(parser, XmlStartElementCallback, XmlEndElementCallback);
    XML_SetCharacterDataHandler(parser, XmlCharacterDataCallback);
}

void XmlResultState::SetResultAndDetach(unsigned int result)
{
    primaryResult = result;
    alternateResult = 0;
    if (linkedResult)
    {
        linkedResult->result = result;
        linkedResult->alternateResult = 0;
    }
}

void XmlResultState::SetAlternateResult(int result)
{
    secondaryResult = result;
    alternateResult = 1;
    if (linkedResult)
    {
        linkedResult->result = result;
        linkedResult->alternateResult = 1;
    }
}

const char* GetXmlParseErrorMessage(unsigned int errorCode)
{
    switch (errorCode)
    {
    case 1: return g_outOfMemoryError;
    case 2: return kErrorTextForCodeTwo;
    case 3: return kErrorTextForCodeThree;
    case 4: return kErrorTextForCodeFour;
    case 5: return kErrorTextForCodeFive;
    case 6: return kErrorTextForCodeSix;
    case 7: return kErrorTextForCodeSeven;
    case 8: return kErrorTextForCodeEight;
    case 9: return kErrorTextForCodeNine;
    case 10: return kErrorTextForCodeTen;
    case 11: return kErrorTextForCodeEleven;
    case 12: return kErrorTextForCodeTwelve;
    case 13: return kErrorTextForCodeThirteen;
    case 14: return kErrorTextForCodeFourteen;
    case 15: return kErrorTextForCodeFifteen;
    case 16: return kErrorTextForCodeSixteen;
    case 17: return kErrorTextForCodeSeventeen;
    case 18: return kErrorTextForCodeEighteen;
    case 19: return kErrorTextForCodeNineteen;
    case 20: return kErrorTextForCodeTwenty;
    case 21: return kErrorTextForCodeTwentyOne;
    case 22: return kErrorTextForCodeTwentyTwo;
    default: return nullptr;
    }
}

void* XmlParseContext::ParseFile(const char* filename, unsigned int bufferCapacity)
{
    const char* error = filename;
    CFile* file = g_openFile(filename, XmlFileOpenMode, &error);
    if (error)
        return const_cast<char*>(error);
    void* result = ParseStream(file, bufferCapacity);
    delete file;
    return result;
}

void* XmlParseContext::ParseStream(void* input, unsigned int bufferCapacity)
{
    CPtrPool* memoryAllocator = static_cast<CPtrPool*>(allocator);
    inputBuffer = memoryAllocator->Allocate(bufferCapacity * sizeof(unsigned int));
    bool finished = false;
    for (;;)
    {
        unsigned int count = 0;
        const char* error = static_cast<CFile*>(input)->Read(inputBuffer, bufferCapacity, &count);
        if (error == g_errorReadPastEnd)
            finished = true;
        else if (error)
            return const_cast<char*>(error);
        if (count == 0)
            return nullptr;
        if (!XML_Parse(parser, static_cast<const char*>(inputBuffer), count, finished))
            return const_cast<char*>(GetXmlParseErrorMessage(XML_GetErrorCode(parser)));
        if (finished)
            break;
    }
    memoryAllocator->Free(inputBuffer);
    return nullptr;
}

__declspec(noinline) XmlElement* XmlParseContext::PushElement(XmlElement* element)
{
    element->previous = currentElement;
    if (currentElement)
    {
        element->handler = currentElement->handler;
        element->usesHandler = currentElement->usesHandler;
        if (currentElement->defaultNamespace)
            element->defaultNamespace = currentElement->defaultNamespace;
    }
    else if (!usesHandler)
    {
        element->handler = callback;
        element->usesHandler = 0;
    }
    else
    {
        element->handler = handler;
        element->usesHandler = 1;
    }
    currentElement = element;
    return element;
}

void XmlParseContext::Reset()
{
    CPtrPool* memoryAllocator = static_cast<CPtrPool*>(allocator);
    while (namespaces)
    {
        if (namespaces->prefix)
            memoryAllocator->Free(namespaces->prefix);
        memoryAllocator->Free(namespaces->uri);
        memoryAllocator->Free(namespaces);
        namespaces = namespaces->next;
    }
    while (currentElement)
    {
        for (unsigned int index = 0; index < currentElement->attributeCount; ++index)
            memoryAllocator->Free(currentElement->attributes[index].name);
        if (currentElement->textSize)
            memoryAllocator->Free(currentElement->name);
        XmlElement* element = currentElement;
        currentElement = element->previous;
        memoryAllocator->Free(element);
    }
    if (textBuffer)
        memoryAllocator->Free(textBuffer);
    if (parser)
        XML_ParserFree(parser);
    parser = nullptr;
    disabled = 1;
}

const char* XmlParseContext::OnStartElement(const char* name, const void* inputAttributes)
{
    if (disabled)
        return nullptr;

    CPtrPool* memoryAllocator = static_cast<CPtrPool*>(allocator);
    const XmlAttribute* attributes = static_cast<const XmlAttribute*>(inputAttributes);
    unsigned int count = 0;
    for (const XmlAttribute* attribute = attributes; attribute->name; ++attribute)
        ++count;

    XmlElement* element = static_cast<XmlElement*>(memoryAllocator->Allocate(count * sizeof(XmlAttribute)
        + sizeof(XmlElement)));
    if (memoryAllocator->GetAllocationCount())
        return g_outOfMemoryError;

    element->defaultNamespace = nullptr;
    element->nameSpace = nullptr;
    element->text = nullptr;
    element->name = nullptr;
    element->attributeCount = count;
    element->textSize = 0;

    if (namespacesEnabled)
    {
        XmlAttribute* destination = element->attributes;
        for (const XmlAttribute* attribute = attributes; attribute->name; ++attribute)
        {
            const char* declaration = strstr(attribute->name, "xmlns");
            if (declaration == attribute->name && declaration)
            {
                XmlNamespace* nameSpace = static_cast<XmlNamespace*>(memoryAllocator->Allocate(sizeof(XmlNamespace)));
                nameSpace->owner = nullptr;
                if (declaration[kXmlNamespaceDeclarationLength] == ':')
                {
                    nameSpace->uri = static_cast<char*>(memoryAllocator->Allocate(
                        strlen(attribute->name) + strlen(attribute->value) - kXmlNamespaceCombinedStringSavings));
                    nameSpace->prefix = nameSpace->uri + strlen(attribute->value) + 1;
                    if (memoryAllocator->GetAllocationCount())
                        return g_outOfMemoryError;
                    TrimWhitespace(static_cast<char*>(allocator));
                    strcpy(nameSpace->prefix, declaration + kXmlNamespacePrefixStart);
                }
                else
                {
                    nameSpace->uri = static_cast<char*>(memoryAllocator->Allocate(strlen(attribute->value) + 1));
                    nameSpace->prefix = nullptr;
                    element->defaultNamespace = nameSpace;
                }
                strcpy(nameSpace->uri, attribute->value);
                nameSpace->owner = element;
                nameSpace->next = namespaces;
                namespaces = nameSpace;
                --element->attributeCount;
            }
            else
            {
                destination->name = static_cast<char*>(memoryAllocator->Allocate(
                    strlen(attribute->value) + strlen(attribute->name) + 2));
                if (memoryAllocator->GetAllocationCount())
                    return g_outOfMemoryError;
                destination->value = destination->name + strlen(attribute->name) + 1;
                strcpy(destination->name, attribute->name);
                strcpy(destination->value, attribute->value);
                ++destination;
            }
        }

        int prefixLength = -1;
        for (XmlNamespace* nameSpace = namespaces; nameSpace; nameSpace = nameSpace->next)
        {
            if (!nameSpace->prefix)
                continue;
            const unsigned int length = strlen(nameSpace->prefix);
            unsigned int matched = 0;
            while (matched < length && name[matched] == nameSpace->prefix[matched])
                ++matched;
            if (matched == length && name[length] == ':')
            {
                element->nameSpace = nameSpace;
                prefixLength = length;
                break;
            }
        }
        element->name = static_cast<char*>(memoryAllocator->Allocate(strlen(name) - prefixLength));
        if (memoryAllocator->GetAllocationCount())
            return g_outOfMemoryError;
        strcpy(element->name, name + prefixLength + 1);
        if (!element->nameSpace && currentElement && currentElement->defaultNamespace)
            element->nameSpace = currentElement->defaultNamespace;
    }
    else
    {
        XmlAttribute* destination = element->attributes;
        for (const XmlAttribute* attribute = attributes; attribute->name; ++attribute, ++destination)
        {
            destination->name = static_cast<char*>(memoryAllocator->Allocate(
                strlen(attribute->value) + strlen(attribute->name) + 2));
            if (memoryAllocator->GetAllocationCount())
                return g_outOfMemoryError;
            destination->value = destination->name + strlen(attribute->name) + 1;
            strcpy(destination->name, attribute->name);
            strcpy(destination->value, attribute->value);
        }
        element->name = static_cast<char*>(memoryAllocator->Allocate(strlen(name) + 1));
        if (memoryAllocator->GetAllocationCount())
            return g_outOfMemoryError;
        strcpy(element->name, name);
    }
    PushElement(element);
    InvokeXmlElementCallback(currentElement->handler, currentElement->usesHandler, this, element, kXmlElementOpening);
    return nullptr;
}

int XmlParseContext::OnEndElement(const char* name)
{
    CPtrPool* memoryAllocator = static_cast<CPtrPool*>(allocator);
    if (disabled)
        return 0;

    XmlElement* element = currentElement;
    InvokeXmlElementCallback(element->handler, element->usesHandler, this, element, kXmlElementClosing);

    element = currentElement;
    if (element)
        currentElement = element->previous;

    while (namespaces && namespaces->owner == element)
    {
        memoryAllocator->Free(namespaces->uri);
        XmlNamespace* next = namespaces->next;
        memoryAllocator->Free(namespaces);
        namespaces = next;
    }
    for (unsigned int index = 0; index < element->attributeCount; ++index)
        memoryAllocator->Free(element->attributes[index].name);
    memoryAllocator->Free(element->name);
    memoryAllocator->Free(element);
    return 0;
}

const char* XmlParseContext::AppendCharacterData(const void* source, unsigned int count)
{
    CPtrPool* memoryAllocator = static_cast<CPtrPool*>(allocator);
    if (disabled || count == 0)
        return nullptr;

    if (currentElement && !textBuffer)
    {
        textBufferCapacity =
            (static_cast<unsigned int>(static_cast<int>(count) / static_cast<int>(kXmlTextBufferQuantum)) + 1)
            * kXmlTextBufferQuantum;
        textBuffer = static_cast<unsigned char*>(memoryAllocator->Allocate(textBufferCapacity));
        currentElement->text = textBuffer;
        if (memoryAllocator->GetAllocationCount())
            return g_outOfMemoryError;
        memcpy(currentElement->text, source, count);
        currentElement->textSize = count;
        return nullptr;
    }

    XmlElement* element = currentElement;
    unsigned int used;
    if (element->previous)
    {
        used = element->previous->text + element->previous->textSize + element->textSize - textBuffer;
        if (!element->text)
            element->text = textBuffer + used;
    }
    else
    {
        used = element->textSize;
    }

    const unsigned int required = used + count;
    if (required > textBufferCapacity)
    {
        unsigned char* oldStorage = textBuffer;
        textBufferCapacity = (required / kXmlTextBufferQuantum + 1) * kXmlTextBufferQuantum;
        textBuffer = static_cast<unsigned char*>(memoryAllocator->Reallocate(oldStorage, textBufferCapacity));
        if (memoryAllocator->GetAllocationCount())
            return g_errorHandleReallocationFailed;
        for (XmlElement* openElement = currentElement; openElement; openElement = openElement->previous)
        {
            if (openElement->text)
                openElement->text = textBuffer + (openElement->text - oldStorage);
        }
    }
    memcpy(currentElement->text + currentElement->textSize, source, count);
    currentElement->textSize += count;
    return nullptr;
}

const char* ParseColorAttributes(XmlParseContext* context, XmlElement* element, IniColor* color)
{
    int red = MissingColorComponent;
    int green = MissingColorComponent;
    int blue = MissingColorComponent;
    int reserved = 0;

    context->callback = nullptr;
    if (context->currentElement)
    {
        context->currentElement->handler = nullptr;
    }

    if (element->attributeCount < RequiredColorAttributeCount)
    {
        return g_insufficientColorAttributesError;
    }

    for (unsigned int index = 0; index < element->attributeCount; ++index)
    {
        XmlAttribute& attribute = element->attributes[index];
        int* component = nullptr;

        if (strcmp(attribute.name, g_redAttributeName) == 0)
        {
            component = &red;
        }
        else if (strcmp(attribute.name, g_greenAttributeName) == 0)
        {
            component = &green;
        }
        else if (strcmp(attribute.name, g_blueAttributeName) == 0)
        {
            component = &blue;
        }
        else if (strcmp(attribute.name, g_reservedAttributeName) == 0)
        {
            component = &reserved;
        }

        if (!component)
        {
            continue;
        }

        TrimWhitespace(attribute.value);
        if (ParseDecimalInteger(attribute.value, component))
        {
            return g_invalidColorError;
        }
    }

    if (red < 0 || red > MaximumColorComponent ||
        green < 0 || green > MaximumColorComponent ||
        blue < 0 || blue > MaximumColorComponent ||
        reserved < 0 || reserved > MaximumColorComponent)
    {
        return g_invalidColorError;
    }

    color->red = static_cast<unsigned char>(red);
    color->green = static_cast<unsigned char>(green);
    color->blue = static_cast<unsigned char>(blue);
    color->reserved = static_cast<unsigned char>(reserved);
    return nullptr;
}

stl::string EscapeXmlText(const char* source)
{
    stl::string escaped;
    for (const char* cursor = source; *cursor; ++cursor)
    {
        switch (*cursor)
        {
        case '\n':
            escaped += g_lineFeedEscape;
            break;
        case '\r':
            escaped += g_carriageReturnEscape;
            break;
        case '"':
            escaped += g_quoteEscape;
            break;
        case '\\':
            escaped += g_backslashEscape;
            break;
        case '<':
            escaped += g_lessThanEscape;
            break;
        case '>':
            escaped += g_greaterThanEscape;
            break;
        case '&':
            escaped += g_ampersandEscape;
            break;
        default:
            escaped += *cursor;
            break;
        }
    }
    return stl::string(escaped);
}

stl::string UnescapeXmlText(const char* input)
{
    stl::string unescaped;
    for (const char* cursor = input; *cursor; ++cursor)
    {
        if (*cursor != '\\')
        {
            unescaped += *cursor;
            continue;
        }

        ++cursor;
        switch (*cursor)
        {
        case '\'':
            unescaped += '"';
            break;
        case 'n':
            unescaped += '\n';
            break;
        case 'r':
            unescaped += '\r';
            break;
        case '\\':
            unescaped += '\\';
            break;
        case 'a':
            unescaped += '&';
            break;
        case 'g':
            unescaped += '>';
            break;
        case 'l':
            unescaped += '<';
            break;
        }
    }
    return stl::string(unescaped);
}

XmlTagScope::XmlTagScope(CVXPersistStream* owner, const char* name)
{
    if (IsXmlOutputStream(owner))
        outputStream = owner->stream;
    else
        outputStream = nullptr;
    if (!outputStream)
        return;
    ++g_persistXmlTagDepth;
    tagName.append(name);
    sprintf(g_persistXmlTagBuffer, "<%s>\r\n", tagName.c_str());
    outputStream->Write(g_persistXmlTagBuffer, strlen(g_persistXmlTagBuffer), nullptr);
}

const char* __stdcall MapLoadParameters::ParseXmlFile(const char* filename)
{
    XmlParseContext context(static_cast<XmlTagHandler*>(nullptr), g_memoryPointerPool, 0);
    return static_cast<const char*>(context.ParseFile(filename, XmlFileBufferCapacity));
}
