live_friends
============

![screenshot](screenshot.png)

*The first user's friends list with an invitation that waits, and the first page of the leaderboard.*

The first account stored on the console signs in to Xbox Live with the statistics service, and the title shows its
friends and a leaderboard through `xodk::live` ([`docs/live.md`](../../../docs/live.md)). The left panel is the user's
friends list as `<xodk/live/friends.hpp>` keeps it while it is watched: each friend with what the service says of it
(online, playing, in a session friends can join), and the requests and invitations that wait. A request is accepted
or declined, a friend is invited to a session the title hosts, a friend's invitation is accepted and its session found
at the matchmaking service, a friend is removed. The right panel is the first page of leaderboard 1 from
`<xodk/live/statistics.hpp>`, each row with its rank, gamertag, rating and wins: Y adds a win to the user's own entry
and reads the page again, and A on a row asks that row's user to be a friend. `live::Update` runs once a frame and
`live::NextEvent` drives everything; the panels' words are made again only when an event says that something
changed. Needs an account on the console's hard disk, made by a dashboard that signs up with the service, and the
service's DNS server in the console's network settings; an account with a pass code is not signed in. The panels,
the lists and the button hints are XODK UI's widgets on the canvas.

**Writes to the console:** a sign-in changes the hard disk as the service's own client library does. It stores the
machine's account in the console's configuration sector when the service makes a new one, keeps the sign-in's tickets
and the time each user last signed in in files under `E:\CACHE`, and sets the console's clock when a server reports
it too far off. This sample also writes the user's friends list and mute list to the files under `E:\CACHE` that every
title on the console shares, and, when an invitation to another title is accepted, the record that title reads at
its start. Run it on a console whose accounts and clock may change.

**Writes to the service:** every press that changes something changes the account for good. A and X on the friends
panel send, accept, decline and take back friend requests and invitations and remove friends from the account's
friends list; A on a friend hosts a session at the matchmaking service under the title's ID and shows the user to
friends as playing in it; A on a leaderboard row sends that user a friend request; Y writes the account's rating and
wins to leaderboard 1 of the title's ID, 25 points and one win more each press. Use an account and a service where
that is welcome.

**Controls:** D-pad left and right pick the panel, up and down the row. On the friends panel A accepts a request or
an invitation, or invites the friend; X declines, or removes the friend. On the leaderboard A asks the row's user to
be a friend. Y adds a win; BACK ends the title.

**Needs to run:** a console with a stored account, and a service reachable through the console's DNS servers that grants the title's ID
the statistics service.
The rules for a Live title of your own: [`agents/live.md`](../../../agents/live.md).

Written for XODK.
