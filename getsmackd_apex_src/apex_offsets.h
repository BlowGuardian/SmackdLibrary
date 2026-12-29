// C:/Users/Smackd/Desktop/AI/Apex/GETSMACKD_APEX/apex_offsets.h
// C11/C++17 / apex_offsets.h / PS4 Orbis PRX / #GetSmackd Apex Legends (r5-310 J40)

#ifndef APEX_OFFSETS_H
#define APEX_OFFSETS_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <math.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

// ---------------------------------------------------------------------------
// PS4 Orbis Kernel / Pad Types & Imports
// ---------------------------------------------------------------------------

typedef struct ApexVirtualQueryInfo {
    uintptr_t start;
    uintptr_t end;
    int64_t   offset;
    int32_t   protection;
    int32_t   memoryType;
    uint32_t  isFlexibleMemory : 1;
    uint32_t  isDirectMemory : 1;
    uint32_t  isStack : 1;
    uint32_t  isPooledMemory : 1;
    uint32_t  isCommitted : 1;
    char      name[32];
} ApexVirtualQueryInfo;

typedef struct ApexVec2 {
    float x;
    float y;
} ApexVec2;

typedef struct ApexVec3 {
    float x;
    float y;
    float z;
} ApexVec3;

typedef struct ApexQAngle {
    float pitch;
    float yaw;
    float roll;
} ApexQAngle;

typedef struct ApexMatrix3x4 {
    float m[3][4];
} ApexMatrix3x4;

typedef struct ApexEntitySlot {
    uint64_t  pad0;        // 0x00
    uintptr_t entityPtr;   // 0x08
    uint32_t  serial;      // 0x10
    uint32_t  flags;       // 0x14
    uint64_t  pad18;       // 0x18
} ApexEntitySlot;          // size = 0x20

// ---------------------------------------------------------------------------
// Verified RVAs (R5ps4_r5-310_J40_CL11775409_FSv31_0_2026_11_18_15_07)
// All values relative to eboot_base (procInfo.base_address).
// ---------------------------------------------------------------------------

// Core Player / Entity / Camera / Glow globals
#define APX_RVA_LOCAL_HANDLE            0x0571CC78ULL
#define APX_RVA_LOCAL_HANDLE_ALT        0x0571CAB8ULL // alternate handle slot used by some modes
#define APX_RVA_LOCAL_HANDLE_SPEC       0x0571CC7CULL
#define APX_RVA_LOCAL_HANDLE_MAG_BIAS   0x003FFEA0ULL // mag 0x5b1cab8 delta if non-ASLR layout
#define APX_RVA_ENTITY_LIST             0x057845C0ULL
#define APX_RVA_ENTITY_LIST_NW          0x057845C8ULL
#define APX_RVA_ENTITY_LIST_MAG         0x05B845C0ULL
#define APX_RVA_VIEW_RENDER             0x05B07120ULL
#define APX_RVA_VIEW_RENDER_MAG         0x05F07120ULL
#define APX_RVA_VIEW_MATRIX_PTR         0x062FC990ULL // double-buffered active 4x4 ViewProj ptr (0x62FC8D0 / 0x62FC910)
#define APX_RVA_PLAYER_NAMES            0x05CB7628ULL
#define APX_RVA_PLAYER_NAMES_MAG        0x060B7628ULL
#define APX_RVA_HIGHLIGHT_ARRAY         0x067CAE28ULL
#define APX_RVA_HIGHLIGHT_SETTINGS      0x067D5B30ULL
#define APX_RVA_HIGHLIGHT_VTABLE_PTR    0x01EA8388ULL
#define APX_RVA_HIGHLIGHT_CTX_CHECK     0x0203C928ULL
#define APX_RVA_ENGINE_TRACE            0x05784378ULL // IEngineTrace* singleton (verified MAG 0x5b84378 - 0x400000 & SPEC)
#define APX_RVA_ENGINE_TRACE_VT         0x01E08D40ULL // IEngineTrace expected vtable (verified SPEC 0x5e0df)
#define APX_RVA_ENGINE_TRACERAY         0x002495C0ULL // IEngineTrace::TraceRay vtable[3] (+0x18) (verified MAG & SPEC)
#define APX_RVA_TRACE_FILTER_VT         0x01F4D370ULL // CTraceFilterSimple vtable (verified MAG 0x234d370 - 0x400000 & SPEC)
#define APX_RVA_TRACE_FILTER_SLOT2      0x00DE8B60ULL // CTraceFilterSimple::ShouldHitEntity check (verified SPEC 0x5e129)
#define APX_RVA_TRACE_FILTER_SLOT4      0x00026A80ULL // CTraceFilterSimple::GetTraceType check (verified SPEC 0x5e154)
#define APX_RVA_HIGHLIGHT_GLOBAL_FLAG   0x020208C8ULL
#define APX_RVA_GLOW_APPLY_FN_A         0x00E57A60ULL
#define APX_RVA_GLOW_APPLY_FN_B         0x017A2FD0ULL
#define APX_RVA_GLOW_APPLY_FN_C         0x017A2FB0ULL

