/* bionic's (upstream-openbsd/android/include): the lock of res_random.c. */
#pragma once
#include "aa_host.h"
__declspec(dllimport) void __stdcall AcquireSRWLockExclusive(void* lock);
__declspec(dllimport) void __stdcall ReleaseSRWLockExclusive(void* lock);
#define _MUTEX_LOCK(lock) AcquireSRWLockExclusive(lock)
#define _MUTEX_UNLOCK(lock) ReleaseSRWLockExclusive(lock)
