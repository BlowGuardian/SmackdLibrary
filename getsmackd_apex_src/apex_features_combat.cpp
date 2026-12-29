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
extern "C" int32_t  sceKernelMprotect(const void* addr, size_t len, int32_t prot);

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

struct CombatVtableHook {
    uintptr_t* slot;
    uintptr_t  orig;
    uintptr_t  detour;
    bool       installed;
};

struct SilentTargetState {
    volatile uint32_t seq;
    bool     active;
    bool     forceFire;
    float    pitch;
    float    yaw;
    float    rawPitch;
    float    rawYaw;
    float    extraOffP;
    float    extraOffY;
    float    fovDeg;
    ApexVec3 targetPos;
    ApexVec3 targetVel;
    float    projSpeed;
    float    gravScale;
    float    dragCoeff;
    int32_t  predMode;
    uint64_t updatedUs;
};

struct SilentCmdFields {
    float    viewangles[3];
    float    forwardmove;
    float    sidemove;
    uint32_t buttons;
    int32_t  hash;
    uint8_t  hasHash;
};

struct SilentCmdEntry {
    int32_t         cmdNum;
    uint8_t         active;
    SilentCmdFields orig;
    SilentCmdFields silent;
};

static uintptr_t         g_combat_eboot = 0;
static CombatVtableHook  g_vt_createmove{};
static CombatVtableHook  g_vt_writecmd{};
static CombatVtableHook  g_vt_viewspoof{};
static volatile int      g_silent_lock  = 0;
static SilentTargetState g_psilent{};
static SilentCmdEntry    g_silent_cmds[APX_USERCMD_RING_COUNT]{};
static int               g_psilent_shot_logged = 0;
static volatile uint64_t g_psilent_shot_active_us = 0;

static uintptr_t cas_uintptr_combat(uintptr_t* slot, uintptr_t expected, uintptr_t desired) {
    return __sync_val_compare_and_swap(slot, expected, desired);
}

static void clear_psilent_target(void) {
    while (__sync_lock_test_and_set(&g_silent_lock, 1) != 0) {}
    g_psilent.active    = false;
    g_psilent.forceFire = false;
    g_psilent.seq++;
    __sync_lock_release(&g_silent_lock);
}

static void publish_psilent_target(
    float pitch, float yaw, float raw_pitch, float raw_yaw,
    float extra_off_p, float extra_off_y, float fov_deg,
    const ApexVec3& target_pos, const ApexVec3& target_vel,
    float proj_speed, float grav_scale, float drag_coeff, int32_t pred_mode,
    bool force_fire, uint64_t now_us) {
    while (__sync_lock_test_and_set(&g_silent_lock, 1) != 0) {}
    g_psilent.pitch     = pitch;
    g_psilent.yaw       = yaw;
    g_psilent.rawPitch  = raw_pitch;
    g_psilent.rawYaw    = raw_yaw;
    g_psilent.extraOffP = extra_off_p;
    g_psilent.extraOffY = extra_off_y;
    g_psilent.fovDeg    = fov_deg;
    g_psilent.targetPos = target_pos;
    g_psilent.targetVel = target_vel;
    g_psilent.projSpeed = proj_speed;
    g_psilent.gravScale = grav_scale;
    g_psilent.dragCoeff = drag_coeff;
    g_psilent.predMode  = pred_mode;
    g_psilent.forceFire = force_fire;
    g_psilent.updatedUs = now_us;
    g_psilent.active    = true;
    g_psilent.seq++;
    __sync_lock_release(&g_silent_lock);
}

static uintptr_t resolve_entity_slot(uintptr_t eboot_base, uint32_t handle);
static ApexVec3  solve_projectile_lead(
    const ApexVec3& eye, const ApexVec3& target, const ApexVec3& vel,
    float speed, float grav_scale, float drag_coeff, int32_t pred_mode);
static ApexVec3  calc_angles_deg(const ApexVec3& src, const ApexVec3& dst);

