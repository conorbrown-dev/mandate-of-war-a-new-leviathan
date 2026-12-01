# Multiplayer menu and lobby: design proposal

Status: **first version built, with the suggested answers** (two players on a local network or VPN, fixed sides, no co-operative play against the computer, no chat, no internet server). The choices marked **(review)** can still be changed. Where the build differs from this proposal: the settings are the map size and the order delay (the scenario takes no seed); there is no in-match line naming the other player or counting down a wait; the host listens on every network address unless **This computer only** is ticked, rather than choosing one.

## What exists today

- A network match for two players works underneath the game: `net_host`, `net_join`, `net_leave` and `net_status` on the bridge (`gdextension/gd_extension.cpp`, `src/bridge/net_match.hpp`). It has been tried only on one computer.
- Both computers must build the same world **before** they connect. The handshake then refuses a different game build, map, content, visual pack, settings or starting state, with a message. It does not send settings from the host to the joiner.
- A match stops, and stays stopped, when refused, desynced, timed out (120 s to connect, 15 s of silence), disconnected or failed.
- Before this was built, the match could only be started by developer tools.
- There is no match discovery, no way through home routers (NAT traversal), no encryption and no sign-in.

## Scope of a first version (review)

Two players, one against the other, on a local network or a VPN such as one that gives each computer a reachable address. The host shares an address and port. No computer opponent, no spectators, no teams, no chat, no reconnecting, no saved network games.

## Flow

```
Main menu ── Multiplayer ──┬── Host game ──► Lobby (host) ──┐
                           └── Join game ──► Lobby (joiner) ─┴─► Loading ──► Match ──► Result
                                                    any step can end in ► "Match ended" panel
```

## Screen 1: main menu

Add one **Multiplayer** button beside the existing start and native-skirmish buttons. The existing buttons do not change.

## Screen 2: Multiplayer

```
┌ MULTIPLAYER ──────────────────────────────────────────┐
│  Your name  [ Commander            ]                  │
│                                                       │
│  HOST A GAME                  JOIN A GAME             │
│  Port [ 51300 ]               Host address [        ] │
│                               Port         [ 51300 ]  │
│  [ Host ]                     [ Join ]                │
│                                                       │
│  Play only with people you trust: the connection is   │
│  not encrypted and does not check who connects.       │
│                                            [ Back ]   │
└───────────────────────────────────────────────────────┘
```

- Remember the name, port and last address on this computer. These are display and connection settings, never part of the match state.
- Check the fields as they are typed. **Join** stays off until the address and port are usable.

## Screen 3: lobby

The same layout for both. Only the host can change match settings.

```
┌ LOBBY ─────────────────────────────────────────────────────────┐
│  Address to share:  192.168.1.20 : 51300          [ Copy ]     │
│                                                                │
│  PLAYERS                              MATCH SETTINGS           │
│  1  Commander (host)  Side A  ✓ Ready   Scenario  Broken Strait│
│  2  waiting...                          Map size  [ 40 km ▾ ]  │
│                                         Seed      [ 4821 ] [↻] │
│                                         Delay     [ Normal ▾ ] │
│  Connection: waiting for a player                              │
│                                                                │
│  [ Leave ]                              [ Ready ]  [ Start ]   │
└────────────────────────────────────────────────────────────────┘
```

