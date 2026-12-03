#pragma once

// Hands the heap's freed pages back to the system. A request or a daemon tick
// reads weeks of history into memory and frees it again, but glibc keeps the
// freed pages with the process, so a process that lives for days would sit at
// its busiest moment's size (measured: an MCP server grew to 100 MB over a
// large history, and 12 MB once trimmed). Call it when the work is done; the
// next one pays a page fault per page again. A no-op where the C library has
// no malloc_trim.
void releaseFreedMemory();
