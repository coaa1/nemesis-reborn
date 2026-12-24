#pragma once
#include "stl/string.h"
#include "resource/File.h"

class CFile;
struct LexerIdentifierToken;
struct LexerKeywordEntry;
struct LexerKeywordLink;
struct LexerNumber;
struct LexerStringToken;

#pragma pack(push, 2)
// Identifier or punctuation token with trailing character storage.
struct LexerIdentifierToken
{

    unsigned int tokenKind;
    char text[4];
};

// Registered spelling and token kind.
struct LexerKeywordEntry
{

    const unsigned char* text;
    unsigned int tokenKind;
};

// Keyword index and next link in the character lookup.
struct LexerKeywordLink
{

    unsigned short token;
    unsigned short next;
};

// Numeric token kind followed by a four-byte-aligned integer-or-double union.
struct LexerNumber
{

    unsigned int tokenKind;
    unsigned int valueWords[2];
};

// Quoted string token with its length and trailing character storage.
struct LexerStringToken
{

    unsigned int tokenKind;
    unsigned int length;
    char text[4];
};

// Polymorphic text lexer with buffered input, keyword lookup, errors, and column tracking.
class TextLexer
{
public:
    virtual void Destroy();
    virtual int InitializeKeywords(LexerKeywordEntry* entries);
    virtual const char* ReadToken(void* token, unsigned int tokenBufferSize);
    virtual const char* ReadCharacter(unsigned char* output);
    virtual unsigned int GetTokenLocation(unsigned int* line, unsigned int* column);
    virtual const char* GetDelegatedByteString();
    virtual unsigned int GetColumnNumber();
    virtual const char* ReadDelimitedText(LexerStringToken* output, unsigned int capacity, signed char delimiter);
    virtual int SkipToDelimiter(signed char delimiter);
    virtual void SkipLine();
    TextLexer(char* text, unsigned int ownsInput, unsigned int tabWidth);
    ~TextLexer();
    const char* ReadQuotedString(LexerStringToken* token, int tokenBufferSize, signed char delimiter);
    int ReadEscapeSequence(unsigned int* value);
    const char* ReadHexInteger(LexerNumber* token, int unused);
    const char* ReadNumber(LexerNumber* result, unsigned int unused);
    const char* ReadIdentifier(LexerIdentifierToken* token, unsigned int size);
    int MatchRegisteredToken(unsigned int* result);
    int RefillBuffer();
    int BuildTokenLookup();
    int SkipWhitespace(int consumeNewlines);
    void SkipContinuedLine();

    unsigned int keywordsInitialized;
    CFile* inputStream;
    unsigned int ownsInput;
    unsigned char* bufferBegin;
    unsigned char* bufferEnd;
    unsigned char* cursor;
    LexerKeywordEntry* keywordEntries;
    LexerKeywordLink* keywordLookupStorage;
    const char* error;
    unsigned int lineNumber;
    unsigned int tokenColumn;
    unsigned int column;
    unsigned int tabWidth;
};

// Registered token spelling paired with its unsigned token value.
struct LexerTokenDefinition
{

    const unsigned char* text;
    unsigned int tokenValue;
};

// Packed token-definition index and next-link index for first-byte lookup chains.
struct LexerTokenLink
{

    unsigned short tokenIndex;
    unsigned short nextIndex;
};

// Integer or floating-point payload of a numeric lexer token.
struct LexerNumericValue
{

    double real;
};

// A real literal token with its double precision value.
struct LexerRealToken
{

    unsigned int tokenKind;
    double value;
};
#pragma pack(pop)

stl::string ReadNextDelimitedToken(const stl::string* input, unsigned int* position);

extern const void* const kTextLexerVirtualTable[];
extern const double kFractionalDecimalPlaceMultiplier;
extern const char kCommaTokenDelimiters[2];
extern const char* g_errorTokenTooLong;
extern const char* g_errorUnterminatedString;
extern const char* g_errorInvalidEscapeSequence;
extern const char* g_errorUnterminatedComment;
extern const char* g_unexpectedNewlineError;