static bool calc_usercmd_hash(int32_t cmd_num, float pitch, float yaw, float roll, int32_t* out_hash) {
    if (cmd_num <= 0 || !out_hash) return false;
    if (!apex_is_finite_f32(pitch) || !apex_is_finite_f32(yaw) || !apex_is_finite_f32(roll)) return false;
    if (fabsf(pitch) > 3600.0f || fabsf(yaw) > 3600.0f || fabsf(roll) > 3600.0f) return false;

    static const uint32_t kMd5T[64] = {
        0xd76aa478u, 0xe8c7b756u, 0x242070dbu, 0xc1bdceeeu, 0xf57c0fafu, 0x4787c62au, 0xa8304613u, 0xfd469501u,
        0x698098d8u, 0x8b44f7afu, 0xffff5bb1u, 0x895cd7beu, 0x6b901122u, 0xfd987193u, 0xa679438eu, 0x49b40821u,
        0xf61e2562u, 0xc040b340u, 0x265e5a51u, 0xe9b6c7aau, 0xd62f105du, 0x02441453u, 0xd8a1e681u, 0xe7d3fbc8u,
        0x21e1cde6u, 0xc33707d6u, 0xf4d50d87u, 0x455a14edu, 0xa9e3e905u, 0xfcefa3f8u, 0x676f02d9u, 0x8d2a4c8au,
        0xfffa3942u, 0x8771f681u, 0x6d9d6122u, 0xfde5380cu, 0xa4beea44u, 0x4bdecfa9u, 0xf6bb4b60u, 0xbebfbc70u,
        0x289b7ec6u, 0xeaa127fau, 0xd4ef3085u, 0x04881d05u, 0xd9d4d039u, 0xe6db99e5u, 0x1fa27cf8u, 0xc4ac5665u,
        0xf4292244u, 0x432aff97u, 0xab9423a7u, 0xfc93a039u, 0x655b59c3u, 0x8f0ccc92u, 0xffeff47du, 0x85845dd1u,
        0x6fa87e4fu, 0xfe2ce6e0u, 0xa3014314u, 0x4e0811a1u, 0xf7537e82u, 0xbd3af235u, 0x2ad7d2bbu, 0xeb86d391u
    };
    static const uint8_t kMd5S[64] = {
        7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
        5,  9, 14, 20, 5,  9, 14, 20, 5,  9, 14, 20, 5,  9, 14, 20,
        4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
        6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21
    };

    uint32_t w[16]{};
    w[0]  = (uint32_t)cmd_num;
    w[1]  = (uint32_t)((int32_t)pitch % 360);
    w[2]  = (uint32_t)((int32_t)yaw   % 360);
    w[3]  = 0x00000080u;
    w[14] = 0x00000060u;

    uint32_t a = 0x67452301u, b = 0xefcdab89u, c = 0x98badcfeu, d = 0x10325476u;
    for (uint32_t i = 0; i < 64u; ++i) {
        uint32_t f = 0, g = 0;
        if (i < 16u) {
            f = (b & c) | ((~b) & d);
            g = i;
        } else if (i < 32u) {
            f = (d & b) | ((~d) & c);
            g = (5u * i + 1u) & 15u;
        } else if (i < 48u) {
            f = b ^ c ^ d;
            g = (3u * i + 5u) & 15u;
        } else {
            f = c ^ (b | (~d));
            g = (7u * i) & 15u;
        }
        uint32_t sum = a + f + kMd5T[i] + w[g];
        uint8_t sh = kMd5S[i];
        uint32_t rot = (sum << sh) | (sum >> (32u - sh));
        uint32_t next_b = b + rot;
        a = d; d = c; c = b; b = next_b;
    }
    *out_hash = (int32_t)((a + 0x67452301u) & 0x7FFFFFFFu);
    return true;
}

static bool read_usercmd_fields(uintptr_t cmd_ptr, int32_t* out_num, SilentCmdFields* out_f) {
    if (!out_num || !out_f) return false;
    int32_t num = 0;
    float va[3]{};
    float mv[2]{};
    uint32_t btn = 0;
    int32_t h = 0;
    if (!apex_safe_read((const void*)(cmd_ptr + APX_USERCMD_OFF_NUMBER),      &num, sizeof(num)) ||
        !apex_safe_read((const void*)(cmd_ptr + APX_USERCMD_OFF_VIEWANGLES),  va,   sizeof(va))  ||
        !apex_safe_read((const void*)(cmd_ptr + APX_USERCMD_OFF_FORWARDMOVE), mv,   sizeof(mv))  ||
        !apex_safe_read((const void*)(cmd_ptr + APX_USERCMD_OFF_BUTTONS),     &btn, sizeof(btn)) ||
        !apex_safe_read((const void*)(cmd_ptr + APX_USERCMD_OFF_HASH),        &h,   sizeof(h))) {
        return false;
    }
    if (!apex_is_finite_f32(va[0]) || !apex_is_finite_f32(va[1]) ||
        !apex_is_finite_f32(mv[0]) || !apex_is_finite_f32(mv[1])) {
        return false;
    }
    *out_num           = num;
    out_f->viewangles[0] = va[0];
    out_f->viewangles[1] = va[1];
    out_f->viewangles[2] = va[2];
    out_f->forwardmove   = mv[0];
    out_f->sidemove      = mv[1];
    out_f->buttons       = btn;
    out_f->hash          = h;
    out_f->hasHash       = 0;
    return true;
}