// ConVar / Camera / ThirdPerson / Scene
#define APX_RVA_CONVAR_FLOAT_FN         0x0068B860ULL
#define APX_RVA_CONVAR_INT_FN           0x0068B970ULL
#define APX_RVA_CONVAR_LIST             0x01EB3B40ULL
#define APX_RVA_CVAR_CAM_IDEALDIST      0x05EA5540ULL
#define APX_RVA_CVAR_SHOULDERDIST       0x05EA58A0ULL
#define APX_RVA_CVAR_LOD_SWITCH_SCALE   0x0533C058ULL
#define APX_RVA_CVAR_R_LOD              0x06007518ULL
#define APX_RVA_CVAR_CL_SHOWFPS         0x06050B78ULL
#define APX_RVA_THIRDPERSON_CHECK_FN    0x00B20250ULL
#define APX_RVA_THIRDPERSON_HOOK_FN     0x00B20380ULL
#define APX_RVA_THIRDPERSON_SLOT_PTR    0x01F279E8ULL
#define APX_RVA_CINPUT_SINGLETON        0x05EB3130ULL
#define APX_RVA_CINPUT_VTABLE           0x01F278B8ULL
#define APX_RVA_CINPUT_COMMANDS         0x05EB3240ULL // CInput::m_pCommands ring (150 * 0x240)
#define APX_RVA_CINPUT_CREATEMOVE_SLOT  0x01F278E0ULL // CInput vtable +0x28
#define APX_RVA_CINPUT_CREATEMOVE_FN    0x00B19100ULL
#define APX_RVA_CINPUT_WRITECMD_SLOT    0x01F278F0ULL // CInput vtable +0x38
#define APX_RVA_CINPUT_WRITECMD_FN      0x00B1BB20ULL
#define APX_RVA_VIEW_SPOOF_SINGLETON    0x06051CD0ULL
#define APX_RVA_VIEW_SPOOF_VTABLE       0x01F40DA0ULL
#define APX_RVA_VIEW_SPOOF_SLOT         0x01F40DE0ULL // +0x40
#define APX_RVA_VIEW_SPOOF_FN           0x00BCB550ULL
#define APX_RVA_VIEW_SPOOF_RET_A        0x00AF5CC8ULL
#define APX_RVA_VIEW_SPOOF_RET_B        0x009F1C82ULL
#define APX_RVA_VIEW_SPOOF_ARG_OBJ      0x061E26E0ULL
#define APX_RVA_VIEW_SPOOF_ARG_OUT      0x061E26ECULL
#define APX_USERCMD_SIZE                0x240u
#define APX_USERCMD_RING_COUNT          150u
#define APX_USERCMD_OFF_NUMBER          0x000u
#define APX_USERCMD_OFF_VIEWANGLES      0x00Cu
#define APX_USERCMD_OFF_FORWARDMOVE     0x020u
#define APX_USERCMD_OFF_SIDEMOVE        0x024u
#define APX_USERCMD_OFF_BUTTONS         0x034u
#define APX_USERCMD_OFF_HASH            0x12Cu

