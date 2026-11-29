/* Only for the optional LLVM build (stock newlib headers): devkitPro newlib's lock
 * types, which libnx's mutex.h expects. devkitA64 builds never see this directory. */
#pragma once
typedef unsigned int _LOCK_T;
typedef struct { _LOCK_T lock; unsigned int thread_tag; unsigned int counter; } _LOCK_RECURSIVE_T;
typedef unsigned int _COND_T;
