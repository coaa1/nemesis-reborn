#pragma once



#pragma pack(push, 2)
// Four argument values with packed eight-bit type tags and argument count.
class TaggedArgumentList
{
public:
    void Append(unsigned int type, unsigned int value);
    TaggedArgumentList& operator=(unsigned int leadingWord)
    {
        packedTypes = leadingWord;
        return *this;
    }

    unsigned int packedTypes;
    unsigned int values[4];
    unsigned int count;
};
#pragma pack(pop)

unsigned int ParseCurrentScriptDecimalArgument();
