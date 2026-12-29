#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright 2026 125hz
# Madeira Converter Exception: see LICENSE-EXCEPTION.md
"""Read-only check of pinned RVAs against an independently obtained Valve DLL.

No Valve binaries are distributed with Dock. This check uses PE/RTTI metadata,
not execution, and needs only Python's standard library. It does not establish
call signatures; retain the disassembly review in docs/CLIENT_LAYOUTS.md.
"""
from pathlib import Path
import hashlib, re, struct, sys

raw = Path(sys.argv[1]).read_bytes()
fingerprint = hashlib.sha256(raw).hexdigest()
source = (Path(__file__).resolve().parents[1] / 'src/client_layout.c').read_text()
block = re.search(r'"' + fingerprint + r'",\s*(\d+),([^}]+)', source)
assert block, 'Unknown SHA-256; never infer a layout from similar metadata'
# Fields in table order: 34 RVAs, the four per-layout IClientUserMap slots, then the
# Steam Input pins (dock-steam-input: CSteamClient slot 66 RVA, ActivateConfig RVA,
# ActivateConfig slot; zeros where a build was not inspected).
fields = [int(x, 0) for x in re.findall(r'\b(0x[0-9a-f]+|\d+)\b', block[2])]
assert len(fields) == 43, len(fields)
rvas = fields[:34]
revision = int(block[1])
slots_tail = fields[34:38]
input_engine, input_activate, input_slot, input_load, input_load_slot = fields[38:43]
s_sub, s_subs, s_can, s_off = slots_tail
# IPC function IDs of wrappers whose ID differs between builds (wrapper and server are
# in the same DLL, so Dock never uses these; they bind the slot to the method).
IPC = {'CanLogonOffline': {202611: 0xe391b9f3}, 'LogOnOffline': {202611: 0x706f013e},
       'AllocateSharedConnection': {202611: 0x309e42df}, 'SendMessage': {202611: 0x8ad70ab0}}
def ipc(name, default):
    return IPC.get(name, {}).get(revision, default)
pe = struct.unpack_from('<I', raw, 0x3c)[0]
assert raw[pe:pe+4] == b'PE\0\0' and struct.unpack_from('<H', raw, pe+4)[0] == 0x8664
sections = struct.unpack_from('<H', raw, pe+6)[0]
optional_size = struct.unpack_from('<H', raw, pe+20)[0]
opt = pe+24
assert struct.unpack_from('<H', raw, opt)[0] == 0x20b
base = struct.unpack_from('<Q', raw, opt+24)[0]
image_size, headers = struct.unpack_from('<II', raw, opt+56)
assert image_size < 128*1024*1024
image = bytearray(image_size); image[:headers] = raw[:headers]
for i in range(sections):
    h = opt+optional_size+i*40
    va, size, offset = struct.unpack_from('<III', raw, h+12)
    assert va+size <= image_size and offset+size <= len(raw)
    image[va:va+size] = raw[offset:offset+size]

def vtable(name):
    pattern = b'.?AV'+name.encode()+b'@@\0'
    td = image.index(pattern)-16
    candidates=[]
    for ref in re.finditer(re.escape(struct.pack('<I', td)), image):
        col=ref.start()-12
        if col < 0: continue
        signature, offset, _, _, _, self_rva = struct.unpack_from('<6I', image, col)
        if signature != 1 or offset != 0 or self_rva != col: continue
        for v in re.finditer(re.escape(struct.pack('<Q', base+col)), image):
            candidates.append(v.start()+8)
    assert len(candidates) == 1, (name, candidates)
    return candidates[0]

groups = [('CSteamClient',[8,33,43],rvas[:3]),
          ('IClientUserMap',[1,4,6,49,50,56,67,s_sub,s_subs],rvas[3:12]),
          ('IClientAppManagerMap',[2,5],rvas[12:14]),
          ('IClientUserMap',[71],rvas[14:15]),
          ('IClientUserMap',[5,s_can,s_off],rvas[15:18]),
          ('CSteamClient',[13],rvas[18:19]),
          ('IClientFriendsMap',[7,10,13,14,23,93,215,194,195,4,5,32],rvas[19:31]),
          ('CSteamClient',[69],rvas[31:32]),
          ('IClientSharedConnectionMap',[0,2],rvas[32:34])]