// Interact / Armor Swap / Loot / Heirloom / Engine
#define APX_RVA_INTERACT_TARGET_ENT     0x05EB3318ULL
#define APX_RVA_INTERACT_STATE_FLAGS    0x05EB331CULL
#define APX_RVA_INTERACT_CTX_A          0x05EA6520ULL
#define APX_RVA_INTERACT_CTX_B          0x05EA6528ULL
#define APX_RVA_LOCAL_ARMOR_LOOKUP      0x01F5C310ULL
#define APX_RVA_LOOT_TABLE_A            0x0808E180ULL
#define APX_RVA_LOOT_TABLE_B            0x07C84A00ULL
#define APX_RVA_ITEM_DATA_FN            0x00DB7AE0ULL
#define APX_RVA_SET_MODEL_FN            0x00CD9B30ULL
#define APX_RVA_PLAY_SEQUENCE_FN        0x00CDAF50ULL
#define APX_RVA_MODEL_BASE_CTX          0x027DA520ULL
#define APX_RVA_MAG_LOOKUP_BONE_FN      0x0094A460ULL
#define APX_RVA_GET_LOCAL_EYEPOS_FN     0x00E84E40ULL
#define APX_RVA_NW_GLOBAL_VARS          0x06384DD8ULL
#define APX_RVA_NW_CURTIME_PTR          0x06385AC8ULL
#define APX_RVA_NW_RAYTRACE_FN          0x00E6C2D0ULL

// Source EngineVGui::Paint, IPanel::PaintTraverse & CMatSystemSurface (verified CUSA12552 r5-310 J40)
#define APX_RVA_IPANEL_SINGLETON        0x0205A0D0ULL
#define APX_RVA_IPANEL_VTABLE           0x01FB5A10ULL
#define APX_RVA_IPANEL_PAINTTRAVERSE_SL 0x01FB5C20ULL
#define APX_RVA_IPANEL_PAINTTRAVERSE_EX 0x012D8850ULL
#define APX_RVA_PAINTTRAVERSE_RET_A     0x012EEE8BULL
#define APX_RVA_PAINTTRAVERSE_RET_B     0x012EEF0BULL
#define APX_RVA_PUSH_RET_A              0x00403D9EULL
#define APX_RVA_PUSH_RET_B              0x00404030ULL
#define APX_RVA_VGUI_PAINT_SLOT         0x01FB6BA0ULL
#define APX_RVA_VGUI_PAINT_EXPECTED     0x012EEFE0ULL
#define APX_RVA_VGUI_PAINT2_SLOT        0x01FB6B98ULL
#define APX_RVA_VGUI_PAINT2_EXPECTED    0x012EED80ULL
#define APX_RVA_VGUI_PAINT_RET_ADDR     0x00403F35ULL
#define APX_RVA_VGUI_CVAR_CHECK_PTR     0x06050E68ULL
#define APX_RVA_VGUI_SURFACE_PTR        0x04D8D578ULL
#define APX_RVA_VGUI_SCREEN_W           0x0611E218ULL
#define APX_RVA_VGUI_SCREEN_H           0x0611E21CULL
#define APX_RVA_SURF_PUSH_MAKE_CURRENT  0x01FB6790ULL
#define APX_RVA_SURF_POP_MAKE_CURRENT   0x01FB6798ULL
#define APX_RVA_SURF_DRAW_SET_COLOR     0x01FB67A0ULL
#define APX_RVA_SURF_DRAW_FILLED_RECT   0x01FB67B8ULL
#define APX_RVA_SURF_DRAW_OUTLINED      0x01FB67D0ULL
#define APX_RVA_SURF_DRAW_LINE          0x01FB67D8ULL
#define APX_RVA_SURF_DRAW_TEXT_STYLED   0x01FB6848ULL
#define APX_RVA_SURF_DRAW_FLUSH_TEXT    0x01FB6860ULL
#define APX_RVA_SURF_DRAW_SET_TEX_RGBA  0x01FB6888ULL
#define APX_RVA_SURF_DRAW_SET_TEX       0x01FB6890ULL
#define APX_RVA_SURF_DRAW_TEX_RECT      0x01FB68A0ULL
#define APX_RVA_SURF_CREATE_TEXTURE_ID  0x01FB68D8ULL
#define APX_RVA_SURF_GET_SCREEN_SIZE    0x01FB6AE0ULL
#define APX_RVA_SURF_GET_DEFAULT_FONT   0x01FB6C40ULL
#define APX_RVA_SURF_DRAW_COLORED_TXT   0x01FB6D58ULL
#define APX_RVA_SURF_SINGLETON          0x092FEB30ULL
#define APX_RVA_SURF_CURRENT_PANEL      0x092FEBD0ULL
#define APX_RVA_SURF_IN_PAINT           0x0930EE1CULL
#define APX_RVA_SURF_PANEL_STACK        0x0930EC50ULL
#define APX_RVA_SURF_PANEL_COUNT        0x0930ECD0ULL
#define APX_RVA_SURF_ZPOS               0x0930ED80ULL
#define APX_RVA_SURF_CLIP_ENABLE        0x092FE440ULL
#define APX_RVA_SURF_CLIP_RECT          0x092FE444ULL
#define APX_RVA_UI_CTX_PTR              0x0302A678ULL
#define APX_RVA_UI_CTX_VTABLE           0x01EA5DE8ULL
#define APX_RVA_UI_INGAME_FLAG          0x0302A6E8ULL