static bool write_usercmd_fields(uintptr_t cmd_ptr, const SilentCmdFields& f) {
    float mv[2] = { f.forwardmove, f.sidemove };
    bool ok = apex_safe_write_rw((void*)(cmd_ptr + APX_USERCMD_OFF_VIEWANGLES),  f.viewangles, sizeof(f.viewangles)) &&
              apex_safe_write_rw((void*)(cmd_ptr + APX_USERCMD_OFF_FORWARDMOVE), mv,           sizeof(mv)) &&
              apex_safe_write_rw((void*)(cmd_ptr + APX_USERCMD_OFF_BUTTONS),     &f.buttons,   sizeof(f.buttons));
    if (ok && f.hasHash) {
        apex_safe_write_rw((void*)(cmd_ptr + APX_USERCMD_OFF_HASH), &f.hash, sizeof(f.hash));
    }
    return ok;
}

static bool build_silent_cmd_fields(
    const SilentCmdFields& orig, int32_t seq_num,
    float silent_p, float silent_y, bool force_fire,
    SilentCmdFields* out_sil) {
    if (!out_sil) return false;
    *out_sil = orig;
    out_sil->viewangles[0] = apex_clamp_f32(apex_norm_angle(silent_p), -89.0f, 89.0f);
    out_sil->viewangles[1] = apex_norm_angle(silent_y);
    out_sil->viewangles[2] = 0.0f;

    // Preserve intended WASD / left-stick world travel direction across silent bullet rotation
    float delta_rad = apex_norm_angle(out_sil->viewangles[1] - orig.viewangles[1]) * (3.14159265f / 180.0f);
    float cs = cosf(delta_rad), sn = sinf(delta_rad);
    float new_fm = orig.forwardmove * cs - orig.sidemove * sn;
    float new_sm = orig.forwardmove * sn + orig.sidemove * cs;
    float max_m = fmaxf(fabsf(new_fm), fabsf(new_sm));
    if (max_m > 1.0f) {
        new_fm /= max_m;
        new_sm /= max_m;
    }
    out_sil->forwardmove = new_fm;
    out_sil->sidemove    = new_sm;
    if (force_fire) out_sil->buttons |= 1u;

    int32_t expected_orig_hash = 0;
    int32_t new_hash = 0;
    if (calc_usercmd_hash(seq_num, orig.viewangles[0], orig.viewangles[1], orig.viewangles[2], &expected_orig_hash) &&
        orig.hash == expected_orig_hash &&
        calc_usercmd_hash(seq_num, out_sil->viewangles[0], out_sil->viewangles[1], out_sil->viewangles[2], &new_hash)) {
        out_sil->hash    = new_hash;
        out_sil->hasHash = 1;
    }
    return true;
}

static bool compute_live_silent_angles(
    uintptr_t base, const SilentTargetState& st, uint64_t now_us,
    float* out_pitch, float* out_yaw) {
    if (!out_pitch || !out_yaw || !st.active) return false;
    float sil_pitch = st.pitch;
    float sil_yaw   = st.yaw;
    uint32_t lh = 0;
    uintptr_t lp = 0;
    if ((apex_safe_read((const void*)(base + APX_RVA_LOCAL_HANDLE), &lh, sizeof(lh)) &&
         (lp = resolve_entity_slot(base, lh)) != 0) ||
        (apex_safe_read((const void*)(base + APX_RVA_LOCAL_HANDLE_ALT), &lh, sizeof(lh)) &&
         (lp = resolve_entity_slot(base, lh)) != 0)) {
        ApexVec3 live_eye{};
        bool has_eye = apex_get_local_eye_pos(base, lp, &live_eye);
        if (!has_eye) {
            ApexVec3 lorg{};
            if (apex_get_entity_origin(base, lp, &lorg)) {
                live_eye = ApexVec3{ lorg.x, lorg.y, lorg.z + 62.0f };
                has_eye = true;
            }
        }
        if (has_eye) {
            float dt_sim = (now_us > st.updatedUs) ? ((float)(now_us - st.updatedUs) * 1e-6f) : 0.0f;
            if (dt_sim > 0.08f) dt_sim = 0.08f;
            ApexVec3 ext_tgt{
                st.targetPos.x + st.targetVel.x * dt_sim,
                st.targetPos.y + st.targetVel.y * dt_sim,
                st.targetPos.z + st.targetVel.z * dt_sim
            };
            ApexVec3 pred = solve_projectile_lead(
                live_eye, ext_tgt, st.targetVel,
                st.projSpeed, st.gravScale, st.dragCoeff, st.predMode);
            ApexVec3 live_ang = calc_angles_deg(live_eye, pred);

            float punch_p = 0.0f, punch_y = 0.0f;
            float sway[2]{}, lva[2]{};
            if (apex_safe_read((const void*)(lp + APX_ENT_AIMPUNCH), sway, sizeof(sway)) &&
                apex_safe_read((const void*)(lp + APX_ENT_VIEW_ANGLES), lva, sizeof(lva)) &&
                apex_is_finite_f32(sway[0]) && apex_is_finite_f32(sway[1]) &&
                apex_is_finite_f32(lva[0])  && apex_is_finite_f32(lva[1])) {
                float dp_r = apex_norm_angle(sway[0] - lva[0]);
                float dy_r = apex_norm_angle(sway[1] - lva[1]);
                if (fabsf(dp_r) <= 25.0f && fabsf(dy_r) <= 25.0f) {
                    punch_p = dp_r;
                    punch_y = dy_r;
                }
            }
            sil_pitch = apex_clamp_f32(apex_norm_angle(live_ang.x + st.extraOffP - punch_p), -89.0f, 89.0f);
            sil_yaw   = apex_norm_angle(live_ang.y + st.extraOffY - punch_y);
        }
    }
    *out_pitch = sil_pitch;
    *out_yaw   = sil_yaw;
    return true;
}