for name,slots,expected in groups:
    if not any(expected):
        print(f'SKIP: {name} {slots} not pinned for this build (feature unavailable)')
        continue
    table = vtable(name)
    for slot,rva in zip(slots,expected):
        actual=struct.unpack_from('<Q', image, table+8*slot)[0]-base
        assert actual==rva,(name,slot,hex(actual),hex(rva))
    print(f'PASS: {name}, {len(slots)} pinned methods')
print('PASS:',fingerprint,'adapter',block[1])

# ml1990: the called IPC wrapper must name its own method through a
# RIP-relative LEA and serialize the method's IPC function ID. This binds the
# pinned slot to RequestCustomBinaries, not merely to a table position.
def names_method(rva, name, function_id, limit=0x200):
    code, found_name = image[rva:rva+limit], False
    for i in range(len(code)-7):
        if code[i] in (0x48, 0x4c) and code[i+1] == 0x8d and code[i+2] & 0xc7 == 0x05:
            target = rva+i+7+struct.unpack_from('<i', code, i+3)[0]
            if image[target:target+len(name)+1] == name.encode()+b'\0': found_name = True
    return found_name and struct.pack('<I', function_id) in code

assert names_method(rvas[14], 'RequestCustomBinaries', 0x08711e2c), 'slot 71 is not RequestCustomBinaries'
print('PASS: IClientUserMap slot 71 names RequestCustomBinaries (IPC function 0x08711e2c)')

# Offline logon: the three wrappers must name their own methods and serialize
# their IPC function IDs, as above.
for rva, name, function_id in ((rvas[15], 'GetLogonState', 0xb3679023),
                               (rvas[16], 'CanLogonOffline', ipc('CanLogonOffline', 0xe391b9f0)),
                               (rvas[17], 'LogOnOffline', ipc('LogOnOffline', 0x706f013f))):
    assert names_method(rva, name, function_id), f'{name} is not at its pinned slot'
print(f'PASS: IClientUserMap slots 5/{s_can}/{s_off} name GetLogonState, CanLogonOffline, LogOnOffline')

# Friends: each called IClientFriendsMap wrapper must name its own method and
# serialize its IPC function ID. Builds without friends pins skip this.
FRIENDS = [('GetFriendCount', 0x1e61eaea), ('GetFriendByIndex', 0x272df28d),
           ('GetFriendPersonaState', 0xbb9a6e98), ('GetFriendPersonaName', 0x3063e89a),
           ('GetFriendGamePlayed', 0xe0ce182e), ('GetFriendRichPresence', 0xa4bf8b60),
           ('InviteUserToGame', 0x481f046d), ('NotifyLobbyJoinRequested', 0x0e74cb2a),
           ('NotifyRichPresenceJoinRequested', 0x5fe1c8cf),
           ('GetPersonaState', 0x534bc194), ('SetPersonaState', 0xe333cf87),
           ('RequestUserInformation', 0xbc9a7cbb)]
if any(rvas[19:31]):
    for rva, (name, function_id) in zip(rvas[19:31], FRIENDS):
        assert names_method(rva, name, function_id, 0x400), f'{hex(rva)} is not {name}'
    print('PASS: IClientFriendsMap pinned slots name their methods and IPC function IDs')

# Friends sign-in: the shared-connection wrappers must name their methods and
# serialize their IPC function IDs; slot 69 must return the per-user
# interface stored at 0x118, where the bundle constructor puts the
# IClientSharedConnectionMap it creates.
if any(rvas[31:34]):
    for rva, name, function_id in ((rvas[32], 'AllocateSharedConnection', ipc('AllocateSharedConnection', 0x309e429d)),
                                   (rvas[33], 'SendMessage', ipc('SendMessage', 0x8ad70af2))):
        assert names_method(rva, name, function_id), f'{hex(rva)} is not {name}'
    assert b'\x48\x8b\x83\x18\x01\x00\x00' in image[rvas[31]:rvas[31]+0x80], 'slot 69 does not return the 0x118 interface'
    print('PASS: CSteamClient slot 69 and IClientSharedConnectionMap slots 0/2 (AllocateSharedConnection, SendMessage)')

