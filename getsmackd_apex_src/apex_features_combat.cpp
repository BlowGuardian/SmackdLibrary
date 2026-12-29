// C:/Users/Smackd/Desktop/AI/Apex/GETSMACKD_APEX/apex_features_combat.cpp
// C++17 / apex_features_combat.cpp / PS4 Orbis PRX / #GetSmackd Apex Legends

#include "apex_crashlog.h"
#include "apex_features.h"
#include "apex_offsets.h"
#include "apex_pad_input.h"
#include "apex_render_bridge.h"
#include <stdio.h>
#include <string.h>
#include <math.h>

extern "C" uint64_t sceKernelGetProcessTime(void);

namespace {

static constexpr int32_t kCanonicalBoneCount = 23;
static constexpr int32_t kMaxVelocitySlots   = 129;

struct EntityTrackSlot {
    uint64_t handle;
    ApexVec3 lastOrigin;
    uint64_t lastSampleNs;
    ApexVec3 velSamples[3];
    uint32_t writeIdx;
    uint32_t count;
    bool     active;
};

struct MagTargetCandidate {
    uintptr_t entityPtr;
    ApexVec3  worldOrigin;
    ApexVec3  aimPos;
    ApexVec3  velocity;
    float     health;
    float     worldDist;
    float     fovDist;
    float     angErrDeg;
    uint32_t  team;
    bool      knocked;
    bool      visible;
};

struct RecoilState {
    ApexQAngle prevPunch;
    bool       hasPrev;
};

struct TriggerState {
    uint64_t acquireMs;
    uint64_t lastFireMs;
    bool     locked;
};

struct CmdShotGate {
    int32_t  lastCmdNum;
    uint32_t history[16];
    uint32_t cursor;
};

struct ActiveWeaponInfo {
    uintptr_t weaponPtr;
    uint32_t  weaponHandle;
    char      scriptName[64];
    float     projSpeed;
    float     gravScale;
    bool      busy;
    bool      isSpecialAbility;
    int32_t   weaponClass;
};

static EntityTrackSlot g_vel_slots[kMaxVelocitySlots];
static RecoilState     g_rcs_state;
static TriggerState    g_trig_state;
static CmdShotGate     g_shot_gate;
static uintptr_t       g_locked_ent         = 0;
static ApexQAngle      g_aim_prev_punch{};
static bool            g_aim_has_prev_punch = false;
static ApexQAngle      g_aim_applied_comp{};
static uint64_t        g_last_fire_us       = 0;
static uint32_t        g_hc_seed            = 0x6D2B79F5u;
static uint64_t        g_hc_last_us         = 0;
static bool            g_hc_shot_hit        = true;
static bool            g_hc_prev_fire       = false;
static uint32_t        g_trace_fail_streak  = 0;

static uint32_t xorshift32_hc(uint32_t x) {
    if (x == 0u) x = 0x9E3779B9u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return x;
}

static bool trace_ray_visible(uintptr_t eboot_base, uintptr_t local_player, uintptr_t target_ent,
                              const ApexVec3& eye, const ApexVec3& end_pt) {
    if (g_trace_fail_streak >= 300u) return true; // Safety bypass if game trace unavailable

    uintptr_t engine_trace = 0;
    if (!apex_safe_read((const void*)(eboot_base + APX_RVA_ENGINE_TRACE), &engine_trace, sizeof(engine_trace)) ||
        !apex_is_valid_ptr((const void*)engine_trace)) {
        return true;
    }

    uintptr_t et_vt = 0, trace_fn = 0, f_slot2 = 0, f_slot4 = 0;
    uintptr_t filter_vt = eboot_base + APX_RVA_TRACE_FILTER_VT;
    if (!apex_safe_read((const void*)engine_trace, &et_vt, sizeof(et_vt)) ||
        et_vt != (eboot_base + APX_RVA_ENGINE_TRACE_VT) ||
        !apex_safe_read((const void*)(et_vt + 0x18u), &trace_fn, sizeof(trace_fn)) ||
        trace_fn != (eboot_base + APX_RVA_ENGINE_TRACERAY) ||
        !apex_safe_read((const void*)(filter_vt + 0x10u), &f_slot2, sizeof(f_slot2)) ||
        f_slot2 != (eboot_base + APX_RVA_TRACE_FILTER_SLOT2) ||
        !apex_safe_read((const void*)(filter_vt + 0x20u), &f_slot4, sizeof(f_slot4)) ||
        f_slot4 != (eboot_base + APX_RVA_TRACE_FILTER_SLOT4)) {
        return true;
    }

    float dx = end_pt.x - eye.x, dy = end_pt.y - eye.y, dz = end_pt.z - eye.z;
    if (!apex_is_finite_f32(dx) || !apex_is_finite_f32(dy) || !apex_is_finite_f32(dz)) return false;
    float d2 = dx * dx + dy * dy + dz * dz;
    if (d2 < 1.0f) return true;

    alignas(16) uint8_t ray[0x80]{};
    alignas(16) uint8_t filter[0x30]{};
    alignas(16) uint8_t trace[0x300]{};

    memcpy(ray + 0x00, &eye.x, 4); memcpy(ray + 0x04, &eye.y, 4); memcpy(ray + 0x08, &eye.z, 4);
    memcpy(ray + 0x10, &dx,    4); memcpy(ray + 0x14, &dy,    4); memcpy(ray + 0x18, &dz,    4);
    uint32_t one_bits = 0x3F800000u;
    memcpy(ray + 0x48, &one_bits, 4);
    ray[0x5C] = 1; // isRay
    ray[0x5D] = 1; // isSwept

    memcpy(filter + 0x00, &filter_vt,    sizeof(uintptr_t));
    memcpy(filter + 0x10, &local_player, sizeof(uintptr_t));
    memcpy(filter + 0x18, &local_player, sizeof(uintptr_t));

    uint32_t neg2_bits = 0xC0000000u;
    memcpy(trace + 0x30, &neg2_bits, 4);
    trace[0x38] = 1; // allsolid default until TraceRay writes output
    trace[0x39] = 1; // startsolid default

    typedef void (*fn_trace_ray_t)(uintptr_t, const void*, uint32_t, const void*, void*);
    fn_trace_ray_t fn_ray = reinterpret_cast<fn_trace_ray_t>(trace_fn);
    fn_ray(engine_trace, ray, 0x6004081u, filter, trace);

    float frac = -2.0f;
    uintptr_t hit_ent = 0;
    memcpy(&frac, trace + 0x30, sizeof(frac));
    memcpy(&hit_ent, trace + 0x70, sizeof(hit_ent));
    bool allsolid   = (trace[0x38] != 0);
    bool startsolid = (trace[0x39] != 0);

    if (!apex_is_finite_f32(frac) || frac < 0.0f || frac > 1.0f) {
        g_trace_fail_streak++;
        return true; // Fail-open rather than locking aimbot if trace output invalid
    }
    if (frac <= 0.0001f && hit_ent == 0) {
        g_trace_fail_streak++;
    } else {
        g_trace_fail_streak = 0;
    }

    if (allsolid || startsolid) return false;
    return (frac >= 0.97f) || (target_ent != 0 && hit_ent == target_ent);
}

static float median_of_3(float a, float b, float c) {
    if ((a <= b && b <= c) || (c <= b && b <= a)) return b;
    if ((b <= a && a <= c) || (c <= a && a <= b)) return a;
    return c;
}

static bool world_to_screen_combat(const float* m, float w, float h, const ApexVec3& world, ApexVec2& out) {
    if (!m) return false;
    float cw = m[12] * world.x + m[13] * world.y + m[14] * world.z + m[15];
    if (cw < 0.001f) return false;
    float invW = 1.0f / cw;
    float ndcX = (m[0] * world.x + m[1] * world.y + m[2] * world.z + m[3]) * invW;
    float ndcY = (m[4] * world.x + m[5] * world.y + m[6] * world.z + m[7]) * invW;
    out.x = (w * 0.5f) * (1.0f + ndcX);
    out.y = (h * 0.5f) * (1.0f - ndcY);
    return apex_is_finite_f32(out.x) && apex_is_finite_f32(out.y);
}

static uintptr_t resolve_entity_slot(uintptr_t eboot_base, uint32_t handle) {
    if (handle == 0u || handle == 0xFFFFFFFFu || (handle & 0xFFFFu) >= 0x4000u) return 0;
    uintptr_t list_base = eboot_base + (g_apex_telem.mag_bias_active ? APX_RVA_ENTITY_LIST_MAG : APX_RVA_ENTITY_LIST);
    ApexEntitySlot slot{};
    if (!apex_safe_read((const void*)(list_base + (size_t)(handle & 0x3FFFu) * sizeof(ApexEntitySlot)), &slot, sizeof(slot))) {
        return 0;
    }
    if (slot.serial != (handle >> 16) || !apex_is_valid_ptr((const void*)slot.entityPtr)) return 0;
    return slot.entityPtr;
}

static bool is_targetable_actor(uintptr_t ent, bool* out_is_npc) {
    uintptr_t sig_ptr = 0;
    if (!apex_safe_read((const void*)(ent + APX_ENT_SIGNIFIER_NAME), &sig_ptr, sizeof(sig_ptr)) ||
        !apex_is_valid_ptr((const void*)sig_ptr)) {
        return false;
    }
    char sig[20]{};
    if (!apex_safe_read((const void*)sig_ptr, sig, sizeof(sig) - 1)) return false;
    if (strcmp(sig, "player") == 0) {
        if (out_is_npc) *out_is_npc = false;
        return true;
    }
    if (strncmp(sig, "npc_", 4) == 0) {
        if (out_is_npc) *out_is_npc = true;
        return true;
    }
    return false;
}

static bool is_excluded_ability_weapon(const char* name) {
    if (!name || !name[0]) return false;
    return strcmp(name, "mp_ability_sniper_ult") == 0 ||
           strcmp(name, "mp_weapon_mobile_hmg") == 0 ||
           strcmp(name, "mp_weapon_mounted_turret_weapon") == 0;
}

static int32_t classify_weapon_name(const char* s) {
    if (!s || !s[0]) return 2;
    if (strstr(s, "_melee_survival") != nullptr) return 8;
    if (is_excluded_ability_weapon(s)) return 9;
    if (strstr(s, "wingman") || strstr(s, "p2020") || strstr(s, "re45")) return 0;
    if (strstr(s, "r97") || strstr(s, "alternator") || strstr(s, "prowler") || strstr(s, "volt") || strstr(s, "car")) return 1;
    if (strstr(s, "mastiff") || strstr(s, "eva8") || strstr(s, "peacekeeper") || strstr(s, "mozambique")) return 6;
    if (strstr(s, "spitfire") || strstr(s, "devotion") || strstr(s, "lstar") || strstr(s, "rampage")) return 3;
    if (strstr(s, "g2") || strstr(s, "3030") || strstr(s, "doubletake") || strstr(s, "dmr")) return 4;
    if (strstr(s, "sentinel") || strstr(s, "charge_rifle") || strstr(s, "kraber")) return 5;
    if (strstr(s, "bow")) return 7;
    return 2;
}

static bool resolve_active_weapon(uintptr_t eboot_base, uintptr_t local_player, ActiveWeaponInfo& out) {
    memset(&out, 0, sizeof(out));
    uint32_t wpn_handle = 0;
    if (!apex_safe_read((const void*)(local_player + APX_ENT_ACTIVE_WEAPON), &wpn_handle, sizeof(wpn_handle))) return false;
    uintptr_t wpn = resolve_entity_slot(eboot_base, wpn_handle);
    if (!wpn) return false;

    apex_safe_read((const void*)(wpn + APX_WPN_NAME_PTR), out.scriptName, sizeof(out.scriptName) - 1);
    out.scriptName[sizeof(out.scriptName) - 1] = '\0';

    uint8_t busy = 1;
    apex_safe_read((const void*)(wpn + APX_WPN_HOLSTER_OR_RELOAD), &busy, sizeof(busy));
    float spd = 27000.0f;
    apex_safe_read((const void*)(wpn + APX_WPN_PROJECTILE_SPEED), &spd, sizeof(spd));
    if (!apex_is_finite_f32(spd) || spd < 4500.0f || spd > 150000.0f) {
        spd = 27000.0f;
    }
    out.weaponPtr        = wpn;
    out.weaponHandle     = wpn_handle;
    out.projSpeed        = spd;
    out.gravScale        = 1.0f;
    out.busy             = (busy != 0);
    out.isSpecialAbility = is_excluded_ability_weapon(out.scriptName);
    out.weaponClass      = classify_weapon_name(out.scriptName);
    return true;
}

static ApexVec3 update_velocity_slot(EntityTrackSlot& slot, uint64_t handle, const ApexVec3& pos, uint64_t now_ns) {
    if (!slot.active || slot.handle != handle) {
        slot.handle       = handle;
        slot.lastOrigin   = pos;
        slot.lastSampleNs = now_ns;
        slot.writeIdx     = 0;
        slot.count        = 0;
        slot.active       = true;
        return ApexVec3{0.0f, 0.0f, 0.0f};
    }

    double dt = (double)(now_ns - slot.lastSampleNs) * 1e-9;
    if (dt >= 0.004 && dt <= 0.5) {
        ApexVec3 d{ pos.x - slot.lastOrigin.x, pos.y - slot.lastOrigin.y, pos.z - slot.lastOrigin.z };
        float step2 = d.x * d.x + d.y * d.y + d.z * d.z;
        if (step2 > 250.0f * 250.0f) {
            slot.writeIdx = 0;
            slot.count    = 0;
        } else {
            float inv_dt = (float)(1.0 / dt);
            ApexVec3 v{ d.x * inv_dt, d.y * inv_dt, d.z * inv_dt };
            float sp2 = v.x * v.x + v.y * v.y + v.z * v.z;
            if (sp2 > 1200.0f * 1200.0f) {
                float s = 1200.0f / sqrtf(sp2);
                v.x *= s; v.y *= s; v.z *= s;
            }
            slot.velSamples[slot.writeIdx % 3u] = v;
            slot.writeIdx++;
            if (slot.count < 3u) slot.count++;
        }
        slot.lastOrigin   = pos;
        slot.lastSampleNs = now_ns;
    } else if (dt > 0.5) {
        slot.lastOrigin   = pos;
        slot.lastSampleNs = now_ns;
        slot.writeIdx     = 0;
        slot.count        = 0;
    }

    if (slot.count == 0) return ApexVec3{0.0f, 0.0f, 0.0f};
    if (slot.count == 1) return slot.velSamples[0];
    if (slot.count == 2) {
        return ApexVec3{
            0.5f * (slot.velSamples[0].x + slot.velSamples[1].x),
            0.5f * (slot.velSamples[0].y + slot.velSamples[1].y),
            0.5f * (slot.velSamples[0].z + slot.velSamples[1].z)
        };
    }
    return ApexVec3{
        median_of_3(slot.velSamples[0].x, slot.velSamples[1].x, slot.velSamples[2].x),
        median_of_3(slot.velSamples[0].y, slot.velSamples[1].y, slot.velSamples[2].y),
        median_of_3(slot.velSamples[0].z, slot.velSamples[1].z, slot.velSamples[2].z)
    };
}

static ApexVec3 solve_projectile_lead(
    const ApexVec3& eye,
    const ApexVec3& target,
    const ApexVec3& vel,
    float speed,
    float grav_scale,
    float drag_coeff,
    int32_t pred_mode) {
    if (pred_mode <= 0 || speed <= 100.0f) return target;
    float dx0 = target.x - eye.x, dy0 = target.y - eye.y, dz0 = target.z - eye.z;
    float dist0 = sqrtf(dx0 * dx0 + dy0 * dy0 + dz0 * dz0);
    if (dist0 < (14.0f * 39.37f)) return target;

    const float g = 750.0f * (grav_scale > 0.0f ? grav_scale : 0.0f);
    ApexVec3 est = target;
    float tof = 0.0f;

    for (int iter = 0; iter < 4; ++iter) {
        float dx = est.x - eye.x, dy = est.y - eye.y, dz = est.z - eye.z;
        float dist = sqrtf(dx * dx + dy * dy + dz * dz);
        float eff = speed * (1.0f - apex_clamp_f32(drag_coeff * tof, 0.0f, 0.45f));
        if (eff < 4500.0f) eff = 4500.0f;
        tof = apex_clamp_f32(dist / eff, 0.0f, 0.65f);

        float lx = vel.x * tof, ly = vel.y * tof, lz = vel.z * tof;
        float lmag = sqrtf(lx * lx + ly * ly + lz * lz);
        if (lmag > 160.0f && lmag > 0.001f) {
            float sc = 160.0f / lmag;
            lx *= sc; ly *= sc; lz *= sc;
        }
        est.x = target.x + lx;
        est.y = target.y + ly;
        est.z = target.z + lz;
        if (pred_mode >= 2) {
            est.z += apex_clamp_f32(0.5f * g * tof * tof, 0.0f, 180.0f);
        }
    }
    return (apex_is_finite_f32(est.x) && apex_is_finite_f32(est.y) && apex_is_finite_f32(est.z)) ? est : target;
}

static bool check_line_of_fire_obstructed(
    const ApexVec3& cam,
    const ApexVec3& aim_pt,
    const MagTargetCandidate* cands,
    int32_t count,
    uintptr_t chosen) {
    ApexVec3 dir{ aim_pt.x - cam.x, aim_pt.y - cam.y, aim_pt.z - cam.z };
    float len2 = dir.x * dir.x + dir.y * dir.y + dir.z * dir.z;
    if (len2 < 1e-4f) return false;
    float inv_len = 1.0f / sqrtf(len2);
    dir.x *= inv_len; dir.y *= inv_len; dir.z *= inv_len;

    for (int32_t i = 0; i < count; ++i) {
        if (!cands[i].entityPtr || cands[i].entityPtr == chosen) continue;
        ApexVec3 toC{ cands[i].worldOrigin.x - cam.x, cands[i].worldOrigin.y - cam.y, cands[i].worldOrigin.z - cam.z };
        float proj = toC.x * dir.x + toC.y * dir.y + toC.z * dir.z;
        if (proj <= 0.0f || proj * proj >= len2) continue;
        ApexVec3 perp{ toC.x - dir.x * proj, toC.y - dir.y * proj, toC.z - dir.z * proj };
        float perp2 = perp.x * perp.x + perp.y * perp.y + perp.z * perp.z;
        if (perp2 < (32.0f * 32.0f)) return true;
    }
    return false;
}

static ApexVec3 calc_angles_deg(const ApexVec3& src, const ApexVec3& dst) {
    float dx = dst.x - src.x, dy = dst.y - src.y, dz = dst.z - src.z;
    float hyp = sqrtf(dx * dx + dy * dy);
    return ApexVec3{
        atan2f(-dz, hyp) * (180.0f / 3.14159265f),
        atan2f(dy, dx) * (180.0f / 3.14159265f),
        0.0f
    };
}

} // namespace

