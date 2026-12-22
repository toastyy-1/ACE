#pragma once

#include <cstdarg>
#include <cstdio>

namespace renderer {

// printf into a rotating set of buffers, so a few results can be alive at once.
inline const char* fmt(const char* f, ...) {
    static thread_local char bufs[8][128];
    static thread_local int  next = 0;
    char* buf = bufs[next++ & 7];
    va_list ap;
    va_start(ap, f);
    vsnprintf(buf, sizeof bufs[0], f, ap);
    va_end(ap);
    return buf;
}

}
