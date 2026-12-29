# Exact client adapters — ml1860

"Private" below means Valve's undocumented client interfaces. These are
compatibility adapters for genuine Valve libraries, not replacements for the
libraries or their authentication/DRM.
An unrecognized SHA-256 or mismatched method address fails closed. Interface
names and PE timestamps alone never authorize private calls.

The previously supported September build has SHA-256
`caba4826aa3501039d095aee1843a6bfb270fb43a3ab4455b2d6733223579fee`.
ml1860 also supports the owner's device's exact January build:
`71b391fe9f3e2006cbc81a5c75eef3eb4186012deabfdb2c8b7e8d4850ecf640`,
PE timestamp 1769726215. `MADEIRA_DOCK_CLIENT_202601=0` disables this adapter.
`[steam-host] ml1860 session-client-adapter=202601` identifies selection;
it is not authentication or entitlement evidence.

dock-client-202611 adds the November 13 2026 build:
`669fa08e259277fbf5a1dfe15ce88afe734e89151194304b44d92f418dcc985b`,
26,787,480 bytes, PE timestamp 1794535322. `MADEIRA_DOCK_CLIENT_202611=0`
disables this adapter (rejection 30, as for an unknown build).
`[steam-host] ml1860 session-client-adapter=202611` identifies selection.
See "November 2026 build" below: four IClientUserMap slots moved, so slots
are now per layout too.

## Provenance and independent inspection

Fetched from Valve on 2026-09-24 via HTTPS:
`https://client-update.akamai.steamstatic.com/steam_client_win32`.
The returned manifest reports version 1769731672 and names
`bins_win32.zip.23e34a6d4b10596a44561a5100dac5585d2517da`, downloaded
from the same host. Archive SHA-256 matches its manifest:
`8b712b2a3412a9066b7725f4e1c5cef9a7ca5b187b6585a5b92d25d09df0ba62`.
Its steamclient64.dll matches the device report byte fingerprint exactly.
Windows Authenticode verification reports Valid, signer Valve Corp.
Downloaded files and analysis output stay ignored in `.build/client-jan2026`.
No Valve DLLs or archives are included in the app/repository distribution.

RTTI gives offset-zero vtables CSteamClient at RVA 0x12ec718,
IClientUserMap at 0x12b8938, IClientAppManagerMap at 0x12c0278.
All 14 called private methods are pinned in `src/client_layout.c`. User and
manager method names were independently checked via their RIP-relative IPC
strings, including LogOn, SetLoginToken, BIsSubscribedApp, GetSubscribedApps,
LaunchApp and GetAppInstallDir. Slots are unchanged between these two builds.

Disassembly comparison of the called wrappers (through their first return)
retains identical argument registers/stack widths and return widths. Engine
user/manager wrappers have identical normalized instructions. Differences in
the others are equivalent signed-negative cleanup tests and reordered loads
before the same underlying call; manager IPC type constants vary by build.
Those constants are implemented by Valve's own matching library, not Dock.
GetAPICallResult still forwards the same buffer/size/callback/failure args.
This inspection is bounded ABI evidence, not full behavioral compatibility.
The launch callback remains strictly checked for ID 1270027, 524 bytes, the
requested GameID and success. Do not loosen it if a future device test fails.

Reproduce the independent RTTI/table checks with Python (no DLL execution):

```
python tools/check-client-layout.py PATH_TO_OFFICIAL_STEAMCLIENT64_DLL
```

Portable sanitizer tests reject unknown/partial/changed fingerprints and
mismatched method pointers. A native Windows probe using the isolated official
January DLL verified all session pointers, with login/launch disabled, and
exited 0. Disabling the January adapter reproduces rejection 30. This does not prove native-token authentication or iOS game launch.
The original supported September table is also checked for regression.

## Device result motivating the change

Log 60 / ml1850 got past the earlier native stale-image crash, loaded both
interfaces, then returned session-unsupported-client=1 / probe-result=30.
It never reached authentication. The apparent infinite wait was separately a
public runtime notification gap on normal Wine exit. ml1860 fixes the common
exit wrapper and exports a bounded whitelist of Dock report fields, including
this adapter revision and fingerprint, in the normal Madeira log.

## ml1990 — custom executable (CEG) preparation