typedef void    (*fn_cinput_createmove_t)(void* this_input, int32_t seq_num, float frametime, uint8_t active);
typedef uint8_t (*fn_cinput_writecmd_t)(void* this_input, int32_t unk_slot, void* buf, int32_t from, int32_t to, uint8_t is_new);
typedef void    (*fn_view_spoof_t)(void* this_ptr, void* arg_obj, float* out_angles);

static void hook_cinput_createmove(void* this_input, int32_t seq_num, float frametime, uint8_t active) {
    fn_cinput_createmove_t orig = reinterpret_cast<fn_cinput_createmove_t>(g_vt_createmove.orig);
    if (orig) orig(this_input, seq_num, frametime, active);

    uintptr_t base = g_combat_eboot;
    if (!base || !apex_is_valid_ptr((const void*)base)) return;
    if (this_input != reinterpret_cast<void*>(base + APX_RVA_CINPUT_SINGLETON)) return;
    if (seq_num <= 0 || g_apex.menu_open != 0) return;

    uint32_t slot_idx = (uint32_t)seq_num % APX_USERCMD_RING_COUNT;
    g_silent_cmds[slot_idx].active = 0;

    if (apex_get_combat_effective_mode() != 2) return;

    SilentTargetState st{};
    while (__sync_lock_test_and_set(&g_silent_lock, 1) != 0) {}
    st = g_psilent;
    __sync_lock_release(&g_silent_lock);
    if (!st.active) return;

    uint64_t now_us = sceKernelGetProcessTime();
    if (now_us > st.updatedUs && (now_us - st.updatedUs) > 150000ULL) return;

    uintptr_t cmd_ring = 0;
    if (!apex_safe_read((const void*)(base + APX_RVA_CINPUT_COMMANDS), &cmd_ring, sizeof(cmd_ring)) ||
        !apex_is_valid_ptr((const void*)cmd_ring)) {
        return;
    }

    uintptr_t cmd_ptr = cmd_ring + (uintptr_t)slot_idx * APX_USERCMD_SIZE;
    int32_t cmd_num = 0;
    SilentCmdFields orig_f{};
    if (!read_usercmd_fields(cmd_ptr, &cmd_num, &orig_f) || cmd_num != seq_num) return;

    // Only redirect bullets when actually firing (IN_ATTACK) or Triggerbot fires — never spin view/weapon idle
    bool shooting = ((orig_f.buttons & 1u) != 0u) || st.forceFire;
    if (!shooting) return;

    // Gate against un-compensated target angle so weapon recoil punch never drops mid-spray silent shots
    float dp = apex_norm_angle(st.rawPitch - orig_f.viewangles[0]);
    float dy = apex_norm_angle(st.rawYaw   - orig_f.viewangles[1]);
    float max_fov = fmaxf(st.fovDeg, 1.0f) + 18.0f;
    if (sqrtf(dp * dp + dy * dy) > max_fov) return;

    float sil_pitch = st.pitch, sil_yaw = st.yaw;
    compute_live_silent_angles(base, st, now_us, &sil_pitch, &sil_yaw);

    SilentCmdEntry& ent = g_silent_cmds[slot_idx];
    if (!build_silent_cmd_fields(orig_f, seq_num, sil_pitch, sil_yaw, st.forceFire, &ent.silent)) {
        return;
    }
    ent.orig                 = orig_f;
    ent.orig.hasHash         = ent.silent.hasHash;
    ent.cmdNum               = seq_num;
    ent.active               = 1;
    g_psilent_shot_active_us = now_us;

    if (!g_vt_writecmd.installed) {
        write_usercmd_fields(cmd_ptr, ent.silent);
    }

    if (!g_psilent_shot_logged) {
        g_psilent_shot_logged = 1;
        char msg[160];
        snprintf(msg, sizeof(msg), "seq=%d wc=%d vs=%d h=%u oh=0x%X orig=(%.2f,%.2f) sil=(%.2f,%.2f)",
                 (int)seq_num, g_vt_writecmd.installed ? 1 : 0, g_vt_viewspoof.installed ? 1 : 0,
                 (unsigned)ent.silent.hasHash, (unsigned)orig_f.hash,
                 orig_f.viewangles[0], orig_f.viewangles[1],
                 ent.silent.viewangles[0], ent.silent.viewangles[1]);
        apex_crashlog_step("PSILENT_SHOT", msg);
    }
}

