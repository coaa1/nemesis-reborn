#include "base/TextLexer.h"

#include "base/Memory.h"
#include "base/PtrPool.h"
#include "base/Strings.h"
#include "engine/ScriptCompiler.h"
#include "game/ScriptEnvironment.h"

#include "stl/string.h"

namespace
{
enum LexerTokenKind
{
    IntegerToken = 0x1001,
    RealToken = 0x1002,
    StringToken = 0x1003,
    IdentifierToken = 0x1004
};

const unsigned int LexerBufferCapacity = 512;
const unsigned int AlphabeticHexBias = 'a' - 10;

bool IsDecimalDigit(unsigned char character)
{
    return character >= '0' && character <= '9';
}

bool IsHexDigit(unsigned char character)
{
    return IsDecimalDigit(character) || (character >= 'A' && character <= 'F') ||
        (character >= 'a' && character <= 'f');
}

bool IsIdentifierStart(unsigned char character)
{
    return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z') ||
        character == '_';
}

bool IsIdentifierPart(unsigned char character)
{
    return IsIdentifierStart(character) || IsDecimalDigit(character) || character == ':';
}

const unsigned int kCharacterBucketCount = 256;
const unsigned short kNoKeywordLink = 0xffff;

bool IsNewlinePair(unsigned char character, signed char previous)
{
    return static_cast<int>(character) + static_cast<int>(previous) == '\r' + '\n';
}
}

TextLexer::TextLexer(char* text, unsigned int ownsInput, unsigned int tabWidth)
    : keywordsInitialized(0), inputStream(nullptr), ownsInput(ownsInput),
      bufferBegin(reinterpret_cast<unsigned char*>(text)),
      bufferEnd(bufferBegin + strlen(text)),
      cursor(bufferBegin), keywordEntries(nullptr), keywordLookupStorage(nullptr),
      error(nullptr), lineNumber(1), tokenColumn(1), column(1), tabWidth(tabWidth)
{
}

TextLexer::~TextLexer()
{
    if (keywordLookupStorage)
    {
        GetMemoryPool()->Free(keywordLookupStorage);
    }
    if (inputStream)
    {
        if (bufferBegin)
        {
            GetMemoryPool()->Free(bufferBegin);
        }
        if (ownsInput && inputStream)
        {
            delete inputStream;
        }
    }
    else if (bufferBegin && ownsInput)
    {
        GetMemoryPool()->Free(bufferBegin);
    }
}

int TextLexer::InitializeKeywords(LexerKeywordEntry* entries)
{
    keywordEntries = entries;
    LexerKeywordEntry* end = entries;
    while (end->text)
    {
        ++end;
    }
    CPtrPool* pool = GetMemoryPool();
    unsigned int count = end - keywordEntries;
    keywordLookupStorage = static_cast<LexerKeywordLink*>(
        pool->Allocate((count + kCharacterBucketCount) * sizeof(LexerKeywordLink)));
    if (keywordLookupStorage && BuildTokenLookup())
    {
        keywordsInitialized = 1;
        return 1;
    }
    return 0;
}

const char* TextLexer::ReadToken(void* token, unsigned int tokenBufferSize)
{
    if (cursor > bufferEnd || !*cursor)
        return g_errorReadPastEnd;
    tokenColumn = column;
    if (!SkipWhitespace(1))
    {
        if (cursor <= bufferEnd && *cursor)
            return error;
        return g_errorReadPastEnd;
    }
    if (*cursor == '/' && (cursor + 1 < bufferEnd || RefillBuffer()))
    {
        if (cursor[1] == '*')
        {
            cursor += 2;
            column += 2;
            for (;;)
            {
                if (SkipToDelimiter('*'))
                {
                    if (cursor >= bufferEnd && !RefillBuffer())
                        continue;
                    if (*cursor == '/')
                        break;
                }
                else if (cursor >= bufferEnd)
                    return g_errorUnterminatedComment;
            }
            ++cursor;
            column += *cursor == '\t' ? tabWidth : 1;
            return ReadToken(token, tokenBufferSize);
        }
        if (cursor[1] == '/')
        {
            cursor += 2;
            column += 2;
            SkipContinuedLine();
            return ReadToken(token, tokenBufferSize);
        }
    }
    if (MatchRegisteredToken(static_cast<unsigned int*>(token)))
        return nullptr;
    unsigned char character = *cursor;
    if (IsIdentifierStart(character))
        return ReadIdentifier(static_cast<LexerIdentifierToken*>(token), tokenBufferSize);
    if (character == '0')
    {
        if (cursor + 2 < bufferEnd || RefillBuffer())
        {
            unsigned char* digits = cursor + 2;
            if (digits < bufferEnd && cursor[1] == 'x' && IsHexDigit(*digits))
            {
                cursor = digits;
                column += 2;
                return ReadHexInteger(static_cast<LexerNumber*>(token), tokenBufferSize);
            }
        }
        return ReadNumber(static_cast<LexerNumber*>(token), tokenBufferSize);
    }
    if (character >= '1' && character <= '9')
        return ReadNumber(static_cast<LexerNumber*>(token), tokenBufferSize);
    if (character == '.' && (cursor + 1 < bufferEnd || RefillBuffer()) && IsDecimalDigit(cursor[1]))
        return ReadNumber(static_cast<LexerNumber*>(token), tokenBufferSize);
    character = *cursor;
    if (character == '"' || character == '\'')
        return ReadQuotedString(static_cast<LexerStringToken*>(token), tokenBufferSize, character);
    auto* punctuation = static_cast<LexerIdentifierToken*>(token);
    punctuation->text[0] = character;
    punctuation->text[1] = 0;
    ++cursor;
    ++column;
    return g_errorUnknownCharacter;
}