extern "C" {

int apex_get_combat_effective_mode(void) {
    if (!g_apex.aim_enabled || g_apex.aim_mode == 0) return 0;
    if (g_apex.aim_auto_legit_spec && g_apex_telem.spectated && g_apex.aim_mode == 2) {
        return 1; // Normal legit fallback while spectated
    }
    return g_apex.aim_mode;
}

void apex_combat_step(uintptr_t eboot_base, uintptr_t local_player, const float* view_proj, uint64_t now_us, uint32_t pad_mask) {
    if (!apex_is_valid_ptr((const void*)eboot_base) || !apex_is_valid_ptr((const void*)local_player)) {
        g_rcs_state.hasPrev     = false;
        g_aim_has_prev_punch    = false;
        g_aim_applied_comp      = ApexQAngle{};
        g_locked_ent            = 0;
        return;
    }

    ActiveWeaponInfo wpn{};
    if (resolve_active_weapon(eboot_base, local_player, wpn)) {
        g_apex_telem.active_weapon_class = wpn.weaponClass;
        g_apex_telem.active_proj_speed   = wpn.projSpeed;
        snprintf(g_apex_telem.active_weapon_name, sizeof(g_apex_telem.active_weapon_name), "%s", wpn.scriptName);
    } else {
        wpn.projSpeed = 27000.0f;
        wpn.gravScale = 1.0f;
    }

    ApexQAngle cur_ang{};
    if (!apex_safe_read((const void*)(local_player + APX_ENT_VIEW_ANGLES), &cur_ang, sizeof(cur_ang)) ||
        !apex_is_finite_f32(cur_ang.pitch) || !apex_is_finite_f32(cur_ang.yaw)) {
        g_locked_ent = 0;
        g_aim_has_prev_punch = false;
        g_aim_applied_comp   = ApexQAngle{};
        return;
    }

    bool ads_held  = (pad_mask & APX_PAD_L2) != 0;
    bool fire_held = (pad_mask & APX_PAD_R2) != 0;
    if (fire_held) g_last_fire_us = now_us;

    // 0x25F0 holds swayAngles = viewAngles + aimPunch (verified MAG @ 0x4c52 / 0x597f)
    float true_punch_p = 0.0f, true_punch_y = 0.0f;
    {
        float sway[2]{};
        if (apex_safe_read((const void*)(local_player + APX_ENT_AIMPUNCH), sway, sizeof(sway)) &&
            apex_is_finite_f32(sway[0]) && apex_is_finite_f32(sway[1])) {
            float dp_raw = apex_norm_angle(sway[0] - cur_ang.pitch);
            float dy_raw = apex_norm_angle(sway[1] - cur_ang.yaw);
            if (fabsf(dp_raw) <= 35.0f && fabsf(dy_raw) <= 35.0f) {
                true_punch_p = dp_raw;
                true_punch_y = dy_raw;
            }
        }
    }

    auto run_standalone_rcs = [&]() {
        if (g_apex.rcs_enabled && (fire_held || ads_held)) {
            if (!g_rcs_state.hasPrev) {
                g_rcs_state.prevPunch = ApexQAngle{ true_punch_p, true_punch_y, 0.0f };
                g_rcs_state.hasPrev   = true;
            } else {
                float d_p = (true_punch_p - g_rcs_state.prevPunch.pitch) * apex_clamp_f32(g_apex.rcs_pitch_pct * 0.01f, 0.0f, 1.0f);
                float d_y = (true_punch_y - g_rcs_state.prevPunch.yaw)   * apex_clamp_f32(g_apex.rcs_yaw_pct * 0.01f,   0.0f, 1.0f);
                if (fabsf(d_p) <= 15.0f && fabsf(d_y) <= 15.0f) {
                    cur_ang.pitch = apex_clamp_f32(apex_norm_angle(cur_ang.pitch - d_p), -89.0f, 89.0f);
                    cur_ang.yaw   = apex_norm_angle(cur_ang.yaw - d_y);
                    apex_safe_write_rw((void*)(local_player + APX_ENT_VIEW_ANGLES), &cur_ang, sizeof(cur_ang));
                }
                g_rcs_state.prevPunch = ApexQAngle{ true_punch_p, true_punch_y, 0.0f };
            }
        } else {
            g_rcs_state.hasPrev = false;
        }
    };

    int eff_mode = apex_get_combat_effective_mode();
    bool aim_key_active = false;
    if (eff_mode != 0) {
        if (g_apex.aim_bind_mode == 2) {
            aim_key_active = true;
        } else if (g_apex.aim_bind_mode == 1) {
            aim_key_active = (ads_held || fire_held);
        } else {
            uint32_t amask = g_apex.aim_bind_mask & APX_PAD_ALLOWED_MASK;
            if (amask == 0u) amask = APX_PAD_L2;
            aim_key_active = ((pad_mask & amask) == amask);
        }
    }
    bool want_trig = (g_apex.trig_enabled != 0) && (!g_apex.trig_require_ads || ads_held);
    if (((eff_mode == 0 || !aim_key_active) && !want_trig) || wpn.isSpecialAbility) {
        g_trig_state.locked  = false;
        g_locked_ent         = 0;
        g_aim_has_prev_punch = false;
        g_aim_applied_comp   = ApexQAngle{};
        g_hc_prev_fire       = fire_held;
        run_standalone_rcs();
        return;
    }

    float max_dist_m = (g_apex.aim_max_dist_m >= 10.0f) ? g_apex.aim_max_dist_m : 250.0f;
    float scan_max_m = max_dist_m;
    if (want_trig && g_apex.trig_max_dist_m > scan_max_m) scan_max_m = g_apex.trig_max_dist_m;
    if (eff_mode == 0) scan_max_m = (g_apex.trig_max_dist_m >= 10.0f) ? g_apex.trig_max_dist_m : 250.0f;
    float scan_max_units = scan_max_m * 39.37f;
    float scan_max_d2    = scan_max_units * scan_max_units;

    ApexVec3 cam_eye{};
    if (!apex_get_local_eye_pos(eboot_base, local_player, &cam_eye)) {
        ApexVec3 local_origin{};
        if (!apex_get_entity_origin(eboot_base, local_player, &local_origin)) return;
        cam_eye = ApexVec3{ local_origin.x, local_origin.y, local_origin.z + 62.0f };
    }
    ApexVec3 local_origin = cam_eye;
    apex_get_entity_origin(eboot_base, local_player, &local_origin);

    int32_t local_team = 0;
    apex_safe_read((const void*)(local_player + APX_ENT_TEAM), &local_team, sizeof(local_team));

    uintptr_t list_base = eboot_base + (g_apex_telem.mag_bias_active ? APX_RVA_ENTITY_LIST_MAG : APX_RVA_ENTITY_LIST);
    const int32_t* npc_slots = nullptr;
    int32_t npc_cnt = apex_get_cached_npc_slots(&npc_slots);
    int32_t total_pass = 128 + npc_cnt;

    MagTargetCandidate cands[kMaxVelocitySlots]{};
    int32_t cand_count = 0;
    uint64_t now_ns = now_us * 1000ULL;
    float cx = g_apex_screen_w * 0.5f;
    float cy = g_apex_screen_h * 0.5f;
    float aim_fov = (g_apex.aim_fov_deg >= 1.0f) ? g_apex.aim_fov_deg : 14.0f;
    float fov_px = (aim_fov / 90.0f) * (g_apex_screen_h * 0.5f);
    if (fov_px < 10.0f) fov_px = 10.0f;

    auto find_vel_slot = [&](uintptr_t ent_key) -> EntityTrackSlot& {
        uint32_t h = (uint32_t)((ent_key >> 4) ^ (ent_key >> 13)) % (uint32_t)kMaxVelocitySlots;
        for (int probe = 0; probe < kMaxVelocitySlots; ++probe) {
            uint32_t s = (h + (uint32_t)probe) % (uint32_t)kMaxVelocitySlots;
            if (!g_vel_slots[s].active || g_vel_slots[s].handle == ent_key) {
                return g_vel_slots[s];
            }
        }
        return g_vel_slots[h];
    };

    for (int32_t pass_i = 0; pass_i < total_pass && cand_count < kMaxVelocitySlots; ++pass_i) {
        int32_t idx = (pass_i < 128) ? (pass_i + 1) : npc_slots[pass_i - 128];
        ApexEntitySlot slot{};
        if (!apex_safe_read((const void*)(list_base + (size_t)idx * sizeof(ApexEntitySlot)), &slot, sizeof(slot))) continue;
        uintptr_t ent = slot.entityPtr;
        if (!apex_is_valid_ptr((const void*)ent) || ent == local_player) continue;
        bool is_npc = false;
        if (!is_targetable_actor(ent, &is_npc)) continue;
        if (is_npc && !g_apex.aim_npcs) continue;

        uint8_t life = 1;
        int32_t hp = 0, team = 0, bleed = 0;
        apex_safe_read((const void*)(ent + APX_ENT_LIFE_STATE), &life, sizeof(life));
        apex_safe_read((const void*)(ent + APX_ENT_HEALTH), &hp, sizeof(hp));
        apex_safe_read((const void*)(ent + APX_ENT_TEAM), &team, sizeof(team));
        apex_safe_read((const void*)(ent + APX_ENT_BLEEDOUT_STATE), &bleed, sizeof(bleed));
        if (life != 0 || hp <= 0) continue;
        if (team == local_team && (!is_npc || local_team != 0)) continue;
        if (g_apex.esp_ignore_knocked && bleed > 0) continue;

        ApexVec3 org{};
        if (!apex_get_entity_origin(eboot_base, ent, &org)) continue;
        float dx = org.x - local_origin.x, dy = org.y - local_origin.y, dz = org.z - local_origin.z;
        float d2 = dx * dx + dy * dy + dz * dz;
        if (d2 > scan_max_d2) continue;
        float dist_u = sqrtf(d2);
        float dist_m = dist_u / 39.37f;

        ApexVec3 aim_pt{ org.x, org.y, org.z + (bleed > 0 ? 22.0f : 56.0f) };
        ApexVec3 rough_err = calc_angles_deg(cam_eye, aim_pt);
        float rdp = apex_norm_angle(rough_err.x - cur_ang.pitch);
        float rdy = apex_norm_angle(rough_err.y - cur_ang.yaw);
        float max_fov_gate = fmaxf(aim_fov, 35.0f) + 20.0f;
        if (!g_apex.aim_sticky_lock || ent != g_locked_ent) {
            if (fabsf(rdp) > max_fov_gate || fabsf(rdy) > max_fov_gate) continue;
        }

        ApexVec3 vel = update_velocity_slot(find_vel_slot(ent), ent, org, now_ns);
        int32_t aim_bidx = -1;
        apex_get_aim_bone_world(eboot_base, ent, &org, g_apex.aim_bone_id, (bleed > 0), &aim_pt, &aim_bidx);

        ApexVec3 ang_err = calc_angles_deg(cam_eye, aim_pt);
        float edp = apex_norm_angle(ang_err.x - cur_ang.pitch);
        float edy = apex_norm_angle(ang_err.y - cur_ang.yaw);
        float ang_deg = sqrtf(edp * edp + edy * edy);
        float fdist = (ang_deg <= aim_fov) ? ((ang_deg / aim_fov) * fov_px) : (1e8f + ang_deg);
        if (view_proj) {
            ApexVec2 sp{};
            if (world_to_screen_combat(view_proj, g_apex_screen_w, g_apex_screen_h, aim_pt, sp)) {
                float px_err = sqrtf((sp.x - cx) * (sp.x - cx) + (sp.y - cy) * (sp.y - cy));
                if (ang_deg <= aim_fov && px_err < fdist) {
                    fdist = px_err;
                }
            }
        }

        MagTargetCandidate& c = cands[cand_count++];
        c.entityPtr   = ent;
        c.worldOrigin = org;
        c.aimPos      = aim_pt;
        c.velocity    = vel;
        c.health      = (float)hp;
        c.worldDist   = dist_m;
        c.fovDist     = fdist;
        c.angErrDeg   = ang_deg;
        c.team        = (uint32_t)team;
        c.knocked     = (bleed > 0);
        c.visible     = true;
    }

    // Triggerbot evaluation with delay & pSilent cmd shot dedup
    bool trig_fired_frame = false;
    if (g_apex.trig_enabled && (!g_apex.trig_require_ads || ads_held)) {
        bool hit_window = false;
        for (int32_t i = 0; i < cand_count; ++i) {
            if (cands[i].worldDist <= g_apex.trig_max_dist_m && cands[i].fovDist <= g_apex.trig_hitbox_px) {
                if (!g_apex.aim_visible_only || trace_ray_visible(eboot_base, local_player, cands[i].entityPtr, cam_eye, cands[i].aimPos)) {
                    hit_window = true;
                    break;
                }
            }
        }
        uint64_t now_ms = now_us / 1000ULL;
        if (hit_window) {
            if (!g_trig_state.locked) {
                g_trig_state.locked    = true;
                g_trig_state.acquireMs = now_ms;
            }
            if ((now_ms - g_trig_state.acquireMs) >= (uint64_t)g_apex.trig_delay_ms) {
                g_trig_state.lastFireMs = now_ms;
                trig_fired_frame        = true;
                int32_t pseudo_cmd = (int32_t)(g_apex_frame_count & 0x7FFFFFFFu);
                bool dedup_ok = true;
                for (int k = 0; k < 16; ++k) {
                    if ((int32_t)g_shot_gate.history[k] == pseudo_cmd) { dedup_ok = false; break; }
                }
                if (dedup_ok && pseudo_cmd > 0) {
                    g_shot_gate.lastCmdNum = pseudo_cmd;
                    g_shot_gate.history[g_shot_gate.cursor++ & 15u] = (uint32_t)pseudo_cmd;
                }
            }
        } else {
            g_trig_state.locked = false;
        }
    }

    if (eff_mode == 0 || !aim_key_active) {
        g_locked_ent         = 0;
        g_aim_has_prev_punch = false;
        g_aim_applied_comp   = ApexQAngle{};
        g_hc_prev_fire       = fire_held;
        run_standalone_rcs();
        return;
    }

    float retain_fov = g_apex.aim_sticky_lock ? fminf(120.0f, fmaxf(aim_fov * 2.0f, aim_fov + 25.0f)) : aim_fov;

    auto score_cand = [&](const MagTargetCandidate& c) -> float {
        switch (g_apex.aim_priority) {
            case 1: return c.worldDist;
            case 2: return c.health;
            case 3: {
                float norm_ang  = apex_clamp_f32(c.angErrDeg / fmaxf(aim_fov, 1.0f), 0.0f, 3.0f);
                float norm_dist = apex_clamp_f32(c.worldDist / max_dist_m, 0.0f, 1.5f);
                return norm_ang * 0.55f + norm_dist * 0.45f + (c.knocked ? 0.35f : 0.0f);
            }
            default: return c.angErrDeg;
        }
    };

    const MagTargetCandidate* best = nullptr;
    int traces_used = 0;
    const int kMaxTracesPerFrame = 16;

    // 1. Sticky Target Lock: keep locked enemy even when fast strafes/slides push past FOV edge
    if (g_apex.aim_sticky_lock && g_locked_ent != 0) {
        for (int32_t i = 0; i < cand_count; ++i) {
            if (cands[i].entityPtr != g_locked_ent) continue;
            if (cands[i].worldDist > max_dist_m || cands[i].angErrDeg > retain_fov) break;
            if (g_apex.aim_visible_only) {
                traces_used++;
                if (!trace_ray_visible(eboot_base, local_player, cands[i].entityPtr, cam_eye, cands[i].aimPos)) {
                    break;
                }
            }
            best = &cands[i];
            break;
        }
    }

    // 2. Fresh target selection sorted by priority score so 5-man FOV clusters stay clean
    if (!best) {
        int32_t order[kMaxVelocitySlots]{};
        float   scores[kMaxVelocitySlots]{};
        int32_t elig_count = 0;
        for (int32_t i = 0; i < cand_count; ++i) {
            if (cands[i].angErrDeg > aim_fov || cands[i].worldDist > max_dist_m) continue;
            float sc = score_cand(cands[i]);
            int32_t pos = elig_count;
            while (pos > 0 && sc < scores[pos - 1]) {
                order[pos]  = order[pos - 1];
                scores[pos] = scores[pos - 1];
                pos--;
            }
            order[pos]  = i;
            scores[pos] = sc;
            elig_count++;
        }

        for (int32_t j = 0; j < elig_count; ++j) {
            const MagTargetCandidate& cand = cands[order[j]];
            if (g_apex.aim_visible_only) {
                if (traces_used >= kMaxTracesPerFrame) break;
                traces_used++;
                if (!trace_ray_visible(eboot_base, local_player, cand.entityPtr, cam_eye, cand.aimPos)) {
                    continue;
                }
            }
            best = &cand;
            break;
        }
    }

    if (!best) {
        g_locked_ent         = 0;
        g_aim_has_prev_punch = false;
        g_aim_applied_comp   = ApexQAngle{};
        g_hc_prev_fire       = fire_held;
        run_standalone_rcs();

        static int s_aim_miss_logged = 0;
        if (!s_aim_miss_logged) {
            s_aim_miss_logged = 1;
            char amsg[128];
            snprintf(amsg, sizeof(amsg), "mode=%d cands=%d npc=%d fov=%.0f vis=%d vp=%d",
                     eff_mode, (int)cand_count, (int)npc_cnt, aim_fov, (int)g_apex.aim_visible_only, view_proj ? 1 : 0);
            apex_crashlog_step("AIM_NO_TARGET", amsg);
        }
        return;
    }

    if (g_locked_ent != best->entityPtr) {
        g_locked_ent         = best->entityPtr;
        g_aim_has_prev_punch = false;
        g_aim_applied_comp   = ApexQAngle{};
    }
    g_rcs_state.hasPrev = false; // Standalone RCS yields cleanly while Aimbot owns recoil comp

    int32_t eff_pred = (wpn.weaponClass == 8) ? 0 : g_apex.aim_predict_mode;
    ApexVec3 pred_pt = solve_projectile_lead(
        cam_eye, best->aimPos, best->velocity,
        wpn.projSpeed, wpn.gravScale, g_apex.aim_drag_coeff, eff_pred);

    if (g_apex.aim_vis_lof_check && check_line_of_fire_obstructed(cam_eye, pred_pt, cands, cand_count, best->entityPtr)) {
        return;
    }

    // Hit Chance gating for BOTH Normal (Memory) and pSilent while shooting
    int32_t hc_pct = g_apex.aim_hitchance_pct;
    if (hc_pct <= 0 || hc_pct > 100) hc_pct = 100;
    bool firing_now = fire_held || trig_fired_frame;
    if (firing_now) g_last_fire_us = now_us;
    if (hc_pct >= 100) {
        g_hc_shot_hit = true;
    } else if (firing_now) {
        if (!g_hc_prev_fire || trig_fired_frame || (now_us - g_hc_last_us) >= 95000ULL) {
            g_hc_last_us = now_us;
            g_hc_seed = xorshift32_hc(g_hc_seed ^ (uint32_t)(now_us & 0xFFFFFFFFu) ^ (uint32_t)g_apex_frame_count);
            g_hc_shot_hit = ((g_hc_seed % 100u) < (uint32_t)hc_pct);
        }
    } else {
        g_hc_shot_hit = true; // Track cleanly while aiming down sights before firing
    }
    g_hc_prev_fire = fire_held;

    ApexVec3 targ_ang = calc_angles_deg(cam_eye, pred_pt);
    if (!g_hc_shot_hit && firing_now) {
        float miss_mag = 2.8f + (float)((g_hc_seed >> 12) & 0x0Fu) * 0.12f;
        uint32_t quad  = (g_hc_seed >> 8) & 3u;
        float sy = (quad & 1u) ? 1.0f : -1.0f;
        float sp = (quad & 2u) ? -0.65f : 0.45f;
        targ_ang.x = apex_clamp_f32(targ_ang.x + sp * miss_mag, -89.0f, 89.0f);
        targ_ang.y = apex_norm_angle(targ_ang.y + sy * miss_mag);
    }
    if (g_apex.aim_sway_amp > 0.0f) {
        float phase = (float)(g_apex_frame_count % 3600u) * 0.05f;
        targ_ang.x += sinf(phase) * g_apex.aim_sway_amp;
        targ_ang.y += cosf(phase * 0.83f) * g_apex.aim_sway_amp;
    }

    // Bounce-free Aimbot Recoil Compensation:
    // - Only compensate active firing recoil (zero false sway-lag punch while not shooting!)
    // - Filter any 1-frame sign-flip artifact between 0x25F0 (sway) and 0x2600 (viewAngles)
    // - Decouple target smoothing (unpunched angle) from full active recoil subtraction
    bool recoil_window = firing_now || (g_last_fire_us != 0 && now_us >= g_last_fire_us && (now_us - g_last_fire_us) <= 180000ULL);
    float eff_punch_p = 0.0f, eff_punch_y = 0.0f;
    if (recoil_window && g_apex.aim_rcs_enabled != 0) {
        float raw_p = apex_clamp_f32(true_punch_p, -14.0f, 14.0f);
        float raw_y = apex_clamp_f32(true_punch_y, -9.0f,  9.0f);
        if (g_aim_has_prev_punch) {
            if (raw_p * g_aim_prev_punch.pitch < -0.5f && fabsf(raw_p - g_aim_prev_punch.pitch) > 2.2f) {
                raw_p = g_aim_prev_punch.pitch * 0.85f;
            }
            if (raw_y * g_aim_prev_punch.yaw < -0.5f && fabsf(raw_y - g_aim_prev_punch.yaw) > 2.2f) {
                raw_y = g_aim_prev_punch.yaw * 0.85f;
            }
        }
        eff_punch_p = raw_p;
        eff_punch_y = raw_y;
        g_aim_prev_punch     = ApexQAngle{ raw_p, raw_y, 0.0f };
        g_aim_has_prev_punch = true;
    } else {
        g_aim_has_prev_punch = false;
    }

    float comp   = (g_apex.aim_rcs_enabled != 0 && recoil_window) ? apex_clamp_f32(g_apex.aim_rcs_pct * 0.01f, 0.0f, 1.0f) : 0.0f;
    float comp_p = eff_punch_p * comp;
    float comp_y = eff_punch_y * comp;

    float unp_p = apex_clamp_f32(apex_norm_angle(cur_ang.pitch + g_aim_applied_comp.pitch), -89.0f, 89.0f);
    float unp_y = apex_norm_angle(cur_ang.yaw + g_aim_applied_comp.yaw);
    float raw_dp = apex_norm_angle(targ_ang.x - unp_p);
    float raw_dy = apex_norm_angle(targ_ang.y - unp_y);
    float dp = raw_dp;
    float dy = raw_dy;
    float sm = (eff_mode == 2) ? 1.0f : (g_apex.aim_smooth >= 1.0f ? g_apex.aim_smooth : 1.0f);
    if (sm > 1.05f) {
        float gain = 1.0f / sm;
        dp *= gain;
        dy *= gain;
        if (g_apex.aim_max_step_deg > 0.0f) {
            dp = apex_clamp_f32(dp, -g_apex.aim_max_step_deg, g_apex.aim_max_step_deg);
            dy = apex_clamp_f32(dy, -g_apex.aim_max_step_deg, g_apex.aim_max_step_deg);
        }
    }
    float next_unp_p = apex_clamp_f32(apex_norm_angle(unp_p + dp), -89.0f, 89.0f);
    float next_unp_y = apex_norm_angle(unp_y + dy);

    cur_ang.pitch      = apex_clamp_f32(apex_norm_angle(next_unp_p - comp_p), -89.0f, 89.0f);
    cur_ang.yaw        = apex_norm_angle(next_unp_y - comp_y);
    g_aim_applied_comp = ApexQAngle{ comp_p, comp_y, 0.0f };
    bool wr_ok = apex_safe_write_rw((void*)(local_player + APX_ENT_VIEW_ANGLES), &cur_ang, sizeof(cur_ang));

    static int s_aim_lock_logged = 0;
    if (!s_aim_lock_logged) {
        s_aim_lock_logged = 1;
        char alog[224];
        snprintf(alog, sizeof(alog),
                 "mode=%d k=%d cands=%d dist=%.1fm spd=%.0f p=(%.2f,%.2f) raw=(%.2f,%.2f) out=(%.2f,%.2f) vis=%d hc=%d wr=%d",
                 eff_mode, (int)g_apex.aim_bind_mode, (int)cand_count, best->worldDist, wpn.projSpeed,
                 eff_punch_p, eff_punch_y, raw_dp, raw_dy, dp, dy,
                 (int)g_apex.aim_visible_only, (int)hc_pct, wr_ok ? 1 : 0);
        apex_crashlog_step("AIM_FIRST_LOCK", alog);
    }
}

} // extern "C"