Both pinned builds add one called method, independently identified in each:
IClientUserMap slot 71 wrapper, September RVA `0x84e8b0`, January RVA
`0x82a8c0`. Slot 70 is GetCustomBinariesState (`0x769b60` / `0x74cc60`;
not called). Each wrapper names "RequestCustomBinaries" through a
RIP-relative LEA and serializes IPC function ID `0x08711e2c` and fencepost
`0x08b15ab0`; `tools/check-client-layout.py` now verifies slot, RVA, name
and function ID. Slot 70's wrapper fails that name check (January negative control).

Wrapper ABI (both builds, identical instructions except call targets):
rcx this, edx u32 AppID, r8b bool, r9b bool, one stack argument serialized
as 8 bytes; it reads one response byte (must be 11) and a 4-byte result,
returning 55 (k_EResultRemoteCallFailed) on IPC failure. The server
dispatcher (`cmp eax,0x8711e2c`) calls the user object's slot 71 with the
same five values. That implementation (`0x9b0860` Jan / `0x9e0d40` Sep)
immediately writes `0` through the fifth value, so it is a `uint32 *`
(the older 32-bit reference lists it as bytes4), then returns: 2 unknown
or uninstalled app, 10 app busy (updating/running flags), 1 with no
CustomExecutable entries, 9 no install folder, else 1 and the count of
per-file jobs started or already in progress. OpenSteamworks reference
lists the older build as `RequestCustomBinaries(AppId_t, bool, bool, uint)`.

First bool: skip DRM-identifier extraction and force a refresh. With zero
identifiers the job reports success without downloading, so Dock passes
false. Second bool: job flag 0x10, which ends the job with Busy (10) after a
server Busy reply instead of Valve's own retry loop; Dock passes false and
bounds the total wait itself (5 minutes).

Completion: CDRM::OnDRMDownloadJobFinish posts callback **1020025**
(`0xf9079`), 8 bytes: int32 EResult, uint32 AppID, once per job (source file
clientjobrequestcustombinary.cpp; strings "OnDRMDownloadJobFinish: %u (%s)").
Each server reply also posts 1020024 (`0xf9078`), 12 bytes: EResult, AppID,
bool. Identical IDs/sizes in both builds. The launch-time runtime DRM path
posts 1020025 with the same layout (Timeout 16) after a 0x8000DEAD report.

LaunchApp does not itself request custom binaries: the only callers of the
per-file request (`0x4f2a50` Jan) are this IClientUser method and the running
game's legacy DRM IPC fix-up. Hence the explicit request before LaunchApp.
Extraction reads PE resources (STEAM_SPLIT_GUID/STEAM_GUIDD/STEAM_MINSTANCE)
in process. The file list comes from the app manifest's CheckGuid entries.
Delivery of 1020025 to a global-user pipe and server success remain unproven
at runtime: this is static evidence only.

## Offline logon (see OFFLINE.md)

Both pinned builds add three called methods on IClientUserMap, at the same
slots in each: 5 `GetLogonState` (September RVA `0x77e460`, January
`0x7612c0`, IPC function `0xb3679023`), 214 `CanLogonOffline` (`0x73cbb0` /
`0x720330`, `0xe391b9f0`) and 215 `LogOnOffline` (`0x8415d0` / `0x81dad0`,
`0x706f013f`). `tools/check-client-layout.py` verifies slot, RVA, the method
name each wrapper references through a RIP-relative LEA, and the function ID.

Wrapper ABI, identical in both builds apart from call targets and the known
signed-negative cleanup test: slots 5 and 214 take only `this` and read back a
4-byte result; slot 215 takes `this` and one byte (dl, serialized as 1 byte)
and reads back a 4-byte result. Neighbouring slots 216
`ValidateOfflineLogonTicket` and 217 `BGetOfflineLogonTicket` are not called:
Dock never handles the ticket itself.

## Friends research (January build)

Static inspection on 2026-10-29, on the January build only; `src/friends.c` now
calls the slots below. The CDN still serves manifest
version 1769731672 and the same `bins_win32` archive (SHA-256 matches the
manifest); its steamclient64.dll has the pinned January fingerprint, and
`tools/check-client-layout.py` passes on it. The September DLL is no longer
served, so **friends support is for the January adapter only** (the November
2026 adapter, below, pins it as well); on September (or any other build) the friends feature reports unavailable and
the launch proceeds as before.