const char* TextLexer::ReadQuotedString(LexerStringToken* token, int tokenBufferSize, signed char delimiter)
{
    token->tokenKind = StringToken;
    token->length = 1;
    unsigned int remaining = static_cast<unsigned int>(tokenBufferSize) -
        sizeof(token->tokenKind) - sizeof(token->length) - 1;
    char* destination = token->text;
    unsigned int escaped;
    ++cursor;
    ++column;
    while (remaining)
    {
        if (cursor >= bufferEnd && !RefillBuffer())
        {
            *destination = 0;
            return g_errorUnterminatedString;
        }
        unsigned char character = *cursor;
        if (character == '\n' || character == '\r')
        {
            SkipWhitespace(1);
            return g_errorUnterminatedString;
        }
        if (static_cast<int>(character) == static_cast<int>(delimiter))
        {
            *destination = 0;
            ++column;
            ++cursor;
            return nullptr;
        }
        if (character == '\\')
        {
            if (!ReadEscapeSequence(&escaped) || static_cast<int>(escaped) > 255)
            {
                SkipToDelimiter(delimiter);
                return g_errorInvalidEscapeSequence;
            }
            *destination = static_cast<char>(escaped);
            ++token->length;
        }
        else
        {
            ++token->length;
            *destination = *cursor;
            ++cursor;
            ++column;
        }
        ++destination;
        --remaining;
    }
    *destination = 0;
    SkipToDelimiter(delimiter);
    return g_errorTokenTooLong;
}

int TextLexer::ReadEscapeSequence(unsigned int* value)
{
    ++cursor;
    ++column;
    if (cursor >= bufferEnd && !RefillBuffer())
        return 0;
    *value = 0;
    if (*cursor == '0' && (cursor + 2 < bufferEnd || RefillBuffer()) &&
        cursor + 2 < bufferEnd && cursor[1] == 'x')
    {
        cursor += 2;
        column += 2;
        if (!IsHexDigit(*cursor))
            return 0;
        for (int digits = 0; digits < 4; ++digits)
        {
            if (cursor >= bufferEnd && !RefillBuffer())
                return 0;
            unsigned char character = *cursor;
            if (!IsHexDigit(character))
                return 1;
            if (IsDecimalDigit(character))
                *value = *value * 16 + character - '0';
            else
                *value = *value * 16 + character - AlphabeticHexBias;
            ++cursor;
            ++column;
        }
        if (cursor >= bufferEnd && !RefillBuffer())
            return 1;
        return !IsHexDigit(*cursor);
    }
    unsigned char character = *cursor;
    if (IsDecimalDigit(character))
    {
        unsigned int nextValue = character - '0';
        for (;;)
        {
            *value = nextValue;
            ++cursor;
            ++column;
            if (cursor >= bufferEnd && !RefillBuffer())
                return 1;
            character = *cursor;
            if (!IsDecimalDigit(character))
                return 1;
            nextValue = *value * 10 + character - '0';
        }
    }
    switch (character)
    {
    case '"': *value = '"'; break;
    case '\'': *value = '\''; break;
    case '?': *value = '?'; break;
    case '\\': *value = '\\'; break;
    case 'a': *value = '\a'; break;
    case 'b': *value = '\b'; break;
    case 'f': *value = '\f'; break;
    case 'n': *value = '\n'; break;
    case 'r': *value = '\r'; break;
    case 't': *value = '\t'; break;
    case 'v': *value = '\v'; break;
    default: return 0;
    }
    ++cursor;
    ++column;
    return 1;
}

