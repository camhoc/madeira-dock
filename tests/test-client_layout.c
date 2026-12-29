/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright 2026 125hz
 * Madeira Converter Exception: see LICENSE-EXCEPTION.md */
#include "client_layout.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
int main(void)
{
    const struct dock_client_layout *jan = dock_client_layout(
        "71b391fe9f3e2006cbc81a5c75eef3eb4186012deabfdb2c8b7e8d4850ecf640");
    const struct dock_client_layout *sep = dock_client_layout(
        "caba4826aa3501039d095aee1843a6bfb270fb43a3ab4455b2d6733223579fee");
    assert(jan && sep && jan != sep && jan->revision == 202601 && sep->revision == 202609);
    assert(!dock_client_layout(NULL) && !dock_client_layout("") && !dock_client_layout("71b391fe"));
    char changed[66]; strcpy(changed, jan->sha256); changed[63] = '1';
    assert(!dock_client_layout(changed));
    strcpy(changed, jan->sha256); strcat(changed, "0");
    assert(!dock_client_layout(changed));
    uintptr_t base = 0x10000000;
    void *vtable[216] = {0}; void **object = vtable;
    vtable[8] = (void *)(base + jan->engine_user);
    assert(dock_method_is(base, &object, 8, jan->engine_user));
    assert(!dock_method_is(base, &object, 8, sep->engine_user));
    assert(!dock_method_is(base, &object, 7, jan->engine_user));
    assert(jan->ceg_request == 0x82a8c0 && sep->ceg_request == 0x84e8b0);
    /* Offline logon: slots 5, 214 and 215, pinned per build. */
    assert(jan->logon_state == 0x7612c0 && jan->can_offline == 0x720330 && jan->logon_offline == 0x81dad0);
    assert(sep->logon_state == 0x77e460 && sep->can_offline == 0x73cbb0 && sep->logon_offline == 0x8415d0);
    vtable[215] = (void *)(base + jan->logon_offline);
    assert(dock_method_is(base, &object, 215, jan->logon_offline));
    assert(!dock_method_is(base, &object, 215, sep->logon_offline));
    assert(!dock_method_is(base, &object, 214, jan->logon_offline));
    /* Friends: pinned for January only; September stays unpinned (feature off). */
    assert(jan->engine_friends == 0x943510 && jan->friend_count == 0x752d60 &&
           jan->friend_join_lobby == 0x81f0a0 && jan->friend_join_presence == 0x81f4f0);
    assert(!sep->engine_friends && !sep->friend_count && !sep->friend_invite && !sep->friend_join_lobby);
    vtable[13] = (void *)(base + jan->engine_friends);
    assert(dock_method_is(base, &object, 13, jan->engine_friends));
    assert(!dock_method_is(base, &object, 13, sep->engine_friends));
    assert(!dock_method_is(base + 1, &object, 8, jan->engine_user));
    assert(!dock_method_is(base, NULL, 8, jan->engine_user));
    object = NULL;
    assert(!dock_method_is(base, &object, 8, jan->engine_user));
    /* dock-client-202611: the Nov 13 2026 build. Same called methods; four IClientUserMap
     * slots moved up by one (a method was inserted at slot 80). */
    const struct dock_client_layout *nov = dock_client_layout(
        "669fa08e259277fbf5a1dfe15ce88afe734e89151194304b44d92f418dcc985b");
    assert(nov && nov != jan && nov != sep && nov->revision == 202611);
    strcpy(changed, nov->sha256); changed[0] = '7';
    assert(!dock_client_layout(changed));
    assert(!dock_client_layout("669fa08e259277fbf5a1dfe15ce88afe734e89151194304b44d92f418dcc985"));
    assert(nov->engine_user == 0x9aa4b0 && nov->ceg_request == 0x884890 && nov->launch == 0x874f20);
    assert(nov->slot_subscribed == 182 && nov->slot_subscriptions == 183 &&
           nov->slot_can_offline == 215 && nov->slot_logon_offline == 216);
    assert(jan->slot_subscribed == 181 && jan->slot_subscriptions == 182 &&
           jan->slot_can_offline == 214 && jan->slot_logon_offline == 215);
    assert(sep->slot_subscribed == 181 && sep->slot_subscriptions == 182 &&
           sep->slot_can_offline == 214 && sep->slot_logon_offline == 215);
    void *user_table[220] = {0}; void **user = user_table;
    user_table[182] = (void *)(base + nov->subscribed);
    user_table[216] = (void *)(base + nov->logon_offline);
    assert(dock_method_is(base, &user, nov->slot_subscribed, nov->subscribed));
    assert(dock_method_is(base, &user, nov->slot_logon_offline, nov->logon_offline));
    /* The January slots would land on other methods in the November table. */
    assert(!dock_method_is(base, &user, jan->slot_subscribed, nov->subscribed));
    assert(!dock_method_is(base, &user, jan->slot_logon_offline, nov->logon_offline));
    assert(!dock_method_is(base, &user, nov->slot_subscribed, jan->subscribed));
    assert(nov->engine_friends == 0x9a8850 && nov->engine_shared == 0x9a9b50 && nov->shared_send == 0x88d020);
    /* dock-steam-input: ActivateConfig pinned for November 2026 only, at slot 37. */
    assert(nov->engine_controller == 0x9a86b0 && nov->controller_activate == 0x7490c0 && nov->slot_activate == 37);
    assert(!jan->engine_controller && !jan->controller_activate && !jan->slot_activate);
    assert(!sep->engine_controller && !sep->controller_activate && !sep->slot_activate);
    void *controller_table[40] = {0}; void **controller = controller_table;
    controller_table[37] = (void *)(base + nov->controller_activate);
    assert(dock_method_is(base, &controller, 37, nov->controller_activate));
    assert(!dock_method_is(base, &controller, 36, nov->controller_activate));
    assert(!dock_method_is(base, &controller, 37, nov->engine_controller));
    assert(nov->controller_load == 0x876520 && nov->slot_load == 34 && !jan->controller_load && !sep->slot_load);
    controller_table[34] = (void *)(base + nov->controller_load);
    assert(dock_method_is(base, &controller, 34, nov->controller_load));
    assert(!dock_method_is(base, &controller, 35, nov->controller_load));
    puts("PASS: exact client selection, unknown/partial/changed hash rejection and mismatched method rejection; friends pinned for January and November only; November slots per layout; Steam Input activation pinned for November only");
}
