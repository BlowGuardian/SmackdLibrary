#include "opti/pages.h"
#include "opti/style.h"
#include "menu/base/submenus/main.h"
#include "menu/base/options/button.h"
#include "menu/base/options/toggle.h"
#include "menu/base/options/number.h"
#include "menu/base/options/break.h"
#include "menu/base/options/submenu_option.h"
#include "menu/base/renderer.h"
#include "rage/invoker/natives.h"
#include "rage/invoker/missing_natives.h"
#include "rage/invoker/natives_hash.h"
#include <stdio.h>

#define TOGGLE(label, var, tip) add_option(toggle_option(label).add_toggle(var).add_tooltip(tip).add_savable(get_submenu_name_stack()))
#define SLIDER(label, var, lo, hi, tip) add_option(number_option<int>(SCROLLSELECT, label).add_number(var, "%i", 1).add_min(lo).add_max(hi).add_tooltip(tip).add_savable(get_submenu_name_stack()))
#define ACTION(label, fn) add_option(button_option(label).add_click(fn))
#define SECTION(label) add_option(break_option(label).ref())
#define PAGE(cls, title, parent) set_name(title); set_parent<parent>()

namespace {
    Ped me() { return native::get_player_ped(-1); }
    Player pid() { return native::player_id(); }
    Vehicle ride() {
        Ped p = me();
        return (p && native::is_ped_in_any_vehicle(p, false)) ? native::get_vehicle_ped_is_in(p, false) : 0;
    }
    // True once each time a toggle or slider changes, so "off" restores one time.
    template <typename T> bool changed(T now, T& last) {
        if (now == last) return false;
        last = now;
        return true;
    }

    // Smackd Specials
    bool sp_jump, sp_melee, sp_heal, sp_ability;
    // self
    bool s_run, s_swim, s_quiet, s_clean, s_dry, s_stamina, s_nodrag, s_bike, s_ghost;
    bool l_run, l_swim, l_quiet, l_nodrag, l_bike, l_ghost;
    int s_defense = 1, l_defense = 1, s_melee = 1, l_melee = 1;
    // vehicle
    bool v_engine, v_drift, v_tyres, v_stick, v_dent, v_light, v_flip, v_hazard;
    int v_power = 0;
    Vehicle v_last = 0;
    // weapon
    bool w_noreload, l_noreload;
    int w_damage = 1, l_damage = 1;
    // world
    int o_traffic = 10, o_peds = 10, o_parked = 10, o_snow = 0, l_snow = 0;
    bool o_nowanted, l_nowanted, o_noboats, l_noboats, o_notrains, l_notrains;
    // hud
    bool h_cross, h_coords, h_clock, h_speed, h_fps, h_bars, h_radar, l_radar;

    void restore_vehicle(Vehicle v) {
        if (!v || !native::does_entity_exist(v)) return;
        native::set_vehicle_reduce_grip(v, false);
        native::set_vehicle_tyres_can_burst(v, true);
        native::set_vehicle_can_be_visibly_damaged(v, true);
        native::set_vehicle_interiorlight(v, false);
        native::set_vehicle_indicator_lights(v, 0, false);
        native::set_vehicle_indicator_lights(v, 1, false);
    }

    void overlay(int row, const char* text) {
        menu::renderer::draw_rect({ 0.012f, 0.018f + row * 0.03f }, { 0.002f, 0.024f }, global::ui::g_scroller);
        menu::renderer::draw_text(text, { 0.018f, 0.018f + row * 0.03f }, 0.32f, 4, color_rgba(255, 255, 255, 255));
    }
}

