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
void apex_safe_cache_begin_frame(void);
void apex_features_invalidate_loot_cache(void);
void apex_features_tick(uint64_t now_us, uint32_t held_pad_mask);

// Combat & World shared verified engine helpers
int  apex_get_combat_effective_mode(void);
void apex_apply_scene_and_cosmetics_now(void);
void apex_restore_all_game_state(void);
void apex_set_video_out_handle(int32_t handle);
float    apex_get_real_fps(void);
uint64_t apex_get_real_flip_seq(void);

bool apex_is_exec_ptr(uintptr_t addr, uintptr_t eboot_base);
bool apex_get_entity_origin(uintptr_t eboot_base, uintptr_t ent, ApexVec3* out_org);
int32_t apex_lookup_bone_cached(uintptr_t eboot_base, uintptr_t ent, const char* bone_name);
bool apex_get_entity_bone_world(uintptr_t eboot_base, uintptr_t ent, const ApexVec3* base_org, int32_t bone_idx, ApexVec3* out_world);
bool apex_get_aim_bone_world(uintptr_t eboot_base, uintptr_t ent, const ApexVec3* base_org, int32_t bone_sel_0_to_4, bool knocked, ApexVec3* out_world, int32_t* out_bone_idx);
bool apex_get_local_eye_pos(uintptr_t eboot_base, uintptr_t local_player, ApexVec3* out_eye);
int32_t apex_get_cached_npc_slots(const int32_t** out_slots);

// Local HTTP Telemetry & Web Bridge control
int  apex_http_start_or_poll(uint64_t now_us);
void apex_http_stop(void);

// Vtable hook management (Highlight + ThirdPerson + Combat CreateMove/WriteCmd/ViewSpoof)
int  apex_install_game_vtable_hooks(void);
void apex_remove_game_vtable_hooks(void);
int  apex_install_combat_vtable_hooks(uintptr_t eboot_base);
void apex_remove_combat_vtable_hooks(void);

#ifdef __cplusplus
}
#endif

#endif // APEX_FEATURES_H
