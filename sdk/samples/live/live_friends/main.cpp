// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// live_friends: the first account stored on the console signs in to Xbox Live with the statistics service and the
// title shows its friends and a leaderboard (<xodk/live/friends.hpp>, <xodk/live/statistics.hpp>). The left panel
// lists the friends as the service describes them, kept current while the list is watched: a request is accepted or
// declined, a friend is invited to a session the title hosts, a friend's invitation is accepted and its session
// found, a friend is removed. The right panel is the first page of board 1 with each user's rating and wins: Y adds
// a win to the user's entry, and A on a row asks that user to be a friend. Live is stepped once a frame
// (live::Update), and the panels' words are made again only when an event says that something changed. Drawn with
// XODK's widgets on the canvas, read with gamepad button events; no SDL and no OpenGL.

#include <algorithm>
#include <array>
#include <cstdio>
#include <span>
#include <string>
#include <vector>
#include <xodk.hpp>

namespace {

namespace canvas = xodk::graphics::canvas;
namespace gamepad = xodk::input::gamepad;
namespace live = xodk::live;
namespace ui = xodk::ui;
using gamepad::Button;

// The logical screen: 854 x 480 units, stretched over 720p or 480p.
constexpr float WIDTH = 854;
constexpr float HEIGHT = 480;
constexpr float MARGIN = 24;
constexpr float PANELS_Y = 84;
constexpr float PANELS_HEIGHT = 316;
constexpr float STATUS_Y = PANELS_Y + PANELS_HEIGHT + 12;
constexpr float HINTS_Y = HEIGHT - 32;
constexpr float ROW_HEIGHT = 26;

// The user's controller port, the board the title keeps and the value it keeps beside the rating.
constexpr int PORT = 0;
constexpr uint32_t BOARD = 1;
constexpr uint16_t STATISTIC_WINS = 1;
constexpr int64_t FIRST_RATING = 1000;
constexpr int64_t RATING_STEP = 25;
constexpr size_t BOARD_ROWS = 10;

// What the title asks of the statistics service, one request at a time.
enum class BoardRequest : uint8_t {
    NONE,
    READ_OWN_ENTRY,  // the user's rating and wins, once signed in
    WRITE_WIN,       // the entry with one more win
    READ_PAGE,       // the board's first page
};

// A row of a panel as it is drawn: the name as its owner wrote it, and what stands at the row's right end.
struct Row {
    live::UserId user = 0;
    std::string name;
    std::string detail;
    ui::Colour detailColour{};
};

// What the screen shows. The words are made when something changes, not every frame, so that a steady frame
// allocates nothing.
struct Screen {
    bool running = true;
    bool hasAccount = false;
    live::StoredUser account{};
    live::SignInState state = live::SignInState::SIGNED_OUT;

    // The friends panel: the list as Live last gave it, and its rows.
    std::array<live::Friend, live::MAX_FRIENDS> friends{};
    size_t friendCount = 0;
    std::vector<Row> friendRows;
    ui::ListState friendList;

    // The board panel.
    std::vector<Row> boardRows;
    ui::ListState boardList;
    BoardRequest boardRequest = BoardRequest::NONE;
    int64_t rating = FIRST_RATING;
    int32_t wins = 0;
    std::array<std::byte, 2048> boardReply{};

    // The session the title hosts for its invitations, and the friend to invite once the service has made it.
    bool hasSession = false;
    live::Session session{};
    live::UserId friendToInvite = 0;
    std::array<std::byte, live::MIN_SEARCH_REPLY_BYTES> searchReply{};