Accessor: CSteamClient slot **13** (`0x943510`). Its instructions are
identical to slot 8 (GetIClientUser, pinned) except the field it returns:
`ClientInterfaces_t+0x20` instead of `+0x18`. The constructor caller at
`0x9ed414` stores the object built at `0x728730`, which installs vtable
`IClientFriendsMap` (RVA `0x12bbed8`), into `+0x20`; the same caller stores
the IClientUserMap object into `+0x18` (`0x9ed5fc`), cross-checking slot 8.

IClientFriendsMap slots, each named by its wrapper's RIP-relative LEA:

| Slot | RVA | Method |
| ---: | --- | --- |
| 4 | 0x768a20 | GetPersonaState (IPC 0x534bc194) |
| 5 | 0x848460 | SetPersonaState (IPC 0xe333cf87); pinned, not called |
| 7 | 0x752d60 | GetFriendCount |
| 10 | 0x7526f0 | GetFriendByIndex |
| 12 | 0x754910 | GetFriendRelationship |
| 13 | 0x7542b0 | GetFriendPersonaState |
| 14 | 0x753c20 | GetFriendPersonaName |
| 23 | 0x753250 | GetFriendGamePlayed (IPC 0xe0ce182e) |
| 25 | 0x753580 | GetFriendGameServer |
| 32 | 0x82e020 | RequestUserInformation (IPC 0xbc9a7cbb); pinned, not called |
| 93 | 0x754aa0 | GetFriendRichPresence |
| 96 | 0x82b830 | RequestFriendRichPresence |
| 194 | 0x81f0a0 | NotifyLobbyJoinRequested (IPC 0x0e74cb2a) |
| 195 | 0x81f4f0 | NotifyRichPresenceJoinRequested |
| 215 | 0x812f10 | InviteUserToGame (IPC 0x481f046d) |

Not to be called: 188/190 ActivateGameOverlayInviteDialog* (overlay UI).

Full wrapper review (Phase 1; each serializes the pipe, the function ID, its
arguments, then a fencepost, and checks response byte 11):

| Slot | Arguments after `this` | Returns |
| ---: | --- | --- |
| 7 | int32 flags | int32 |
| 10 | hidden `uint64 *` result (rdx), int32 index, int32 flags | CSteamID through rdx |
| 13 | uint64 SteamID | int32 |
| 14 | uint64 SteamID | string (copied at once) |
| 23 | uint64 SteamID, `FriendGameInfo_t *` | bool, then 24 bytes into the pointer |
| 93 | uint32 AppID, uint64 SteamID, string key | string or NULL |
| 215 | uint32 AppID, uint64 SteamID, string connect | bool |
| 194 | uint32 AppID, uint64, uint64 | bool |
| 195 | uint32 AppID, uint64 SteamID, string connect | bool |

Slot 4 is not in that review: `src/friends.c` calls it with no arguments after
`this` and reads an int32.

Slot 194's two IDs are serialized and forwarded by the server dispatcher
(`0x798d29`) in the same order; Dock passes lobby then friend, following the
reference and `GameLobbyJoinRequested_t`. Joining a friend's lobby this way has
worked on a device (`docs/HANDOFF.md`).

Earlier entry-register notes (first instructions only): GetFriendGamePlayed takes rdx (8-byte SteamID) and r8 (out pointer);
InviteUserToGame takes edx (4 bytes), r8 and r9; NotifyLobbyJoinRequested
takes edx (4 bytes, AppID), r8 and r9 (lobby and friend SteamIDs). The wrapper
review above replaces these notes for the slots it lists, and
`tools/check-client-layout.py` checks the pinned slots, names and IPC IDs.

Consequences:
- Joining a running game: NotifyLobbyJoinRequested / NotifyRichPresenceJoin
  Requested are the client's own path for an accepted invite (they post the
  game's GameLobbyJoinRequested / GameRichPresenceJoinRequested), so no game
  restart is needed for games that listen to those callbacks.
- Joining at start: the host already passes MADEIRA_STEAM_HOST_ARGUMENTS to
  LaunchApp's pszUserArgs (bounded), so `+connect_lobby <id>` needs no new
  launch path. Untested live.
- Host lifetime: the launch loop polls callbacks every 50 ms until 3 s after
  the game exits, and the friends feed and commands run in that loop.

## Friends sign-in (January build, 2026-10-30)

