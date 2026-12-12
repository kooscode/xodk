// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Display lists (state/display_lists.h; GL 1.5 §5.4): compiling commands and vertices into a list, running a list, and
// freeing lists with their vertices once the GPU is done with them.

#include "engines/opengl/state/display_lists.h"

#include "engines/opengl/geometry/geometry.h"
#include "engines/opengl/state/resources.h"
#include <algorithm>
#include <cstring>
#include <iterator>
#include <new>

namespace xodk::graphics::gl {

namespace {

DisplayListState &ListsOf(Context &context)
{
    return *context.objects.lists;
}

void FreeList(Context &context, DisplayList &list)
{
    for (std::unique_ptr<StoredGeometry> &geometry : list.geometry)
        FreeAfterUse(context, geometry->use, geometry->memory);
    list.geometry.clear();
    list.commands.clear();
}

}  // namespace

bool IsRecording(const Context &context)
{
    const DisplayListState &lists = *context.objects.lists;
    return lists.compilingName != 0 && lists.executionDepth == 0;
}

bool ExecutesCommands(const Context &context)
{
    const DisplayListState &lists = *context.objects.lists;
    return lists.compilingName == 0 || lists.compileMode == GL_COMPILE_AND_EXECUTE || lists.executionDepth > 0;
}

void AppendCommand(Context &context, std::function<void()> &&command)
{
    ListsOf(context).compiling->commands.push_back(std::move(command));
}

CurrentValues &VertexValues(Context &context)
{
    DisplayListState &lists = ListsOf(context);
    if (lists.compilingName != 0 && lists.compileMode == GL_COMPILE && lists.executionDepth == 0)
        return lists.compileCurrent;
    return context.state.current;
}

void StoreGeometry(Context &context, GLenum mode, const float (*vertices)[IMMEDIATE_VERTEX_FLOATS], uint32_t count, AttributeMask carried)
{
    GuardAllocations([&] {
        uint32_t floats = 0;
        for (uint32_t index = 0; index < ATTRIBUTES; index++) {
            if ((carried & MaskOf(static_cast<Attribute>(index))) != 0)
                floats += FloatsOf(static_cast<Attribute>(index));
        }
        auto geometry = std::make_unique<StoredGeometry>();
        geometry->mode = mode;
        geometry->count = count;
        geometry->carried = carried;
        geometry->vertexBytes = floats * sizeof(float);
        geometry->memory = static_cast<uint8_t *>(gpu::AllocateMemory(size_t{geometry->vertexBytes} * count, 128));
        if (geometry->memory == nullptr) {
            RecordError(context, GL_OUT_OF_MEMORY);
            return;
        }
        auto *to = reinterpret_cast<float *>(geometry->memory);
        for (uint32_t vertex = 0; vertex < count; vertex++) {
            for (uint32_t index = 0; index < ATTRIBUTES; index++) {
                auto attribute = static_cast<Attribute>(index);
                if ((carried & MaskOf(attribute)) == 0)
                    continue;
                std::memcpy(to, vertices[vertex] + OffsetOf(attribute), FloatsOf(attribute) * sizeof(float));
                to += FloatsOf(attribute);
            }
        }
        StoredGeometry *stored = geometry.get();
        DisplayList &list = *ListsOf(context).compiling;
        // The list owns the vertices from here on (a failed push_back leaves geometry as it was: its memory goes back).
        try {
            list.geometry.push_back(std::move(geometry));
        } catch (const std::bad_alloc &) {
            gpu::FreeMemory(stored->memory);
            throw;
        }
        RecordCommand(context, [stored] {
            if (Context *current = CurrentContext())
                DrawStoredGeometry(*current, *stored);
        });
    });
}

void RecordCurrentValues(Context &context, AttributeMask changed)
{
    if (changed == 0)
        return;
    CurrentValues values = VertexValues(context);
    RecordCommand(context, [values, changed] {
        Context *current = CurrentContext();
        if (current == nullptr)
            return;
        CurrentValues &target = current->state.current;
        if ((changed & MaskOf(Attribute::NORMAL)) != 0)
            std::copy(std::begin(values.normal), std::end(values.normal), target.normal);
        if ((changed & MaskOf(Attribute::COLOR)) != 0)
            std::copy(std::begin(values.color), std::end(values.color), target.color);
        if ((changed & MaskOf(Attribute::SECONDARY_COLOR)) != 0)
            std::copy(std::begin(values.secondaryColor), std::end(values.secondaryColor), target.secondaryColor);
        if ((changed & MaskOf(Attribute::FOG_COORDINATE)) != 0)
            target.fogCoordinate = values.fogCoordinate;
        for (int unit = 0; unit < TEXTURE_UNITS; unit++) {
            if ((changed & MaskOf(static_cast<Attribute>(static_cast<int>(Attribute::TEXTURE0) + unit))) != 0)
                std::copy(std::begin(values.textureCoordinates[unit]), std::end(values.textureCoordinates[unit]), target.textureCoordinates[unit]);
        }
    });
}

void BeginList(Context &context, GLuint name, GLenum mode)
{
    // The list first: without memory for it (std::bad_alloc) nothing is compiled.
    auto compiling = std::make_unique<DisplayList>();
    DisplayListState &lists = ListsOf(context);
    lists.compilingName = name;
    lists.compileMode = mode;
    lists.compiling = std::move(compiling);
    lists.compileCurrent = context.state.current;
}

void EndList(Context &context)
{
    DisplayListState &lists = ListsOf(context);
    std::unique_ptr<DisplayList> compiled = std::move(lists.compiling);
    GLuint name = lists.compilingName;
    lists.compilingName = 0;
    // Without memory for the name's entry (std::bad_alloc) the list is dropped, its vertices freed.
    try {
        std::unique_ptr<DisplayList> &slot = lists.lists[name];
        if (slot)
            FreeList(context, *slot);
        slot = std::move(compiled);
    } catch (const std::bad_alloc &) {
        FreeList(context, *compiled);
        throw;
    }
}

void CallList(Context &context, GLuint name)
{
    DisplayListState &lists = ListsOf(context);
    if (lists.executionDepth >= MAX_LIST_NESTING)
        return;
    auto found = lists.lists.find(name);
    if (found == lists.lists.end() || !found->second)
        return;
    // Lists cannot change while one runs: glNewList and glDeleteLists are never compiled into a list.
    DisplayList *list = found->second.get();
    lists.executionDepth++;
    for (size_t command = 0; command < list->commands.size(); command++)
        list->commands[command]();
    lists.executionDepth--;
}

void DeleteLists(Context &context, GLuint first, GLsizei range)
{
    DisplayListState &lists = ListsOf(context);
    for (GLsizei offset = 0; offset < range; offset++) {
        auto found = lists.lists.find(first + static_cast<GLuint>(offset));
        if (found == lists.lists.end())
            continue;
        if (found->second)
            FreeList(context, *found->second);
        lists.lists.erase(found);
    }
}

void FreeLists(Context &context)
{
    DisplayListState &lists = ListsOf(context);
    for (auto &entry : lists.lists) {
        if (entry.second)
            FreeList(context, *entry.second);
    }
    lists.lists.clear();
    if (lists.compiling)
        FreeList(context, *lists.compiling);
}

}  // namespace xodk::graphics::gl
