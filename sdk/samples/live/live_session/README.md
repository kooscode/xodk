live_session
============

![screenshot](screenshot.png)

*The joining console: in the host's session, its datagrams answered through the secure address.*

Two consoles that run this title meet in a session of Xbox Live through `xodk::live`
([`docs/live.md`](../../../docs/live.md), "Sessions"), one as the host and one as a joining console; one title has both
roles, since a search finds the sessions of the title that asks. On the host, A advertises a session with the
matchmaking service (`StartCreateSession`), registers its key, answers quality probes with the host's gamertag
(`StartListening`) and opens a datagram socket. On the other console, X searches (`StartSearch`), measures the
connection to each host found (`StartQualityLookup`), registers the key of the one with the shortest round trip,
gets its secure address (`GetSecureAddress`) and sends it a datagram a second through an ordinary socket
(`network::SendTo`); the first one starts the key exchange between the two consoles, and the host sends each one back.
The left panel shows the sign-in, the session (the host counts its players and updates the session's slots as
consoles come and go) and the connection with the round trip of the last datagram; the right panel lists Live's
events as they arrive. A host that signs out and in again keeps its session: Live advertises it at the console's new
address by itself, and the panel shows the event. Every result of Live and of the sockets is checked, and a failure
is a line on the events panel.

Needs two consoles, each with an account on its hard disk made by a dashboard that signs up with the service, the
service's DNS server in each console's network settings, and a network on which the two reach each other on UDP port
3074. An account with a pass code is not signed in. The panels and the button hints are XODK UI's widgets on the
canvas.

**Writes to the console:** a sign-in changes the hard disk as the service's own client library does. It stores the
machine's account in the console's configuration sector when the service makes a new one, keeps the sign-in's tickets
and the time each user last signed in (the order the accounts are listed in) in files under `E:\CACHE`, and sets the
console's clock when a server reports it too far off. Run it on a console whose accounts and clock may change.

**Controls:** A hosts a session; X searches for one and joins it; B leaves the session; Y signs out, or signs in again;
BACK ends the title.

**Needs to run:** two consoles, each with a stored account, a service reachable through their DNS servers, and UDP port 3074 open between them.
The rules for a Live title of your own: [`agents/live.md`](../../../agents/live.md).

Written for XODK.