static uint8_t hook_cinput_writeusercmd(
    void* this_input, int32_t unk_slot, void* buf, int32_t from, int32_t to, uint8_t is_new) {
    fn_cinput_writecmd_t orig = reinterpret_cast<fn_cinput_writecmd_t>(g_vt_writecmd.orig);
    uintptr_t base = g_combat_eboot;
    if (!orig || !base || this_input != reinterpret_cast<void*>(base + APX_RVA_CINPUT_SINGLETON) ||
        to <= 0 || apex_get_combat_effective_mode() != 2 || g_apex.menu_open != 0) {
        return orig ? orig(this_input, unk_slot, buf, from, to, is_new) : 0;
    }

    uint32_t slot_idx = (uint32_t)to % APX_USERCMD_RING_COUNT;
    SilentCmdEntry& ent = g_silent_cmds[slot_idx];
    if (!ent.active || ent.cmdNum != to) {
        return orig(this_input, unk_slot, buf, from, to, is_new);
    }

    uintptr_t cmd_ring = 0;
    if (!apex_safe_read((const void*)(base + APX_RVA_CINPUT_COMMANDS), &cmd_ring, sizeof(cmd_ring)) ||
        !apex_is_valid_ptr((const void*)cmd_ring)) {
        return orig(this_input, unk_slot, buf, from, to, is_new);
    }

    uintptr_t cmd_ptr = cmd_ring + (uintptr_t)slot_idx * APX_USERCMD_SIZE;
    int32_t cur_num = 0;
    SilentCmdFields cur_f{};
    if (!read_usercmd_fields(cmd_ptr, &cur_num, &cur_f) || cur_num != to) {
        return orig(this_input, unk_slot, buf, from, to, is_new);
    }

    // Re-snapshot live orig fields (e.g. if right stick moved between CreateMove and WriteUsercmd) so restore never snaps!
    SilentCmdFields live_sil = ent.silent;
    if (fabsf(apex_norm_angle(cur_f.viewangles[0] - ent.orig.viewangles[0])) > 0.005f ||
        fabsf(apex_norm_angle(cur_f.viewangles[1] - ent.orig.viewangles[1])) > 0.005f) {
        build_silent_cmd_fields(cur_f, to, ent.silent.viewangles[0], ent.silent.viewangles[1],
                                (ent.silent.buttons & 1u) != 0u, &live_sil);
        ent.orig         = cur_f;
        ent.orig.hasHash = live_sil.hasHash;
        ent.silent       = live_sil;
    }

    // Also keep delta-compression 'from' command consistent with what was previously sent
    bool          has_from     = false;
    uintptr_t     from_ptr     = 0;
    SilentCmdFields from_restore{};
    if (from > 0) {
        uint32_t from_idx = (uint32_t)from % APX_USERCMD_RING_COUNT;
        const SilentCmdEntry& fent = g_silent_cmds[from_idx];
        if (fent.active && fent.cmdNum == from) {
            from_ptr = cmd_ring + (uintptr_t)from_idx * APX_USERCMD_SIZE;
            int32_t fnum = 0;
            if (read_usercmd_fields(from_ptr, &fnum, &from_restore) && fnum == from) {
                from_restore.hasHash = fent.orig.hasHash;
                write_usercmd_fields(from_ptr, fent.silent);
                has_from = true;
            }
        }
    }

    write_usercmd_fields(cmd_ptr, live_sil);
    uint8_t rc = orig(this_input, unk_slot, buf, from, to, is_new);
    write_usercmd_fields(cmd_ptr, ent.orig);
    if (has_from) {
        write_usercmd_fields(from_ptr, from_restore);
    }
    return rc;
}

