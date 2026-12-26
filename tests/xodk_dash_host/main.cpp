// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// XODK Dash's settings-file editing and debugger line (sdk/tools/xodk_dash/extension_settings.cpp on XODK's INI
// documents, debugger_line.cpp), on the
// build machine: turning extensions on and off in oxos_extensions.ini and setting the debugger's address in oxos_gdb.ini,
// keeping every other line, comment and line ending; the DEBUGGER line under the logo from oxos_gdb's status line; and
// the title folders in xodk_dash.ini; and OXOS's version text. Each
// check prints "xodk_dash_host: PASS name" or "xodk_dash_host: FAIL name" with the text it got; the exit status is the
// number of failures.

#include "dash_settings.hpp"
#include "debugger_line.hpp"
#include "extensions.hpp"
#include "extension_settings.hpp"

#include <cstdio>
#include <string>

namespace ini = xodk::runtime::files::ini;

namespace {

int failures = 0;

void Check(const std::string &name, const std::string &got, const std::string &wanted)
{
    if (got == wanted) {
        std::printf("xodk_dash_host: PASS %s\n", name.c_str());
        return;
    }
    failures++;
    std::printf("xodk_dash_host: FAIL %s\n--- got:\n%s\n--- wanted:\n%s\n", name.c_str(), got.c_str(), wanted.c_str());
}

void Check(const std::string &name, bool passed)
{
    Check(name, passed ? "yes" : "no", "yes");
}

// oxos_extensions.ini as OXOS ships it, in its shape: a comment block, then one section per extension.
const std::string EXTENSIONS = "; OXOS kernel extensions\n"
                               "; enabled = yes loads it before each title\n"
                               "\n"
                               "[oxos_gdb]\n"
                               "extension = oxos_gdb.xos\n"
                               "enabled = no   ; the debugger\n"
                               "logging_enabled = no\n"
                               "\n"
                               "[oxos_trainers]\n"
                               "extension = oxos_trainers.xos\n"
                               "enabled = yes\n"
                               "logging_enabled = no\n";

// oxos_extensions.ini's text after turning an extension on or off, as the dash's APPLY does.
std::string SetExtensionEnabled(const std::string &text, const std::string &name, const std::string &file, bool enabled)
{
    ini::Document settings = ini::Document::ParseText(text);
    if (!dash::extension_settings::SetExtensionEnabled(&settings, name, file, enabled))
        return "error: the names do not fit";
    return settings.WriteText();
}

std::string GetValue(const std::string &text, const std::string &section, const std::string &key)
{
    return ini::Document::ParseText(text).GetStringValue(section, key, "missing");
}

void CheckExtensions()
{
    std::string on = SetExtensionEnabled(EXTENSIONS, "oxos_gdb", "oxos_gdb.xos", true);
    Check("enable keeps everything else", on,
          "; OXOS kernel extensions\n; enabled = yes loads it before each title\n\n[oxos_gdb]\nextension = oxos_gdb.xos\n"
          "enabled = yes   ; the debugger\nlogging_enabled = no\n\n[oxos_trainers]\nextension = oxos_trainers.xos\nenabled = yes\n"
          "logging_enabled = no\n");
    std::string off = SetExtensionEnabled(EXTENSIONS, "OXOS_Trainers", "oxos_trainers.xos", false);
    Check("disable by name in any case", GetValue(off, "oxos_trainers", "enabled"), "no");
    Check("disable leaves the other section", GetValue(off, "oxos_gdb", "enabled"), "no");
    Check("on and off again is the file as it was",
          SetExtensionEnabled(SetExtensionEnabled(EXTENSIONS, "oxos_trainers", "oxos_trainers.xos", false), "oxos_trainers", "oxos_trainers.xos", true),
          EXTENSIONS);

    std::string added = SetExtensionEnabled(EXTENSIONS, "my_hook", "my_hook.xos", true);
    Check("an unlisted extension gets a section at the end", added,
          EXTENSIONS + "\n[my_hook]\nextension = my_hook.xos\nenabled = yes\n");

    std::string noEnabledLine = "[oxos_gdb]\nextension = oxos_gdb.xos\n\n[other]\nextension = other.xos\n";
    Check("a section without an enabled line gets one after its settings", SetExtensionEnabled(noEnabledLine, "oxos_gdb", "oxos_gdb.xos", true),
          "[oxos_gdb]\nextension = oxos_gdb.xos\nenabled = yes\n\n[other]\nextension = other.xos\n");

    std::string windows = "[oxos_gdb]\r\nextension = oxos_gdb.xos\r\nenabled = no\r\n";
    Check("Windows line endings stay", SetExtensionEnabled(windows, "oxos_gdb", "oxos_gdb.xos", true),
          "[oxos_gdb]\r\nextension = oxos_gdb.xos\r\nenabled = yes\r\n");
    Check("new lines take the file's endings", SetExtensionEnabled(windows, "my_hook", "my_hook.xos", true),
          windows + "\r\n[my_hook]\r\nextension = my_hook.xos\r\nenabled = yes\r\n");
    Check("an unfinished last line is finished first", SetExtensionEnabled("[a]\nenabled = no", "b", "b.xos", true),
          "[a]\nenabled = no\n\n[b]\nextension = b.xos\nenabled = yes\n");
    Check("an empty file gets the section", SetExtensionEnabled("", "oxos_gdb", "oxos_gdb.xos", true),
          "[oxos_gdb]\nextension = oxos_gdb.xos\nenabled = yes\n");
    Check("a name the file cannot hold", SetExtensionEnabled("", "bad]name", "bad.xos", true), "error: the names do not fit");
}

// oxos_gdb.ini: settings with no section.
const std::string DEBUGGER = "; oxos_gdb settings\nname = oxos-gdb\nport = 2159\nstatic_ip =\nwait_for_gdb = no\n";

// oxos_gdb.ini's text after the IP ADDRESS tab sets the debugger's fixed address ("" for DHCP), as SaveDebugger does.
std::string SetStaticAddress(const std::string &text, const std::string &address)
{
    ini::Document settings = ini::Document::ParseText(text);
    if (settings.SetValue("", "static_ip", address) != ini::Result::SUCCESS)
        return "error";
    return settings.WriteText();
}

void CheckDebuggerAddress()
{
    Check("a static address", SetStaticAddress(DEBUGGER, "192.0.2.10"),
          "; oxos_gdb settings\nname = oxos-gdb\nport = 2159\nstatic_ip = 192.0.2.10\nwait_for_gdb = no\n");
    Check("back to DHCP", SetStaticAddress(SetStaticAddress(DEBUGGER, "192.0.2.10"), ""), DEBUGGER);
    Check("the value reads back", GetValue(SetStaticAddress(DEBUGGER, "192.0.2.10"), "", "static_ip"), "192.0.2.10");
    Check("a missing line goes after the last setting", SetStaticAddress("; comment\nname = kit\n", "192.0.2.10"),
          "; comment\nname = kit\nstatic_ip = 192.0.2.10\n");
    Check("an empty file gets the line", SetStaticAddress("", "192.0.2.10"), "static_ip = 192.0.2.10\n");
    Check("a section's key is not the top's", GetValue("[other]\nstatic_ip = 192.0.2.1\n", "", "static_ip"), "missing");
}

// The debugger's line for facts, as Describe writes it.
std::string Describe(const dash::debugger_line::Facts &facts)
{
    std::string line = "what the string held before";
    dash::debugger_line::Describe(facts, line);
    return line;
}

void CheckDebuggerLine()
{
    using dash::debugger_line::Facts;
    Check("not loaded", Describe(Facts{false, "oxos-gdb.local 192.0.2.10:2159", "oxos-gdb", ""}), "DEBUGGER: DISABLED");
    Check("an address", Describe(Facts{true, "oxos-gdb.local 192.0.2.10:2159", "oxos-gdb", ""}), "DEBUGGER: oxos-gdb.local / 192.0.2.10");
    Check("another port", Describe(Facts{true, "kit.local 192.0.2.10:3000", "kit", ""}), "DEBUGGER: kit.local / 192.0.2.10:3000");
    Check("no address yet", Describe(Facts{true, "oxos-gdb.local", "oxos-gdb", ""}), "DEBUGGER: oxos-gdb.local");
    Check("serial only", Describe(Facts{true, "serial", "oxos-gdb", ""}), "DEBUGGER: SERIAL");
    Check("an older kernel: the name", Describe(Facts{true, "", "kit", ""}), "DEBUGGER: kit.local");
    Check("an older kernel: the fixed address", Describe(Facts{true, "", "kit", "192.0.2.10/24 gateway 192.0.2.1"}), "DEBUGGER: kit.local / 192.0.2.10");
}

// A Transports in one line, for comparing: "ADDRESS|serial|attached OVER".
std::string Summarise(const dash::debugger_line::Transports &transports)
{
    return std::string(transports.address) + "|" + (transports.serial ? "serial" : "") + "|" + (transports.attached ? "attached " : "") +
           std::string(transports.attachedOver);
}

void CheckDebuggerTransports()
{
    using dash::debugger_line::DescribeTransports;
    using dash::debugger_line::Facts;
    namespace bits = dash::extensions;
    const std::string status = "oxos-gdb.local 192.0.2.10:2159";
    Check("network only, waiting", Summarise(DescribeTransports(Facts{true, status, "oxos-gdb", "", bits::GDB_NETWORK})), "192.0.2.10||");
    Check("network only, attached: LAN", Summarise(DescribeTransports(Facts{true, status, "oxos-gdb", "", bits::GDB_NETWORK | bits::GDB_ATTACHED})),
          "192.0.2.10||attached LAN");
    Check("serial only, attached: SERIAL", Summarise(DescribeTransports(Facts{true, "serial", "oxos-gdb", "", bits::GDB_SERIAL | bits::GDB_ATTACHED})),
          "|serial|attached SERIAL");
    uint32_t both = bits::GDB_NETWORK | bits::GDB_SERIAL | bits::GDB_ATTACHED;
    Check("both, over serial", Summarise(DescribeTransports(Facts{true, status, "oxos-gdb", "", both | bits::GDB_ON_SERIAL})),
          "192.0.2.10|serial|attached SERIAL");
    Check("both, over the network", Summarise(DescribeTransports(Facts{true, status, "oxos-gdb", "", both | bits::GDB_ON_NETWORK})),
          "192.0.2.10|serial|attached LAN");
    Check("both, a kernel that does not tell", Summarise(DescribeTransports(Facts{true, status, "oxos-gdb", "", both})), "192.0.2.10|serial|attached ");
    Check("another port", std::string(DescribeTransports(Facts{true, "kit.local 192.0.2.10:3000", "kit", "", bits::GDB_NETWORK}).address), "192.0.2.10:3000");
    Check("no address yet", Summarise(DescribeTransports(Facts{true, "oxos-gdb.local", "oxos-gdb", "", bits::GDB_NETWORK})), "||");
    Check("an older kernel: the fixed address", std::string(DescribeTransports(Facts{true, "", "kit", "192.0.2.10/24", 0}).address), "192.0.2.10");
    uint32_t serialHost = bits::GDB_NETWORK | bits::GDB_SERIAL | bits::GDB_SERIAL_HOST;
    Check("a PC on the serial port", DescribeTransports(Facts{true, status, "oxos-gdb", "", serialHost}).serialHost);
    Check("serial on, nobody talking", !DescribeTransports(Facts{true, status, "oxos-gdb", "", bits::GDB_NETWORK | bits::GDB_SERIAL}).serialHost);
    Check("cable out: no address", std::string(DescribeTransports(Facts{true, status, "oxos-gdb", "", bits::GDB_NETWORK, true}).address), "");
    Check("cable out, the line", Describe(Facts{true, status, "oxos-gdb", "", bits::GDB_NETWORK, true}), "DEBUGGER: NO CABLE");
    Check("cable out, serial on, the line", Describe(Facts{true, status, "oxos-gdb", "", bits::GDB_NETWORK | bits::GDB_SERIAL, true}),
          "DEBUGGER: SERIAL");
}

// A settings' folders in one line, the deploy folder marked: "E:\XODK-DEV*|F:\Games".
std::string Summarise(const dash::settings::DashSettings &settings)
{
    std::string text;
    for (size_t index = 0; index < settings.titleFolders.size(); index++)
        text += (index == 0 ? "" : "|") + settings.titleFolders[index] + (index == settings.deployIndex ? "*" : "");
    return text;
}

void CheckTitleFolders()
{
    auto Parse = [](const char *text) {
        return dash::settings::Parse(ini::Document::ParseText(text));
    };
    Check("no file: the default", Summarise(Parse("")), "E:\\XODK-DEV*");
    Check("the first versions' dev_folder", Summarise(Parse("dev_folder = F:\\dev\r\n")), "F:\\dev*");
    Check("title folders in their numbers' order, deploys to the first",
          Summarise(Parse("title_folder2 = F:\\Games\ntitle_folder1 = E:\\XODK-DEV\n")), "E:\\XODK-DEV*|F:\\Games");
    Check("deploy_folder by name", Summarise(Parse("title_folder1 = E:\\XODK-DEV\ntitle_folder2 = F:\\Games\ndeploy_folder = title_folder2\n")),
          "E:\\XODK-DEV|F:\\Games*");
    Check("deploy_folder by path, any case", Summarise(Parse("title_folder1 = E:\\A\ntitle_folder3 = f:/games/\ndeploy_folder = F:\\GAMES\n")),
          "E:\\A|F:\\games*");
    Check("title folders win over dev_folder", Summarise(Parse("dev_folder = E:\\old\ntitle_folder1 = E:\\new ; comment\n")), "E:\\new*");
    Check("a deploy_folder naming no folder: the first", Summarise(Parse("title_folder1 = E:\\A\ndeploy_folder = title_folder9\n")), "E:\\A*");
    dash::settings::DashSettings settings = Parse("title_folder1 = E:\\A\ntitle_folder4 = F:\\B\n");
    Check("the folders' numbers", settings.titleFolderNumbers.size() == 2 && settings.titleFolderNumbers[1] == 4);
    Check("the same folder", dash::settings::IsSameFolder("f:\\Games\\", "F:\\GAMES"));
    Check("an FTP path", dash::settings::ToFtpPath("F:\\Games"), "/F/Games");
}

// OXOS's version from kernel export 445: a version text, or nothing for anything else at that address.
void CheckFtpPassiveSettings()
{
    auto Parse = [](const char *text) {
        return dash::settings::Parse(ini::Document::ParseText(text));
    };
    dash::settings::DashSettings none = Parse("title_folder1 = E:\\A\n");
    Check("no passive settings: any port, the console's address", none.ftpPassiveFirstPort == 0 && none.ftpPassiveAddress.empty());
    dash::settings::DashSettings xemu = Parse("ftp_passive_ports = 12200-12231\nftp_passive_address = 127.0.0.1\n");
    Check("a passive port range", xemu.ftpPassiveFirstPort == 12200 && xemu.ftpPassiveLastPort == 12231);
    Check("a passive address", xemu.ftpPassiveAddress, "127.0.0.1");
    Check("one port", Parse("ftp_passive_ports = 5000-5000\n").ftpPassiveLastPort == 5000);
    Check("a range the wrong way round is ignored", Parse("ftp_passive_ports = 6000-5000\n").ftpPassiveFirstPort == 0);
    Check("port 0 is ignored", Parse("ftp_passive_ports = 0-10\n").ftpPassiveFirstPort == 0);
    Check("a port past 65535 is ignored", Parse("ftp_passive_ports = 65000-70000\n").ftpPassiveFirstPort == 0);
    Check("not a range is ignored", Parse("ftp_passive_ports = 12200\n").ftpPassiveFirstPort == 0);
    Check("a name is not an address", Parse("ftp_passive_address = localhost\n").ftpPassiveAddress.empty());
    Check("a number past 255 is not an address", Parse("ftp_passive_address = 10.0.2.256\n").ftpPassiveAddress.empty());
    Check("three numbers are not an address", Parse("ftp_passive_address = 10.0.2\n").ftpPassiveAddress.empty());
}

void CheckOxosVersion()
{
    using dash::debugger_line::ReadOxosVersion;
    Check("an OXOS release", ReadOxosVersion("0.6.6"), "0.6.6");
    Check("a serial build", ReadOxosVersion("0.6.6-S"), "0.6.6-S");
    Check("a local build", ReadOxosVersion("DEV-S"), "DEV-S");
    Check("no export", ReadOxosVersion(nullptr), "");
    const char code[] = {'\x55', '\x89', '\xe5', '\x83', '\xec', '\x08', '\0'};
    Check("a function's code", ReadOxosVersion(code), "");
    Check("printable but not a version", ReadOxosVersion("U\x89\xe5"), "");
    Check("empty", ReadOxosVersion(""), "");
    char unended[40];
    for (char &character : unended)
        character = '1';
    Check("no NUL within 32 bytes", ReadOxosVersion(unended), "");
}

}  // namespace

int main()
{
    CheckTitleFolders();
    CheckExtensions();
    CheckDebuggerAddress();
    CheckDebuggerLine();
    CheckDebuggerTransports();
    CheckFtpPassiveSettings();
    CheckOxosVersion();
    std::printf("xodk_dash_host: %d failed\n", failures);
    return failures;
}
