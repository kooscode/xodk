// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Loading and saving the console's network settings for the IP ADDRESS tab (address_settings.hpp).

#include "address_settings.hpp"

#include <optional>
#include <xodk.hpp>
#include "console_status.hpp"
#include "debugger_line.hpp"

namespace dash::address_settings {

namespace ini = xodk::runtime::files::ini;

namespace {

bool IsSet(const xodk::network::Ipv4Address &address)
{
    return address != xodk::network::ANY_ADDRESS;
}

}  // namespace

Editable Load()
{
    Editable values{false, {}};
    xodk::network::NetworkSettings saved{};
    if (!xodk::network::LoadNetworkSettings(&saved))
        return values;
    values.manual = (saved.flags & xodk::network::SETTINGS_MANUAL_ADDRESS) != 0;
    values.addresses = {saved.manual.address, saved.manual.subnetMask, saved.manual.gateway, saved.manual.primaryDns, saved.manual.secondaryDns};
    if (!values.manual && !IsSet(saved.manual.address) && xodk::network::IsStarted()) {
        xodk::network::InterfaceAddresses now = xodk::network::GetAddresses();
        values.addresses = {now.address, now.subnetMask, now.gateway, now.primaryDns, now.secondaryDns};
    }
    return values;
}

std::string Save(const Editable &values)
{
    xodk::network::NetworkSettings settings{};
    if (!xodk::network::LoadNetworkSettings(&settings))
        return "THE SETTINGS COULD NOT BE READ";
    constexpr uint32_t MANUAL = xodk::network::SETTINGS_MANUAL_ADDRESS | xodk::network::SETTINGS_MANUAL_DNS;
    if (values.manual) {
        const auto &addresses = values.addresses;
        if (!IsSet(addresses[static_cast<int>(Address::ADDRESS)]) || !IsSet(addresses[static_cast<int>(Address::SUBNET_MASK)]))
            return "A FIXED ADDRESS NEEDS AN ADDRESS AND A MASK";
        settings.flags |= MANUAL;
        settings.manual.address = addresses[static_cast<int>(Address::ADDRESS)];
        settings.manual.subnetMask = addresses[static_cast<int>(Address::SUBNET_MASK)];
        settings.manual.gateway = addresses[static_cast<int>(Address::GATEWAY)];
        settings.manual.primaryDns = addresses[static_cast<int>(Address::PRIMARY_DNS)];
        settings.manual.secondaryDns = addresses[static_cast<int>(Address::SECONDARY_DNS)];
    } else {
        // DHCP gives the DNS servers too; the fixed addresses stay saved for the next switch to STATIC.
        settings.flags &= ~MANUAL;
    }
    if (!xodk::network::SaveNetworkSettings(settings))
        return "THE SETTINGS COULD NOT BE WRITTEN";
    return "";
}

DebuggerAddress LoadDebugger()
{
    DebuggerAddress value{false, xodk::network::ANY_ADDRESS};
    ini::Document settings;
    if (ini::Document::LoadFile(console_status::DEBUGGER_SETTINGS_PATH, &settings) == ini::Result::READ_FAILED)
        return value;
    std::string staticAddress = settings.GetStringValue("", "static_ip", "");
    std::string fixed(debugger_line::FirstAddress(staticAddress));
    std::optional<xodk::network::Ipv4Address> address = xodk::network::ParseAddress(fixed);
    if (address && IsSet(*address))
        return DebuggerAddress{true, *address};
    // On DHCP: the address it has now (from its status line), so the tab shows it and STATIC starts from it.
    const console_status::Debugger debugger = console_status::Get().debugger;
    debugger_line::Facts facts{true, debugger.statusText, debugger.name, debugger.staticAddress, debugger.ownBits};
    std::string current(debugger_line::DescribeTransports(facts).address);
    std::optional<xodk::network::Ipv4Address> now = xodk::network::ParseAddress(current.substr(0, current.find(':')));
    if (now)
        value.address = *now;
    return value;
}

std::string SaveDebugger(const DebuggerAddress &value)
{
    if (value.manual && !IsSet(value.address))
        return "THE DEBUGGER'S FIXED ADDRESS IS NOT SET";
    ini::Document settings;
    if (ini::Document::LoadFile(console_status::DEBUGGER_SETTINGS_PATH, &settings) == ini::Result::READ_FAILED)
        return "THE DEBUGGER'S SETTINGS COULD NOT BE READ";
    std::string address = value.manual ? xodk::network::FormatAddress(value.address) : "";
    if (settings.SetValue("", "static_ip", address) != ini::Result::SUCCESS || settings.SaveFile(console_status::DEBUGGER_SETTINGS_PATH) != ini::Result::SUCCESS)
        return "THE DEBUGGER'S SETTINGS COULD NOT BE WRITTEN";
    return "";
}

}  // namespace dash::address_settings