const char* TextLexer::ReadHexInteger(LexerNumber* token, int unused)
{
    unsigned int value = 0;
    for (;;)
    {
        unsigned char character = *cursor;
        if (!IsHexDigit(character))
            break;
        value <<= 4;
        value += IsDecimalDigit(character) ? character - '0' : character - AlphabeticHexBias;
        ++column;
        ++cursor;
        if (cursor >= bufferEnd && !RefillBuffer())
            break;
    }
    token->valueWords[0] = value;
    token->tokenKind = IntegerToken;
    return nullptr;
}

const char* TextLexer::ReadNumber(LexerNumber* result, unsigned int unused)
{
    unsigned int integer = 0;
    unsigned char digit = *cursor;
    while (IsDecimalDigit(digit))
    {
        integer = integer * 10 + digit - '0';
        ++column;
        ++cursor;
        if (cursor >= bufferEnd && !RefillBuffer())
            break;
        digit = *cursor;
    }
    if (cursor >= bufferEnd || *cursor != '.')
    {
        result->valueWords[0] = integer;
        result->tokenKind = IntegerToken;
        return nullptr;
    }
    ++cursor;
    ++column;
    if (cursor >= bufferEnd && !RefillBuffer())
    {
        result->tokenKind = RealToken;
        double number = static_cast<double>(integer);
        memcpy(result->valueWords, &number, sizeof(number));
        return nullptr;
    }
    double number = static_cast<double>(integer);
    double place = 1.0;
    digit = *cursor;
    while (IsDecimalDigit(digit))
    {
        place *= kFractionalDecimalPlaceMultiplier;
        ++column;
        ++cursor;
        number = static_cast<int>(digit - '0') * place + number;
        if (cursor >= bufferEnd && !RefillBuffer())
            break;
        digit = *cursor;
    }
    memcpy(result->valueWords, &number, sizeof(number));
    result->tokenKind = RealToken;
    return nullptr;
}

const char* TextLexer::ReadIdentifier(LexerIdentifierToken* token, unsigned int size)
{
    unsigned int remaining = size - sizeof(token->tokenKind) - 1;
    char* destination = token->text;
    token->tokenKind = IdentifierToken;
    if (remaining)
    {
        do
        {
            *destination++ = *cursor;
            ++cursor;
            ++column;
            if (cursor >= bufferEnd && !RefillBuffer())
                break;
            if (!IsIdentifierPart(*cursor))
                break;
        } while (--remaining);
    }
    *destination = 0;
    return remaining == 0 ? g_errorTokenTooLong : nullptr;
}

int TextLexer::MatchRegisteredToken(unsigned int* result)
{
    const unsigned short noKeyword = 0xffff;
    LexerKeywordLink link = keywordLookupStorage[*cursor];
    unsigned short token = link.token;
    unsigned short next = link.next;
    unsigned char* end;
    for (;;)
    {
        if (token == noKeyword)
            return 0;
        end = cursor;
        const unsigned char* text = keywordEntries[token].text;
        while (*text)
        {
            if (end >= bufferEnd)
            {
                end = bufferBegin + (bufferEnd - cursor);
                if (!RefillBuffer())
                    break;
            }
            if (*text != *end)
                break;
            ++text;
            ++end;
        }
        if (!*text)
            break;
        if (next == noKeyword)
            return 0;
        link = keywordLookupStorage[next];
        token = link.token;
        next = link.next;
    }
    unsigned char* start = cursor;
    if (IsIdentifierStart(*start))
    {
        unsigned char* scan = start;
        do
        {
            ++scan;
            if (scan >= end)
                break;
        } while (IsIdentifierPart(*scan));
        if (scan >= end)
        {
            if (end >= bufferEnd)
            {
                end = bufferBegin + (bufferEnd - start);
                if (!RefillBuffer())
                {
                    *result = keywordEntries[token].tokenKind;
                    column += static_cast<unsigned int>(end - cursor);
                    cursor = end;
                    return 1;
                }
            }
            if (IsIdentifierPart(*end))
                return 0;
        }
    }
    *result = keywordEntries[token].tokenKind;
    column += static_cast<unsigned int>(end - cursor);
    cursor = end;
    return 1;
}

__declspec(noinline) int TextLexer::RefillBuffer()
{
    if (!inputStream)
        return 0;
    unsigned int remaining = 0;
    if (cursor < bufferEnd)
    {
        remaining = bufferEnd - cursor;
        MoveMemory(bufferBegin, cursor, remaining);
    }
    unsigned int bytesRead;
    error = inputStream->Read(bufferBegin + remaining, LexerBufferCapacity - remaining, &bytesRead);
    cursor = bufferBegin;
    bufferEnd = bufferBegin + bytesRead + remaining;
    return bytesRead != 0;
}

