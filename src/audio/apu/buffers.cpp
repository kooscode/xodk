// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 Ryzee119
// SPDX-FileCopyrightText: 2026 XODK contributors

// Buffers: a static voice's buffer goes to the voice processor as scatter-gather entries, a page each, from a pool of
// MAX_BUFFER_ENTRIES; a stream's buffers go as segment lists (A and B, up to 16 physically contiguous segments each),
// which the voice processor plays in turn, notifying each when it has played.

#include "audio/apu/driver.h"

#include <bitset>

namespace xodk::audio::apu {

namespace {

// The pool of buffer entries: a set bit is taken.
std::bitset<MAX_BUFFER_ENTRIES> takenEntries;

// The most samples one segment holds (its 16-bit length).
constexpr uint32_t MAX_SEGMENT_SAMPLES = 65535;

// Samples an ADPCM block decodes to.
constexpr uint32_t ADPCM_SAMPLES_PER_BLOCK = 64;

void MarkEntries(uint32_t first, uint32_t count, bool taken)
{
    for (uint32_t entry = first; entry < first + count; entry++)
        takenEntries[entry] = taken;
}

// The first run of count free entries, taken; -1 when there is none.
int32_t AllocateBufferEntries(uint32_t count)
{
    PioSection section;
    if (count == 0)
        return -1;
    uint32_t runLength = 0;
    for (uint32_t entry = 0; entry < MAX_BUFFER_ENTRIES; entry++) {
        runLength = takenEntries[entry] ? 0 : runLength + 1;
        if (runLength == count) {
            uint32_t first = entry + 1 - count;
            MarkEntries(first, count, true);
            return static_cast<int32_t>(first);
        }
    }
    return -1;
}

uint32_t PhysicalAddressOf(const void *pointer)
{
    return static_cast<uint32_t>(MmGetPhysicalAddress(const_cast<void *>(pointer)));
}

// The physical address of address and how many of the bytes after it (up to limit) are physically contiguous. Memory
// in the contiguous mapping (0x80000000-0x8FFFFFFF) is contiguous throughout; other memory is followed page by page.
uint32_t ContiguousBytesAt(const uint8_t *address, uint32_t limit, uint32_t *physicalAddress)
{
    *physicalAddress = PhysicalAddressOf(address);
    auto virtualAddress = reinterpret_cast<uintptr_t>(address);
    if (virtualAddress >= 0x80000000 && virtualAddress < 0x90000000)
        return limit;
    uint32_t contiguous = PAGE_SIZE - (*physicalAddress & (PAGE_SIZE - 1));
    if (contiguous > limit)
        contiguous = limit;
    uint32_t expected = *physicalAddress + contiguous;
    while (contiguous < limit) {
        uint32_t next = PhysicalAddressOf(address + contiguous);
        if (next != expected)
            break;
        uint32_t step = PAGE_SIZE - (next & (PAGE_SIZE - 1));
        if (step > limit - contiguous)
            step = limit - contiguous;
        contiguous += step;
        expected += step;
    }
    return contiguous;
}

// Puts buffer in the voice's segment list list (0 A, 1 B) and hands the list to the voice processor.
Result QueueSegments(Voice &voice, const Buffer &buffer, uint32_t list)
{
    uint32_t containerSize = ContainerSizeOf(voice.format);
    uint32_t firstSegment = voice.index * SEGMENTS_PER_VOICE + list * SEGMENTS_PER_LIST;
    uint32_t bytesPerBlock = BlocksToBytes(voice.format, 1);
    uint32_t samplesPerBlock = voice.format.codec == Codec::ADPCM ? ADPCM_SAMPLES_PER_BLOCK : 1;
    uint32_t maxSegmentBytes = BlocksToBytes(voice.format, MAX_SEGMENT_SAMPLES / samplesPerBlock);

    // The segments, worked out before the hardware is touched.
    PrdEntry segments[SEGMENTS_PER_LIST];
    uint32_t count = 0;
    auto *address = static_cast<const uint8_t *>(buffer.data);
    uint32_t remaining = buffer.bytes;
    while (remaining > 0) {
        if (count >= SEGMENTS_PER_LIST)
            return Result::OUT_OF_MEMORY;
        uint32_t physicalAddress;
        uint32_t bytes = ContiguousBytesAt(address, remaining, &physicalAddress);
        if (bytes > maxSegmentBytes)
            bytes = maxSegmentBytes;
        bytes -= bytes % bytesPerBlock;
        if (bytes == 0)
            break;
        address += bytes;
        remaining -= bytes;
        uint32_t samples = BytesToSamples(voice.format, bytes);
        segments[count].physicalAddress = physicalAddress;
        segments[count].lengthAndFormat = (samples & 0xFFFF) | (containerSize << 16) | ((voice.format.channels - 1u) << 18)
                                          | ((voice.format.channels > 1 ? 1u : 0u) << 23);
        count++;
    }

    // Segments are set through a page of 64: the page, then the entry within it.
    for (uint32_t segment = 0; segment < count; segment++) {
        uint32_t absolute = firstSegment + segment;
        if (!WaitForPio(3))
            return Result::TIMED_OUT;
        WriteMethod(PIO_SET_CURRENT_SEGMENT_PAGE, Field(SEGMENT_PAGE, absolute / 64));
        WriteMethod(PIO_SET_SEGMENT_ADDRESS + (absolute % 64) * 8, segments[segment].physicalAddress);
        WriteMethod(PIO_SET_SEGMENT_LENGTH + (absolute % 64) * 8, segments[segment].lengthAndFormat);
    }
    if (!WaitForPio(2))
        return Result::TIMED_OUT;
    notifiers[NotifierOf(voice.index, list)].status = NOTIFICATION_IN_PROGRESS;
    WriteMethod(PIO_SET_CURRENT_VOICE, voice.index);
    WriteMethod(list == 0 ? PIO_SET_VOICE_SEGMENTS_A : PIO_SET_VOICE_SEGMENTS_B, Field(VOICE_SEGMENTS_BASE, firstSegment) | Field(VOICE_SEGMENTS_COUNT, count));
    return Result::SUCCESS;
}

// Maps buffer as the voice's static buffer: a buffer entry for each page it touches, the buffer starting at its offset
// in the first page, and ending at its last sample (an ADPCM buffer's end offset counts its samples, 64 a block, not its
// blocks: at the block count it played its first 1/64 on a 1.6, tests/apu_adpcm).
Result MapStaticBuffer(Voice &voice, const Buffer &buffer)
{
    uint32_t samples = BytesToSamples(voice.format, buffer.bytes);
    if (samples == 0)
        return Result::SUCCESS;
    auto *address = static_cast<const uint8_t *>(buffer.data);
    uint32_t pages = ((reinterpret_cast<uintptr_t>(address) & (PAGE_SIZE - 1)) + buffer.bytes + PAGE_SIZE - 1) / PAGE_SIZE;
    int32_t first = AllocateBufferEntries(pages);
    if (first < 0)
        return Result::OUT_OF_MEMORY;
    voice.firstBufferEntry = static_cast<uint32_t>(first);
    voice.bufferEntryCount = pages;
    for (uint32_t page = 0; page < pages; page++) {
        PioSection section;
        if (!WaitForPio(2)) {
            FreeBufferEntries(voice.firstBufferEntry, voice.bufferEntryCount);
            voice.bufferEntryCount = 0;
            return Result::TIMED_OUT;
        }
        WriteMethod(PIO_SET_CURRENT_INPUT_ENTRY, voice.firstBufferEntry + page);
        WriteMethod(PIO_SET_INPUT_ENTRY_ADDRESS, PhysicalAddressOf(address + page * PAGE_SIZE) & ~(PAGE_SIZE - 1));
    }
    uint32_t firstPageOffset = PhysicalAddressOf(buffer.data) & (PAGE_SIZE - 1);
    WriteVoiceMethods(voice, {{PIO_SET_VOICE_BUFFER_BASE, voice.firstBufferEntry * PAGE_SIZE + firstPageOffset},
                              {PIO_SET_VOICE_BUFFER_LOOP_OFFSET, 0},
                              {PIO_SET_VOICE_BUFFER_CURRENT_OFFSET, 0},
                              {PIO_SET_VOICE_BUFFER_END_OFFSET, samples - 1}});
    voice.queuedBuffers[0] = &buffer;
    return Result::SUCCESS;
}

}  // namespace

uint32_t BytesToBlocks(const Format &format, uint32_t bytes)
{
    if (format.codec == Codec::ADPCM)
        return bytes / (36u * format.channels);
    uint32_t bytesPerSample = format.bytesPerSample == 3 ? 4 : format.bytesPerSample;
    return bytes / (bytesPerSample * format.channels);
}

uint32_t BytesToSamples(const Format &format, uint32_t bytes)
{
    uint32_t blocks = BytesToBlocks(format, bytes);
    return format.codec == Codec::ADPCM ? blocks * ADPCM_SAMPLES_PER_BLOCK : blocks;
}

uint32_t BlocksToBytes(const Format &format, uint32_t blocks)
{
    if (format.codec == Codec::ADPCM)
        return blocks * 36u * format.channels;
    uint32_t bytesPerSample = format.bytesPerSample == 3 ? 4 : format.bytesPerSample;
    return blocks * bytesPerSample * format.channels;
}

void FreeBufferEntries(uint32_t first, uint32_t count)
{
    PioSection section;
    MarkEntries(first, count, false);
}

void LockBuffer(const Buffer &buffer)
{
    MmLockUnlockBufferPages(const_cast<void *>(buffer.data), buffer.bytes, FALSE);
}

void UnlockBuffer(const Buffer &buffer)
{
    MmLockUnlockBufferPages(const_cast<void *>(buffer.data), buffer.bytes, TRUE);
}

void SetBufferCallback(Voice &voice, BufferCallback callback, void *context)
{
    // The DPC reads the two together.
    KIRQL previous = KeRaiseIrqlToDpcLevel();
    voice.callback = callback;
    voice.callbackContext = context;
    KfLowerIrql(previous);
}

Result QueueBuffer(Voice &voice, const Buffer &buffer)
{
    if (!voice.streaming && (voice.state == VoiceState::PLAYING || voice.state == VoiceState::PAUSED))
        return Result::INVALID_STATE;
    KIRQL previous = KeRaiseIrqlToDpcLevel();
    voice.streaming = true;
    voice.formatWord |= FORMAT_STREAM;
    WriteVoiceMethods(voice, {{PIO_SET_VOICE_FORMAT, voice.formatWord}});
    uint32_t list = voice.queuedBuffers[0] == nullptr ? 0 : (voice.queuedBuffers[1] == nullptr ? 1 : 2);
    if (list == 2) {
        KfLowerIrql(previous);
        return Result::QUEUE_FULL;
    }
    LockBuffer(buffer);
    Result result = QueueSegments(voice, buffer, list);
    if (result != Result::SUCCESS)
        UnlockBuffer(buffer);
    else
        voice.queuedBuffers[list] = &buffer;
    KfLowerIrql(previous);
    return result;
}

Result SubmitBuffer(Voice &voice, const Buffer &buffer)
{
    if (voice.state != VoiceState::STOPPED)
        return Result::INVALID_STATE;
    voice.streaming = false;
    voice.formatWord &= ~FORMAT_STREAM;
    // The buffer before is unmapped and unlocked.
    if (voice.bufferEntryCount > 0) {
        FreeBufferEntries(voice.firstBufferEntry, voice.bufferEntryCount);
        voice.bufferEntryCount = 0;
        for (const Buffer *&queued : voice.queuedBuffers) {
            if (queued == nullptr)
                continue;
            UnlockBuffer(*queued);
            queued = nullptr;
        }
    }
    WriteVoiceMethods(voice, {{PIO_SET_VOICE_FORMAT, voice.formatWord}});
    LockBuffer(buffer);
    Result result = MapStaticBuffer(voice, buffer);
    if (result != Result::SUCCESS)
        UnlockBuffer(buffer);
    return result;
}

}  // namespace xodk::audio::apu
