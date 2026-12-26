// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// What the Win32 subset's thread creation tells the stack diagnostics (<xodk/runtime/threads.hpp>): each thread it
// starts joins the table of known threads with the unused part of its stack filled, and leaves it when it ends.

#pragma once

#include <xodk/runtime/threads.hpp>

namespace xodk::runtime::threads {

// Called first on a new thread, before anything else uses its stack: the thread joins the table, and its stack below
// the caller's frame is filled with the pattern its deepest use is read from.
void AddCurrentThread();

// Called last on a thread that ends: the thread leaves the table.
void RemoveCurrentThread();

// The stack of the thread with this id (GetCurrentThreadId's); false when the table does not have it.
[[nodiscard]] bool GetStackUseOfThread(uint32_t threadId, StackUse *use);

}  // namespace xodk::runtime::threads