| Where | RVA | What |
| --- | --- | --- |
| CSteamClient slot 69 | 0x9447d0 | GetIClientSharedConnection(user, pipe): same shape as slot 13, returns `ClientInterfaces_t+0x118`, where the bundle constructor (`0x9ed519`) stores the object built at `0x729cc0` (vtable IClientSharedConnectionMap) |
| IClientSharedConnectionMap 0 | 0x70a0b0 | AllocateSharedConnection() -> uint32 handle (IPC 0x309e429d) |
| IClientSharedConnectionMap 2 | 0x832cb0 | SendMessage(uint32 handle, const void *data, uint32 size) -> bool (IPC 0x8ad70af2) |

Other slots, not called: 1 ReleaseSharedConnection, 3
SendMessageAndAwaitResponse, 4 RegisterEMsgHandler, 5
RegisterServiceMethodHandler, 6 BPopReceivedMessage, 7 InitiateConnection.

A message is `uint32 EMsg | 0x80000000`, `uint32` header length, a
CMsgProtoBufHeader (empty, or `routing_appid` field 3), then the body; the
client fills SteamID and session as for the web UI. Field numbers come from
the Friends window's own message definitions: CMsgClientChangeStatus 1
persona_state, 5 persona_set_by_user, 7 need_persona_response, 8
is_client_idle; CMsgClientRequestFriendData 1 persona_state_requested, 2
friends (fixed64); CMsgClientMMSInviteToLobby 2 steam_id_lobby, 3
steam_id_user_invited (fixed64). Builders: `src/friends_format.c`, byte-checked
in `tests/test-friends_format.c`.

Why it is needed: `SetPersonaStateInternal` (`0x9e61d0`) returns early in
web-UI mode (`0x68f550` true) after posting `SetPersonaStateInternal_t`; the
status sender `0x590850` needs logon state 4 and drops an unchanged status
(`0x1d`). Logon setup (`0x9dab1d`) reads `PersonaStateDesired` and
`AutoSignIntoFriends`.

Service calls use EMsg 151 with header field 12 target_job_name; Dock sends
`Chat.RequestFriendPersonaStates#1` this way (no response is read).

## November 2026 build (dock-client-202611, inspected 2026-12-06)

**File and provenance.** Fetched from Valve on 2026-12-06 via HTTPS:
`https://client-update.akamai.steamstatic.com/steam_client_win64`, manifest
version 1794536281, package `bins_win64.zip.119a215939f1426cff28bdf03a5c55fcd865720c`
(64,658,652 bytes), whose SHA-256
`5c9337cc6712adc696db81d483cc63663559bcf8604539f6b745883f505526d6` matches the
manifest. Its steamclient64.dll is byte-identical to the copy from the owner's
auto-updated Windows PC (SHA-256 `669fa08e...`, PE timestamp 1794535322 =
2026-11-13 02:02 UTC). Authenticode, checked on Linux without executing the DLL:
the PE image hash (SHA-256) equals the signed SpcIndirectData digest, the content
messageDigest matches, the RSA signature over the signed attributes verifies
with the signer certificate (CN=Valve Corp., O=Valve Corp., Bellevue, WA, US),
and that certificate chains to DigiCert Trusted Root G4 through DigiCert Trusted
G4 Code Signing RSA4096 SHA384 2021 CA1 (`openssl verify`, system roots). The
same check passes on the January DLL from `bins_win32` (manifest 1769731672,
still served). Not a Windows WinVerifyTrust run.
**UNPROVEN:** that the players' file is this one. The 49 kept Get Help reports
(code 30) carry client-pe-timestamp=1794535322 but never kept the hash.

**RTTI.** Offset-zero vtables: CSteamClient `0x138f580` (83 slots; January 81,
two appended at 80-81), IClientUserMap `0x1357d28`, IClientAppManagerMap
`0x135f708` (115; two appended), IClientFriendsMap `0x135b2f0`,
IClientSharedConnectionMap `0x1367f68`.

**Slots: not unchanged this time.** Each IClientUserMap wrapper was named by
its RIP-relative LEA and the whole table compared with January: one method,
`OnSiteAssociationApproval`, is inserted at slot 80, so every IClientUserMap
slot from 80 up moved by one, and January's last slot (259,
SaveHardwareInformationToAccount, not called) is gone, so both tables still have
260 slots. Called slots that moved:

