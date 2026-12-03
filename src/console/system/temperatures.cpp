// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The CPU's and the board's temperatures, read on the SMBus. Consoles before the 1.6 have an ADM1032 sensor (SMBus
// address 0x98: register 0x00 its own temperature, on the board beside the GPU; 0x01 the CPU's, from the diode inside
// it). The 1.6 has none: its system management controller reports both (SMBus address 0x20, registers 0x09 the CPU, 0x0A
// the board). Both give whole degrees Celsius. See https://xboxdevwiki.net/SMBus and https://xboxdevwiki.net/PIC.

#include <xodk/console/system.hpp>
#include "runtime/kernel/kernel.h"

namespace xodk::console::system {

namespace {

constexpr UCHAR SENSOR_ADDRESS = 0x98;
constexpr UCHAR SENSOR_BOARD_REGISTER = 0x00;
constexpr UCHAR SENSOR_CPU_REGISTER = 0x01;
constexpr UCHAR SMC_ADDRESS = 0x20;
constexpr UCHAR SMC_CPU_REGISTER = 0x09;
constexpr UCHAR SMC_BOARD_REGISTER = 0x0A;

// Reads one byte register of the device at address; nothing when the device does not answer.
std::optional<int> ReadByteRegister(UCHAR address, UCHAR byteRegister)
{
    ULONG value = 0;
    if (!NT_SUCCESS(HalReadSMBusValue(address, byteRegister, FALSE, &value)))
        return std::nullopt;
    // The sensor's registers are two's complement; the controller's never go below zero.
    return static_cast<int>(static_cast<int8_t>(value & 0xFF));
}

std::optional<Temperatures> ReadPair(UCHAR address, UCHAR cpuRegister, UCHAR boardRegister)
{
    std::optional<int> cpu = ReadByteRegister(address, cpuRegister);
    if (!cpu)
        return std::nullopt;
    std::optional<int> board = ReadByteRegister(address, boardRegister);
    if (!board)
        return std::nullopt;
    return Temperatures{*cpu, *board};
}

}  // namespace

std::optional<Temperatures> GetTemperatures()
{
    std::optional<Temperatures> fromSensor = ReadPair(SENSOR_ADDRESS, SENSOR_CPU_REGISTER, SENSOR_BOARD_REGISTER);
    if (fromSensor)
        return fromSensor;
    return ReadPair(SMC_ADDRESS, SMC_CPU_REGISTER, SMC_BOARD_REGISTER);
}

}  // namespace xodk::console::system
