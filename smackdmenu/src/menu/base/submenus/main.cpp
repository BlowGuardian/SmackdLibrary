#include "menu/base/submenus/main.h"
#include "opti/pages.h"
#include "menu/base/submenu_handler.h"
#include "menu/base/options/button.h"
#include "menu/base/options/toggle.h"
#include "menu/base/options/break.h"
#include "menu/base/options/submenu_option.h"
#include "menu/base/options/number.h"
#include "menu/base/options/scroll.h"
#include "menu/base/options/scrollbar.h"
#include "menu/base/options/radio.h"
#include "menu/base/options/color_option.h"
#include "menu/base/options/dropdown.h"
#include "menu/base/options/modal.h"
#include "menu/base/util/notify.h"
#include "menu/base/util/animated_texture.h"
#include "menu/base/submenus/player.h"
#include "menu/base/submenus/network.h"
#include "menu/base/submenus/protections.h"
#include "menu/base/submenus/teleport.h"
#include "menu/base/submenus/weapon.h"
#include "menu/base/submenus/spawner.h"
#include "menu/base/submenus/world.h"
#include "menu/base/submenus/misc.h"
#include "menu/base/submenus/vehicle.h"
#include "menu/base/submenus/settings.h"
#include "menu/base/util/notify.h"
#include "menu/base/util/stacked_display.h"
#include "platform/log.h"
#include "rage/gfx.h"

// Demo state (POD globals = constant-initialised; the string/map-bearing ones
// are zero-init and populated at runtime in load()).
static bool g_demo_toggle_a = false;
static bool g_demo_toggle_b = true;
static int g_demo_int = 50;
static float g_demo_float = 1.0f;
static int g_demo_list_index = 0;
static int g_demo_bar = 60;
static int g_demo_dropdown = 1;
static scroll_struct<int> g_demo_list[3];
static radio_context g_demo_radio;
static int g_demo_radio_ignored = 0;
static color_rgba g_demo_color = color_rgba(220, 76, 81, 255);
static bool g_show_stat = false;
static bool g_saved_toggle = false;
static int g_saved_int = 25;
static color_rgba g_saved_color = color_rgba(80, 160, 240, 255);

void main_menu::load() {
    set_name("#Get Smackd");

    // runtime-init the string/map-bearing demo state (no .init_array on console).
    g_demo_list[0].m_name.set("Low");   g_demo_list[0].m_result = 0;
    g_demo_list[1].m_name.set("Medium"); g_demo_list[1].m_result = 1;
    g_demo_list[2].m_name.set("High");  g_demo_list[2].m_result = 2;
    g_demo_radio.m_sprite = stl::make_pair("commonmenu", "shop_art_icon");
    g_demo_radio.m_count = 0;

    // Same order as Ozark: Player, Network, Protections, Teleport, Weapon,
    // Vehicle, Spawner, World, Miscellaneous, Settings.
    add_option(submenu_option("Smackd Specials").add_submenu<smackd_specials_menu>());
    add_option(submenu_option("Smackd Mods").add_submenu<opti_hub_menu>());
    add_option(submenu_option("Player").add_submenu<player_menu>());
    add_option(submenu_option("Network").add_submenu<network_menu>());
    add_option(submenu_option("Protections").add_submenu<protections_menu>());
    add_option(submenu_option("Teleport").add_submenu<teleport_menu>());
    add_option(submenu_option("Weapon").add_submenu<weapon_menu>());
    add_option(submenu_option("Vehicle").add_submenu<vehicle_menu>());
    add_option(submenu_option("Spawner").add_submenu<spawner_menu>());
    add_option(submenu_option("World").add_submenu<world_menu>());
    add_option(submenu_option("Miscellaneous").add_submenu<misc_menu>());
    add_option(submenu_option("Settings").add_submenu<settings_menu>());
    add_option(submenu_option("Smackd Style").add_submenu<opti_style_menu>());

}

void main_menu::update_once() {}

void main_menu::update() {
    // Drive the demo stacked-display row each frame from the toggle.
    if (g_show_stat) {
        menu::display::update("demo", "Int Slider", stl::string::format("%i", g_demo_int));
    } else {
        menu::display::disable("demo");
    }
}

void main_menu::feature_update() {}

main_menu* main_menu::get() {
    static main_menu instance;
    return &instance;
}

void demo_child::load() {
    set_name("Demo Submenu");
    set_parent<main_menu>();

    add_option(button_option("Child Button 1")
        .add_click([] { platform::notify("child button 1"); }));
    add_option(button_option("Child Button 2")
        .add_click([] { platform::notify("child button 2"); }));

    add_option(break_option("Saved (survive restart)").ref());

    add_option(toggle_option("Saved Toggle")
        .add_toggle(g_saved_toggle)
        .add_savable(get_submenu_name_stack())
        .add_tooltip("Persists across a restart"));

    add_option(number_option<int>(SCROLLSELECT, "Saved Int")
        .add_number(g_saved_int, "%i", 1)
        .add_min(0).add_max(100)
        .add_savable(get_submenu_name_stack())
        .add_tooltip("Persists across a restart"));

    add_option(color_option("Saved Color")
        .add_color(g_saved_color)
        .add_savable(get_submenu_name_stack())
        .add_tooltip("Persists across a restart"));
}

demo_child* demo_child::get() {
    static demo_child instance;
    return &instance;
}
