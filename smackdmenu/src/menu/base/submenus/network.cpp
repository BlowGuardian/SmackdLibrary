#include "menu/base/submenus/network.h"
#include "menu/base/submenus/main.h"
#include "menu/base/options/button.h"
#include "menu/base/options/toggle.h"
#include "menu/base/options/break.h"
#include "menu/base/options/submenu_option.h"
#include "menu/base/submenus/network_players.h"
#include "menu/base/util/notify.h"
#include "rage/invoker/natives.h"
#include "rage/invoker/missing_natives.h"
#include "game/player_list.h"
#include "rage/invoker/natives_hash.h"
#include "platform/log.h"

// Everything here only means something once a session is up. In Story Mode the
// readouts report "no session" and the toggles do nothing, which is the honest
// behaviour - the alternative would be hiding the menu and leaving you guessing
// whether the plugin sees the session at all.

namespace {
    bool g_stay_off_radar = false;
    bool g_anti_attach = false, g_anti_ptfx = false, g_mute = false, l_mute = false;

    math::vector3<float> here() {
        return native::get_entity_coords(native::get_player_ped(-1), true);
    }

    // stl has no to_string.
    stl::string itos(int v) {
        char digits[12];
        int n = 0;
        if (v <= 0) {
            digits[n++] = '0';
        } else {
            while (v > 0 && n < 11) { digits[n++] = (char)('0' + (v % 10)); v /= 10; }
        }
        char out[12];
        for (int i = 0; i < n; i++) out[i] = digits[n - 1 - i];
        out[n] = '\0';
        return stl::string(out);
    }
}

void network_menu::load() {
    set_name("Network");
    set_parent<main_menu>();

    add_option(submenu_option("Players").add_submenu<network_players_menu>()
        .add_tooltip("Everyone in the current session"));

    add_option(break_option("Session").ref());

    add_option(button_option("Session Info")
        .add_tooltip("Reports whether the game considers itself in a session")
        .add_click([] {
            if (!native::network_is_session_active()) {
                menu::notify::stacked("Network", "No active session");
                return;
            }
            stl::string msg = itos(native::network_get_num_connected_players()) + " players";
            menu::notify::stacked("Network", msg.c_str());
        }));

    add_option(button_option("Am I Host")
        .add_click([] {
            menu::notify::stacked("Network",
                native::network_is_host() ? "You are the host" : "Not the host");
        }));

    add_option(button_option("Teleport To Nearest Player")
        .add_click([] {
            math::vector3<float> me = here(), best = {};
            float closest = 1e18f;
            for (int i = 0; i < game::players::MAX_PLAYERS; i++) {
                if (i == game::players::local_id() || !game::players::valid(i)) continue;
                Ped ped = native::get_player_ped(i);
                if (!ped) continue;
                math::vector3<float> c = native::get_entity_coords(ped, true);
                float d = (c.x - me.x) * (c.x - me.x) + (c.y - me.y) * (c.y - me.y);
                if (d < closest) { closest = d; best = c; }
            }
            if (closest < 1e18f)
                native::set_entity_coords_no_offset(native::get_player_ped(-1), best.x, best.y + 2.f, best.z, false, false, false);
            else
                menu::notify::stacked("Network", "No other players");
        }));

    add_option(break_option("My Protections").ref());

    add_option(toggle_option("Anti Attach")
        .add_toggle(g_anti_attach)
        .add_tooltip("Detaches you if something is stuck to you")
        .add_savable(get_submenu_name_stack()));
    add_option(toggle_option("Clear Effect Spam")
        .add_toggle(g_anti_ptfx)
        .add_tooltip("Removes particle effects around you")
        .add_savable(get_submenu_name_stack()));
    add_option(button_option("Clear Nearby Objects")
        .add_click([] {
            math::vector3<float> c = here();
            native::clear_area_of_objects(c.x, c.y, c.z, 30.f, 0);
        }));
    add_option(toggle_option("Voice Chat Off")
        .add_toggle(g_mute)
        .add_tooltip("Turns voice chat off for you"));

    add_option(break_option("Presence").ref());

    add_option(toggle_option("Off The Radar")
        .add_toggle(g_stay_off_radar)
        .add_tooltip("Hides your blip from other players. Session only.")
        .add_savable(get_submenu_name_stack()));
}

void network_menu::feature_update() {
    // Guard on the session: pushing presence flags outside one is pointless work
    // every frame, and on some builds it is how you get a stuck flag afterwards.
    if (!native::network_is_session_active())
        return;

    if (g_stay_off_radar)
        native::network_set_in_free_cam_mode(true);

    Ped me = native::get_player_ped(-1);
    if (!me) return;
    // Attached while on foot only, so trailers and seats are left alone.
    if (g_anti_attach && !native::is_ped_in_any_vehicle(me, false) && native::is_entity_attached(me))
        native::detach_entity(me, true, true);
    if (g_anti_ptfx) {
        math::vector3<float> c = here();
        native::remove_particle_fx_in_range(c.x, c.y, c.z, 15.f);
    }
    if (g_mute != l_mute) {
        l_mute = g_mute;
        native::network_set_voice_active(!g_mute);
    }
}

network_menu* network_menu::get() {
    static network_menu instance;
    return &instance;
}