    bool isBoardFocused = false;
    std::string status;
};

// --- The words on screen

void SetStatus(Screen &screen, const char *what, live::Result result = live::Result::SUCCESS)
{
    screen.status = what;
    if (result != live::Result::SUCCESS)
        screen.status += std::string(": ") + live::DescribeResult(result);
}

// What a friend's row says at its right end, the most pressing thing first.
const char *DescribeFriend(const live::Friend &entry)
{
    if (entry.inviteReceived)
        return "INVITES YOU";
    if (entry.requestReceived)
        return "WANTS TO BE A FRIEND";
    if (entry.requestSent)
        return "ASKED";
    if (entry.inviteAccepted)
        return "ACCEPTED YOUR INVITATION";
    if (entry.inviteRejected)
        return "DECLINED YOUR INVITATION";
    if (entry.inviteSent)
        return "INVITED";
    if (!entry.online)
        return "OFFLINE";
    if (entry.joinable)
        return "IN A SESSION";
    return entry.playing ? "PLAYING" : "ONLINE";
}

// Reads the list again and makes the friends panel's rows from it.
void RefreshFriends(Screen &screen)
{
    const ui::Theme &theme = ui::GetTheme();
    screen.friendCount = live::GetFriends(PORT, screen.friends);
    screen.friendRows.clear();
    for (size_t index = 0; index < screen.friendCount; index++) {
        const live::Friend &entry = screen.friends[index];
        bool needsAnswer = entry.inviteReceived || entry.requestReceived;
        ui::Colour colour = needsAnswer ? theme.warning : entry.online ? theme.text : theme.dimText;
        screen.friendRows.push_back({entry.id, entry.gamertag.data(), DescribeFriend(entry), colour});
    }
    int last = static_cast<int>(screen.friendRows.size()) - 1;
    screen.friendList.selected = last < 0 ? -1 : std::clamp(screen.friendList.selected, 0, last);
}

// Makes the board panel's rows from the page that has just arrived.
void RefreshBoard(Screen &screen)
{
    const ui::Theme &theme = ui::GetTheme();
    screen.boardRows.clear();
    for (size_t index = 0; index < live::GetLeaderboardRowCount(); index++) {
        live::LeaderboardRow row;
        live::Statistic wins;
        if (!live::GetLeaderboardRow(index, &row))
            continue;
        bool hasWins = live::GetLeaderboardStatistic(index, 0, &wins) && wins.kind != live::StatisticKind::NONE;
        char detail[64];
        std::snprintf(detail, sizeof(detail), "%lld   %lld WINS", static_cast<long long>(row.rating), hasWins ? static_cast<long long>(wins.integer) : 0LL);
        char name[32];
        std::snprintf(name, sizeof(name), "%u  %s", static_cast<unsigned>(row.rank), row.gamertag.data());
        screen.boardRows.push_back({row.user, name, detail, row.user == screen.account.id ? theme.accentPale : theme.text});
    }
    int last = static_cast<int>(screen.boardRows.size()) - 1;
    screen.boardList.selected = last < 0 ? -1 : std::clamp(screen.boardList.selected, 0, last);
}

// --- The leaderboard

// Starts the next request to the statistics service, and says on the status line why when it cannot start.
void StartBoardRequest(Screen &screen, BoardRequest request)
{
    std::array<live::Statistic, 2> values = {live::Statistic{live::STATISTIC_RATING, live::StatisticKind::INTEGER_64, screen.rating, 0},
                                             live::Statistic{STATISTIC_WINS, live::StatisticKind::INTEGER_32, screen.wins, 0}};
    live::StatisticEntry entry{screen.account.id, BOARD, values};
    static constexpr std::array<uint16_t, 1> PAGE_NUMBERS = {STATISTIC_WINS};
    live::LeaderboardOptions page;
    page.leaderboard = BOARD;
    page.maximumRows = BOARD_ROWS;
    page.statisticNumbers = PAGE_NUMBERS;
    page.replyBuffer = screen.boardReply;
    live::Result started = live::Result::FAILED;
    switch (request) {
    case BoardRequest::READ_OWN_ENTRY:
        started = live::StartReadStatistics(std::span(&entry, 1), screen.boardReply);
        break;
    case BoardRequest::WRITE_WIN:
        started = live::StartWriteStatistics(std::span(&entry, 1));
        break;
    case BoardRequest::READ_PAGE:
        started = live::StartReadLeaderboard(page);
        break;
    case BoardRequest::NONE:
        return;
    }
    screen.boardRequest = started == live::Result::SUCCESS ? request : BoardRequest::NONE;
    if (started != live::Result::SUCCESS)
        SetStatus(screen, "LEADERBOARD", started);
}

// A request to the statistics service ended: the entry read, then the page; a win written, then the page again.
void FinishBoardRequest(Screen &screen, live::Result result)
{
    BoardRequest ended = screen.boardRequest;
    screen.boardRequest = BoardRequest::NONE;
    if (result != live::Result::SUCCESS) {
        SetStatus(screen, "LEADERBOARD", result);
        return;
    }
    if (ended == BoardRequest::READ_PAGE) {
        RefreshBoard(screen);
        return;
    }
    live::Statistic rating;
    live::Statistic wins;
    if (ended == BoardRequest::READ_OWN_ENTRY && live::GetReadStatistic(0, 0, &rating) && rating.kind != live::StatisticKind::NONE) {
        screen.rating = rating.integer;
        screen.wins = live::GetReadStatistic(0, 1, &wins) ? static_cast<int32_t>(wins.integer) : 0;
    }
    if (ended == BoardRequest::WRITE_WIN)
        SetStatus(screen, "A WIN WAS ADDED TO YOUR ENTRY");
    StartBoardRequest(screen, BoardRequest::READ_PAGE);
}

// --- Friends and invitations

// Says on the status line how a call that starts a change of the user's friends went.
void ReportChange(Screen &screen, const char *what, live::Result started)
{
    SetStatus(screen, started == live::Result::SUCCESS ? what : "NOT DONE", started);
}

// Names the session in the user's state and invites the friend into it.
void InviteToSession(Screen &screen)
{
    live::UserState state;
    state.playing = true;
    state.joinable = true;
    state.session = screen.session.id;
    live::Result set = live::SetUserState(PORT, state);
    live::Result invited = set == live::Result::SUCCESS ? live::InviteFriends(PORT, screen.session.id, std::span(&screen.friendToInvite, 1)) : set;
    ReportChange(screen, "INVITATION SENT", invited);
    screen.friendToInvite = 0;
}

// Invites a friend to the title's session, which the service makes first when the title hosts none yet.
void StartInvite(Screen &screen, live::UserId user)
{
    screen.friendToInvite = user;
    if (screen.hasSession) {
        InviteToSession(screen);
        return;
    }
    live::SessionOptions options;
    options.slots.publicOpen = 3;
    options.slots.publicFilled = 1;
    live::Result started = live::StartCreateSession(options);
    SetStatus(screen, started == live::Result::SUCCESS ? "HOSTING A SESSION" : "SESSION NOT HOSTED", started);
    if (started != live::Result::SUCCESS)
        screen.friendToInvite = 0;
}

// Accepts a friend's invitation and asks the matchmaking service for its session. The session is read from the
// list's entry before the answer, which clears it there.
void AcceptInvite(Screen &screen, const live::Friend &inviter)
{
    live::SessionId session = inviter.session;
    live::Result answered = live::AnswerInvite(PORT, inviter.id, live::InviteAnswer::ACCEPT);
    live::Result finding = answered == live::Result::SUCCESS ? live::StartFindSession(session, screen.searchReply) : answered;
    ReportChange(screen, "INVITATION ACCEPTED, LOOKING FOR ITS SESSION", finding);
}

// A on a friend's row: answers what waits, else invites the friend.
void ActOnFriend(Screen &screen)
{
    if (screen.friendList.selected < 0)
        return;
    const live::Friend &entry = screen.friends[static_cast<size_t>(screen.friendList.selected)];
    if (entry.inviteReceived)
        AcceptInvite(screen, entry);
    else if (entry.requestReceived)
        ReportChange(screen, "REQUEST ACCEPTED", live::AnswerFriendRequest(PORT, entry.id, live::RequestAnswer::ACCEPT));
    else if (!entry.requestSent)
        StartInvite(screen, entry.id);
}

// X on a friend's row: declines what waits, else removes the friend or takes the user's request back.
void RefuseFriend(Screen &screen)
{
    if (screen.friendList.selected < 0)
        return;
    const live::Friend &entry = screen.friends[static_cast<size_t>(screen.friendList.selected)];
    if (entry.inviteReceived)
        ReportChange(screen, "INVITATION DECLINED", live::AnswerInvite(PORT, entry.id, live::InviteAnswer::DECLINE));
    else if (entry.requestReceived)
        ReportChange(screen, "REQUEST DECLINED", live::AnswerFriendRequest(PORT, entry.id, live::RequestAnswer::DECLINE));
    else
        ReportChange(screen, entry.requestSent ? "REQUEST TAKEN BACK" : "FRIEND REMOVED", live::RemoveFriend(PORT, entry.id));
}

// A on a row of the board: asks that user to be a friend.
void AskBoardUser(Screen &screen)
{
    if (screen.boardList.selected < 0)
        return;
    live::UserId user = screen.boardRows[static_cast<size_t>(screen.boardList.selected)].user;
    ReportChange(screen, "REQUEST SENT", live::RequestFriend(PORT, user));
}

// --- Live

// Starts signing the stored account in with the statistics service, and says why when it cannot start.
void StartSignIn(Screen &screen)
{
    if (!screen.hasAccount || screen.account.requiresPasscode) {
        SetStatus(screen, screen.hasAccount ? "THE ACCOUNT HAS A PASS CODE" : "NO ACCOUNT ON THIS CONSOLE");
        return;
    }
    live::SignInOptions options;
    options.players[PORT].user = screen.account.id;
    options.statistics = true;
    live::Result started = live::StartSignIn(options);
    SetStatus(screen, started == live::Result::SUCCESS ? "SIGNING IN" : "SIGN-IN NOT STARTED", started);
}

// The title is signed in: the friends list is watched from now on, and the user's board entry is read.
void BeginOnline(Screen &screen)
{
    live::Result watching = live::WatchFriends(PORT);
    SetStatus(screen, watching == live::Result::SUCCESS ? "SIGNED IN" : "FRIENDS LIST NOT WATCHED", watching);
    RefreshFriends(screen);
    StartBoardRequest(screen, BoardRequest::READ_OWN_ENTRY);
}

void HandleEvent(Screen &screen, const live::Event &event)
{
    switch (event.kind) {
    case live::EventKind::SIGNED_IN:
        BeginOnline(screen);
        break;
    case live::EventKind::SIGN_IN_ENDED:
        SetStatus(screen, "SIGNED OUT", event.result);
        screen.friendRows.clear();
        screen.boardRows.clear();
        screen.friendList.selected = -1;
        screen.boardList.selected = -1;
        screen.boardRequest = BoardRequest::NONE;
        screen.hasSession = false;
        break;
    case live::EventKind::FRIENDS_CHANGED:
        RefreshFriends(screen);
        break;
    case live::EventKind::INVITE_RECEIVED:
        SetStatus(screen, "A FRIEND INVITES YOU");
        live::AcknowledgeNewInvite(event.port);
        break;
    case live::EventKind::FRIENDS_REQUEST_DONE:
        if (event.result != live::Result::SUCCESS)
            SetStatus(screen, "THE SERVICE DID NOT TAKE IT", event.result);
        break;
    case live::EventKind::STATISTICS_DONE:
        FinishBoardRequest(screen, event.result);
        break;
    case live::EventKind::SESSION_REQUEST_DONE:
        screen.hasSession = event.result == live::Result::SUCCESS && live::GetHostedSession(&screen.session);
        if (screen.hasSession && screen.friendToInvite != 0)
            InviteToSession(screen);
        else if (!screen.hasSession)
            SetStatus(screen, "SESSION NOT HOSTED", event.result);
        break;
    case live::EventKind::SEARCH_DONE:
        // A title would register the session's key here and connect to its host (docs/live.md, "Searching and joining").
        SetStatus(screen, event.result == live::Result::SUCCESS && live::GetSearchResultCount() == 1 ? "THE INVITATION'S SESSION WAS FOUND"
                                                                                                   : "THE INVITATION'S SESSION WAS NOT FOUND",
                  event.result);
        break;
    default:
        break;
    }
}

// One step of Live and what its events change on screen.
void StepLive(Screen &screen)
{
    screen.state = live::Update();
    live::Event event;
    while (live::NextEvent(&event))
        HandleEvent(screen, event);
}

void Press(Screen &screen, Button button)
{
    if (button == Button::BACK) {
        screen.running = false;
        return;
    }
    if (screen.state != live::SignInState::SIGNED_IN) {
        if (button == Button::A && screen.state != live::SignInState::SIGNING_IN)
            StartSignIn(screen);
        return;
    }
    ui::ListState &list = screen.isBoardFocused ? screen.boardList : screen.friendList;
    int rowCount = static_cast<int>(screen.isBoardFocused ? screen.boardRows.size() : screen.friendRows.size());
    if (button == Button::DPAD_LEFT || button == Button::DPAD_RIGHT) {
        screen.isBoardFocused = button == Button::DPAD_RIGHT;
    } else if ((button == Button::DPAD_UP || button == Button::DPAD_DOWN) && rowCount > 0) {
        list.selected = std::clamp(list.selected + (button == Button::DPAD_DOWN ? 1 : -1), 0, rowCount - 1);
    } else if (button == Button::A && screen.isBoardFocused) {
        AskBoardUser(screen);
    } else if (button == Button::A) {
        ActOnFriend(screen);
    } else if (button == Button::X && !screen.isBoardFocused) {
        RefuseFriend(screen);
    } else if (button == Button::Y && screen.boardRequest == BoardRequest::NONE) {
        screen.wins++;
        screen.rating += RATING_STEP;
        StartBoardRequest(screen, BoardRequest::WRITE_WIN);
    }
}

// --- The screen

// A panel with its rows as a list: each row's name at the left as it was written, its detail at the right.
void DrawRowsPanel(const ui::Rect &area, const char *heading, const std::vector<Row> &rows, ui::ListState &state, bool isFocused, const char *whenEmpty)
{
    const ui::Theme &theme = ui::GetTheme();
    ui::Panel panel = ui::DrawPanel(area);
    ui::DrawPanelHeading(panel, heading);
    if (rows.empty()) {
        ui::DrawText(panel.x, panel.y, whenEmpty, theme.dimText);
        return;
    }
    ui::Rect listArea{panel.x, panel.y, panel.width, panel.bottom - panel.y};
    ui::ListView list = ui::BeginList(listArea, static_cast<int>(rows.size()), ROW_HEIGHT, isFocused ? state.selected : -1, state);
    for (int index = 0; index < static_cast<int>(rows.size()); index++) {
        if (!ui::IsRowVisible(list, index))
            continue;
        const Row &row = rows[static_cast<size_t>(index)];
        ui::Rect rect = ui::ListRow(list, index);
        float textY = ui::CentreIn(rect, ui::GetTextHeight());
        ui::DrawTextAsWritten(rect.x + 22, textY, row.name, theme.text);
        ui::DrawText(rect.x + rect.w - ui::MeasureText(row.detail) - 8, textY, row.detail, row.detailColour);
    }
    ui::EndList(list);
}

void Draw(Screen &screen)
{
    const ui::Theme &theme = ui::GetTheme();
    ui::BeginFrame();
    static const std::string NAME = "LIVE FRIENDS";
    ui::DrawGlowingText((WIDTH - ui::MeasureText(NAME, 3)) / 2, 28, NAME, theme.accentPale, theme.accent, 3);
    std::array<ui::Rect, 2> columns;
    static constexpr std::array<float, 2> WEIGHTS = {1, 1};
    ui::SplitColumns(ui::Rect{MARGIN, PANELS_Y, WIDTH - 2 * MARGIN, PANELS_HEIGHT}, WEIGHTS, 16, columns);
    bool isSignedIn = screen.state == live::SignInState::SIGNED_IN;
    DrawRowsPanel(columns[0], "FRIENDS", screen.friendRows, screen.friendList, !screen.isBoardFocused, isSignedIn ? "NO FRIENDS YET" : "NOT SIGNED IN");
    DrawRowsPanel(columns[1], "LEADERBOARD", screen.boardRows, screen.boardList, screen.isBoardFocused, isSignedIn ? "NO ENTRIES YET" : "NOT SIGNED IN");
    const ui::FittedText &status = ui::FitText(screen.status, WIDTH - 2 * MARGIN);
    ui::DrawFittedTextCentred(WIDTH / 2, STATUS_Y, status, theme.accentPale);

    static const std::vector<ui::Hint> IDLE_HINTS{{ui::GamepadGlyph(Button::A), "SIGN IN"}, {ui::PillGlyph("BACK"), "QUIT"}};
    static const std::vector<ui::Hint> FRIENDS_HINTS{{ui::GamepadGlyph(Button::A), "ACCEPT OR INVITE"},
                                                     {ui::GamepadGlyph(Button::X), "DECLINE OR REMOVE"},
                                                     {ui::GamepadGlyph(Button::Y), "ADD A WIN"},
                                                     {ui::PillGlyph("BACK"), "QUIT"}};
    static const std::vector<ui::Hint> BOARD_HINTS{
        {ui::GamepadGlyph(Button::A), "ASK TO BE A FRIEND"}, {ui::GamepadGlyph(Button::Y), "ADD A WIN"}, {ui::PillGlyph("BACK"), "QUIT"}};
    const std::vector<ui::Hint> &hints = !isSignedIn ? IDLE_HINTS : screen.isBoardFocused ? BOARD_HINTS : FRIENDS_HINTS;
    ui::DrawHints((WIDTH - ui::MeasureHints(hints)) / 2, HINTS_Y, hints);
    ui::EndFrame();
}

}  // namespace

int main()
{
    // Every word in capitals, the results Live describes in lower case included; the gamertags are drawn as written.
    ui::Theme theme = ui::PlainTheme();
    theme.capitals = true;
    if (!ui::Open(theme))
        return 1;
    // One layout at both screen sizes: 854 x 480 units, squeezed into 640 x 480 at 480p.
    canvas::SetLogicalSize(static_cast<int>(WIDTH), static_cast<int>(HEIGHT));
    Screen screen;
    screen.friendRows.reserve(live::MAX_FRIENDS);
    screen.boardRows.reserve(BOARD_ROWS);
    std::array<live::StoredUser, live::MAX_STORED_USERS> stored{};
    screen.hasAccount = live::GetStoredUsers(stored) > 0;
    screen.account = stored[0];
    // The first frame goes up before the network starts, which the sign-in's start waits for.
    Draw(screen);
    StartSignIn(screen);
    while (screen.running) {
        gamepad::ButtonEvent event;
        while (gamepad::NextButtonEvent(&event)) {
            if (event.pressed)
                Press(screen, event.button);
        }
        StepLive(screen);
        Draw(screen);
    }
    live::Shutdown();
    ui::Close();
    return 0;
}
