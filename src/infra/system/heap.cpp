#include "infra/system/heap.h"

// <cstdlib> first: it is what defines __GLIBC__, which the test below needs.
#include <cstdlib>
#ifdef __GLIBC__
#include <malloc.h>
#endif

void releaseFreedMemory() {
#ifdef __GLIBC__
    malloc_trim(0);
#endif
}