void smackd_specials_menu::load() {
    PAGE(smackd_specials_menu, "Smackd Specials", main_menu);
    SECTION("Movement & Combat");
    TOGGLE("Super Jump", sp_jump, "Hold jump to jump much higher");
    TOGGLE("Explosive Melee", sp_melee, "Punches and melee hits explode");
    TOGGLE("Auto Heal", sp_heal, "Refills your health when it drops");
    TOGGLE("Infinite Ability", sp_ability, "Special ability meter stays full");
    SECTION("Quick Actions");
    ACTION("Heal & Armor", [] {
        Ped p = me();
        if (p) {
            native::set_entity_health(p, native::get_ped_max_health(p));
            native::set_ped_armour(p, 100);
        }
    });
    ACTION("Clear Wanted Level", [] {
        Player id = pid();
        native::set_player_wanted_level(id, 0, false);
        native::set_player_wanted_level_now(id, false);
    });
}
void smackd_specials_menu::feature_update() {
    Ped p = me();
    if (!p) return;
    Player id = pid();
    if (sp_jump) native::set_super_jump_this_frame(id);
    if (sp_melee) native::set_explosive_melee_this_frame(id);
    if (sp_ability) native::special_ability_fill_meter(id, true);
    if (sp_heal) {
        int max = native::get_ped_max_health(p);
        if (native::get_entity_health(p) < max) native::set_entity_health(p, max);
    }
}

void opti_hub_menu::load() {
    PAGE(opti_hub_menu, "Smackd Mods", main_menu);
    add_option(submenu_option("Smackd Specials").add_submenu<smackd_specials_menu>());
    add_option(submenu_option("Self Tweaks").add_submenu<opti_self_menu>());
    add_option(submenu_option("Vehicle Tweaks").add_submenu<opti_vehicle_menu>());
    add_option(submenu_option("Weapon Tweaks").add_submenu<opti_weapon_menu>());
    add_option(submenu_option("World Tweaks").add_submenu<opti_world_menu>());
    add_option(submenu_option("HUD Overlays").add_submenu<opti_hud_menu>());
}
void opti_hub_menu::feature_update() {}

void opti_self_menu::load() {
    PAGE(opti_self_menu, "Self Tweaks", opti_hub_menu);
    SECTION("Movement");
    TOGGLE("Fast Run", s_run, "Faster sprinting");
    TOGGLE("Fast Swim", s_swim, "Faster swimming");
    TOGGLE("Endless Stamina", s_stamina, "Never run out of breath while sprinting");
    TOGGLE("Silent Steps", s_quiet, "NPCs hear you less");
    SECTION("Body");
    TOGGLE("Stay Clean", s_clean, "Removes blood and wounds");
    TOGGLE("Stay Dry", s_dry, "Water never soaks your clothes");
    TOGGLE("Ghost Look", s_ghost, "Semi transparent character");
    TOGGLE("No Carjacking", s_nodrag, "Cannot be dragged out of vehicles");
    TOGGLE("Stick To Bike", s_bike, "Cannot be knocked off bikes");
    SLIDER("Toughness", s_defense, 1, 10, "Divides incoming weapon damage");
    SLIDER("Melee Power", s_melee, 1, 20, "Multiplies punch and melee damage");
    ACTION("Heal Wounds", [] { native::clear_ped_blood_damage(me()); });
}
void opti_self_menu::feature_update() {
    Ped p = me();
    if (!p) return;
    if (changed(s_run, l_run)) native::set_run_sprint_multiplier_for_player(pid(), s_run ? 1.49f : 1.f);
    if (changed(s_swim, l_swim)) native::set_swim_multiplier_for_player(pid(), s_swim ? 1.49f : 1.f);
    if (changed(s_quiet, l_quiet)) {
        native::set_player_noise_multiplier(pid(), s_quiet ? 0.f : 1.f);
        native::set_player_sneaking_noise_multiplier(pid(), s_quiet ? 0.f : 1.f);
    }
    if (s_stamina) native::restore_player_stamina(pid(), 1.f);
    if (s_clean) native::clear_ped_blood_damage(p);
    if (s_dry) native::set_ped_wetness_height(p, -2.f);
    if (changed(s_ghost, l_ghost)) {
        if (s_ghost) native::set_entity_alpha(p, 120, false);
        else native::reset_entity_alpha(p);
    }
    if (changed(s_nodrag, l_nodrag)) native::set_ped_can_be_dragged_out(p, !s_nodrag);
    if (changed(s_bike, l_bike)) native::set_ped_can_be_knocked_off_vehicle(p, s_bike ? 1 : 0);
    if (changed(s_defense, l_defense)) native::set_player_weapon_defense_modifier(pid(), 1.f / (float)s_defense);
    if (changed(s_melee, l_melee)) native::set_player_melee_weapon_damage_modifier(pid(), (float)s_melee, 0);
}