int TextLexer::BuildTokenLookup()
{
    unsigned int nodeCount = kCharacterBucketCount;
    for (unsigned int bucket = 0; bucket < kCharacterBucketCount; ++bucket)
    {
        keywordLookupStorage[bucket].token = kNoKeywordLink;
        keywordLookupStorage[bucket].next = kNoKeywordLink;
    }

    unsigned int entryIndex = 0;
    for (LexerKeywordEntry* entry = keywordEntries; entry->text; ++entry, ++entryIndex)
    {
        unsigned short current = entry->text[0];
        unsigned short previous = kNoKeywordLink;
        do
        {
            unsigned short storedIndex = keywordLookupStorage[current].token;
            if (storedIndex == kNoKeywordLink ||
                CompareStrings(keywordEntries[storedIndex].text, entry->text) <= 0)
            {
                break;
            }
            previous = current;
            current = keywordLookupStorage[current].next;
        } while (current != kNoKeywordLink);

        if (previous == kNoKeywordLink)
        {
            if (keywordLookupStorage[current].token == kNoKeywordLink)
            {
                keywordLookupStorage[current].token = static_cast<unsigned short>(entryIndex);
            }
            else
            {
                CopyMemory(&keywordLookupStorage[nodeCount], &keywordLookupStorage[current],
                    sizeof(LexerKeywordLink));
                keywordLookupStorage[current].token = static_cast<unsigned short>(entryIndex);
                keywordLookupStorage[current].next = static_cast<unsigned short>(nodeCount);
                ++nodeCount;
            }
        }
        else
        {
            keywordLookupStorage[nodeCount].token = static_cast<unsigned short>(entryIndex);
            keywordLookupStorage[nodeCount].next = keywordLookupStorage[previous].next;
            keywordLookupStorage[previous].next = static_cast<unsigned short>(nodeCount);
            ++nodeCount;
        }
    }
    keywordLookupStorage = static_cast<LexerKeywordLink*>(
        GetMemoryPool()->Reallocate(keywordLookupStorage, nodeCount * sizeof(LexerKeywordLink)));
    return keywordLookupStorage != nullptr;
}

int TextLexer::SkipWhitespace(int consumeNewlines)
{
    for (;;)
    {
        while (cursor < bufferEnd)
        {
            switch (*cursor)
            {
            case '\t':
                column += tabWidth;
                ++cursor;
                break;
            case ' ':
                ++column;
                ++cursor;
                break;
            case '\n':
            case '\r':
            {
                if (!consumeNewlines)
                {
                    return 1;
                }
                ++lineNumber;
                column = 1;
                tokenColumn = 1;
                signed char newline = static_cast<signed char>(*cursor++);
                if (cursor < bufferEnd || RefillBuffer())
                {
                    if (IsNewlinePair(*cursor, newline))
                    {
                        ++cursor;
                    }
                }
                break;
            }
            default:
                tokenColumn = column;
                return 1;
            }
        }
        if (cursor < bufferEnd)
        {
            return 1;
        }
        if (error || !RefillBuffer())
        {
            return 0;
        }
    }
}

int TextLexer::SkipToDelimiter(signed char delimiter)
{
    unsigned char* end = bufferEnd;
    for (;;)
    {
        while (cursor < end)
        {
            unsigned int character = *cursor;
            if (character == delimiter || character == '\n' || character == '\r')
            {
                break;
            }
            ++cursor;
            column += *cursor == '\t' ? tabWidth : 1;
        }
        if (cursor < end)
        {
            break;
        }
        if (error || !RefillBuffer())
        {
            return 0;
        }
        end = bufferEnd;
    }

    if (static_cast<unsigned int>(*cursor) == delimiter)
    {
        ++cursor;
        ++column;
        return 1;
    }
    ++lineNumber;
    column = 1;
    tokenColumn = 1;
    signed char newline = static_cast<signed char>(*cursor++);
    if (cursor >= bufferEnd && !RefillBuffer())
    {
        return 0;
    }
    if (IsNewlinePair(*cursor, newline))
    {
        ++cursor;
    }
    return 0;
}

