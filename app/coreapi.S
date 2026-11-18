/*
 * The core's calls (core/core.h), as the app links them: each a jmp to its
 * slot in the core's table, so the core's own layout never matters.
 */
#include "layout.h"

#define X(n, f) .section .text.f,"ax",@progbits $ .global f $ f: jmp CORE_TABLE + 2 * (n) $
    CORE_CALLS(X)