void opti_vehicle_menu::load() {
    PAGE(opti_vehicle_menu, "Vehicle Tweaks", opti_hub_menu);
    SECTION("Handling");
    SLIDER("Extra Power", v_power, 0, 20, "Adds engine power, 0 is stock");
    TOGGLE("Drift Mode", v_drift, "Low grip");
    TOGGLE("Stick To Ground", v_stick, "Extra downforce at speed");
    TOGGLE("Auto Flip", v_flip, "Rights the vehicle when it rolls over");
    SECTION("Condition");
    TOGGLE("Engine Always On", v_engine, "Engine keeps running");
    TOGGLE("Bulletproof Tyres", v_tyres, "Tyres cannot burst");
    TOGGLE("No Dents", v_dent, "No visible damage");
    TOGGLE("Interior Light", v_light, "Cabin light on");
    TOGGLE("Hazard Lights", v_hazard, "Both indicators");
    SECTION("Actions");
    ACTION("Flip Upright", [] { if (ride()) native::set_vehicle_on_ground_properly(ride(), 0); });
    ACTION("Instant Stop", [] { if (ride()) native::set_vehicle_forward_speed(ride(), 0.f); });
    ACTION("Launch Forward", [] { if (ride()) native::set_vehicle_forward_speed(ride(), 80.f); });
    ACTION("Open All Doors", [] { if (ride()) for (int i = 0; i < 6; i++) native::set_vehicle_door_open(ride(), i, false, false); });
}
void opti_vehicle_menu::feature_update() {
    Vehicle v = ride();
    static bool drift, tyres, dent, light, hazard;
    bool off = changed(v_drift, drift) | changed(v_tyres, tyres) | changed(v_dent, dent)
             | changed(v_light, light) | changed(v_hazard, hazard);
    // Reset the vehicle we touched when options change or we switch vehicles;
    // anything still enabled is re-applied just below.
    bool any = v_drift || v_tyres || v_dent || v_light || v_hazard;
    if (off || (any && v && v != v_last)) restore_vehicle(v_last);
    if (!v) return;
    v_last = v;

    if (v_power) native::set_vehicle_cheat_power_increase(v, 1.f + v_power * 0.5f);
    if (v_drift) native::set_vehicle_reduce_grip(v, true);
    if (v_tyres) native::set_vehicle_tyres_can_burst(v, false);
    if (v_dent) native::set_vehicle_can_be_visibly_damaged(v, false);
    if (v_light) native::set_vehicle_interiorlight(v, true);
    if (v_hazard) {
        native::set_vehicle_indicator_lights(v, 0, true);
        native::set_vehicle_indicator_lights(v, 1, true);
    }
    if (v_engine) native::set_vehicle_engine_on(v, true, true, false);
    if (v_stick && native::get_entity_speed(v) > 15.f)
        native::apply_force_to_entity(v, 1, 0.f, 0.f, -0.6f, 0.f, 0.f, 0.f, 0, true, true, true, false, true);
    if (v_flip) {
        float roll = native::get_entity_roll(v);
        if ((roll > 100.f || roll < -100.f) && native::get_entity_speed(v) < 3.f)
            native::set_vehicle_on_ground_properly(v, 0);
    }
}

void opti_weapon_menu::load() {
    PAGE(opti_weapon_menu, "Weapon Tweaks", opti_hub_menu);
    SLIDER("Damage Multiplier", w_damage, 1, 20, "Weapon damage");
    TOGGLE("No Reload", w_noreload, "Bottomless magazine");
}
void opti_weapon_menu::feature_update() {
    Ped p = me();
    if (!p) return;
    if (changed(w_damage, l_damage)) native::set_player_weapon_damage_modifier(pid(), (float)w_damage);
    if (changed(w_noreload, l_noreload) || w_noreload) native::set_ped_infinite_ammo_clip(p, w_noreload);
}

