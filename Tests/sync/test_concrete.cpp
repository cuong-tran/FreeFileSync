// The engine's fff::createAbstractPath() plus the file system in memory of memory_fs.h. The library's concrete.cpp is compiled here with that
// one function renamed: the linker finds all its functions in this object and doesn't take the library's (works on every platform, unlike
// the linker's "--wrap")

#include <FreeFileSync/Source/afs/abstract.h>
#define createAbstractPath createAbstractPathOfEngine
#include <FreeFileSync/Source/afs/concrete.cpp>
#undef createAbstractPath
#include "memory_fs.h"

namespace fff
{
AbstractPath createAbstractPath(const Zstring& itemPathPhrase); //noexcept
}


AbstractPath fff::createAbstractPath(const Zstring& itemPathPhrase) //noexcept
{
    if (synctest::acceptsItemPathPhraseMem(itemPathPhrase))
        return synctest::createItemPathMem(itemPathPhrase);
    return createAbstractPathOfEngine(itemPathPhrase);
}