# (dock-client-202611) the subscribed/subscriptions slots must name their methods too: a
# build that inserts a method shifts them (November 2026: slot 80, +1 from there on).
for rva, name in ((rvas[10], 'BIsSubscribedApp'), (rvas[11], 'GetSubscribedApps'), (rvas[3], 'LogOn'),
                  (rvas[4], 'BLoggedOn'), (rvas[5], 'BConnected'), (rvas[9], 'BIsGameRunning'),
                  (rvas[12], 'LaunchApp'), (rvas[13], 'GetAppInstallDir')):
    code = image[rva:rva+0x200]
    assert any(image[rva+i+7+struct.unpack_from('<i', code, i+3)[0]:][:len(name)+1] == name.encode()+b'\0'
               for i in range(len(code)-7) if code[i] in (0x48, 0x4c) and code[i+1] == 0x8d and code[i+2] & 0xc7 == 0x05), \
        f'{hex(rva)} is not {name}'
print(f'PASS: IClientUserMap slots {s_sub}/{s_subs} name BIsSubscribedApp, GetSubscribedApps (and LogOn, BLoggedOn, BConnected, BIsGameRunning, LaunchApp, GetAppInstallDir by name)')

# Negative control: the slot before RequestCustomBinaries (70, GetCustomBinariesState)
# must fail the slot-71 name check.
slot70 = struct.unpack_from('<Q', image, vtable('IClientUserMap')+8*70)[0]-base
assert not names_method(slot70, 'RequestCustomBinaries', 0x08711e2c), 'negative control: slot 70 passed the slot-71 check'
print('PASS: negative control, slot 70 fails the RequestCustomBinaries check')

# dock-steam-input: CSteamClient slot 66 must return the per-pipe bundle field +0x60
# (where the bundle constructor stores IClientControllerSerializedMap), and the pinned
# Map slot must name ActivateConfig and serialize its IPC function ID 0xe4de7557.
# Negative control: the slot before it fails that check.
if input_engine or input_activate or input_slot:
    assert input_engine and input_activate and input_slot, 'partial Steam Input pins'
    cs = vtable('CSteamClient')
    assert struct.unpack_from('<Q', image, cs+8*66)[0]-base == input_engine, 'CSteamClient slot 66 moved'
    assert b'\x48\x8b\x5c\x01\x60' in image[input_engine:input_engine+0x150], 'slot 66 does not return the +0x60 interface'
    cmap = vtable('IClientControllerSerializedMap')
    assert struct.unpack_from('<Q', image, cmap+8*input_slot)[0]-base == input_activate, 'ActivateConfig slot moved'
    assert names_method(input_activate, 'ActivateConfig', 0xe4de7557), 'pinned slot is not ActivateConfig'
    before = struct.unpack_from('<Q', image, cmap+8*(input_slot-1))[0]-base
    assert not names_method(before, 'ActivateConfig', 0xe4de7557), 'negative control: slot before ActivateConfig passed'
    assert input_load and input_load_slot, 'LoadConfigFromVDFString not pinned with ActivateConfig'
    assert struct.unpack_from('<Q', image, cmap+8*input_load_slot)[0]-base == input_load, 'LoadConfigFromVDFString slot moved'
    assert names_method(input_load, 'LoadConfigFromVDFString', 0x35617405), 'pinned slot is not LoadConfigFromVDFString'
    for neighbour in (input_load_slot-1, input_load_slot+1):
        rva = struct.unpack_from('<Q', image, cmap+8*neighbour)[0]-base
        assert not names_method(rva, 'LoadConfigFromVDFString', 0x35617405), 'negative control: LoadConfigFromVDFString neighbour passed'
    print(f'PASS: CSteamClient slot 66 and IClientControllerSerializedMap slots {input_slot} (ActivateConfig, IPC 0xe4de7557) and {input_load_slot} (LoadConfigFromVDFString, IPC 0x35617405)')
else:
    print('SKIP: Steam Input activation not pinned for this build (test call unavailable)')