- **Sides (review):** the first version keeps the scenario's two sides and their factions. The host is side A and the joiner side B. A **Swap sides** button and faction choice come later, because a faction choice changes how the world is built.
- **Map size:** the same choices as single player.
- **Seed:** shown so both players can see it; the host can reroll it.
- **Delay (review):** Low, Normal (3 ticks, 150 ms, today's default) or High. It is fixed once the match starts. Show the real figure in a tooltip.
- **Speed:** not shown. A network match always runs at normal speed.
- **Ready and Start:** changing any setting clears both players' Ready. **Start** is on for the host only when both are ready.
- **Leaving:** if the host leaves, the lobby closes for both with a message.

## Screen 4: loading

Both computers build the world from the lobby's settings, then run the existing handshake. Show these steps with a **Cancel** button: *Building the map → Checking both games match → Waiting for the other player → Starting*.

## In the match

- A small status line: the other player's name and **Connected**. When a tick has waited more than 1 s **(review)**: *Waiting for Alex... (12 s until disconnect)*.
- Pause, speed controls, save, load and debug tools are hidden.
- Orders take effect after the delay. Show a marker at once so a click feels answered. It must be marked as *sent*, because the simulation can still refuse the order when it runs.
- **Leave match** asks for confirmation and says that the match cannot be rejoined.
- Result screen: say who won by name, and offer **Back to menu**. Rematch comes later.

## "Match ended" panel

One panel for every way a match stops. It shows a plain sentence first, then the technical message under **Details**, then **Back to menu**.

| Phase from `net_status` | What the player reads (review) |
|---|---|
| Refused | "Your game and the host's don't match." Then what differs: version, map, game data, visual pack or settings. |
| Desynced | "The two games stopped matching, so the match has ended." Details give the tick. |
| TimedOut, connecting | "Couldn't connect." Suggest checking the address, the port and the host's firewall. |
| TimedOut, playing | "The other player stopped responding." |
| Disconnected | "The connection was lost." Today this cannot tell a player who left from a dropped line. |
| Failed | "The match couldn't continue." |

No outcome should be shown as a win or a loss unless the simulation decided one.

## What has to be built

| # | Work | Layer | Why |
|---|---|---|---|
| 1 | Let the playable view play either side | Godot, bridge queries | `main.gd` assumes side 0 in many places (`HUMAN_PLAYER_ID`). Match results, the match record and some rules also take side 0's view. **This is the largest job and everything else depends on it.** |
| 2 | Show only the local side's intelligence | Godot, bridge | Queries answer for any side they are asked about, so the view must ask only for its own. |
| 3 | A lobby stage before the world exists | `net/`, bridge | The host must send names, settings and Ready states first. Proposal: small versioned lobby messages on the same connection, then hand the connection to the lockstep session. They never enter the simulation. |
| 4 | Limits on lobby messages | `net/` | Fixed size limits on names and fields, reject anything else, and add them to the reader mutation tests. Names are display text only. |
| 5 | Menu, lobby, loading, status line and ended panel | Godot | New scene `multiplayer_menu.tscn`, separate from `main.gd`, which is already large. |
| 6 | Let the host choose which network address to listen on | bridge, Godot | An empty address listens on every network interface. Show that clearly. Opening a firewall port stays the player's own action. |

Suggested order: 1 and 2 (testable with the existing developer connection), then 3 and 4, then 5 and 6.

## Known limits to accept or fix

- **Cheating:** in lockstep each computer holds the whole match, so a modified game could reveal the enemy. Fog of war is enforced only by what the view shows. Fine among friends; not for ranked play.
- **Computer opponent:** the AI only plays the scenario's second side, so "two players against AI" is not possible yet.
- **Game version:** the network version number is raised by hand (`kNetworkBuildVersion`).
- **Internet play:** needs port forwarding or a VPN. A relay or NAT traversal needs a server, which is a separate decision with running costs.
- **Not yet tried:** two real computers.

## Testing

- Lobby messages: unit tests for every message, wrong order, oversized and damaged input.
- Two headless instances on `127.0.0.1`: host, join, change settings, ready, start, play, leave.
- Each row of the "Match ended" table, produced on purpose.
- Side B: the single-player view tests run again while playing side 1.
- By hand, on two computers, before calling it done.

## Questions for you

1. Is two players over a local network or VPN enough for the first version?
2. Fixed sides first, or do you need side and faction choice from the start?
3. Should players be able to play together against the computer? That needs AI work first.
4. Do you want text chat in the lobby?
5. Should internet play without a VPN or port forwarding be a goal? It would need a server.
