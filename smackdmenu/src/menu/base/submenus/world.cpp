#include "menu/base/submenus/world.h"
#include "menu/base/submenus/main.h"
#include "menu/base/submenus/world_local_entities.h"
#include "menu/base/submenus/world_game_fx.h"
#include "menu/base/submenus/world_weather.h"
#include "menu/base/submenus/world_time.h"
#include "menu/base/submenus/world_clear_area.h"
#include "menu/base/submenus/world_ocean.h"
#include "menu/base/submenus/world_bullet_tracers.h"
#include "menu/base/submenus/world_trains.h"
#include "menu/base/options/button.h"
#include "menu/base/options/toggle.h"
#include "menu/base/options/number.h"
#include "menu/base/options/break.h"
#include "menu/base/options/submenu_option.h"
#include "menu/base/util/notify.h"
#include "rage/invoker/natives.h"
#include "rage/invoker/natives_hash.h"

namespace {
    bool g_blackout = false, g_riot = false, g_force_wind = false;
    bool g_blackout_on = false, g_riot_on = false, g_wind_on = false;
    int g_gravity = 0, g_gravity_applied = 0, g_wind_speed = 0;

    void tint(const char* name) {
        native::set_timecycle_modifier(name);
        native::set_timecycle_modifier_strength(1.f);
    }
}

// Ozark's World menu. Bullet Tracers, World Waypoint and Train are not here yet -
// each needs its own asset or entity handling rather than a native call.
void world_menu::load() {
    set_name("World");
    set_parent<main_menu>();

    add_option(submenu_option("Local Entities").add_submenu<world_local_entities_menu>());
    add_option(submenu_option("Game FX").add_submenu<world_game_fx_menu>());
    add_option(submenu_option("Weather").add_submenu<world_weather_menu>());
    add_option(submenu_option("Time").add_submenu<world_time_menu>());
    add_option(submenu_option("Clear Area").add_submenu<world_clear_area_menu>());
    add_option(submenu_option("Bullet Tracers").add_submenu<world_bullet_tracers_menu>());
    add_option(submenu_option("Ocean").add_submenu<world_ocean_menu>());
    add_option(submenu_option("Train").add_submenu<world_trains_menu>());

    add_option(toggle_option("Blackout").add_toggle(g_blackout));
    add_option(toggle_option("Riot Mode").add_toggle(g_riot));
    add_option(number_option<int>(SCROLLSELECT, "Gravity Level")
        .add_number(g_gravity, "%i", 1).add_min(0).add_max(3)
        .add_tooltip("0 is normal, 3 is lowest"));
    add_option(toggle_option("Force Wind").add_toggle(g_force_wind));
    add_option(number_option<int>(SCROLLSELECT, "Forced Wind Speed")
        .add_number(g_wind_speed, "%i", 1).add_min(0).add_max(12));

    add_option(break_option("Screen Tints").ref());
    add_option(button_option("Red Mist").add_click([] { tint("REDMIST"); }));
    add_option(button_option("Film Noir").add_click([] { tint("NG_filmnoir_BW01"); }));
    add_option(button_option("Trippy").add_click([] { tint("drug_flying_01"); }));
    add_option(button_option("Reset Tint").add_click([] { native::clear_timecycle_modifier(); }));

    add_option(button_option("Interior Refresh")
        .add_tooltip("Reloads the interior you are standing in")
        .add_click([] {
            Ped ped = native::get_player_ped(-1);
            int interior = native::get_interior_from_entity(ped);
            if (interior) {
                native::refresh_interior(interior);
                menu::notify::stacked("World", "Interior refreshed");
            } else {
                menu::notify::stacked("World", "Not in an interior");
            }
        }));
}

void world_menu::feature_update() {
    // Apply on change only, so turning an option off restores the game once
    // and leaves mission scripts alone the rest of the time.
    if (g_blackout != g_blackout_on) {
        g_blackout_on = g_blackout;
        native::set_artificial_lights_state(g_blackout);
    }
    if (g_riot != g_riot_on) {
        g_riot_on = g_riot;
        native::set_riot_mode_enabled(g_riot);
    }
    if (g_gravity != g_gravity_applied) {
        g_gravity_applied = g_gravity;
        native::set_gravity_level(g_gravity);
    }
    if (g_force_wind) {
        g_wind_on = true;
        native::set_wind_speed((float)g_wind_speed);
    } else if (g_wind_on) {
        g_wind_on = false;
        native::set_wind_speed(-1.f);
    }
}

world_menu* world_menu::get() {
    static world_menu instance;
    return &instance;
}