void opti_world_menu::load() {
    PAGE(opti_world_menu, "World Tweaks", opti_hub_menu);
    SECTION("Population (10 = normal)");
    SLIDER("Traffic", o_traffic, 0, 10, "Moving vehicles");
    SLIDER("Pedestrians", o_peds, 0, 10, "People on foot");
    SLIDER("Parked Cars", o_parked, 0, 10, "Parked vehicles");
    TOGGLE("No Boats", o_noboats, "Stops random boats");
    TOGGLE("No Trains", o_notrains, "Stops random trains");
    SECTION("Atmosphere");
    SLIDER("Snow Cover", o_snow, 0, 10, "Snow on the ground");
    TOGGLE("Never Wanted", o_nowanted, "Caps the wanted level at zero");
}
void opti_world_menu::feature_update() {
    if (o_traffic < 10) {
        native::set_vehicle_density_multiplier_this_frame(o_traffic / 10.f);
        native::set_random_vehicle_density_multiplier_this_frame(o_traffic / 10.f);
    }
    if (o_peds < 10) native::set_ped_density_multiplier_this_frame(o_peds / 10.f);
    if (o_parked < 10) native::set_parked_vehicle_density_multiplier_this_frame(o_parked / 10.f);
    if (changed(o_noboats, l_noboats)) native::set_random_boats(!o_noboats);
    if (changed(o_notrains, l_notrains)) native::set_random_trains(!o_notrains);
    if (changed(o_snow, l_snow)) native::set_snow(o_snow ? o_snow / 10.f : -1.f);
    if (changed(o_nowanted, l_nowanted)) native::set_max_wanted_level(o_nowanted ? 0 : 5);
    if (o_nowanted) native::clear_player_wanted_level(pid());
}

void opti_hud_menu::load() {
    PAGE(opti_hud_menu, "HUD Overlays", opti_hub_menu);
    TOGGLE("Crosshair", h_cross, "Accent coloured centre crosshair");
    TOGGLE("Speed Readout", h_speed, "Speed in mph");
    TOGGLE("Coordinates", h_coords, "Your position");
    TOGGLE("Game Clock", h_clock, "In-game time");
    TOGGLE("FPS Counter", h_fps, "Frames per second");
    TOGGLE("Cinematic Bars", h_bars, "Letterbox");
    TOGGLE("Hide Radar", h_radar, "Removes the minimap");
}
void opti_hud_menu::feature_update() {
    char text[96];
    int row = 0;
    Ped p = me();
    if (changed(h_radar, l_radar)) native::display_radar(!h_radar);
    if (h_bars) {
        menu::renderer::draw_rect({ 0.f, 0.f }, { 1.f, 0.1f }, color_rgba(0, 0, 0, 255));
        menu::renderer::draw_rect({ 0.f, 0.9f }, { 1.f, 0.1f }, color_rgba(0, 0, 0, 255));
    }
    if (h_cross) {
        menu::renderer::draw_rect({ 0.4935f, 0.499f }, { 0.013f, 0.002f }, global::ui::g_scroller);
        menu::renderer::draw_rect({ 0.4994f, 0.4885f }, { 0.0012f, 0.023f }, global::ui::g_scroller);
    }
    if (h_speed && p) {
        Entity e = ride() ? ride() : p;
        snprintf(text, sizeof(text), "%.0f mph", native::get_entity_speed(e) * 2.236936f);
        overlay(row++, text);
    }
    if (h_coords && p) {
        math::vector3<float> c = native::get_entity_coords(p, true);
        snprintf(text, sizeof(text), "X %.1f  Y %.1f  Z %.1f", c.x, c.y, c.z);
        overlay(row++, text);
    }
    if (h_clock) {
        snprintf(text, sizeof(text), "%02i:%02i", native::get_clock_hours(), native::get_clock_minutes());
        overlay(row++, text);
    }
    if (h_fps) {
        float dt = native::get_frame_time();
        snprintf(text, sizeof(text), "%.0f FPS", dt > 0.f ? 1.f / dt : 0.f);
        overlay(row++, text);
    }
}

void opti_style_menu::load() {
    PAGE(opti_style_menu, "Smackd Style", main_menu);
    TOGGLE("Animations", opti::style::g_animate, "Moving header and pulsing accents");
    SLIDER("Theme", opti::style::g_theme, 0, opti::style::THEME_COUNT - 1,
           "0 Pink & Blue, 1 Synthwave, 2 Ocean, 3 Sunset, 4 Gold, 5 Mono");
}
void opti_style_menu::feature_update() {}