// Entity Field Offsets
#define APX_ENT_INDEX                   0x0038u
#define APX_ENT_ORIGIN                  0x017Cu
#define APX_ENT_SHIELD                  0x0190u
#define APX_ENT_MAX_SHIELD              0x0194u
#define APX_ENT_HEALTH                  0x032Cu
#define APX_ENT_TEAM                    0x033Cu
#define APX_ENT_EYE_ANGLES              0x0390u
#define APX_ENT_TRAVERSAL_STATE         0x03B2u
#define APX_ENT_MAX_HEALTH              0x0478u
#define APX_ENT_SIGNIFIER_NAME          0x0480u
#define APX_ENT_LIFE_STATE              0x0690u
#define APX_ENT_BACKREF                 0x0DE0u
#define APX_ENT_BONE_ARRAY              0x0DF8u
#define APX_ENT_STUDIO_HDR              0x0FE0u
#define APX_ENT_SCRIPT_INT              0x15E4u
#define APX_ENT_ACTIVE_WEAPON           0x19C0u
#define APX_ENT_AIMPUNCH                0x25F0u
#define APX_ENT_VIEW_ANGLES             0x2600u
#define APX_ENT_BLEEDOUT_STATE          0x27E0u
#define APX_ENT_MANTLE_STATE_A          0x2BF4u
#define APX_ENT_MANTLE_STATE_B          0x2BF8u
#define APX_ENT_MANTLE_TIMER            0x2C58u
#define APX_ENT_VIEWMODEL_HANDLE        0x2E54u
#define APX_ENT_OBSERVER_MODE           0x367Cu
#define APX_ENT_OBSERVER_TARGET         0x3688u
#define APX_ENT_THIRDPERSON_FLAG        0x38CCu

// Weapon Field Offsets
#define APX_WPN_SKIN_INDEX              0x0E80u
#define APX_WPN_NAME_PTR                0x18C0u
#define APX_WPN_PROJECTILE_SPEED        0x215Cu
#define APX_WPN_AMMO_OR_DATA            0x26C4u
#define APX_WPN_HOLSTER_OR_RELOAD       0x28B2u
#define APX_WPN_CMD_CHECK               0x2AD8u

// ViewRender Matrix Ptr Offset inside ViewRender object (vtable[+0x80] fallback)
#define APX_VIEWRENDER_MATRIX_VTABLE_OFF 0x80u

// Safe memory & runtime Orbis API helpers (dynamic dlsym so no extra DT_NEEDED)
int  apex_resolve_runtime_apis(void);
bool apex_safe_read(const void* src, void* dst, size_t size);
bool apex_safe_write_rw(void* dst, const void* src, size_t size);
bool apex_is_valid_ptr(const void* p);

static inline bool apex_is_finite_f32(float v) {
    uint32_t bits = 0;
    memcpy(&bits, &v, sizeof(bits));
    return (bits & 0x7F800000u) != 0x7F800000u;
}

static inline float apex_clamp_f32(float v, float lo, float hi) {
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

static inline float apex_norm_angle(float ang) {
    while (ang > 180.0f)  ang -= 360.0f;
    while (ang < -180.0f) ang += 360.0f;
    return ang;
}

#ifdef __cplusplus
}
#endif

#endif // APEX_OFFSETS_H
