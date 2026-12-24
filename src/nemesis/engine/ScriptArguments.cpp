#include "engine/ScriptArguments.h"

#include "base/TextParsing.h"
#include "engine/ScriptInterpreter.h"

namespace
{
constexpr unsigned int kArgumentTypeBits = 8;
constexpr unsigned int kPackedTypeBits = 32;
}

void TaggedArgumentList::Append(unsigned int type, unsigned int value)
{
    const unsigned int index = count;
    packedTypes |= type << ((index * kArgumentTypeBits) % kPackedTypeBits);
    values[index] = value;
    ++count;
}

unsigned int ParseCurrentScriptDecimalArgument()
{
    return ParseDecimalTextInteger(g_scriptVM->context);
}
