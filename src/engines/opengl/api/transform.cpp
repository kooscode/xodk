// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Coordinate transformations (GL 1.5 §2.11): the viewport and depth range, and the model-view, projection and texture
// matrix stacks, with cglm's matrix functions (column-major, as GL's).

#include "engines/opengl/api/api.h"

#include "engines/opengl/state/display_lists.h"
#include <algorithm>
#include <array>
#include <cstring>

namespace xodk::graphics::gl {

namespace {

// The context for a command outside glBegin/glEnd, or null.
Context *ContextForCommand()
{
    Context *context = CurrentContext();
    if (context == nullptr || IsInsideBeginEnd(*context))
        return nullptr;
    return context;
}

// The matrix glMatrixMode chose, and the state group it is in.
mat4 &CurrentMatrix(Context &context, Dirty *group)
{
    TransformState &transform = context.state.transform;
    // The program matrices.
    if (int program = ProgramMatrixIndex(transform.matrixMode); program >= 0) {
        *group = Dirty::PROGRAM_CONSTANTS;
        return transform.program[program].Top();
    }
    switch (transform.matrixMode) {
    case GL_PROJECTION:
        *group = Dirty::TRANSFORM;
        return transform.projection.Top();
    case GL_TEXTURE:
        *group = Dirty::TEXTURE_MATRICES;
        return transform.texture[transform.activeTextureUnit].Top();
    default:
        *group = Dirty::TRANSFORM;
        return transform.modelView.Top();
    }
}

// Runs change on the current matrix and marks its group dirty when the matrix changed: renderers load the same matrix
// again for each batch, and each such load sent the whole transform (the Quake3 port's transform group went with 61%
// of its draws).
template <typename Change>
void ChangeCurrentMatrix(Change change)
{
    Context *context = ContextForCommand();
    if (context == nullptr)
        return;
    Dirty group = Dirty::TRANSFORM;
    mat4 &current = CurrentMatrix(*context, &group);
    mat4 before;
    std::memcpy(before, current, sizeof(mat4));
    change(current);
    if (std::memcmp(before, current, sizeof(mat4)) != 0)
        context->MarkDirty(group);
}

// The current matrix times matrix (GL's order: the new transformation applies first).
void MultiplyCurrentMatrix(mat4 matrix)
{
    ChangeCurrentMatrix([matrix](mat4 &current) {
        mat4 product;
        glm_mat4_mul(current, matrix, product);
        glm_mat4_copy(product, current);
    });
}

// 16 values in column order (GL's) or row order (the transpose functions of GL 1.3) as a matrix.
template <typename Value>
void MatrixFromValues(const Value *values, bool rows, mat4 matrix)
{
    for (int column = 0; column < 4; column++) {
        for (int row = 0; row < 4; row++)
            matrix[column][row] = static_cast<float>(rows ? values[row * 4 + column] : values[column * 4 + row]);
    }
}

template <typename Value>
void LoadMatrix(const Value *values, bool rows)
{
    if (values == nullptr)
        return;
    ChangeCurrentMatrix([values, rows](mat4 &current) {
        MatrixFromValues(values, rows, current);
    });
}

template <typename Value>
void MultiplyMatrix(const Value *values, bool rows)
{
    if (values == nullptr)
        return;
    mat4 matrix;
    MatrixFromValues(values, rows, matrix);
    MultiplyCurrentMatrix(matrix);
}

template <int DEPTH>
bool PushStack(MatrixStack<DEPTH> &stack)
{
    if (stack.depth == DEPTH)
        return false;
    glm_mat4_copy(stack.Top(), stack.entries[stack.depth]);
    stack.depth++;
    return true;
}

template <int DEPTH>
bool PopStack(MatrixStack<DEPTH> &stack, bool &changed)
{
    if (stack.depth == 1)
        return false;
    changed = std::memcmp(stack.entries[stack.depth - 1], stack.entries[stack.depth - 2], sizeof(mat4)) != 0;
    stack.depth--;
    return true;
}

void Translate(float x, float y, float z)
{
    ChangeCurrentMatrix([x, y, z](mat4 &current) {
        vec3 offset = {x, y, z};
        glm_translate(current, offset);
    });
}

// angle in degrees about the axis (x, y, z), which cglm normalises.
void Rotate(float angle, float x, float y, float z)
{
    ChangeCurrentMatrix([angle, x, y, z](mat4 &current) {
        vec3 axis = {x, y, z};
        glm_rotate(current, glm_rad(angle), axis);
    });
}

void Scale(float x, float y, float z)
{
    ChangeCurrentMatrix([x, y, z](mat4 &current) {
        vec3 factors = {x, y, z};
        glm_scale(current, factors);
    });
}

void SetDepthRange(float zNear, float zFar)
{
    Context *context = ContextForCommand();
    if (context == nullptr)
        return;
    GLfloat *range = context->state.transform.depthRange;
    float nearValue = std::clamp(zNear, 0.0f, 1.0f);
    float farValue = std::clamp(zFar, 0.0f, 1.0f);
    if (range[0] == nearValue && range[1] == farValue)
        return;
    range[0] = nearValue;
    range[1] = farValue;
    context->MarkDirty(Dirty::VIEWPORT);
    context->MarkDirty(Dirty::TRANSFORM);
}

}  // namespace

// --- The viewport and the depth range

extern "C" void APIENTRY glViewport(GLint x, GLint y, GLsizei width, GLsizei height)
{
    if (RecordInList([=] { glViewport(x, y, width, height); }))
        return;
    Context *context = CurrentContext();
    if (context == nullptr)
        return;
    if (IsInsideBeginEnd(*context))
        return;
    if (width < 0 || height < 0) {
        RecordError(*context, GL_INVALID_VALUE);
        return;
    }
    GLint *viewport = context->state.transform.viewport;
    GLsizei clampedWidth = std::min(width, MAX_VIEWPORT_SIDE);
    GLsizei clampedHeight = std::min(height, MAX_VIEWPORT_SIDE);
    if (viewport[0] == x && viewport[1] == y && viewport[2] == clampedWidth && viewport[3] == clampedHeight)
        return;
    viewport[0] = x;
    viewport[1] = y;
    viewport[2] = clampedWidth;
    viewport[3] = clampedHeight;
    context->MarkDirty(Dirty::TRANSFORM);
    // The draws' window clip is the viewport cut to the scissor box (emit/emitter.h, DrawClipRectangle).
    context->MarkDirty(Dirty::SCISSOR);
}

extern "C" void APIENTRY glDepthRange(GLclampd zNear, GLclampd zFar)
{
    if (RecordInList([=] { glDepthRange(zNear, zFar); }))
        return;
    SetDepthRange(static_cast<float>(zNear), static_cast<float>(zFar));
}

extern "C" void APIENTRY glDepthRangef(GLfloat zNear, GLfloat zFar)
{
    if (RecordInList([=] { glDepthRangef(zNear, zFar); }))
        return;
    SetDepthRange(zNear, zFar);
}

// --- The matrix stacks

extern "C" void APIENTRY glMatrixMode(GLenum mode)
{
    if (RecordInList([=] { glMatrixMode(mode); }))
        return;
    Context *context = CurrentContext();
    if (context == nullptr)
        return;
    if (IsInsideBeginEnd(*context))
        return;
    if (mode != GL_MODELVIEW && mode != GL_PROJECTION && mode != GL_TEXTURE && ProgramMatrixIndex(mode) < 0) {
        RecordError(*context, GL_INVALID_ENUM);
        return;
    }
    context->state.transform.matrixMode = mode;
}

extern "C" void APIENTRY glPushMatrix()
{
    if (RecordInList([=] { glPushMatrix(); }))
        return;
    Context *context = CurrentContext();
    if (context == nullptr)
        return;
    if (IsInsideBeginEnd(*context))
        return;
    TransformState &transform = context->state.transform;
    bool pushed = false;
    if (int program = ProgramMatrixIndex(transform.matrixMode); program >= 0)
        pushed = PushStack(transform.program[program]);
    else if (transform.matrixMode == GL_PROJECTION)
        pushed = PushStack(transform.projection);
    else if (transform.matrixMode == GL_TEXTURE)
        pushed = PushStack(transform.texture[transform.activeTextureUnit]);
    else
        pushed = PushStack(transform.modelView);
    if (!pushed)
        RecordError(*context, GL_STACK_OVERFLOW);
}

extern "C" void APIENTRY glPopMatrix()
{
    if (RecordInList([=] { glPopMatrix(); }))
        return;
    Context *context = CurrentContext();
    if (context == nullptr)
        return;
    if (IsInsideBeginEnd(*context))
        return;
    TransformState &transform = context->state.transform;
    bool popped = false;
    // A push and pop around a draw that left the matrix as it was changes nothing.
    bool changed = false;
    Dirty group = Dirty::TRANSFORM;
    if (int program = ProgramMatrixIndex(transform.matrixMode); program >= 0) {
        popped = PopStack(transform.program[program], changed);
        group = Dirty::PROGRAM_CONSTANTS;
    } else if (transform.matrixMode == GL_PROJECTION) {
        popped = PopStack(transform.projection, changed);
    } else if (transform.matrixMode == GL_TEXTURE) {
        popped = PopStack(transform.texture[transform.activeTextureUnit], changed);
        group = Dirty::TEXTURE_MATRICES;
    } else {
        popped = PopStack(transform.modelView, changed);
    }
    if (!popped) {
        RecordError(*context, GL_STACK_UNDERFLOW);
        return;
    }
    if (changed)
        context->MarkDirty(group);
}

extern "C" void APIENTRY glLoadIdentity()
{
    if (RecordInList([=] { glLoadIdentity(); }))
        return;
    ChangeCurrentMatrix([](mat4 &current) {
        glm_mat4_identity(current);
    });
}

extern "C" void APIENTRY glLoadMatrixf(const GLfloat *matrix)
{
    if (matrix == nullptr)
        return;
    std::array<GLfloat, 16> copy;
    std::copy(matrix, matrix + 16, copy.begin());
    if (RecordInList([=] { glLoadMatrixf(copy.data()); }))
        return;
    LoadMatrix(matrix, false);
}

extern "C" void APIENTRY glLoadMatrixd(const GLdouble *matrix)
{
    if (matrix == nullptr)
        return;
    std::array<GLdouble, 16> copy;
    std::copy(matrix, matrix + 16, copy.begin());
    if (RecordInList([=] { glLoadMatrixd(copy.data()); }))
        return;
    LoadMatrix(matrix, false);
}

extern "C" void APIENTRY glLoadTransposeMatrixf(const GLfloat *matrix)
{
    if (matrix == nullptr)
        return;
    std::array<GLfloat, 16> copy;
    std::copy(matrix, matrix + 16, copy.begin());
    if (RecordInList([=] { glLoadTransposeMatrixf(copy.data()); }))
        return;
    LoadMatrix(matrix, true);
}

extern "C" void APIENTRY glLoadTransposeMatrixd(const GLdouble *matrix)
{
    if (matrix == nullptr)
        return;
    std::array<GLdouble, 16> copy;
    std::copy(matrix, matrix + 16, copy.begin());
    if (RecordInList([=] { glLoadTransposeMatrixd(copy.data()); }))
        return;
    LoadMatrix(matrix, true);
}

extern "C" void APIENTRY glMultMatrixf(const GLfloat *matrix)
{
    if (matrix == nullptr)
        return;
    std::array<GLfloat, 16> copy;
    std::copy(matrix, matrix + 16, copy.begin());
    if (RecordInList([=] { glMultMatrixf(copy.data()); }))
        return;
    MultiplyMatrix(matrix, false);
}

extern "C" void APIENTRY glMultMatrixd(const GLdouble *matrix)
{
    if (matrix == nullptr)
        return;
    std::array<GLdouble, 16> copy;
    std::copy(matrix, matrix + 16, copy.begin());
    if (RecordInList([=] { glMultMatrixd(copy.data()); }))
        return;
    MultiplyMatrix(matrix, false);
}

extern "C" void APIENTRY glMultTransposeMatrixf(const GLfloat *matrix)
{
    if (matrix == nullptr)
        return;
    std::array<GLfloat, 16> copy;
    std::copy(matrix, matrix + 16, copy.begin());
    if (RecordInList([=] { glMultTransposeMatrixf(copy.data()); }))
        return;
    MultiplyMatrix(matrix, true);
}

extern "C" void APIENTRY glMultTransposeMatrixd(const GLdouble *matrix)
{
    if (matrix == nullptr)
        return;
    std::array<GLdouble, 16> copy;
    std::copy(matrix, matrix + 16, copy.begin());
    if (RecordInList([=] { glMultTransposeMatrixd(copy.data()); }))
        return;
    MultiplyMatrix(matrix, true);
}

// --- Transformations

extern "C" void APIENTRY glTranslatef(GLfloat x, GLfloat y, GLfloat z)
{
    if (RecordInList([=] { glTranslatef(x, y, z); }))
        return;
    Translate(x, y, z);
}

extern "C" void APIENTRY glTranslated(GLdouble x, GLdouble y, GLdouble z)
{
    if (RecordInList([=] { glTranslated(x, y, z); }))
        return;
    Translate(static_cast<float>(x), static_cast<float>(y), static_cast<float>(z));
}

extern "C" void APIENTRY glRotatef(GLfloat angle, GLfloat x, GLfloat y, GLfloat z)
{
    if (RecordInList([=] { glRotatef(angle, x, y, z); }))
        return;
    Rotate(angle, x, y, z);
}

extern "C" void APIENTRY glRotated(GLdouble angle, GLdouble x, GLdouble y, GLdouble z)
{
    if (RecordInList([=] { glRotated(angle, x, y, z); }))
        return;
    Rotate(static_cast<float>(angle), static_cast<float>(x), static_cast<float>(y), static_cast<float>(z));
}

extern "C" void APIENTRY glScalef(GLfloat x, GLfloat y, GLfloat z)
{
    if (RecordInList([=] { glScalef(x, y, z); }))
        return;
    Scale(x, y, z);
}

extern "C" void APIENTRY glScaled(GLdouble x, GLdouble y, GLdouble z)
{
    if (RecordInList([=] { glScaled(x, y, z); }))
        return;
    Scale(static_cast<float>(x), static_cast<float>(y), static_cast<float>(z));
}

extern "C" void APIENTRY glOrtho(GLdouble left, GLdouble right, GLdouble bottom, GLdouble top, GLdouble zNear, GLdouble zFar)
{
    if (RecordInList([=] { glOrtho(left, right, bottom, top, zNear, zFar); }))
        return;
    Context *context = ContextForCommand();
    if (context == nullptr)
        return;
    if (left == right || bottom == top || zNear == zFar) {
        RecordError(*context, GL_INVALID_VALUE);
        return;
    }
    mat4 projection;
    glm_ortho(static_cast<float>(left), static_cast<float>(right), static_cast<float>(bottom), static_cast<float>(top), static_cast<float>(zNear),
              static_cast<float>(zFar), projection);
    MultiplyCurrentMatrix(projection);
}

extern "C" void APIENTRY glFrustum(GLdouble left, GLdouble right, GLdouble bottom, GLdouble top, GLdouble zNear, GLdouble zFar)
{
    if (RecordInList([=] { glFrustum(left, right, bottom, top, zNear, zFar); }))
        return;
    Context *context = ContextForCommand();
    if (context == nullptr)
        return;
    if (zNear <= 0.0 || zFar <= 0.0 || left == right || bottom == top || zNear == zFar) {
        RecordError(*context, GL_INVALID_VALUE);
        return;
    }
    mat4 projection;
    glm_frustum(static_cast<float>(left), static_cast<float>(right), static_cast<float>(bottom), static_cast<float>(top), static_cast<float>(zNear),
                static_cast<float>(zFar), projection);
    MultiplyCurrentMatrix(projection);
}

}  // namespace xodk::graphics::gl
