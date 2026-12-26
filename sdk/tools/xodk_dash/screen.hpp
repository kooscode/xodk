// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The dash's screen: the XODK logo over "DEBUG DASHBOARD", flat panels with one-unit edges on a plain dark green
// background, status lamps and the button legend at the bottom, drawn on the GPU with the SDK's canvas and widgets
// (<xodk/ui/ui.hpp>) in Vegur Regular, on a canvas 480 units tall: 640 wide at 480p, 854 at 720p (when the console
// offers it).
//
// Under the logo, a panel with the console's address (FTP) and the debugger's (DEBUGGER); under it five tabs, each with
// the rest of the screen to itself: TITLES (each title folder's titles), IP ADDRESS (the console's network settings and
// the debugger's address, typed on the on-screen keyboard), EXTENSIONS (OXOS's kernel extensions and their states, each
// turned on or off with its radio buttons), ACTIVITY LOG and EXIT (dashboard, reboot, power off); the console card with
// its lamps beside them all, and the dash's version under the tabs' box.

#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>
#include <xodk/network/network.hpp>
#include <xodk/ui/ui.hpp>
#include "address_settings.hpp"
#include "extensions.hpp"
#include "titles.hpp"

namespace dash::screen {

enum class Tab : uint8_t {
    TITLES,
    ADDRESS,
    EXTENSIONS,
    LOG,
    EXIT,
};
inline constexpr int TAB_COUNT = 5;

// The EXIT tab's buttons: OXOS's Boot Manager first when the console has it (ListExitActions).
enum class ExitAction : uint8_t {
    BOOT_MANAGER,
    DASHBOARD,
    REBOOT,
    POWER_OFF,
};

// Where OXOS keeps its Boot Manager.
inline constexpr const char *BOOT_MANAGER_PATH = "C:\\OXOS\\apps\\oxos_boot_manager.xbe";

// The IP ADDRESS tab's rows: the console's mode and its five addresses (address_settings::Address, one row each), the
// debugger's mode and address (shown only when oxos_gdb is installed), the buttons.
inline constexpr int MODE_ROW = 0;
inline constexpr int FIRST_ADDRESS_ROW = 1;
inline constexpr int DEBUGGER_MODE_ROW = FIRST_ADDRESS_ROW + address_settings::ADDRESS_COUNT;
inline constexpr int DEBUGGER_ADDRESS_ROW = DEBUGGER_MODE_ROW + 1;
inline constexpr int BUTTONS_ROW = DEBUGGER_ADDRESS_ROW + 1;
inline constexpr int ADDRESS_ROW_COUNT = BUTTONS_ROW + 1;

// The columns of a row with two choices: a mode row's DHCP and STATIC, an extension's ON and OFF, and the buttons'
// APPLY and RESET (with no change pending, the IP ADDRESS tab's one button, RESTART NETWORK).
inline constexpr int FIRST_COLUMN = 0;
inline constexpr int SECOND_COLUMN = 1;

// What the IP ADDRESS tab shows and edits.
struct AddressEditor {
    address_settings::Editable values{};                // the console's, as edited
    address_settings::Editable saved{};                 // the console's as saved
    address_settings::DebuggerAddress debugger{};       // the debugger's, as edited
    address_settings::DebuggerAddress savedDebugger{};  // the debugger's as its settings file has it
    bool showDebugger = false;            // oxos_gdb is installed: its rows are shown
    int row = MODE_ROW;
    int column = FIRST_COLUMN;            // the highlighted choice on a mode row or the buttons row
    bool editing = false;                 // an address row is open: typed in its text box on the IPv4 keyboard
    xodk::ui::TextBoxState box;           // the address as typed
    xodk::ui::KeyboardState keyboard;
    xodk::ui::Toast toast;                // why enter did not take what was typed
};

// Whether the tab holds changes not applied yet.
[[nodiscard]] inline bool IsChanged(const AddressEditor &editor)
{
    return editor.values != editor.saved || editor.debugger != editor.savedDebugger;
}

// One direction's transfers as the screen shows them.
struct TransferView {
    int running;            // 0: nothing moves this way
    double bytesPerSecond;  // averaged over the last seconds
    int64_t done;           // of the transfers whose size is known
    int64_t total;
    std::string name;       // the newest transfer's file
};

// What the main thread decides the screen shows; the rest (the log, the network, the clients, the console) is read
// from where it is kept.
struct View {
    Tab tab = Tab::TITLES;
    titles::TitleList titleList;        // the title folders' titles and subfolders, as far as they were read
    std::set<std::string> openFolders;  // the TITLES tab's open folders (TitleNode keys)
    uint32_t treeRevision = 0;          // counts the changes to titleList and openFolders: the tree is made again after one
    std::string selectedNode;           // the TITLES tab's selected node (its key), the first when none
    int deleteTitle = -1;               // the title (in titles) whose folder the delete box is about
    AddressEditor address;
    size_t logScroll = 0;  // log lines scrolled back from the newest
    int extensionSelected = 0;  // the selected row of the EXTENSIONS tab (one past the list: its buttons)
    int extensionColumn = FIRST_COLUMN;  // ON or OFF on an extension's row, APPLY or RESET on the buttons
    std::map<std::string, bool> extensionChoices;  // by name, the extensions whose radio buttons were changed: on or off
    int exitSelected = 0;       // the selected button of the EXIT tab (an index into ListExitActions)
    bool bootManager = false;   // OXOS's Boot Manager is on the console: the EXIT tab offers it
    bool titleDisc = false;     // a title's disc is in the drive: START launches it
    bool confirmingDelete = false;  // the TITLES tab asks whether to delete deleteTitle's folder
    std::string question;           // a question answered with A (yes) or B (no) over the tab, empty when none
    bool questionIsNotice = false;  // the question is a notice: A or B closes it
    bool questionIsWait = false;    // the question is a wait the dash ends itself: no buttons
    std::string questionDetail;     // a line under it in small text, empty when none
    std::string deleteRefusal;      // why it cannot be deleted (the dash runs from it), empty when it can
    bool launching = false;
    std::string message;   // what is starting, while launching
    TransferView upload{};
    TransferView download{};
};

// Sets the video mode (720p when offered, else 640 x 480), starts the GPU and makes the logo. False when the screen
// cannot be shown (the debug output says why).
[[nodiscard]] bool Open();

// Destroys what Open made and stops the GPU, before a launch.
void Close();

[[nodiscard]] bool IsOpen();

// How many lines the ACTIVITY LOG tab shows, for scrolling by a page.
[[nodiscard]] size_t GetLogLinesShown();

// The TITLES tab's tree as it shows now: each title folder, under an open one its subfolders and its titles' folders,
// under an open subfolder the same again, under an open title's folder its XBEs.
enum class TitleNodeKind : uint8_t {
    TITLE_FOLDER,  // a title folder of xodk_dash.ini, "F:\Games"
    SUBFOLDER,     // a folder in it with no XBE of its own, "F:\Games\Racing"
    FOLDER,        // a title's folder, "F:\Games\Some Title"
    XBE,           // an XBE in that
};

struct TitleNode {
    TitleNodeKind kind;
    int depth;          // 0 for a title folder
    std::string key;    // TitleNodeKey: the same node after the list is read again
    std::string label;  // a title folder's path, a folder's name, an XBE's file name
    int title;          // the XBE (in View::titleList); for a title's folder its first XBE; -1 for the other folders
    bool open;          // a folder showing what is in it
    bool deploy;        // the deploy folder, or in it
    int count;          // a title folder's titles, a folder's XBEs
    std::string path;   // a folder's or an XBE's path as the console spells it
    std::string location;  // the title folder it is under (its own path for a title folder)
};

[[nodiscard]] std::vector<TitleNode> ListTitleNodes(const View &view);

// A TitleNode's key: a title folder's is its path in lower case; a node under one adds '>' and its path from there
// ("e:\\games>racing\\kart"), so a folder under two title folders (E:\\ and E:\\Games) is two nodes.
[[nodiscard]] std::string TitleNodeKey(const std::string &location, const std::string &path = {});

// Whether row is shown on the IP ADDRESS tab, and whether it can be selected (an address only while its mode is STATIC).
[[nodiscard]] bool IsAddressRowShown(const AddressEditor &editor, int row);
[[nodiscard]] bool IsAddressRowSelectable(const AddressEditor &editor, int row);

// Whether extension is to be on: as its radio buttons were set, else as oxos_extensions.ini has it.
[[nodiscard]] bool IsWantedOn(const View &view, const extensions::Extension &extension);

// Whether any extension's radio buttons differ from oxos_extensions.ini.
[[nodiscard]] bool HasExtensionChanges(const View &view, const std::vector<extensions::Extension> &list);

// The EXIT tab's buttons, in order.
[[nodiscard]] std::vector<ExitAction> ListExitActions(const View &view);

// Draws view (animated: call it every frame) and shows it at the next vertical blank.
void Draw(const View &view);

}  // namespace dash::screen
