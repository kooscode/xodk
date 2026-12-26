// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The FTP server (ftp_server.hpp), after RFC 959 with RFC 2389's FEAT, RFC 2428's EPSV and RFC 3659's SIZE, MDTM, REST
// STREAM and MLST/MLSD. Commands: USER PASS SYST FEAT OPTS PWD CWD CDUP TYPE MODE STRU PASV EPSV PORT LIST NLST MLSD
// MLST RETR STOR APPE REST SIZE MDTM DELE MKD RMD RNFR RNTO NOOP ABOR QUIT ALLO and SITE (LAUNCH, REBOOT, POWEROFF,
// DASHBOARD, INFO, TITLES, DEPLOY-FOLDER, FORMAT-EXFAT, DELETE-ALL-PARTITIONS). Always binary. One thread runs the network and accepts clients,
// each client has a thread of its own, the discovery answer one more, and each transfer's disk side one (disk_transfers.hpp).

#include "ftp_server.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <mutex>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>
#include <xodk.hpp>
#include "activity.hpp"
#include "console_status.hpp"
#include "dash_settings.hpp"
#include "extension_settings.hpp"
#include "extensions.hpp"
#include "titles.hpp"
#include "disk_transfers.hpp"
#include "file_system.hpp"

namespace dash::ftp {

using file_system::PathParts;

namespace {

// How long a client may say nothing on its control connection, and a data connection may stall, before it is closed.
constexpr int CONTROL_IDLE_SECONDS = 30 * 60;
constexpr int DATA_STALL_SECONDS = 60;
// How long a passive data connection is waited for.
constexpr int PASSIVE_WAIT_SECONDS = 20;
// The time a reply is given to reach the client before the console reboots, switches off or starts a title.
constexpr auto REPLY_GRACE = std::chrono::milliseconds(300);
constexpr auto NETWORK_RETRY_PAUSE = std::chrono::seconds(2);

std::string ToUpper(std::string text)
{
    for (char &character : text) {
        if (character >= 'a' && character <= 'z')
            character = static_cast<char>(character - 'a' + 'A');
    }
    return text;
}

// --- The sockets the server holds

// Every socket the server opens is listed here, so Stop can close them all and wake the threads waiting on them.
std::mutex socketLock;
std::vector<int> openSockets;
bool stopping = false;  // Stop has run: new sockets are closed at once
int generation = 0;     // counts the starts: a thread of an earlier start ends once it sees a newer one

// Lists socket (a new one, or -1 for none) and returns it; once Stop has run it is closed and -1 returned.
int Track(int socket)
{
    if (socket < 0)
        return socket;
    std::lock_guard lock(socketLock);
    if (stopping) {
        close(socket);
        return -1;
    }
    openSockets.push_back(socket);
    return socket;
}

// Closes a listed socket. One Stop closed already is left alone, since its number may belong to something new.
void CloseSocket(int socket)
{
    if (socket < 0)
        return;
    {
        std::lock_guard lock(socketLock);
        auto found = std::find(openSockets.begin(), openSockets.end(), socket);
        if (found == openSockets.end())
            return;
        openSockets.erase(found);
    }
    close(socket);
}

// Whether the threads of the start numbered serverGeneration should end: Stop ran, or Restart started anew.
bool IsStopping(int serverGeneration)
{
    std::lock_guard lock(socketLock);
    return stopping || generation != serverGeneration;
}

void SetTimeouts(int socket, int seconds)
{
    timeval wait{seconds, 0};
    setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof(wait));
    setsockopt(socket, SOL_SOCKET, SO_SNDTIMEO, &wait, sizeof(wait));
}

// --- The network's state

std::mutex networkLock;
NetworkStatus networkStatus{NetworkState::STARTING, false, 1, {}};

void SetNetworkStatus(const NetworkStatus &status)
{
    {
        std::lock_guard lock(networkLock);
        networkStatus = status;
    }
    MarkChanged();
}

// --- Sessions

std::atomic<int> sessionCount;

// --- What SITE INFO and the "XODK?" discovery question answer

// A fact's value without the characters that separate facts.
std::string FactValue(std::string value)
{
    for (char &character : value) {
        if (character == ';' || character == '\r' || character == '\n')
            character = '_';
    }
    return value;
}

// The dash and the console as NAME=VALUE facts separated by ';' (as MLST's facts are), in this order:
// dash=xodk_dash;version=0.1.8;build=2026-11-28T14:05:31;console=NAME;ip=A.B.C.D;mac=aa:bb:cc:dd:ee:ff;kernel=1.0.5838.1;
// oxos=yes|no;oxos_version=0.6.1-S;dev_folder=E:\XODK-DEV;dev_folder_ftp=/E/XODK-DEV;debugger=none|disabled|failed|installed|connected;debugger_name=NAME;
// debugger_port=2159;wait_for_gdb=yes|no;clients=N
std::string DescribeDash()
{
    console_status::ConsoleStatus status = console_status::Get();
    xodk::network::InterfaceAddresses addresses = xodk::network::GetAddresses();
    const std::array<uint8_t, 6> &mac = addresses.macAddress;
    const char *debugger = console_status::NameDebuggerState(status.debugger.state);
    std::string build = GetBuildTime();
    build[10] = 'T';
    char macText[24];
    std::snprintf(macText, sizeof(macText), "%02x:%02x:%02x:%02x:%02x:%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    const std::string devFolder = settings::Get().devFolder;
    return "dash=xodk_dash;version=" + std::string(VERSION) + ";build=" + build + ";console=" + FactValue(status.consoleName)
           + ";ip=" + xodk::network::FormatAddress(addresses.address) + ";mac=" + macText
           + ";kernel=" + xodk::console::system::FormatKernelVersion(xodk::console::system::GetKernelVersion())
           + ";oxos=" + (status.oxosKernel ? "yes" : "no") + ";oxos_version=" + FactValue(status.oxosVersion) + ";dev_folder=" + FactValue(devFolder)
           + ";dev_folder_ftp=" + FactValue(settings::ToFtpPath(devFolder))
           + ";debugger=" + debugger + ";debugger_name=" + FactValue(status.debugger.name) + ";debugger_port=" + std::to_string(status.debugger.port)
           + ";wait_for_gdb=" + (status.debugger.waitForGdb ? "yes" : "no") + ";clients=" + std::to_string(sessionCount.load());
}

// One client's control connection and what it has set up.
class Session {
public:
    Session(int control, std::string peer) : control(control), peer(std::move(peer)) {}

    void Run()
    {
        Reply(220, "XODK Dash %s (%s)", VERSION, GetBuildTime());
        std::string line;
        while (ReadLine(&line)) {
            if (line.empty())
                continue;
            if (ToUpper(line.substr(0, 4)) == "QUIT") {
                Reply(221, "Bye");
                break;
            }
            Command(line);
        }
        ClosePassive();
    }

    const std::string &Peer() const
    {
        return peer;
    }

private:
    // --- The control connection

    void Reply(int code, const char *format, ...) __attribute__((format(printf, 3, 4)))
    {
        char line[512];
        int length = std::snprintf(line, sizeof(line), "%d ", code);
        va_list arguments;
        va_start(arguments, format);
        length += std::vsnprintf(line + length, sizeof(line) - static_cast<size_t>(length) - 2, format, arguments);
        va_end(arguments);
        if (length > static_cast<int>(sizeof(line)) - 3)
            length = static_cast<int>(sizeof(line)) - 3;
        // Every refusal and failure is logged with the command it answers.
        if (code >= 400)
            Log(LogKind::FAILURE, "%s: %s -> %.*s", peer.c_str(), lastCommand.c_str(), length, line);
        line[length++] = '\r';
        line[length++] = '\n';
        SendAll(control, line, static_cast<size_t>(length));
    }

    static bool SendAll(int socket, const char *data, size_t length)
    {
        while (length > 0) {
            ssize_t sent = send(socket, data, length, 0);
            if (sent <= 0)
                return false;
            data += sent;
            length -= static_cast<size_t>(sent);
        }
        return true;
    }

    // The next command line, without its CR LF; false when the client is gone or sends a line too long.
    bool ReadLine(std::string *line)
    {
        constexpr size_t LONGEST_LINE = 4096;
        for (;;) {
            size_t end = pending.find('\n');
            if (end != std::string::npos) {
                *line = pending.substr(0, end);
                pending.erase(0, end + 1);
                if (!line->empty() && line->back() == '\r')
                    line->pop_back();
                return true;
            }
            char chunk[512];
            ssize_t received = recv(control, chunk, sizeof(chunk), 0);
            if (received <= 0)
                return false;
            pending.append(chunk, static_cast<size_t>(received));
            if (pending.size() > LONGEST_LINE)
                return false;
        }
    }

    // --- Data connections

    void ClosePassive()
    {
        CloseSocket(passive);
        passive = -1;
    }

    // A listening data socket on port (0: one lwIP picks), or -1.
    int ListenForData(uint16_t port, bool reuse)
    {
        int listener = Track(socket(AF_INET, SOCK_STREAM, 0));
        if (listener < 0)
            return -1;
        int on = 1;
        if (reuse)
            setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
        sockaddr_in any{};
        any.sin_family = AF_INET;
        any.sin_addr.s_addr = htonl(INADDR_ANY);
        any.sin_port = htons(port);
        if (bind(listener, reinterpret_cast<sockaddr *>(&any), sizeof(any)) != 0 || listen(listener, 1) != 0) {
            CloseSocket(listener);
            return -1;
        }
        return listener;
    }

    // PASV and EPSV: a listening socket on a port lwIP picks (49152-65535, skipping ports still in TIME_WAIT: a closed
    // data connection keeps its port two minutes, and OXOS's first fixed set of 100 ports ran out copying many small
    // files), or, with ftp_passive_ports set (a console behind NAT, xodk_dash.ini), on the next port of that range, in
    // turn, reused while in TIME_WAIT. ftp_passive_address names the address PASV replies give.
    void Passive(bool extended)
    {
        ClosePassive();
        haveActive = false;
        const settings::DashSettings dashSettings = settings::Get();
        sockaddr_in local{};
        socklen_t localLength = sizeof(local);
        getsockname(control, reinterpret_cast<sockaddr *>(&local), &localLength);
        int listener = -1;
        if (dashSettings.ftpPassiveFirstPort == 0) {
            listener = ListenForData(0, false);
        } else {
            unsigned count = dashSettings.ftpPassiveLastPort - dashSettings.ftpPassiveFirstPort + 1u;
            for (unsigned tried = 0; tried < count && listener < 0; tried++) {
                nextPassiveOffset = (nextPassiveOffset + 1) % count;
                listener = ListenForData(static_cast<uint16_t>(dashSettings.ftpPassiveFirstPort + nextPassiveOffset), true);
            }
        }
        sockaddr_in bound{};
        socklen_t boundLength = sizeof(bound);
        if (listener < 0 || getsockname(listener, reinterpret_cast<sockaddr *>(&bound), &boundLength) != 0) {
            CloseSocket(listener);
            Reply(425, "No data port free");
            return;
        }
        passive = listener;
        unsigned port = ntohs(bound.sin_port);
        uint32_t address = ntohl(local.sin_addr.s_addr);
        in_addr named{};
        if (!dashSettings.ftpPassiveAddress.empty() && inet_pton(AF_INET, dashSettings.ftpPassiveAddress.c_str(), &named) == 1)
            address = ntohl(named.s_addr);
        if (extended)
            Reply(229, "Entering Extended Passive Mode (|||%u|)", port);
        else
            Reply(227, "Entering Passive Mode (%u,%u,%u,%u,%u,%u)", address >> 24, address >> 16 & 255, address >> 8 & 255, address & 255, port >> 8,
                  port & 255);
    }

    // The data connection for a transfer; -1 (and 425 sent) when there is none.
    int OpenData()
    {
        int data = -1;
        if (passive >= 0) {
            fd_set ready;
            FD_ZERO(&ready);
            FD_SET(passive, &ready);
            timeval wait{PASSIVE_WAIT_SECONDS, 0};
            if (select(passive + 1, &ready, nullptr, nullptr, &wait) > 0)
                data = Track(accept(passive, nullptr, nullptr));
            ClosePassive();
        } else if (haveActive) {
            data = Track(socket(AF_INET, SOCK_STREAM, 0));
            if (data >= 0 && connect(data, reinterpret_cast<sockaddr *>(&active), sizeof(active)) != 0) {
                CloseSocket(data);
                data = -1;
            }
            haveActive = false;
        }
        if (data < 0) {
            Reply(425, "Use PASV or PORT first");
            return -1;
        }
        SetTimeouts(data, DATA_STALL_SECONDS);
        return data;
    }

    // --- Paths

    bool Resolve(const std::string &argument, PathParts *parts)
    {
        if (file_system::ResolvePath(folder, argument, parts))
            return true;
        Reply(553, "Invalid path");
        return false;
    }

    // --- Listings

    enum class ListFormat : uint8_t {
        LIST,  // ls -l lines
        NLST,  // names only
        MLSD,  // RFC 3659 facts
    };

    std::string FormatEntry(const file_system::FolderEntry &entry, ListFormat format, time_t now)
    {
        char line[400];
        if (format == ListFormat::NLST) {
            std::snprintf(line, sizeof(line), "%s\r\n", entry.name.c_str());
        } else if (format == ListFormat::MLSD) {
            std::snprintf(line, sizeof(line), "type=%s;size=%lld;modify=%s; %s\r\n", entry.isDirectory ? "dir" : "file", static_cast<long long>(entry.size),
                          file_system::FormatMachineTime(entry.written).c_str(), entry.name.c_str());
        } else {
            std::snprintf(line, sizeof(line), "%s 1 xbox xbox %13lld %s %s\r\n", entry.isDirectory ? "drwxrwxrwx" : "-rw-rw-rw-",
                          static_cast<long long>(entry.size), file_system::FormatListTime(entry.written, now).c_str(), entry.name.c_str());
        }
        return line;
    }

    void SendList(const std::string &argument, ListFormat format)
    {
        // ls options (LIST -la) are skipped.
        std::string path = argument;
        while (!path.empty() && path[0] == '-') {
            size_t space = path.find(' ');
            path = space == std::string::npos ? "" : path.substr(space + 1);
        }
        PathParts parts;
        if (!Resolve(path, &parts))
            return;
        std::vector<file_system::FolderEntry> entries;
        file_system::EntryInfo info = file_system::GetEntryInfo(parts);
        if (info.exists && !info.isDirectory) {
            entries.push_back(file_system::FolderEntry{parts.back(), false, info.size, info.written});
        } else if (!info.exists || file_system::ListFolder(parts, &entries)) {
            Reply(550, "No such folder");
            return;
        }
        int data = OpenData();
        if (data < 0)
            return;
        Reply(150, "Listing %s", file_system::FormatFtpPath(parts).c_str());
        time_t now = std::time(nullptr);
        std::string text;
        for (const file_system::FolderEntry &entry : entries)
            text += FormatEntry(entry, format, now);
        bool sent = SendAll(data, text.data(), text.size());
        CloseSocket(data);
        if (!sent) {
            Reply(426, "Connection lost");
            return;
        }
        Log(LogKind::SUCCESS, "%s listed %s (%u entries)", peer.c_str(), file_system::FormatFtpPath(parts).c_str(), static_cast<unsigned>(entries.size()));
        Reply(226, "%u entries", static_cast<unsigned>(entries.size()));
    }

    void SendFacts(const std::string &argument)
    {
        PathParts parts;
        if (!Resolve(argument, &parts))
            return;
        file_system::EntryInfo info = file_system::GetEntryInfo(parts);
        if (!info.exists) {
            Reply(550, "No such file or folder");
            return;
        }
        char text[400];
        std::snprintf(text, sizeof(text), "250-Listing\r\n type=%s;size=%lld;modify=%s; %s\r\n250 End\r\n", info.isDirectory ? "dir" : "file",
                      static_cast<long long>(info.size), file_system::FormatMachineTime(info.written).c_str(), file_system::FormatFtpPath(parts).c_str());
        SendAll(control, text, std::strlen(text));
    }

    // --- Transfers

    void Retrieve(const std::string &argument)
    {
        PathParts parts;
        if (!Resolve(argument, &parts))
            return;
        int file = parts.size() < 2 ? -1 : open(file_system::FormatDrivePath(parts).c_str(), O_RDONLY);
        if (file < 0) {
            Reply(550, "%s", file_system::DescribeError(std::error_code(parts.size() < 2 ? ENOENT : errno, std::generic_category())).c_str());
            return;
        }
        int64_t offset = restartOffset;
        restartOffset = 0;
        struct stat status{};
        int64_t size = fstat(file, &status) == 0 ? static_cast<int64_t>(status.st_size) : 0;
        if (offset > 0 && lseek(file, static_cast<off_t>(offset), SEEK_SET) < 0) {
            close(file);
            Reply(550, "Cannot start at %lld", static_cast<long long>(offset));
            return;
        }
        int data = OpenData();
        if (data < 0) {
            close(file);
            return;
        }
        bool complete = true;
        int readError = 0;
        {
            // The reader ends and frees its blocks before the file closes.
            DiskReader reader;
            if (!reader.Start(file)) {
                close(file);
                CloseSocket(data);
                Reply(451, "Out of memory");
                return;
            }
            Reply(150, "Sending %s", parts.back().c_str());
            TransferInProgress transfer(false, offset, size, parts.back());
            for (;;) {
                size_t length = 0;
                char *block = reader.TakeBlock(&length);
                if (block == nullptr || length == 0) {
                    complete = block != nullptr;
                    readError = reader.Error();
                    break;
                }
                bool sent = SendAll(data, block, length);
                reader.ReturnBlock();
                if (!sent) {
                    complete = false;
                    break;
                }
                offset += static_cast<int64_t>(length);
                transfer.Count(static_cast<uint32_t>(length));
            }
        }
        close(file);
        CloseSocket(data);
        if (!complete) {
            Reply(426, "%s", readError != 0 ? file_system::DescribeError(std::error_code(readError, std::generic_category())).c_str() : "Transfer failed");
            return;
        }
        Log(LogKind::SUCCESS, "%s sent %s (%lld bytes)", peer.c_str(), file_system::FormatFtpPath(parts).c_str(), static_cast<long long>(offset));
        Reply(226, "Done");
    }

    // STOR and APPE; after REST the file is written from that offset (opened as it is, not emptied).
    void Store(const std::string &argument, bool append)
    {
        PathParts parts;
        if (!Resolve(argument, &parts))
            return;
        if (parts.size() < 2) {
            Reply(553, "Not in a folder of a drive");
            return;
        }
        bool resume = restartOffset > 0 || append;
        int file = open(file_system::FormatDrivePath(parts).c_str(), O_WRONLY | O_CREAT | (resume ? 0 : O_TRUNC), 0666);
        if (file < 0) {
            Reply(550, "%s", file_system::DescribeError(std::error_code(errno, std::generic_category())).c_str());
            return;
        }
        off_t start = append ? lseek(file, 0, SEEK_END) : lseek(file, static_cast<off_t>(restartOffset), SEEK_SET);
        restartOffset = 0;
        if (start < 0) {
            close(file);
            Reply(550, "Cannot seek");
            return;
        }
        int data = OpenData();
        if (data < 0) {
            close(file);
            return;
        }
        int64_t size = announcedSize;
        announcedSize = 0;
        int64_t total = 0;
        bool connectionKept = true;
        int writeError = 0;
        {
            DiskWriter writer;
            if (!writer.Start(file)) {
                close(file);
                CloseSocket(data);
                Reply(451, "Out of memory");
                return;
            }
            Reply(150, "Receiving %s", parts.back().c_str());
            TransferInProgress transfer(true, start, size, parts.back());
            for (bool more = true; more;) {
                char *block = writer.TakeBlock();
                if (block == nullptr)
                    break;
                // Whole blocks: large disk writes.
                size_t filled = 0;
                while (filled < BLOCK_BYTES) {
                    ssize_t received = recv(data, block + filled, BLOCK_BYTES - filled, 0);
                    if (received <= 0) {
                        more = false;
                        connectionKept = received == 0;
                        break;
                    }
                    filled += static_cast<size_t>(received);
                }
                if (filled == 0) {
                    writer.ReturnBlock();
                    continue;
                }
                writer.QueueBlock(filled);
                total += static_cast<int64_t>(filled);
                transfer.Count(static_cast<uint32_t>(filled));
            }
            writeError = writer.Finish();
        }
        fsync(file);
        close(file);
        CloseSocket(data);
        if (writeError != 0) {
            std::string reason = file_system::DescribeError(std::error_code(writeError, std::generic_category()));
            Log(LogKind::FAILURE, "%s store FAILED %s: %s", peer.c_str(), file_system::FormatFtpPath(parts).c_str(), reason.c_str());
            Reply(552, "%s", reason.c_str());
            return;
        }
        if (!connectionKept) {
            Reply(426, "Connection lost");
            return;
        }
        MarkFilesChanged();
        Log(LogKind::SUCCESS, "%s stored %s (%lld bytes)", peer.c_str(), file_system::FormatFtpPath(parts).c_str(), static_cast<long long>(total));
        Reply(226, "Stored %lld bytes", static_cast<long long>(total));
    }

    // --- Files and folders

    void Delete(const std::string &argument, bool directory)
    {
        PathParts parts;
        if (!Resolve(argument, &parts))
            return;
        std::error_code error = file_system::DeleteEntry(parts, directory);
        std::string path = file_system::FormatFtpPath(parts);
        if (error) {
            Reply(550, "%s", file_system::DescribeError(error).c_str());
            return;
        }
        MarkFilesChanged();
        Log(LogKind::SUCCESS, "%s deleted %s", peer.c_str(), path.c_str());
        Reply(250, "Deleted");
    }

    void MakeFolder(const std::string &argument)
    {
        PathParts parts;
        if (!Resolve(argument, &parts))
            return;
        std::error_code error = file_system::MakeFolder(parts);
        std::string path = file_system::FormatFtpPath(parts);
        if (error) {
            Reply(550, "%s", file_system::DescribeError(error).c_str());
            return;
        }
        MarkFilesChanged();
        Log(LogKind::SUCCESS, "%s made %s", peer.c_str(), path.c_str());
        Reply(257, "\"%s\" created", path.c_str());
    }

    void RenameFrom(const std::string &argument)
    {
        PathParts parts;
        haveRenameFrom = false;
        if (!Resolve(argument, &parts))
            return;
        if (parts.size() < 2 || !file_system::GetEntryInfo(parts).exists) {
            Reply(550, "No such file or folder");
            return;
        }
        renameFrom = parts;
        haveRenameFrom = true;
        Reply(350, "Ready for RNTO");
    }

    void RenameTo(const std::string &argument)
    {
        if (!haveRenameFrom) {
            Reply(503, "RNFR first");
            return;
        }
        haveRenameFrom = false;
        PathParts parts;
        if (!Resolve(argument, &parts))
            return;
        bool copied = false;
        std::error_code error = file_system::MoveEntry(renameFrom, parts, &copied);
        std::string from = file_system::FormatFtpPath(renameFrom);
        std::string to = file_system::FormatFtpPath(parts);
        if (error) {
            Reply(550, "%s", file_system::DescribeError(error).c_str());
            return;
        }
        MarkFilesChanged();
        Log(LogKind::SUCCESS, "%s moved %s -> %s%s", peer.c_str(), from.c_str(), to.c_str(), copied ? " (copied across drives, then deleted)" : "");
        Reply(250, "Renamed");
    }

    void ChangeFolder(const std::string &argument)
    {
        PathParts parts;
        if (!Resolve(argument, &parts))
            return;
        file_system::EntryInfo info = file_system::GetEntryInfo(parts);
        if (!info.exists || !info.isDirectory) {
            Reply(550, "No such folder");
            return;
        }
        folder = parts;
        Reply(250, "Now in %s", file_system::FormatFtpPath(folder).c_str());
    }

    void SendSize(const std::string &argument, bool time)
    {
        PathParts parts;
        if (!Resolve(argument, &parts))
            return;
        file_system::EntryInfo info = file_system::GetEntryInfo(parts);
        if (!info.exists || info.isDirectory)
            Reply(550, "No such file");
        else if (time)
            Reply(213, "%s", file_system::FormatMachineTime(info.written).c_str());
        else
            Reply(213, "%lld", static_cast<long long>(info.size));
    }

    void SetActive(const std::string &argument)
    {
        unsigned values[6];
        if (std::sscanf(argument.c_str(), "%u,%u,%u,%u,%u,%u", &values[0], &values[1], &values[2], &values[3], &values[4], &values[5]) != 6) {
            Reply(501, "Bad PORT");
            return;
        }
        ClosePassive();
        active = {};
        active.sin_family = AF_INET;
        active.sin_addr.s_addr = htonl(values[0] << 24 | values[1] << 16 | values[2] << 8 | values[3]);
        active.sin_port = htons(static_cast<uint16_t>(values[4] << 8 | values[5]));
        haveActive = true;
        Reply(200, "PORT OK");
    }

    // --- SITE commands

    // SITE LAUNCH PATH: an XBE, or a folder whose default.xbe is started (an ISO's folder holds its launcher as
    // default.xbe), through the launch data page and a quick reboot, as a dashboard starts one. The reply goes first,
    // since the connection ends with the dash.
    void Launch(const std::string &argument)
    {
        PathParts parts;
        // Resolve answers an invalid path itself.
        if (!argument.empty() && !Resolve(argument, &parts))
            return;
        if (parts.empty()) {
            Reply(501, "SITE LAUNCH /E/XODK/title/default.xbe (or a folder holding a default.xbe)");
            return;
        }
        file_system::EntryInfo info = file_system::GetEntryInfo(parts);
        if (info.exists && info.isDirectory) {
            parts.push_back("default.xbe");
            info = file_system::GetEntryInfo(parts);
        }
        std::string path = file_system::FormatFtpPath(parts);
        if (!info.exists || info.isDirectory || parts.size() < 2) {
            Reply(550, "%s: no such XBE", path.c_str());
            return;
        }
        std::string name = ToUpper(parts.back());
        if (name.size() < 4 || name.compare(name.size() - 4, 4, ".XBE") != 0) {
            Reply(550, "%s is not an XBE", path.c_str());
            return;
        }
        Reply(200, "Launching %s", path.c_str());
        Log(LogKind::INFO, "%s: launch %s", peer.c_str(), path.c_str());
        std::this_thread::sleep_for(REPLY_GRACE);
        PostRequest(Request{RequestKind::LAUNCH, file_system::FormatDrivePath(parts), false});
    }

    // SITE INFO: the dash and the console as facts (DescribeDash).
    void Info()
    {
        Reply(200, "%s", DescribeDash().c_str());
    }

    // SITE TITLES: the title folders and their titles as the TITLES tab lists them, one per line between "200-" and "200
    // End", fields separated by tabs:
    //     folder<TAB>E:\XODK-DEV<TAB>deploy        a title folder ("deploy" for the deploy folder, else "other")
    //     title<TAB>E:\XODK-DEV<TAB>E:\XODK-DEV\demo\default.xbe<TAB>NAME   a title: its title folder, its XBE, its name
    void Titles()
    {
        auto clean = [](std::string text) {
            for (char &character : text) {
                if (character == '\t' || character == '\r' || character == '\n')
                    character = ' ';
            }
            return text;
        };
        const settings::DashSettings dashSettings = settings::Get();
        std::string reply = "200-Titles\r\n";
        for (const std::string &folder : dashSettings.titleFolders)
            reply += " folder\t" + folder + "\t" + (dashSettings.IsDeployFolder(folder) ? "deploy" : "other") + "\r\n";
        for (const titles::InstalledTitle &title : titles::GetPublished())
            reply += " title\t" + title.location + "\t" + title.path + "\t" + clean(title.name) + "\r\n";
        reply += "200 End\r\n";
        SendAll(control, reply.data(), reply.size());
    }

    // SITE EXTENSIONS: OXOS's kernel extensions as the EXTENSIONS tab lists them, one per line between "200-" and "200 End",
    // fields separated by tabs:
    //     NAME<TAB>FILE<TAB>STATE<TAB>NEXT<TAB>VERSION<TAB>STATUS
    // STATE is what the kernel did for this launch: words joined by "," from installed, listed, enabled, loaded, and
    // failed:REASON ("reported" when the kernel says, "files" when only C: does). NEXT is on or off as oxos_extensions.ini
    // says now, which is what the next start loads. VERSION and STATUS are the extension's, empty when it has none.
    void Extensions()
    {
        auto clean = [](std::string text) {
            for (char &character : text) {
                if (character == '\t' || character == '\r' || character == '\n')
                    character = ' ';
            }
            return text;
        };
        const console_status::ConsoleStatus status = console_status::Get();
        if (!status.oxosKernel) {
            Reply(550, "Extensions are OXOS's: this kernel has none");
            return;
        }
        namespace ini = xodk::runtime::files::ini;
        ini::Document settings;
        bool readable = ini::Document::LoadFile(console_status::EXTENSIONS_SETTINGS_PATH, &settings) == ini::Result::SUCCESS;
        std::string reply = std::string("200-Extensions (") + (status.extensionsReported ? "reported" : "files") + ")\r\n";
        for (const extensions::Extension &extension : status.extensions) {
            std::string state;
            auto add = [&state](const char *word) {
                state += state.empty() ? word : std::string(",") + word;
            };
            if ((extension.state & extensions::INSTALLED) != 0)
                add("installed");
            if ((extension.state & extensions::LISTED) != 0)
                add("listed");
            if ((extension.state & extensions::ENABLED) != 0)
                add("enabled");
            if ((extension.state & extensions::LOADED) != 0)
                add("loaded");
            if ((extension.state & extensions::FAILED) != 0)
                add((std::string("failed:") + extensions::DescribeReason(extension.reason)).c_str());
            bool next = readable ? settings.GetBoolValue(extension.name, "enabled", false) : extensions::IsEnabled(extension);
            reply += " " + clean(extension.name) + "\t" + clean(extension.file) + "\t" + (state.empty() ? "none" : state) + "\t" + (next ? "on" : "off")
                     + "\t" + clean(extension.version) + "\t" + clean(extension.statusText) + "\r\n";
        }
        reply += "200 End\r\n";
        SendAll(control, reply.data(), reply.size());
    }

    // SITE EXTENSION NAME ON|OFF: turns an installed extension on or off in oxos_extensions.ini, as the EXTENSIONS tab's
    // APPLY does. The kernel loads or leaves extensions only when a title starts, so it takes effect at the next start
    // (SITE REBOOT, or any launch).
    void ExtensionSwitch(const std::string &argument)
    {
        size_t gap = argument.find(' ');
        std::string name = argument.substr(0, gap);
        std::string choice = gap == std::string::npos ? "" : ToUpper(argument.substr(gap + 1));
        if (name.empty() || (choice != "ON" && choice != "OFF")) {
            Reply(501, "SITE EXTENSION NAME ON or OFF");
            return;
        }
        const console_status::ConsoleStatus status = console_status::Get();
        if (!status.oxosKernel) {
            Reply(550, "Extensions are OXOS's: this kernel has none");
            return;
        }
        const extensions::Extension *extension = extensions::Find(status.extensions, name.c_str());
        // An extension no list names (the kernel lists only what oxos_extensions.ini names): its file decides.
        extensions::Extension unlisted{};
        if (extension == nullptr) {
            std::string path = std::string("C:\\OXOS\\extensions\\") + name + ".xos";
            struct stat fileStatus {};
            if (stat(path.c_str(), &fileStatus) == 0) {
                unlisted.name = name;
                unlisted.file = path;
                unlisted.state = extensions::INSTALLED;
                extension = &unlisted;
            }
        }
        if (extension == nullptr || !extensions::CanSwitch(*extension)) {
            Reply(550, "%s is not installed in C:\\OXOS\\extensions", name.c_str());
            return;
        }
        namespace ini = xodk::runtime::files::ini;
        ini::Document settings;
        ini::Result loaded = ini::Document::LoadFile(console_status::EXTENSIONS_SETTINGS_PATH, &settings);
        if (loaded != ini::Result::SUCCESS && loaded != ini::Result::FILE_NOT_FOUND) {
            Reply(550, "oxos_extensions.ini could not be read: %s", ini::DescribeResult(loaded));
            return;
        }
        size_t slash = extension->file.find_last_of("\\/");
        std::string file = slash == std::string::npos ? extension->file : extension->file.substr(slash + 1);
        bool on = choice == "ON";
        if (!extension_settings::SetExtensionEnabled(&settings, extension->name, file, on)) {
            Reply(550, "%s cannot be named in oxos_extensions.ini", extension->name.c_str());
            return;
        }
        ini::Result saved = settings.SaveFile(console_status::EXTENSIONS_SETTINGS_PATH);
        if (saved != ini::Result::SUCCESS) {
            Reply(550, "oxos_extensions.ini could not be written: %s", ini::DescribeResult(saved));
            return;
        }
        Log(LogKind::INFO, "%s: %s %s", peer.c_str(), on ? "enabling" : "disabling", extension->name.c_str());
        Reply(200, "%s is %s from the next start (SITE REBOOT)", extension->name.c_str(), on ? "on" : "off");
    }

    // SITE DEPLOY-FOLDER PATH: makes PATH (a title folder, as a drive path or an FTP path) the deploy folder.
    void DeployFolder(const std::string &argument)
    {
        PathParts parts;
        // Resolve answers an invalid path itself.
        if (!argument.empty() && !Resolve(argument, &parts))
            return;
        if (parts.empty()) {
            Reply(501, "SITE DEPLOY-FOLDER /E/XODK-DEV (one of the title folders)");
            return;
        }
        std::string folder = file_system::FormatDrivePath(parts);
        std::string problem = settings::SetDeployFolder(folder);
        if (!problem.empty()) {
            Reply(550, "%s", problem.c_str());
            return;
        }
        Log(LogKind::SUCCESS, "%s: deploy folder %s", peer.c_str(), folder.c_str());
        // The TITLES tab reads its list again (which titles are development builds changed).
        MarkFilesChanged();
        Reply(200, "Deploy folder %s", folder.c_str());
    }

    // SITE FORMAT-EXFAT YES: OXOS formats the hard disk as exFAT (the folders C E F X Y Z and C\OXOS) and keeps the
    // dash's XBE at the same place; the dash then starts again from the new disk (a launch, so the kernel mounts
    // the new layout). Without YES it only says what it would do.
    void FormatDisk(const std::string &argument)
    {
        using FormatDiskRoutine = int32_t(__attribute__((stdcall)) *)(const char *keepPath);
        auto format = reinterpret_cast<FormatDiskRoutine>(xodk::console::system::FindKernelExport(console_status::OXOS_FORMAT_DISK_ORDINAL));
        if (format == nullptr) {
            Log(LogKind::WARNING, "%s: format: this kernel has no OXOSFormatDisk", peer.c_str());
            Reply(502, "This kernel cannot format the disk (it needs OXOS)");
            return;
        }
        if (ToUpper(argument) != "YES") {
            Log(LogKind::INFO, "%s: format not confirmed (send SITE FORMAT-EXFAT YES)", peer.c_str());
            Reply(200, "SITE FORMAT-EXFAT YES erases the whole hard disk and makes it one exFAT volume");
            return;
        }
        char self[260] = "";
        bool keep = xodk::title::GetImagePath(self, sizeof(self)) && std::strncmp(self, "\\Device\\Harddisk0\\", 18) == 0;
        Log(LogKind::WARNING, "%s: format the hard disk as exFAT (keeping %s)", peer.c_str(), keep ? self : "nothing");
        int32_t result = format(keep ? self : nullptr);
        if (result < 0) {
            Log(LogKind::FAILURE, "format FAILED: %08lx", static_cast<unsigned long>(result));
            Reply(550, "Format failed (status %08lx)", static_cast<unsigned long>(result));
            return;
        }
        Log(LogKind::SUCCESS, "formatted as exFAT; %s", keep ? "starting again from the new disk" : "rebooting");
        Reply(200, "Formatted as exFAT; %s", keep ? "the dash starts again from the new disk" : "rebooting");
        std::this_thread::sleep_for(REPLY_GRACE);
        if (!keep)
            xodk::title::Reboot();
        PostRequest(Request{RequestKind::LAUNCH, self, true});
    }

    // SITE DELETE-ALL-PARTITIONS YES [SECONDS]: OXOS clears every partition table and header and the console reboots;
    // OXOS finds a blank disk at the next boot and formats it as exFAT after SECONDS (default 0) of countdown.
    void DeleteAllPartitions(const std::string &argument)
    {
        using DeleteAllPartitionsRoutine = int32_t(__attribute__((stdcall)) *)(uint32_t countdownSeconds);
        auto remove = reinterpret_cast<DeleteAllPartitionsRoutine>(
            xodk::console::system::FindKernelExport(console_status::OXOS_DELETE_ALL_PARTITIONS_ORDINAL));
        if (remove == nullptr) {
            Log(LogKind::WARNING, "%s: delete partitions: this kernel has no OXOSDeleteAllPartitions", peer.c_str());
            Reply(502, "This kernel cannot delete partitions (it needs OXOS)");
            return;
        }
        size_t gap = argument.find(' ');
        std::string confirm = ToUpper(argument.substr(0, gap));
        uint32_t seconds = gap == std::string::npos ? 0 : static_cast<uint32_t>(std::strtoul(argument.c_str() + gap + 1, nullptr, 10));
        if (confirm != "YES") {
            Log(LogKind::INFO, "%s: partition delete not confirmed (send SITE DELETE-ALL-PARTITIONS YES)", peer.c_str());
            Reply(200, "SITE DELETE-ALL-PARTITIONS YES deletes every partition; OXOS formats the blank disk at boot");
            return;
        }
        Log(LogKind::WARNING, "%s: delete all partitions (the next boot formats after %lu s)", peer.c_str(), static_cast<unsigned long>(seconds));
        int32_t result = remove(seconds);
        if (result < 0) {
            Log(LogKind::FAILURE, "delete all partitions FAILED: %08lx", static_cast<unsigned long>(result));
            Reply(550, "Deleting the partitions failed (status %08lx)", static_cast<unsigned long>(result));
            return;
        }
        Log(LogKind::SUCCESS, "all partitions deleted; rebooting");
        Reply(200, "All partitions deleted; rebooting");
        std::this_thread::sleep_for(REPLY_GRACE);
        xodk::title::Reboot();
    }

    void Site(const std::string &argument)
    {
        size_t gap = argument.find(' ');
        std::string what = ToUpper(argument.substr(0, gap));
        std::string rest = gap == std::string::npos ? "" : argument.substr(gap + 1);
        if (what == "LAUNCH") {
            Launch(rest);
        } else if (what == "REBOOT") {
            Reply(200, "Rebooting");
            Log(LogKind::INFO, "%s: reboot", peer.c_str());
            std::this_thread::sleep_for(REPLY_GRACE);
            xodk::title::Reboot();
        } else if (what == "POWEROFF") {
            Reply(200, "Powering off");
            Log(LogKind::INFO, "%s: power off", peer.c_str());
            std::this_thread::sleep_for(REPLY_GRACE);
            xodk::title::PowerOff();
        } else if (what == "DASHBOARD") {
            Reply(200, "Going to the dashboard");
            Log(LogKind::INFO, "%s: dashboard", peer.c_str());
            std::this_thread::sleep_for(REPLY_GRACE);
            PostRequest(Request{RequestKind::DASHBOARD, {}, false});
        } else if (what == "INFO") {
            Info();
        } else if (what == "TITLES") {
            Titles();
        } else if (what == "EXTENSIONS") {
            Extensions();
        } else if (what == "EXTENSION") {
            ExtensionSwitch(rest);
        } else if (what == "DEPLOY-FOLDER") {
            DeployFolder(rest);
        } else if (what == "FORMAT-EXFAT") {
            FormatDisk(rest);
        } else if (what == "DELETE-ALL-PARTITIONS") {
            DeleteAllPartitions(rest);
        } else {
            Reply(504, "SITE LAUNCH PATH, INFO, TITLES, EXTENSIONS, EXTENSION NAME ON|OFF, DEPLOY-FOLDER PATH, REBOOT, POWEROFF, DASHBOARD, "
                       "FORMAT-EXFAT or DELETE-ALL-PARTITIONS");
        }
    }

    // --- Commands

    void Command(const std::string &line)
    {
        // Never a password on the screen.
        lastCommand = ToUpper(line.substr(0, 5)) == "PASS " ? "PASS" : line;
        Log(LogKind::COMMAND, "%s: %s", peer.c_str(), lastCommand.c_str());
        size_t space = line.find(' ');
        std::string verb = ToUpper(line.substr(0, space));
        std::string argument = space == std::string::npos ? "" : line.substr(space + 1);
        if (verb != "RNTO" && verb != "RNFR")
            haveRenameFrom = false;

        if (verb == "USER") {
            Reply(331, "Any password will do");
        } else if (verb == "PASS") {
            Reply(230, "Logged in");
        } else if (verb == "SYST") {
            Reply(215, "UNIX Type: L8");
        } else if (verb == "FEAT") {
            constexpr char FEATURES[] = "211-Features:\r\n SIZE\r\n MDTM\r\n REST STREAM\r\n PASV\r\n EPSV\r\n MLST type*;size*;modify*;\r\n211 End\r\n";
            SendAll(control, FEATURES, sizeof(FEATURES) - 1);
        } else if (verb == "ALLO") {
            announcedSize = std::strtoll(argument.c_str(), nullptr, 10);
            Reply(200, "OK");
        } else if (verb == "OPTS" || verb == "MODE" || verb == "STRU" || verb == "NOOP") {
            Reply(200, "OK");
        } else if (verb == "TYPE") {
            Reply(200, "Type set (always binary)");
        } else if (verb == "PWD" || verb == "XPWD") {
            Reply(257, "\"%s\" is the current folder", file_system::FormatFtpPath(folder).c_str());
        } else if (verb == "CWD" || verb == "XCWD") {
            ChangeFolder(argument);
        } else if (verb == "CDUP" || verb == "XCUP") {
            ChangeFolder("..");
        } else if (verb == "PASV") {
            Passive(false);
        } else if (verb == "EPSV") {
            Passive(true);
        } else if (verb == "PORT") {
            SetActive(argument);
        } else if (verb == "LIST") {
            SendList(argument, ListFormat::LIST);
        } else if (verb == "NLST") {
            SendList(argument, ListFormat::NLST);
        } else if (verb == "MLSD") {
            SendList(argument, ListFormat::MLSD);
        } else if (verb == "MLST") {
            SendFacts(argument);
        } else if (verb == "RETR") {
            Retrieve(argument);
        } else if (verb == "STOR") {
            Store(argument, false);
        } else if (verb == "APPE") {
            Store(argument, true);
        } else if (verb == "REST") {
            restartOffset = std::strtoll(argument.c_str(), nullptr, 10);
            Reply(350, "Restarting at %lld", static_cast<long long>(restartOffset));
        } else if (verb == "SIZE") {
            SendSize(argument, false);
        } else if (verb == "MDTM") {
            SendSize(argument, true);
        } else if (verb == "DELE") {
            Delete(argument, false);
        } else if (verb == "RMD" || verb == "XRMD") {
            Delete(argument, true);
        } else if (verb == "MKD" || verb == "XMKD") {
            MakeFolder(argument);
        } else if (verb == "RNFR") {
            RenameFrom(argument);
        } else if (verb == "RNTO") {
            RenameTo(argument);
        } else if (verb == "ABOR") {
            Reply(226, "Nothing to abort");
        } else if (verb == "SITE") {
            Site(argument);
        } else {
            Reply(502, "%s not implemented", verb.c_str());
        }
    }

    int control;                     // the control connection
    std::string peer;                // the client's address, for the log
    PathParts folder;                // the current folder (CWD)
    int passive = -1;                // the listening data socket (PASV, EPSV)
    unsigned nextPassiveOffset = 0;  // with ftp_passive_ports: the last port used, from the range's first
    sockaddr_in active{};            // the PORT address
    bool haveActive = false;
    int64_t restartOffset = 0;       // REST
    int64_t announcedSize = 0;       // ALLO: the next upload's size, for its progress on screen; 0 when not sent
    bool haveRenameFrom = false;     // RNFR
    PathParts renameFrom;
    std::string pending;             // received control bytes that are not a whole line yet
    std::string lastCommand;         // the command being answered, for the log of failures
};

void RunSession(int control, std::string peer)
{
    {
        Session session(control, peer);
        session.Run();
    }
    Log(LogKind::INFO, "%s disconnected", peer.c_str());
    CloseSocket(control);
    RemoveClient(peer);
    sessionCount.fetch_sub(1);
}

// --- Discovery

// Answers discovery datagrams for as long as the server runs.
void AnswerDiscovery(int serverGeneration)
{
    int listener = Track(socket(AF_INET, SOCK_DGRAM, 0));
    sockaddr_in any{};
    any.sin_family = AF_INET;
    any.sin_port = htons(DISCOVERY_PORT);
    any.sin_addr.s_addr = htonl(INADDR_ANY);
    if (listener < 0 || bind(listener, reinterpret_cast<sockaddr *>(&any), sizeof(any)) != 0) {
        Log(LogKind::FAILURE, "discovery: cannot listen on UDP port %u", DISCOVERY_PORT);
        CloseSocket(listener);
        return;
    }
    for (;;) {
        char question[16];
        sockaddr_in from{};
        socklen_t fromLength = sizeof(from);
        ssize_t received = recvfrom(listener, question, sizeof(question), 0, reinterpret_cast<sockaddr *>(&from), &fromLength);
        if (received < 0 && IsStopping(serverGeneration))
            return;
        bool oxosQuestion = received >= 5 && std::memcmp(question, "OXOS?", 5) == 0;
        bool xodkQuestion = received >= 5 && std::memcmp(question, "XODK?", 5) == 0;
        if (!oxosQuestion && !xodkQuestion)
            continue;
        std::string answer;
        if (xodkQuestion) {
            answer = "xodk_dash " + DescribeDash();
        } else {
            xodk::network::InterfaceAddresses addresses = xodk::network::GetAddresses();
            const std::array<uint8_t, 6> &mac = addresses.macAddress;
            char text[64];
            std::snprintf(text, sizeof(text), "oxos_ftp %02x:%02x:%02x:%02x:%02x:%02x %s", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5],
                          xodk::network::FormatAddress(addresses.address).c_str());
            answer = text;
        }
        sendto(listener, answer.data(), answer.size(), 0, reinterpret_cast<sockaddr *>(&from), fromLength);
    }
}

// --- The server

// Why a start failed, in a few words for the screen.
const char *DescribeShortly(xodk::network::InitializeResult result)
{
    switch (result) {
    case xodk::network::InitializeResult::NO_DHCP_ADDRESS:
        return "DHCP TIMED OUT";
    case xodk::network::InitializeResult::INTERFACE_FAILED:
        return "NETWORK CARD FAILED";
    case xodk::network::InitializeResult::SETTINGS_UNREADABLE:
        return "SETTINGS UNREADABLE";
    case xodk::network::InitializeResult::SUCCESS:
        break;
    }
    return "";
}

// Starts the network with the console's settings (a fixed address when they give one, else DHCP), again and again
// until it runs: after a title switch the link or the DHCP server can take longer than one start waits. False when
// Stop or Restart ended the wait.
bool StartNetwork(int serverGeneration)
{
    xodk::network::NetworkSettings saved{};
    bool manual = xodk::network::LoadNetworkSettings(&saved) && (saved.flags & xodk::network::SETTINGS_MANUAL_ADDRESS) != 0;
    // A failure's reason stays shown through the next tries, until one succeeds.
    std::string lastFailure;
    for (int attempt = 1; !IsStopping(serverGeneration); attempt++) {
        SetNetworkStatus(NetworkStatus{NetworkState::STARTING, manual, attempt, lastFailure});
        xodk::network::InitializeResult started = xodk::network::Initialize(nullptr);
        if (started == xodk::network::InitializeResult::SUCCESS)
            return !IsStopping(serverGeneration);
        const char *reason = xodk::network::DescribeInitializeResult(started);
        Log(LogKind::WARNING, "network: %s (try %d); trying again", reason, attempt);
        lastFailure = DescribeShortly(started);
        SetNetworkStatus(NetworkStatus{NetworkState::RETRYING, manual, attempt, lastFailure});
        std::this_thread::sleep_for(NETWORK_RETRY_PAUSE);
    }
    return false;
}

void RunServer(int serverGeneration)
{
    if (!StartNetwork(serverGeneration))
        return;
    xodk::network::NetworkSettings saved{};
    bool manual = xodk::network::LoadNetworkSettings(&saved) && (saved.flags & xodk::network::SETTINGS_MANUAL_ADDRESS) != 0;
    std::string address = xodk::network::FormatAddress(xodk::network::GetAddresses().address);
    Log(LogKind::SUCCESS, "ftp://%s/ (%s; any user name and password)", address.c_str(), manual ? "fixed address" : "DHCP");
    std::thread(AnswerDiscovery, serverGeneration).detach();

    int listener = Track(socket(AF_INET, SOCK_STREAM, 0));
    int reuse = 1;
    sockaddr_in any{};
    any.sin_family = AF_INET;
    any.sin_port = htons(CONTROL_PORT);
    any.sin_addr.s_addr = htonl(INADDR_ANY);
    if (listener >= 0)
        setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
    if (listener < 0 || bind(listener, reinterpret_cast<sockaddr *>(&any), sizeof(any)) != 0 || listen(listener, 4) != 0) {
        Log(LogKind::FAILURE, "cannot listen on port %u", CONTROL_PORT);
        CloseSocket(listener);
        SetNetworkStatus(NetworkStatus{NetworkState::SERVER_FAILED, manual, 1, "CANNOT LISTEN ON PORT 21"});
        return;
    }
    SetNetworkStatus(NetworkStatus{NetworkState::RUNNING, manual, 1, {}});
    for (;;) {
        sockaddr_in from{};
        socklen_t fromLength = sizeof(from);
        int control = Track(accept(listener, reinterpret_cast<sockaddr *>(&from), &fromLength));
        if (control < 0) {
            if (IsStopping(serverGeneration))
                return;
            continue;
        }
        if (sessionCount.load() >= MAX_SESSIONS) {
            constexpr char BUSY[] = "421 Too many connections\r\n";
            send(control, BUSY, sizeof(BUSY) - 1, 0);
            CloseSocket(control);
            continue;
        }
        int one = 1;
        setsockopt(control, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
        SetTimeouts(control, CONTROL_IDLE_SECONDS);
        char peerText[INET_ADDRSTRLEN] = "?";
        inet_ntop(AF_INET, &from.sin_addr, peerText, sizeof(peerText));
        Log(LogKind::INFO, "%s connected", peerText);
        AddClient(peerText);
        sessionCount.fetch_add(1);
        std::thread(RunSession, control, std::string(peerText)).detach();
    }
}

}  // namespace

void Start()
{
    int serverGeneration = 0;
    {
        std::lock_guard lock(socketLock);
        serverGeneration = ++generation;
    }
    std::thread(RunServer, serverGeneration).detach();
}

void Stop()
{
    std::vector<int> closing;
    {
        std::lock_guard lock(socketLock);
        stopping = true;
        closing.swap(openSockets);
    }
    for (int socket : closing)
        close(socket);
    // The threads wake with errors and end; the network stops once they had a moment to.
    for (int waited = 0; waited < 50 && sessionCount.load() > 0; waited++)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    xodk::network::Shutdown();
    SetNetworkStatus(NetworkStatus{NetworkState::STOPPED, false, 0, {}});
}

void Restart()
{
    Stop();
    {
        std::lock_guard lock(socketLock);
        stopping = false;
    }
    Start();
}

NetworkState GetNetworkState()
{
    std::lock_guard lock(networkLock);
    return networkStatus.state;
}

void ReadNetworkStatus(NetworkStatus &status)
{
    std::lock_guard lock(networkLock);
    status.state = networkStatus.state;
    status.manualAddress = networkStatus.manualAddress;
    status.attempt = networkStatus.attempt;
    status.detail.assign(networkStatus.detail);
}

}  // namespace dash::ftp
