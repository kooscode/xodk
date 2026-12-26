// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The C API of the profiler (profile.h).

#include <xodk/profile/profile.h>
#include <xodk/profile/profile.hpp>

namespace profile = xodk::profile;

static_assert(XODK_PROFILE_START_OUT_OF_MEMORY == static_cast<int>(profile::StartResult::OUT_OF_MEMORY));

extern "C" xodk_profile_start_result xodk_profile_start(size_t ring_bytes)
{
    profile::Settings settings;
    if (ring_bytes != 0)
        settings.ringBytes = ring_bytes;
    return static_cast<xodk_profile_start_result>(profile::Start(settings));
}

extern "C" const char *xodk_profile_describe_start_result(xodk_profile_start_result result)
{
    return profile::DescribeStartResult(static_cast<profile::StartResult>(result));
}

extern "C" void xodk_profile_stop(void)
{
    profile::Stop();
}

extern "C" void xodk_profile_set_frame_trigger(uint32_t milliseconds, uint32_t frames_after)
{
    profile::SetFrameTrigger(milliseconds, frames_after);
}

extern "C" void xodk_profile_freeze(void)
{
    profile::Freeze();
}

extern "C" bool xodk_profile_is_recording(void)
{
    return profile::IsRecording();
}

extern "C" void xodk_profile_begin_scope(const char *name)
{
    profile::BeginScope(name);
}

extern "C" void xodk_profile_end_scope(const char *name)
{
    profile::EndScope(name);
}

extern "C" void xodk_profile_mark(const char *name, int64_t value)
{
    profile::Mark(name, value);
}

extern "C" void xodk_profile_count(const char *name, int64_t value)
{
    profile::Count(name, value);
}

extern "C" void xodk_profile_end_frame(void)
{
    profile::EndFrame();
}

extern "C" void xodk_profile_snapshot(void)
{
    profile::Snapshot();
}

extern "C" void xodk_profile_name_thread(const char *name)
{
    profile::NameThread(name);
}
