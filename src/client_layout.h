/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright 2026 125hz
 * Madeira Converter Exception: see LICENSE-EXCEPTION.md */
#ifndef MADEIRA_DOCK_CLIENT_LAYOUT_H
#define MADEIRA_DOCK_CLIENT_LAYOUT_H
#include <stdint.h>
#include <stdbool.h>
struct dock_client_layout {
    const char *sha256;
    int revision;
    uintptr_t engine_user, engine_result, engine_manager;
    uintptr_t logon, logged_on, connected, cached, select_account, token;
    uintptr_t running, subscribed, subscriptions, launch, install_dir;
    /* ml1990: IClientUserMap slot 71, RequestCustomBinaries (see CLIENT_LAYOUTS.md). */
    uintptr_t ceg_request;
    /* Offline logon: IClientUserMap slots 5 GetLogonState, 214 CanLogonOffline,
     * 215 LogOnOffline (215/216 on the November 2026 build: slot_* below; see CLIENT_LAYOUTS.md). Valve's client decides whether the
     * account may log on offline, from the offline logon ticket it fetched itself
     * during an earlier online logon. */
    uintptr_t logon_state, can_offline, logon_offline;
    /* Friends (see CLIENT_LAYOUTS.md): CSteamClient slot 13 GetIClientFriends, then
     * IClientFriendsMap slots 7 GetFriendCount, 10 GetFriendByIndex, 13
     * GetFriendPersonaState, 14 GetFriendPersonaName, 23 GetFriendGamePlayed,
     * 93 GetFriendRichPresence, 215 InviteUserToGame, 194 NotifyLobbyJoinRequested,
     * 195 NotifyRichPresenceJoinRequested, 4 GetPersonaState, 5 SetPersonaState, 32 RequestUserInformation. Friends sign-in: CSteamClient
     * slot 69 GetIClientSharedConnection, then IClientSharedConnectionMap slots 0
     * AllocateSharedConnection and 2 SendMessage. Zero where a build was not inspected:
     * the friends feature is then unavailable and the launch is unaffected. */
    uintptr_t engine_friends, friend_count, friend_by_index, friend_state, friend_name,
        friend_game, friend_presence, friend_invite, friend_join_lobby, friend_join_presence,
        persona_state, set_persona_state, request_user_info,
        engine_shared, shared_allocate, shared_send;
    /* (dock-client-202611) IClientUserMap slots of BIsSubscribedApp, GetSubscribedApps,
     * CanLogonOffline and LogOnOffline. The November 2026 build inserted one method at
     * slot 80 (OnSiteAssociationApproval), so these moved up by one (181/182/214/215 ->
     * 182/183/215/216); every other called slot is unchanged. Per layout, never assumed. */
    unsigned slot_subscribed, slot_subscriptions, slot_can_offline, slot_logon_offline;
    /* dock-steam-input: CSteamClient slot 66 GetIClientControllerSerialized(hPipe), then
     * IClientControllerSerializedMap ActivateConfig at slot_activate (it moves between
     * builds). Desktop Steam's SteamUI makes this call when the controller engine asks
     * for a layout (k_EControllerAction_RequestConfigActivation); Dock runs no SteamUI.
     * Zero where a build was not inspected: the test call is then unavailable. See
     * CLIENT_LAYOUTS.md, "Steam Input activation". */
    uintptr_t engine_controller, controller_activate;
    unsigned slot_activate;
    /* IClientControllerSerializedMap LoadConfigFromVDFString at slot_load (it logs Valve's
     * "Add to Config Cache Request"); SteamUI calls it before ActivateConfig. */
    uintptr_t controller_load;
    unsigned slot_load;
};
const struct dock_client_layout *dock_client_layout(const char *sha256);
bool dock_method_is(uintptr_t module, void *object, unsigned slot, uintptr_t rva);
#endif
