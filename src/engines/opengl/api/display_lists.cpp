// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Display lists (GL 1.5 §5.4): glNewList, glEndList, glCallList, glCallLists, glGenLists, glDeleteLists, glIsList,
// glListBase and their glGet state. Compiling and running them is state/display_lists.cpp.

#include "engines/opengl/api/api.h"

#include "engines/opengl/state/display_lists.h"
#include <cstring>
#include <xodk/profile/profile.hpp>

namespace xodk::graphics::gl {

namespace {

using Kind = StateValue::Kind;

Context *ContextForCommand()
{
    Context *context = CurrentContext();
    if (context == nullptr || IsInsideBeginEnd(*context))
        return nullptr;
    return context;
}

// The list name number index of glCallLists' names of type is (without the list base); false for a bad type.
bool NameAt(const void *names, GLenum type, GLsizei index, GLuint *name)
{
    const auto *bytes = static_cast<const uint8_t *>(names);
    auto position = static_cast<size_t>(index);
    switch (type) {
    case GL_BYTE:
        *name = static_cast<GLuint>(static_cast<int8_t>(bytes[position]));
        return true;
    case GL_UNSIGNED_BYTE:
        *name = bytes[position];
        return true;
    case GL_SHORT:
    case GL_UNSIGNED_SHORT: {
        uint16_t value;
        std::memcpy(&value, bytes + position * 2, sizeof(value));
        *name = type == GL_SHORT ? static_cast<GLuint>(static_cast<int16_t>(value)) : value;
        return true;
    }
    case GL_INT:
    case GL_UNSIGNED_INT:
    case GL_FLOAT: {
        uint32_t value;
        std::memcpy(&value, bytes + position * 4, sizeof(value));
        if (type == GL_FLOAT) {
            float number;
            std::memcpy(&number, &value, sizeof(number));
            value = static_cast<uint32_t>(static_cast<int32_t>(number));
        }
        *name = value;
        return true;
    }
    case GL_2_BYTES:
        *name = static_cast<GLuint>(bytes[position * 2]) * 256 + bytes[position * 2 + 1];
        return true;
    case GL_3_BYTES:
        *name = (static_cast<GLuint>(bytes[position * 3]) * 256 + bytes[position * 3 + 1]) * 256 + bytes[position * 3 + 2];
        return true;
    case GL_4_BYTES:
        *name = ((static_cast<GLuint>(bytes[position * 4]) * 256 + bytes[position * 4 + 1]) * 256 + bytes[position * 4 + 2]) * 256
                + bytes[position * 4 + 3];
        return true;
    default:
        return false;
    }
}

}  // namespace

bool QueryDisplayListState(Context &context, GLenum name, StateValue &value)
{
    const DisplayListState &lists = *context.objects.lists;
    switch (name) {
    case GL_LIST_INDEX:
        value.Set(Kind::INTEGER, {static_cast<double>(lists.compilingName)});
        return true;
    case GL_LIST_MODE:
        value.Set(Kind::INTEGER, {lists.compilingName != 0 ? static_cast<double>(lists.compileMode) : 0.0});
        return true;
    case GL_LIST_BASE:
        value.Set(Kind::INTEGER, {static_cast<double>(lists.base)});
        return true;
    case GL_MAX_LIST_NESTING:
        value.Set(Kind::INTEGER, {MAX_LIST_NESTING});
        return true;
    default:
        return false;
    }
}

extern "C" void APIENTRY glNewList(GLuint name, GLenum mode)
{
    GuardAllocations([&] {
        Context *context = ContextForCommand();
        if (context == nullptr)
            return;
        if (name == 0) {
            RecordError(*context, GL_INVALID_VALUE);
            return;
        }
        if (mode != GL_COMPILE && mode != GL_COMPILE_AND_EXECUTE) {
            RecordError(*context, GL_INVALID_ENUM);
            return;
        }
        if (context->objects.lists->compilingName != 0) {
            RecordError(*context, GL_INVALID_OPERATION);
            return;
        }
        BeginList(*context, name, mode);
    });
}

extern "C" void APIENTRY glEndList()
{
    GuardAllocations([&] {
        Context *context = ContextForCommand();
        if (context == nullptr)
            return;
        if (context->objects.lists->compilingName == 0) {
            RecordError(*context, GL_INVALID_OPERATION);
            return;
        }
        EndList(*context);
    });
}

extern "C" void APIENTRY glCallList(GLuint name)
{
    profile::DrawCallSite callSite(__builtin_return_address(0));
    GuardAllocations([&] {
        if (RecordInList([=] { glCallList(name); }))
            return;
        Context *context = ContextForCommand();
        if (context != nullptr)
            CallList(*context, name);
    });
}

extern "C" void APIENTRY glCallLists(GLsizei count, GLenum type, const void *names)
{
    profile::DrawCallSite callSite(__builtin_return_address(0));
    GuardAllocations([&] {
        Context *context = ContextForCommand();
        if (context == nullptr)
            return;
        if (count < 0) {
            RecordError(*context, GL_INVALID_VALUE);
            return;
        }
        GLuint first = 0;
        if (count > 0 && !NameAt(names, type, 0, &first)) {
            RecordError(*context, GL_INVALID_ENUM);
            return;
        }
        // The names are read now; the list base applies when the lists run (GL 1.5 §5.4).
        for (GLsizei index = 0; index < count; index++) {
            GLuint name = 0;
            static_cast<void>(NameAt(names, type, index, &name));
            if (RecordInList([=] {
                    if (Context *current = CurrentContext())
                        CallList(*current, current->objects.lists->base + name);
                }))
                continue;
            CallList(*context, context->objects.lists->base + name);
        }
    });
}

extern "C" GLuint APIENTRY glGenLists(GLsizei range)
{
    return GuardAllocations<GLuint>(0u, [&]() -> GLuint {
        Context *context = ContextForCommand();
        if (context == nullptr)
            return 0;
        if (range < 0) {
            RecordError(*context, GL_INVALID_VALUE);
            return 0;
        }
        if (range == 0)
            return 0;
        auto &lists = context->objects.lists->lists;
        // The first run of range unused names.
        GLuint first = 1;
        for (GLuint name = 1; name - first < static_cast<GLuint>(range); name++) {
            if (lists.contains(name))
                first = name + 1;
        }
        for (GLuint name = first; name < first + static_cast<GLuint>(range); name++)
            lists[name] = std::make_unique<DisplayList>();
        return first;
    });
}

extern "C" void APIENTRY glDeleteLists(GLuint first, GLsizei range)
{
    Context *context = ContextForCommand();
    if (context == nullptr)
        return;
    if (range < 0) {
        RecordError(*context, GL_INVALID_VALUE);
        return;
    }
    DeleteLists(*context, first, range);
}

extern "C" GLboolean APIENTRY glIsList(GLuint name)
{
    Context *context = ContextForCommand();
    if (context == nullptr)
        return GL_FALSE;
    return context->objects.lists->lists.contains(name) ? GL_TRUE : GL_FALSE;
}

extern "C" void APIENTRY glListBase(GLuint base)
{
    if (RecordInList([=] { glListBase(base); }))
        return;
    if (Context *context = ContextForCommand())
        context->objects.lists->base = base;
}

}  // namespace xodk::graphics::gl