static void hook_view_spoof(void* this_ptr, void* arg_obj, float* out_angles) {
    fn_view_spoof_t orig = reinterpret_cast<fn_view_spoof_t>(g_vt_viewspoof.orig);
    if (orig) orig(this_ptr, arg_obj, out_angles);

    uintptr_t base = g_combat_eboot;
    if (!base || !out_angles || g_apex.menu_open != 0 || apex_get_combat_effective_mode() != 2) return;
    if (this_ptr != reinterpret_cast<void*>(base + APX_RVA_VIEW_SPOOF_SINGLETON)) return;

    uintptr_t ret_addr = reinterpret_cast<uintptr_t>(__builtin_return_address(0));
    if (ret_addr < base) return;
    uintptr_t rva = ret_addr - base;

    bool match_a = (rva == APX_RVA_VIEW_SPOOF_RET_A) &&
                   (reinterpret_cast<uintptr_t>(arg_obj) == (reinterpret_cast<uintptr_t>(out_angles) + 0x10u));
    bool match_b = (rva == APX_RVA_VIEW_SPOOF_RET_B) &&
                   (arg_obj == reinterpret_cast<void*>(base + APX_RVA_VIEW_SPOOF_ARG_OBJ)) &&
                   (out_angles == reinterpret_cast<float*>(base + APX_RVA_VIEW_SPOOF_ARG_OUT));
    if (!match_a && !match_b) return;

    SilentTargetState st{};
    while (__sync_lock_test_and_set(&g_silent_lock, 1) != 0) {}
    st = g_psilent;
    __sync_lock_release(&g_silent_lock);
    if (!st.active) return;

    uint64_t now_us = sceKernelGetProcessTime();
    if (now_us > st.updatedUs && (now_us - st.updatedUs) > 150000ULL) return;
    bool in_shot = st.forceFire ||
                   ((apex_pad_get_held_mask() & APX_PAD_R2) != 0u) ||
                   (now_us >= g_psilent_shot_active_us && (now_us - g_psilent_shot_active_us) <= 45000ULL);
    if (!in_shot) return;

    float cur[3]{};
    if (!apex_safe_read(out_angles, cur, sizeof(cur)) ||
        !apex_is_finite_f32(cur[0]) || !apex_is_finite_f32(cur[1])) {
        return;
    }
    float dp = apex_norm_angle(st.rawPitch - cur[0]);
    float dy = apex_norm_angle(st.rawYaw   - cur[1]);
    float max_fov = fmaxf(st.fovDeg, 1.0f) + 18.0f;
    if (sqrtf(dp * dp + dy * dy) > max_fov) return;

    float sil_p = st.pitch, sil_y = st.yaw;
    compute_live_silent_angles(base, st, now_us, &sil_p, &sil_y);
    float spo[3] = { sil_p, sil_y, 0.0f };
    apex_safe_write_rw(out_angles, spo, sizeof(spo));
}

static uint32_t xorshift32_hc(uint32_t x) {
    if (x == 0u) x = 0x9E3779B9u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return x;
}

