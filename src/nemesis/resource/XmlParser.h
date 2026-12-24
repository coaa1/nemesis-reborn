#pragma once
#include "stl/string.h"
#include "platform/CRuntime.h"
#include "resource/File.h"
#include "resource/PersistStream.h"

class CFile;
class CVXPersistStream;
struct IniColor;
struct XmlAttribute;
struct XmlElement;
struct XmlNamespace;
class XmlParseContext;
struct XmlResultLink;
class XmlTagHandler;

#pragma pack(push, 2)
// Interface that receives the tags of an XML file as they are read.
class XmlTagHandler
{
public:
    virtual const char* ParseTag(unsigned int unused, void* node);
    virtual const char* EndTag(unsigned int unused, void* element);
    XmlTagHandler()
    {
    }
    ~XmlTagHandler()
    {
    }
};

// A copied XML attribute name and value.
struct XmlAttribute
{

    char* name;
    char* value;
};

// A namespace declaration owned by an XML element.
struct XmlNamespace
{

    XmlElement* owner;
    char* prefix;
    char* uri;
    XmlNamespace* next;
};

// An open XML element and its trailing attributes.
struct XmlElement
{

    char* name;
    unsigned int textSize;
    unsigned char* text;
    int usesHandler;
    void* handler;
    XmlNamespace* nameSpace;
    XmlNamespace* defaultNamespace;
    XmlElement* previous;
    unsigned int attributeCount;
    XmlAttribute attributes[1];
};

// XML parsing state with allocator, element stack, namespaces, and shared text storage.
class XmlParseContext
{
public:
    XmlParseContext(void* callback, void* allocator, int namespacesEnabled);
    XmlParseContext(XmlTagHandler* handler, void* allocator, int namespacesEnabled);
    void* ParseFile(const char* filename, unsigned int bufferCapacity);
    void* ParseStream(void* input, unsigned int bufferCapacity);
    XmlElement* PushElement(XmlElement* element);
    void Reset();
    const char* OnStartElement(const char* name, const void* inputAttributes);
    int OnEndElement(const char* name);
    const char* AppendCharacterData(const void* source, unsigned int count);
    ~XmlParseContext() { Reset(); }

    void* allocator;
    void* parser;
    int namespacesEnabled;
    XmlElement* currentElement;
    XmlNamespace* namespaces;
    int usesHandler;
    void* callback;
    XmlTagHandler* handler;
    int disabled;
    void* inputBuffer;
    unsigned int textBufferCapacity;
    unsigned char* textBuffer;
};

// XML tag scope containing an output stream and owned tag name.
class XmlTagScope
{
public:
    XmlTagScope(CVXPersistStream* owner, const char* tagName);
    template<class Output>
    static void WriteClosingTag(Output* output, const stl::string& name)
    {
        --g_persistXmlTagDepth;
        sprintf(g_persistXmlTagBuffer, "</%s>\r\n", name.c_str());
        output->Write(g_persistXmlTagBuffer, strlen(g_persistXmlTagBuffer), nullptr);
    }
    ~XmlTagScope()
    {
        if (outputStream)
        {
            WriteClosingTag(outputStream, tagName);
        }
    }

    CFile* outputStream;
    stl::string tagName;
};

// Map source and dimensions used when creating the current world.
struct MapLoadParameters
{
    static const char* __stdcall ParseXmlFile(const char* filename);
    static const char* ParseXmlFile(unsigned int xmlSource)
    {
        return ParseXmlFile(reinterpret_cast<const char*>(xmlSource));
    }

    unsigned int source;
    unsigned int width;
    unsigned int height;
};

// Receives a parser result and its alternate-result flag.
struct XmlResultLink
{

    char* name;
    unsigned int textSize;
    unsigned char* text;
    unsigned int alternateResult;
    unsigned int result;
};

// Stores primary and alternate parsing results and an optional result link.
struct XmlResultState
{
    void SetResultAndDetach(unsigned int result);
    void SetAlternateResult(int result);

    void* allocator;
    void* parser;
    int namespacesEnabled;
    XmlResultLink* linkedResult;
    XmlNamespace* namespaces;
    unsigned int alternateResult;
    unsigned int primaryResult;
    int secondaryResult;
};

// Blue, green, red and dummy color components.
struct XmlColorBytes
{

    unsigned char blue;
    unsigned char green;
    unsigned char red;
    unsigned char dummy;
};
#pragma pack(pop)

void EscapeMarkupText(stl::string* text);
void XmlStartElementCallback(void* context, const char* name, const char** attributes);
void XmlEndElementCallback(void* context, const char* name);
void XmlCharacterDataCallback(void* context, const char* text, int length);
const char* GetXmlParseErrorMessage(unsigned int errorCode);
const char* ParseColorAttributes(XmlParseContext* context, XmlElement* element, IniColor* color);
stl::string EscapeXmlText(const char* source);
stl::string UnescapeXmlText(const char* input);

extern const void* const kSharedPolymorphicBaseVtable[];
extern const char g_ampersandEntity[6];
extern const char g_greaterThanEntity[5];
extern const char g_lessThanEntity[5];
extern const char* g_invalidColorError;
extern const char* g_insufficientColorAttributesError;
extern const char* const kErrorTextForCodeTwo;
extern const char* const kErrorTextForCodeThree;
extern const char* const kErrorTextForCodeFour;
extern const char* const kErrorTextForCodeFive;
extern const char* const kErrorTextForCodeSix;
extern const char* const kErrorTextForCodeSeven;
extern const char* const kErrorTextForCodeEight;
extern const char* const kErrorTextForCodeNine;
extern const char* const kErrorTextForCodeTen;
extern const char* const kErrorTextForCodeEleven;
extern const char* const kErrorTextForCodeTwelve;
extern const char* const kErrorTextForCodeThirteen;
extern const char* const kErrorTextForCodeFourteen;
extern const char* const kErrorTextForCodeFifteen;
extern const char* const kErrorTextForCodeSixteen;
extern const char* const kErrorTextForCodeSeventeen;
extern const char* const kErrorTextForCodeEighteen;
extern const char* const kErrorTextForCodeNineteen;
extern const char* const kErrorTextForCodeTwenty;
extern const char* const kErrorTextForCodeTwentyOne;
extern const char* const kErrorTextForCodeTwentyTwo;
extern const char g_reservedAttributeName[6];
extern const char g_blueAttributeName[5];
extern const char g_greenAttributeName[6];
extern const char g_redAttributeName[4];
extern const char g_ampersandEscape[3];
extern const char g_greaterThanEscape[3];
extern const char g_lessThanEscape[3];
extern const char g_backslashEscape[3];
extern const char g_quoteEscape[3];
extern const char g_carriageReturnEscape[3];
extern const char g_lineFeedEscape[3];
