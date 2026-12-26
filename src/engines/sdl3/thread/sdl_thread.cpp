// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2025 Ryan Wendland
// SPDX-FileCopyrightText: 2026 XODK contributors

// SDL's threads on the Win32 subset's CreateThread. A stack size of 0 (what SDL's own threads ask for: audio, timer,
// asynchronous I/O) takes the image's default stack; any other size is rounded up to whole pages.

extern "C" {
#include "SDL_internal.h"
#include <../src/thread/SDL_thread_c.h>
}

#include <windows.h>
#include <xodk/profile/profile.hpp>

namespace {

DWORD WINAPI RunSdlThread(LPVOID parameter)
{
    SDL_RunThread(static_cast<SDL_Thread *>(parameter));
    return 0;
}

}  // namespace

extern "C" SDL_ThreadID SDL_GetCurrentThreadID(void)
{
    return static_cast<SDL_ThreadID>(GetCurrentThreadId());
}

// SDL names its threads (SDLAudioP1, SDLasyncio0, SDLTimer, ...): pass the name to the profiler, which shows it on the
// thread's track and in the CPU samples.
extern "C" void SDL_SYS_SetupThread(const char *name)
{
    if (name != nullptr)
        xodk::profile::NameThread(name);
}

// The begin and end functions are for C runtimes that need them per thread; XODK's does not.
extern "C" bool SDL_SYS_CreateThread(SDL_Thread *thread, SDL_FunctionPointer, SDL_FunctionPointer)
{
    SIZE_T stackSize = thread->stacksize == 0 ? 0 : ROUND_TO_PAGES(thread->stacksize);
    thread->handle = CreateThread(nullptr, stackSize, RunSdlThread, thread, 0, nullptr);
    if (thread->handle == nullptr)
        return WIN_SetError("Not enough resources to create thread");
    return true;
}

extern "C" bool SDL_SYS_SetThreadPriority(SDL_ThreadPriority priority)
{
    int value = THREAD_PRIORITY_NORMAL;
    switch (priority) {
    case SDL_THREAD_PRIORITY_LOW:
        value = THREAD_PRIORITY_LOWEST;
        break;
    case SDL_THREAD_PRIORITY_HIGH:
        value = THREAD_PRIORITY_HIGHEST;
        break;
    case SDL_THREAD_PRIORITY_TIME_CRITICAL:
        value = THREAD_PRIORITY_TIME_CRITICAL;
        break;
    default:
        break;
    }
    if (!SetThreadPriority(GetCurrentThread(), value))
        return WIN_SetError("SetThreadPriority()");
    return true;
}

extern "C" void SDL_SYS_WaitThread(SDL_Thread *thread)
{
    WaitForSingleObjectEx(thread->handle, INFINITE, FALSE);
    CloseHandle(thread->handle);
}

extern "C" void SDL_SYS_DetachThread(SDL_Thread *thread)
{
    CloseHandle(thread->handle);
}