| Method | Sep/Jan slot | Nov slot | Nov RVA |
| --- | ---: | ---: | --- |
| BIsSubscribedApp | 181 | 182 | 0x75d640 |
| GetSubscribedApps | 182 | 183 | 0x7ba890 |
| CanLogonOffline | 214 | 215 | 0x764ef0 |
| LogOnOffline | 215 | 216 | 0x877580 |

On the November table, slot 181 is BGetDurationControlExtendedResults and 214
is BTextFilterIgnoresFriends: calling the old numbers would call the wrong
methods. Dock therefore takes these four slots from the layout
(`slot_subscribed`, `slot_subscriptions`, `slot_can_offline`,
`slot_logon_offline`; 181/182/214/215 for September and January). Unchanged:
IClientUserMap 1, 4, 5, 6, 49, 50, 56, 67, 70, 71; IClientAppManagerMap 2, 5;
every pinned IClientFriendsMap slot; IClientSharedConnectionMap 0, 2;
CSteamClient 8, 13, 33, 43, 69.

**CSteamClient accessors.** Slots 8, 13, 43 and 69 are instruction-identical
to January after address normalisation and return `ClientInterfaces_t+0x18`,
`+0x20`, `+0x90` and `+0x118`. The bundle constructor stores the objects built
at `0x76f810` (IClientUserMap), `0x76d740` (IClientFriendsMap), `0x76cfc0`
(IClientAppManagerMap) and `0x76ecd0` (IClientSharedConnectionMap) into exactly
those fields (calls at `0xa52dbc`, `0xa52bd4`, `0xa52dd6`, `0xa52cd2`). Slot 33
(GetAPICallResult forwarder) has reordered loads only: it still calls `this`
slot 14 and then slot 24 of the result with the same five arguments.

**Wrappers.** All 30 called (and pinned) wrappers were disassembled through
their first return and compared with January after normalising addresses: the
only differences are the known equivalent sign test (`cmpl $0,x; jl` became
`mov x,reg; shr $31,reg; test; jne`), so argument registers, stack widths and
return widths are unchanged. IPC function IDs: unchanged for every wrapper
except BIsSubscribedApp, GetSubscribedApps, CanLogonOffline (`0xe391b9f3`),
LogOnOffline (`0x706f013e`), LaunchApp, GetAppInstallDir,
AllocateSharedConnection (`0x309e42df`) and SendMessage (`0x8ad70ab0`). These
are serialized by Valve's wrapper and matched by Valve's server in the same
DLL; Dock never uses them. `tools/check-client-layout.py` checks them per
revision.

**Constants Dock relies on, same counts in both builds:** the
RequestCustomBinaries dispatcher `cmp eax,0x8711e2c`; callback 1020025
(`0xf9079`) and 1020024 (`0xf9078`) immediates; the launch callback 1270027
posted with size 524 (`0x20c`) at both sites; the
"OnDRMDownloadJobFinish: %u (%s)" string and clientjobrequestcustombinary.cpp.

**Friends.** Pinned for November too (same slots, same names, same IPC IDs
for IClientFriendsMap, identical wrappers apart from the sign test).

`tools/check-client-layout.py` passes on both the November and January DLLs,
including the negative control (slot 70 GetCustomBinariesState fails the
RequestCustomBinaries check) and a name check for every moved slot. Device
behaviour is unproven until a device runs Dock on this client.


## Steam Input activation (dock-steam-input, test only)

Desktop Steam's SteamUI.dll, not the client, activates a game's controller layout.
The controller engine asks for it (`k_EControllerAction_RequestConfigActivation`);
SteamUI gets IClientControllerSerialized from IClientEngine slot 66
(GetIClientControllerSerialized(hPipe)), calls LoadConfigFromVDFString with the
layout text it read itself, then ActivateConfig. Dock runs no SteamUI, so a game
opted in to Steam Input (for example Deadlock, mask ffff) gets no layout: Valve's
controller.txt never logs `Add to Config Cache Request` or `Queueing activation`.

Pinned for the November 2026 build only:
- CSteamClient slot 66 RVA `0x9a86b0`: returns the per-pipe bundle field +0x60, where
  the bundle constructor (0x1389a7bc0) stores the IClientControllerSerializedMap it creates.