static bool trace_ray_visible(uintptr_t eboot_base, uintptr_t local_player, uintptr_t target_ent,
                              const ApexVec3& eye, const ApexVec3& end_pt) {
    uintptr_t engine_trace = 0;
    if (!apex_safe_read((const void*)(eboot_base + APX_RVA_ENGINE_TRACE), &engine_trace, sizeof(engine_trace)) ||
        !apex_is_valid_ptr((const void*)engine_trace)) {
        return false;
    }

    uintptr_t et_vt = 0, trace_fn = 0, f_slot2 = 0, f_slot6 = 0;
    uintptr_t filter_vt = eboot_base + APX_RVA_TRACE_FILTER_VT;
    if (!apex_safe_read((const void*)engine_trace, &et_vt, sizeof(et_vt)) ||
        et_vt != (eboot_base + APX_RVA_ENGINE_TRACE_VT) ||
        !apex_safe_read((const void*)(et_vt + 0x18u), &trace_fn, sizeof(trace_fn)) ||
        trace_fn != (eboot_base + APX_RVA_ENGINE_TRACERAY) ||
        !apex_safe_read((const void*)(filter_vt + 0x10u), &f_slot2, sizeof(f_slot2)) ||
        f_slot2 != (eboot_base + APX_RVA_TRACE_FILTER_SLOT2) ||
        !apex_safe_read((const void*)(filter_vt + 0x30u), &f_slot6, sizeof(f_slot6)) ||
        f_slot6 != (eboot_base + APX_RVA_TRACE_FILTER_SLOT4)) {
        return false;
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

    // Match Spec (0x5e4cf..0x5e4da): NaN fraction + allsolid/startsolid=1 before TraceRay
    uint32_t nan_bits = 0x7FC00000u;
    memcpy(trace + 0x30, &nan_bits, 4);
    trace[0x38] = 1; // allsolid default until TraceRay writes output
    trace[0x39] = 1; // startsolid default

    typedef void (*fn_trace_ray_t)(uintptr_t, const void*, uint32_t, const void*, void*);
    fn_trace_ray_t fn_ray = reinterpret_cast<fn_trace_ray_t>(trace_fn);
    fn_ray(engine_trace, ray, 0x6004081u, filter, trace);

    float frac = 0.0f;
    uintptr_t hit_ent = 0;
    memcpy(&frac, trace + 0x30, sizeof(frac));
    memcpy(&hit_ent, trace + 0x70, sizeof(hit_ent));
    bool allsolid   = (trace[0x38] != 0);
    bool startsolid = (trace[0x39] != 0);

    if (!apex_is_finite_f32(frac) || frac < 0.0f || frac > 1.0f) {
        return false;
    }
    if (allsolid || startsolid) return false;
    g_trace_fail_streak = 0;
    return (frac >= 0.96f) || (target_ent != 0 && hit_ent == target_ent);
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
    if (strncmp(sig, "npc_", 4) == 0 || strstr(sig, "dummie") != nullptr) {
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
    if (dist0 < (3.0f * 39.37f)) return target;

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
    g_combat_eboot = eboot_base;
    if ((!g_vt_createmove.installed || !g_vt_writecmd.installed || !g_vt_viewspoof.installed) &&
        (g_apex_frame_count % 60ULL) == 0ULL && apex_is_valid_ptr((const void*)eboot_base)) {
        apex_install_combat_vtable_hooks(eboot_base);
    }
    if (!apex_is_valid_ptr((const void*)eboot_base) || !apex_is_valid_ptr((const void*)local_player)) {
        clear_psilent_target();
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
        clear_psilent_target();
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
            // For pSilent, pre-track FOV targets so single-frame hipfire R2 taps redirect instantly in CreateMove
            aim_key_active = (eff_mode == 2) ? true : (ads_held || fire_held);
        } else {
            uint32_t amask = g_apex.aim_bind_mask & APX_PAD_ALLOWED_MASK;
            if (amask == 0u) amask = APX_PAD_L2;
            aim_key_active = ((pad_mask & amask) == amask);
        }
    }
    bool want_trig = (g_apex.trig_enabled != 0) && (!g_apex.trig_require_ads || ads_held);
    if (((eff_mode == 0 || !aim_key_active) && !want_trig) || wpn.isSpecialAbility) {
        clear_psilent_target();
        g_trig_state.locked  = false;
        g_locked_ent         = 0;
        g_aim_has_prev_punch = false;
        g_aim_applied_comp   = ApexQAngle{};
        g_hc_prev_fire       = fire_held;
        run_standalone_rcs();
        return;
    }
    if (eff_mode != 2) clear_psilent_target();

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
        if (!is_npc && team == local_team) continue;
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
        clear_psilent_target();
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
        clear_psilent_target();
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
        clear_psilent_target();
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

    ApexVec3 raw_ang = calc_angles_deg(cam_eye, pred_pt);
    float extra_off_p = 0.0f, extra_off_y = 0.0f;
    if (!g_hc_shot_hit && firing_now) {
        float miss_mag = 2.8f + (float)((g_hc_seed >> 12) & 0x0Fu) * 0.12f;
        uint32_t quad  = (g_hc_seed >> 8) & 3u;
        float sy = (quad & 1u) ? 1.0f : -1.0f;
        float sp = (quad & 2u) ? -0.65f : 0.45f;
        extra_off_p += sp * miss_mag;
        extra_off_y += sy * miss_mag;
    }
    if (g_apex.aim_sway_amp > 0.0f) {
        float phase = (float)(g_apex_frame_count % 3600u) * 0.05f;
        extra_off_p += sinf(phase) * g_apex.aim_sway_amp;
        extra_off_y += cosf(phase * 0.83f) * g_apex.aim_sway_amp;
    }
    ApexVec3 targ_ang{
        apex_clamp_f32(apex_norm_angle(raw_ang.x + extra_off_p), -89.0f, 89.0f),
        apex_norm_angle(raw_ang.y + extra_off_y),
        0.0f
    };

    // Bounce-free Aimbot Recoil Compensation:
    // - Only compensate active firing recoil (zero false sway-lag punch while not shooting!)
    // - Filter any 1-frame sign-flip artifact between 0x25F0 (sway) and 0x2600 (viewAngles)
    // - Decouple target smoothing (unpunched angle) from full active recoil subtraction
    bool recoil_window = firing_now || (g_last_fire_us != 0 && now_us >= g_last_fire_us && (now_us - g_last_fire_us) <= 180000ULL);
    float eff_punch_p = 0.0f, eff_punch_y = 0.0f;
    if (recoil_window && (g_apex.aim_rcs_enabled != 0 || eff_mode == 2)) {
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

    float comp   = (eff_mode == 2) ? 1.0f : ((g_apex.aim_rcs_enabled != 0 && recoil_window) ? apex_clamp_f32(g_apex.aim_rcs_pct * 0.01f, 0.0f, 1.0f) : 0.0f);
    float comp_p = eff_punch_p * comp;
    float comp_y = eff_punch_y * comp;

    // True pSilent (mode 2): leave camera APX_ENT_VIEW_ANGLES completely untouched and publish silent target to CreateMove/UserCmd!
    if (eff_mode == 2) {
        float silent_p = apex_clamp_f32(apex_norm_angle(targ_ang.x - comp_p), -89.0f, 89.0f);
        float silent_y = apex_norm_angle(targ_ang.y - comp_y);
        publish_psilent_target(
            silent_p, silent_y, raw_ang.x, raw_ang.y, extra_off_p, extra_off_y, retain_fov,
            best->aimPos, best->velocity, wpn.projSpeed, wpn.gravScale, g_apex.aim_drag_coeff, eff_pred,
            trig_fired_frame, now_us);
        return;
    }
    clear_psilent_target();

    float unp_p = apex_clamp_f32(apex_norm_angle(cur_ang.pitch + g_aim_applied_comp.pitch), -89.0f, 89.0f);
    float unp_y = apex_norm_angle(cur_ang.yaw + g_aim_applied_comp.yaw);
    float raw_dp = apex_norm_angle(targ_ang.x - unp_p);
    float raw_dy = apex_norm_angle(targ_ang.y - unp_y);
    float dp = raw_dp;
    float dy = raw_dy;
    float sm = (g_apex.aim_smooth >= 1.0f ? g_apex.aim_smooth : 1.0f);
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

int apex_install_combat_vtable_hooks(uintptr_t eboot_base) {
    if (!apex_is_valid_ptr((const void*)eboot_base)) return -1;
    g_combat_eboot = eboot_base;

    auto install_slot = [&](CombatVtableHook& hk, uintptr_t slot_rva, uintptr_t exp_rva, void* detour_fn) -> bool {
        if (hk.installed) return true;
        uintptr_t* slot = reinterpret_cast<uintptr_t*>(eboot_base + slot_rva);
        uintptr_t orig = 0;
        if (!apex_safe_read(slot, &orig, sizeof(orig)) || orig != (eboot_base + exp_rva)) {
            return false;
        }
        uintptr_t pg = reinterpret_cast<uintptr_t>(slot) & ~uintptr_t(0x3FFF);
        if (sceKernelMprotect(reinterpret_cast<void*>(pg), 0x4000, APX_PROT_RW) != 0) return false;
        if (cas_uintptr_combat(slot, orig, (uintptr_t)detour_fn) == orig) {
            hk = CombatVtableHook{ slot, orig, (uintptr_t)detour_fn, true };
            return true;
        }
        return false;
    };

    uintptr_t cinput_vt = 0;
    if (apex_safe_read((const void*)(eboot_base + APX_RVA_CINPUT_SINGLETON), &cinput_vt, sizeof(cinput_vt)) &&
        cinput_vt == (eboot_base + APX_RVA_CINPUT_VTABLE)) {
        install_slot(g_vt_writecmd,   APX_RVA_CINPUT_WRITECMD_SLOT,   APX_RVA_CINPUT_WRITECMD_FN,   (void*)hook_cinput_writeusercmd);
        install_slot(g_vt_createmove, APX_RVA_CINPUT_CREATEMOVE_SLOT, APX_RVA_CINPUT_CREATEMOVE_FN, (void*)hook_cinput_createmove);
    }

    uintptr_t view_vt = 0;
    if (apex_safe_read((const void*)(eboot_base + APX_RVA_VIEW_SPOOF_SINGLETON), &view_vt, sizeof(view_vt)) &&
        view_vt == (eboot_base + APX_RVA_VIEW_SPOOF_VTABLE)) {
        install_slot(g_vt_viewspoof, APX_RVA_VIEW_SPOOF_SLOT, APX_RVA_VIEW_SPOOF_FN, (void*)hook_view_spoof);
    }

    char hmsg[64];
    snprintf(hmsg, sizeof(hmsg), "cm=%d wc=%d vs=%d",
             g_vt_createmove.installed ? 1 : 0,
             g_vt_writecmd.installed ? 1 : 0,
             g_vt_viewspoof.installed ? 1 : 0);
    apex_crashlog_step("PSILENT_HOOKS", hmsg);
    return (g_vt_createmove.installed) ? 0 : -1;
}

void apex_remove_combat_vtable_hooks(void) {
    clear_psilent_target();
    CombatVtableHook* hooks[3] = { &g_vt_createmove, &g_vt_writecmd, &g_vt_viewspoof };
    for (int i = 0; i < 3; ++i) {
        if (hooks[i]->installed && apex_is_valid_ptr(hooks[i]->slot)) {
            uintptr_t pg = reinterpret_cast<uintptr_t>(hooks[i]->slot) & ~uintptr_t(0x3FFF);
            sceKernelMprotect(reinterpret_cast<void*>(pg), 0x4000, APX_PROT_RW);
            cas_uintptr_combat(hooks[i]->slot, hooks[i]->detour, hooks[i]->orig);
            hooks[i]->installed = false;
        }
    }
}

} // extern "C"