const char* TextLexer::ReadDelimitedText(LexerStringToken* output, unsigned int capacity, signed char delimiter)
{
    SkipWhitespace(0);
    char* destination = output->text;
    unsigned int size = 1;
    for (;;)
    {
        while (cursor < bufferEnd)
        {
            unsigned char character = *cursor;
            if (static_cast<int>(character) == delimiter ||
                character == '\n' || character == '\r' || size >= capacity)
            {
                break;
            }
            *destination++ = static_cast<char>(character);
            ++cursor;
            ++size;
            column += *cursor == '\t' ? tabWidth : 1;
        }
        if (cursor < bufferEnd)
        {
            break;
        }
        if (error || !RefillBuffer())
        {
            break;
        }
    }
    *destination = 0;
    output->length = size;
    unsigned char character = *cursor;
    if (static_cast<int>(character) == delimiter)
    {
        ++cursor;
        if (delimiter != '\n' && delimiter != '\r')
        {
            column += delimiter == '\t' ? tabWidth : 1;
            return nullptr;
        }
        column = 1;
        tokenColumn = 1;
        ++lineNumber;
        signed char next = static_cast<signed char>(*cursor++);
        if (cursor >= bufferEnd && !RefillBuffer())
        {
            return nullptr;
        }
        if (IsNewlinePair(*cursor, next))
        {
            ++cursor;
        }
        return nullptr;
    }
    if (character != '\n' && character != '\r')
    {
        return size >= capacity ? g_errorTokenTooLong : error;
    }
    column = 1;
    tokenColumn = 1;
    ++lineNumber;
    signed char newline = static_cast<signed char>(*cursor++);
    if (cursor >= bufferEnd && !RefillBuffer())
    {
        return g_unexpectedNewlineError;
    }
    if (IsNewlinePair(*cursor, newline))
    {
        ++cursor;
    }
    return g_unexpectedNewlineError;
}

unsigned int TextLexer::GetTokenLocation(unsigned int* line, unsigned int* column)
{
    *line = lineNumber;
    unsigned int startColumn = tokenColumn;
    *column = startColumn;
    return startColumn;
}

const char* TextLexer::GetDelegatedByteString()
{
    return inputStream ? static_cast<const char*>(inputStream->GetByteString()) : kEmptyTextLiteral;
}

void TextLexer::SkipLine()
{
    unsigned char* end = bufferEnd;
    for (;;)
    {
        while (cursor < end && *cursor != '\n' && *cursor != '\r')
        {
            ++cursor;
        }
        if (cursor < end)
        {
            break;
        }
        if (error || !RefillBuffer())
        {
            return;
        }
        end = bufferEnd;
    }
    ++lineNumber;
    column = 1;
    tokenColumn = 1;
    signed char newline = static_cast<signed char>(*cursor++);
    if (cursor >= bufferEnd && !RefillBuffer())
    {
        return;
    }
    if (IsNewlinePair(*cursor, newline))
    {
        ++cursor;
    }
}

void TextLexer::SkipContinuedLine()
{
    for (;;)
    {
        unsigned char lastCharacter = 0;
        unsigned char* end = bufferEnd;
        for (;;)
        {
            while (cursor < end && *cursor != '\n' && *cursor != '\r')
            {
                lastCharacter = *cursor++;
            }
            if (cursor < end)
            {
                break;
            }
            if (error || !RefillBuffer())
            {
                return;
            }
            end = bufferEnd;
        }
        ++lineNumber;
        column = 1;
        tokenColumn = 1;
        signed char newline = static_cast<signed char>(*cursor++);
        if (cursor < bufferEnd || RefillBuffer())
        {
            if (IsNewlinePair(*cursor, newline))
            {
                ++cursor;
            }
        }
        if (lastCharacter != '\\')
        {
            return;
        }
    }
}

const char* TextLexer::ReadCharacter(unsigned char* output)
{
    if (cursor >= bufferEnd && !RefillBuffer())
    {
        return error;
    }
    *output = *cursor++;
    tokenColumn = column;
    column += *cursor == '\t' ? tabWidth : 1;
    return nullptr;
}

stl::string ReadNextDelimitedToken(const stl::string* input, unsigned int* position)
{
    *position = input->find_first_not_of(kCommaTokenDelimiters, *position);
    if (*position == stl::string::npos)
    {
        *position = stl::string::npos;
        return stl::string(kEmptyTextLiteral);
    }

    unsigned int end = input->find_first_of(kCommaTokenDelimiters, *position + 1);
    if (end == stl::string::npos)
    {
        end = input->size();
    }

    while ((*input)[*position] == ' ')
    {
        ++*position;
    }
    while ((*input)[end] == ' ')
    {
        --end;
    }

    stl::string token = input->substr(*position, end - *position);
    *position = end + 1;
    return stl::string(token);
}