- IClientControllerSerializedMap slot 37 RVA `0x7490c0`: `void ActivateConfig(uint32
  controllerIndex, AppId_t appId, bool)`, IPC function `0xe4de7557`. Server slot 37
  reaches CSteamController slot 109, which checks index < 16 and queues the activation.
  The bool's meaning is unknown (SteamUI passes a per-job flag).

Map slots move between builds (ActivateConfig 40/38/37, LoadConfigFromVDFString
38/35/34 in January/September/November), so they are per layout.
tools/check-client-layout.py checks the name, IPC ID and a negative control (slot 36).

`MADEIRA_DOCK_INPUT_ACTIVATE=1` (bool false) or `2` (bool true) turns the test on: once
the game runs, Dock calls ActivateConfig(0, app, bool) 3, 10 and 30 s in. Reports
`input-activate-available` (0, or the mode) and `input-activate` (calls made).
Off by default. LoadConfigFromVDFString is not called yet, so the engine may have no
layout to activate; Valve's controller.txt shows what happened.

### Test 2: load the game's own layout first

Device result of test 1 (Deadlock, November build): Valve's controller.txt logged
`Queueing activation for controller: 0 app: 1422450` for each call and PollState 1 -> 2,
but no `Add to Config Cache Request`, so an empty layout was activated.

LoadConfigFromVDFString is IClientControllerSerializedMap slot 34 on the November build
(RVA `0x876520`, IPC `0x35617405`; slots 33 and 35 fail the name check). The engine
function (CSteamController slot 107) logs `Add to Config Cache Request %u %u` and queues
the layout. Arguments: controller index, app ID, layout text, an optional string (NULL
here), a 64-bit value (0 here) and a required 28-byte source descriptor; SteamUI fills it
`{1, 0, -1, 0, -1, 0, kind}` with kind 4 for apps 769, 250820 and 330050, else 1.

The layout text comes from the game's own action manifest. Deadlock ships
`steam_input_manifest.vdf` ("In Game Actions"), whose `configurations` block names one
file per controller type (`controller_xbox360` -> `xbox_360_mapping.vdf`, ...) beside it.
Dock searches the verified install folder for that file name (at most 6 folders deep,
50 000 entries, no reparse points), reads the path for `MADEIRA_DOCK_INPUT_TYPE` (default
`controller_xbox360`, then `controller_xboxone`) with src/input_manifest.c, which accepts
plain relative paths only, and calls LoadConfigFromVDFString before each ActivateConfig.
Reports: `input-manifest-found`, `input-manifest-bytes`, `input-layout-named`,
`input-layout-bytes`, `input-load`.

### Test 4: the overlay flag (works on device, 2026-12-28)

Deadlock's `CCitadelSteamInputHandler` (client.dll) starts Steam Input only when convar
`steam_inputhandler_enabled` (default 1) is set and `ISteamUtils::IsOverlayEnabled()` is
true. It retries every frame. Valve's client answers that by calling `IsOverlayEnabled`
in the `GameOverlayRenderer64.dll` that steam_api loads into the game. That export is
`movzx eax, byte [rip+d]; ret`. The overlay sets the byte only after hooking presents and
meeting Steam's overlay UI, which never happens under Madeira.

With `MADEIRA_DOCK_INPUT_OVERLAY=1`, Dock (src/input.c) does this for 180 s after launch:
- finds that module in every process under the install folder;
- decodes the flag's address from the export's own bytes; any other code shape is left alone;
- sets the byte.

Madeira's wineserver refuses cross-process writes on iOS. Every Windows process is a
pseudo-process of one Unix task, though, so Dock checks through the game's handle that the
module header and the flag read the same from both sides. It writes directly, then reads
the flag back through the handle. Report: `input-overlay-flag`: 1 set, 2 was already set,
or a negative number for the step that failed.

Dead ends:
- Loading a stand-in DLL by remote thread. WriteProcessMemory is denied. Any code in the
  stand-in hit FEX "NoExec", because the DLL was recorded in Dock's emulator tracker, not
  the game's.
- `-joy`. It switches on Source 2's raw SDL joystick path, which has no Deadlock bindings.

Deadlock also needs `env.MADEIRA_X64_IMAGE_NOCOPY = 1` and `pool-split = 1`. Without them
the JIT pool runs out at panoramauiclient/video64.dll.

Result on device (Deadlock, November client): `input-overlay-flag=1`, then load and
activate. The controller drives Deadlock through its own Steam Input layout.
