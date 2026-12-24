#include "resource/PersistentUintVector.h"

#include "game/Command.h"
#include "resource/PersistStream.h"
#include "resource/XmlParser.h"

#include "stl/vector.h"

void PersistentUintVector::Persist(CVXPersistStream* stream)
{
    PersistTagScope root(stream, "linkstoclose");
    unsigned int count;
    unsigned int linkIndex;
    stl::vector<unsigned int>::iterator current;
    unsigned int index = 0;
    bool serializingProperties = true;
    do
    {
        {
            XmlTagScope section(stream, serializingProperties ? "properties" : "object");
            if (serializingProperties)
            {
                if (stream->loading == 0)
                {
                    count = static_cast<unsigned int>(values.size());
                    stream->SerializeInt(&count, "count");
                }
                else
                {
                    stream->SerializeInt(&count, "count");
                    values.clear();
                }
            }
            else if (stream->loading == 0)
            {
                stream->SerializeLong(&*current, "linkidx");
            }
            else
            {
                DoNothing();
                stream->SerializeLong(&linkIndex, "linkidx");
                values.push_back(linkIndex);
            }
        }

        if (serializingProperties)
        {
            current = values.begin();
            serializingProperties = false;
        }
        else
        {
            ++index;
            ++current;
        }
    }
    while (index < count);
}
