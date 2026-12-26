// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// stdin, stdout and stderr for picolibc's stdio. stdout and stderr go to the kernel's debug output (DbgPrint), which
// the debugger shows and OXOS writes to its serial log: a line at a time, or when flushed.
// stdin has no device behind it and reads end of file.

#include "runtime/kernel/kernel.h"
#include <stdio.h>
#include <xodk/profile/profile.hpp>

namespace {

// The longest piece written to the debug output at once; a longer line goes out in pieces. OXOS's DbgPrint formats into
// a 256-byte line, so a piece holds at most 255 characters.
constexpr size_t LINE_LENGTH = 255;

// A stream with the text gathered since its last line end. picolibc locks the stream around every call to it.
struct ConsoleStream {
    FILE file;
    char line[LINE_LENGTH + 1];
    size_t length;
};

ConsoleStream *StreamOf(FILE *file)
{
    return reinterpret_cast<ConsoleStream *>(file);
}

int FlushConsole(FILE *file)
{
    ConsoleStream *stream = StreamOf(file);
    if (stream->length == 0)
        return 0;
    xodk::profile::detail::WriteLog(stream->line, stream->length);
    stream->line[stream->length] = '\0';
    DbgPrint("%s", stream->line);
    stream->length = 0;
    return 0;
}

int PutConsole(char character, FILE *file)
{
    ConsoleStream *stream = StreamOf(file);
    stream->line[stream->length++] = character;
    if (character == '\n' || stream->length == LINE_LENGTH)
        FlushConsole(file);
    return static_cast<unsigned char>(character);
}

int GetNothing(FILE *)
{
    // No input device: stdin is always at its end.
    return _FDEV_EOF;
}

ConsoleStream inputStream = {FDEV_SETUP_STREAM(nullptr, GetNothing, nullptr, _FDEV_SETUP_READ), {}, 0};
ConsoleStream outputStream = {FDEV_SETUP_STREAM(PutConsole, nullptr, FlushConsole, _FDEV_SETUP_WRITE), {}, 0};
ConsoleStream errorStream = {FDEV_SETUP_STREAM(PutConsole, nullptr, FlushConsole, _FDEV_SETUP_WRITE), {}, 0};

}  // namespace

extern "C" {
FILE *const stdin = &inputStream.file;
FILE *const stdout = &outputStream.file;
FILE *const stderr = &errorStream.file;
}
