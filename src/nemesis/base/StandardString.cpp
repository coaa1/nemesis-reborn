#include "base/StandardString.h"

#include "app/Application.h"

void DestroyNonameString()
{
    g_nonameString.~string();
}
