// C:/Users/Smackd/Desktop/AI/Apex/GETSMACKD_APEX/apex_features.h
// C11/C++17 / apex_features.h / PS4 Orbis PRX / #GetSmackd Apex Legends

#ifndef APEX_FEATURES_H
#define APEX_FEATURES_H

#include "apex_offsets.h"
#include "apex_state.h"

#ifdef __cplusplus
extern "C" {
#endif

// Lifecycle & per-frame tick called by plugin_entry.c
void apex_features_init(uintptr_t eboot_base);
void apex_features_shutdown(void);
void apex_features_probe_offsets(void);
void apex_features_tick(uint64_t now_us, uint32_t held_pad_mask);

// Combat & World hook entrypoints / actions callable from UI
int  apex_get_combat_effective_mode(void);
void apex_apply_scene_and_cosmetics_now(void);
void apex_restore_all_game_state(void);

// Local HTTP Telemetry & Web Bridge control
int  apex_http_start_or_poll(uint64_t now_us);
void apex_http_stop(void);

// Vtable hook management (Highlight + ThirdPerson)
int  apex_install_game_vtable_hooks(void);
void apex_remove_game_vtable_hooks(void);

#ifdef __cplusplus
}
#endif

#endif // APEX_FEATURES_H
