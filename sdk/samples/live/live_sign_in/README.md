live_sign_in
============

![screenshot](screenshot.png)

*The first stored user signed in, with the matchmaking service granted and an open NAT.*

The first account stored on the console signs in to Xbox Live through `xodk::live` ([`docs/live.md`](../../../docs/live.md)):
the online service the console's network settings lead to, with no server named by the title. The left panel shows the
account's gamertag, the sign-in's state with the reason when it fails, whether the matchmaking service was granted and
the NAT type; the right panel lists the events as they arrive, with the time. `live::Update` runs once a frame and
`live::NextEvent` feeds the list; the panels' words are made again only when something changes. Needs an account on
the console's hard disk, made by a dashboard that signs up with the service, and the service's DNS server in the
console's network settings; without an account it says so. An account with a pass code is not signed in. The panels
and the button hints are XODK UI's widgets on the canvas.

**Writes to the console:** a sign-in changes the hard disk as the service's own client library does. It stores the
machine's account in the console's configuration sector when the service makes a new one, keeps the sign-in's tickets
and the time each user last signed in (the order the accounts are listed in) in files under `E:\CACHE`, and sets the
console's clock when a server reports it too far off. Run it on a console whose accounts and clock may change.

**Controls:** A signs out, or signs in again; Y tells the service the user is playing, or no longer; BACK ends the title.

**Needs to run:** a console with a stored account, and a service reachable through the console's DNS servers.
The rules for a Live title of your own: [`agents/live.md`](../../../agents/live.md).

Written for XODK.
