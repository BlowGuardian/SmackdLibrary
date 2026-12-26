// fn_chests - GoldHEN plugin for Fortnite CUSA07022 / CUSA07669 (own EZFN server, offline use).
// Calls FortCheatManager functions through UObject::ProcessEvent, on the game thread (Detour on ProcessEvent).
// Triggers: pad combos (L1 + D-pad) and text commands on TCP 9099 (fn_cmd.bat). Log: /data/GoldHEN/fn_chests_log.txt
// Build: OpenOrbis toolchain + GoldHEN Plugins SDK, same flow as the BO2 plugins (BUILD_FN_CHESTS.bat).
// Never run on a console by the author of this file; see README "What can still go wrong".
#include <stdio.h>
#include <string.h>
#include <stdarg.h>
#include <orbis/libkernel.h>
#include <orbis/Net.h>
#include <orbis/UserService.h>
#include <orbis/_types/pad.h>
#include "plugin_common.h"
#include "fn_bridge.h"

attr_public const char *g_pluginName = "fn_chests";
attr_public const char *g_pluginDesc = "Fortnite FortCheatManager caller (private server)";
attr_public const char *g_pluginAuth = "B33";
#define BUILD_VER "v161"
#define BUILD_TAG "BUILD-V161 (CUSA07022 v05.31 #GetSmackd DearImGui + Follow-Rig + BulletTP)"
#define BOOT_PATH "/data/GoldHEN/fn_chests_boot.txt"     // one letter per stage of plugin_load
attr_public uint32_t g_pluginVersion = 0x00001B10;

// ---- config ---------------------------------------------------------------------------------------------
#define LOG_PATH        "/data/GoldHEN/fn_chests_log.txt"
// Runtime copies: a console that never ran this plugin may not have /data/GoldHEN writable (or at all),
// so bootstrap_fs() picks the first writable location at load time and everything else follows it.
static char g_log_path[96]      = "/data/GoldHEN/fn_chests_log.txt";
static char g_crash_path[96]    = "/data/GoldHEN/fn_chests_crash.txt";
static char g_cfg_path[96]      = "/data/GoldHEN/fn_chests_cfg.txt";
static char g_settings_path[96] = "/data/GoldHEN/fn_chests_settings.cfg";
static char g_fs_base[96]       = "/data/GoldHEN";        // the GoldHEN folder this console actually uses
static void settings_load(int startup);
static int settings_save(void);
static void settings_reset_defaults(void);
#define CMD_PORT        9099
#define START_DELAY_US  (30u * 1000000u)      // wait before patching the game code (engine init)
#define QUEUE_SIZE      16
#define PAD_POLL_MS     16

// ---- phase breadcrumbs ---------------------------------------------------------------------------
// The pad reader runs on its own thread and prints a line every ~second. It also prints the phase the
// GAME thread is in, so if the title dies the last line of the log says whether it died inside our HUD
// hook, our tick, a game stub call, ... instead of leaving us with a silent log.
#define PH_IDLE 0
#define PH_PE 1
#define PH_TICK 2
#define PH_MATCH 3
#define PH_WORLD 4
#define PH_ESP 5
#define PH_TOUR 6
#define PH_UI 7
#define PH_HUD 8
#define PH_DRAW 9
#define PH_STUB 10
static const char *const PH_NAMES[] = { "idle", "pe", "tick", "match", "world", "esp", "tour", "ui", "hud", "draw", "stub" };
// ---- remote bisect flags: /data/GoldHEN/fn_chests_cfg.txt ------------------------------------------
// One flag per line (or comma separated), read once at plugin start. Lets individual parts be switched
// off without a rebuild while a crash is being hunted:
//   off      - install nothing at all (the plugin is completely inert, like not loaded)
//   nocvars  - never touch console cvars (no Graphics presets)
//   nohud    - never patch the AHUD PostRender vtable (no menu / ESP / watermark)
//   nopad    - never patch the libScePad stubs (no R1+Square menu, no tapout)
//   nogvp    - never redirect the GetPlayerViewPoint vtable slot (no native silent aim)
#define CFG_PATH "/data/GoldHEN/fn_chests_cfg.txt"
static void logf_(const char *fmt, ...);
static void crash_snapshot(const char *tag, int also_log);
static void aim_resolve_fire(void);
static int find_methods_on(uint64_t cls, const char *const *names, uint64_t *out, int n);
static int cfg_off = 0, cfg_nocvars = 0, cfg_nohud = 0, cfg_nopad = 0, cfg_nogvp = 0;
static int g_supported_title = 0;               // CUSA07022 / CUSA07669: the two Fortnite regions
static void cfg_load(void) {
    char buf[512];
    int fd = sceKernelOpen(g_cfg_path, 0x0000, 0);
    if (fd < 0) return;
    int n = sceKernelRead(fd, buf, sizeof buf - 1);
    sceKernelClose(fd);
    if (n <= 0) return;
    buf[n] = 0;
    for (char *t = buf; *t; ) {
        while (*t == ' ' || *t == '\n' || *t == '\r' || *t == ',' || *t == '\t') t++;
        if (*t == '#') { while (*t && *t != '\n') t++; continue; }   // comment line in the generated config
        char *e = t;
        while (*e && *e != ' ' && *e != '\n' && *e != '\r' && *e != ',' && *e != '\t') e++;
        int len = (int)(e - t);
        if (len == 3 && !strncmp(t, "off", 3)) cfg_off = 1;
        else if (len == 7 && !strncmp(t, "nocvars", 7)) cfg_nocvars = 1;
        else if (len == 5 && !strncmp(t, "nohud", 5)) cfg_nohud = 1;
        else if (len == 5 && !strncmp(t, "nopad", 5)) cfg_nopad = 1;
        else if (len == 5 && !strncmp(t, "nogvp", 5)) cfg_nogvp = 1;
        t = e;
    }
    logf_("cfg: off=%d nocvars=%d nohud=%d nopad=%d nogvp=%d", cfg_off, cfg_nocvars, cfg_nohud, cfg_nopad, cfg_nogvp);
}
static volatile int g_phase = PH_IDLE;
static volatile const char *g_subphase = "boot";
static void ph(int i) { g_phase = i; }
static void sub(const char *s) { g_subphase = s; }
// last ProcessEvent calls (function + self) so a stall or crash report can say what the game thread was doing
#define PE_RING 8
static struct { uint64_t fn, self; } g_pe_ring[PE_RING];
static volatile uint32_t g_pe_ri = 0, g_pe_ctr = 1;
static volatile uint64_t g_gt = 0;

// build-specific addresses (CUSA07022 v05.31 / ++Fortnite+Release-44.10-CL-61568780)
#define A_PROCESSEVENT      0x00f925a0ULL   // UObject::ProcessEvent (vtable slot 71), verified in v05.31 dump
#define A_GENGINE_A         0x15cc5de8ULL   // GEngine global candidates (verified in v05.31 dump)
#define A_GENGINE_B         0x15cf7ed0ULL
#define A_CLS_FORTENGINE    0x12f3fb00ULL   // UClass objects (static module data)
#define A_CLS_GAMEINSTANCE  0x12f542e0ULL   // FortGameInstance
#define A_CLS_CHEATMANAGER  0x137de018ULL   // FortCheatManager
#define ENGINE_SCAN_SIZE    0x4000          // GameInstance pointer lives inside GameEngine (+0x10f8)
#define OBJ_CLASS           0x10            // UObject::ClassPrivate
#define GI_LOCALPLAYERS     0x38            // GameInstance.LocalPlayers (TArray: data, num)
#define LP_CONTROLLER       0x30            // LocalPlayer.PlayerController
#define A_GOBJECTS          0x15c66640ULL   // chunked FUObjectItem array: +0 chunk table, 24-byte items, 65536 per chunk
#define A_CLS_CONTAINER     0x12b7c260ULL   // BuildingContainer
#define A_CLS_INTERACTION   0x12c67568ULL   // FortControllerComponent_Interaction (owns ServerAttemptInteract)
#define A_FN_GETPAWN        0x118e81f0ULL   // Controller.K2_GetPawn
#define A_FN_GETLOC         0x117af4f0ULL   // Actor.K2_GetActorLocation
#define A_GETPLAYERVIEWPOINT 0x118e78c0ULL  // AController::GetPlayerViewPoint
#define A_HITNOTIFY         0ULL            // BlueprintEvent on v05.31 (use ClientAddDamageNumber via ProcessEvent)
#define A_FN_GETROT         0x117af640ULL   // Actor.K2_GetActorRotation
#define A_FN_TELEPORT       0x117b1328ULL   // Actor.K2_TeleportTo(DestLocation, DestRotation) -> bool
#define A_FN_SERVERCHEAT    0x13802a50ULL   // FortPlayerController.ServerCheat(FString Msg)
#define A_FN_GETVEHICLE     0x13777a18ULL   // FortPlayerPawn.GetVehicleActor() -> AActor*
#define A_FN_INTERACT       0x12c641b8ULL   // FortControllerComponent_Interaction.ServerAttemptInteract
#define VEH_WATER_LEVEL     0x0eb4ULL       // AFortAthenaVehicle.WaterLevel (float, world Z of the surface)
#define VEH_WATER_OVERLAP   0x0eb8ULL       // AFortAthenaVehicle.WaterOverlapCount (int32, 0 = hull is dry)
#define OBJ_OUTER           0x20
#define MAX_CONT            4096
#define STEP_MS             250
#define TP_WAIT_MS          700
#define INT_WAIT_MS         2500            // 2.5 s per chest: stay on the container while the server runs the search
#define AURA_RADIUS         320.0           // game units (~3 m)
#define AURA_SCAN_MS        10000
#define AURA_TICK_MS        300
#define TOUR_STEP_MS        200             // dwell at a chest before the next leg (continuous flight); 'speed <ms>'
#define TOUR_ARRIVE_MS      700             // max time to get the pawn onto the target
#define TOUR_PIN_MS         25              // re-send the teleport this often until it holds
#define TOUR_NEAR           150.0           // close enough to interact
#define TOUR_RANGE          600.0           // max distance from tour point to accept a re-found chest
#define TP_LIFT             120.0           // teleport this far above the container
#define FLY_STEP_MS         16              // fly: one movement step this often (~60 Hz, smooth)
#define FLY_STEP_UU         3000.0          // fly: safety cap per step
#define FLY_SPEED_UU        5500.0          // fly: constant speed, units/second (no easing, dead straight)
#define FLY_NEAR            120.0           // fly: close enough to stop (no snap teleport at all)
#define FLY_SETTLE_MS       200             // after the flight: let the interact land, then keep flying
#define ACTOR_ROOT          0x1b0           // AActor.RootComponent
#define SCENE_REL_LOC       0x138           // USceneComponent.RelativeLocation (FVector, 3 doubles)
#define PC_CHEATMANAGER     0x3d0           // PlayerController.CheatManager (CheatClass at +0x3d8)

typedef struct { const char *name; uint64_t addr; int on_controller; uint32_t pad_combo; int sp; } Fn;   // sp != 0: handled by the plugin itself (no cheat call)
// UFunction objects for CUSA07022 v05.31.
static const Fn FNS[] = {
    { "enablecheats", 0x11ab3108ULL, 1, 0 },                                    // PlayerController.EnableCheats
    { "tpchest",      0, 0, ORBIS_PAD_BUTTON_L1 | ORBIS_PAD_BUTTON_UP, 1 },   // own impl: teleport to nearest not-yet-visited container
    { "chests",       0, 0, 0, 2 },  // own impl: visit + interact with every container
    { "probe",        0, 0, 0, 3 },
    { "stop",         0, 0, 0, 4 },
    { "reset",        0, 0, 0, 5 },
    { "trace",        0, 0, 0, 6 },
    { "chest1",       0, 0, 0, 7 },
    { "near",         0, 0, 0, 8 },     // interact with the nearest chest without teleporting
    { "sc",           0, 0, 0, 9 },
    { "radius",       0, 0, 0, 11 },
    { "tour",         0, 0, ORBIS_PAD_BUTTON_L1 | ORBIS_PAD_BUTTON_R3, 12 },
    { "speed",        0, 0, 0, 13 },
    { "menu",         0, 0, ORBIS_PAD_BUTTON_R1 | ORBIS_PAD_BUTTON_SQUARE, 14 }, // R1+Square: open/close the menu
    { "aura",         0, 0, ORBIS_PAD_BUTTON_L1 | ORBIS_PAD_BUTTON_R1, 10 },   // toggle: auto-open every chest within AURA_RADIUS while you walk
    { "god",          0x137db040ULL, 0, 0 },  // ToggleUnlimitedHealth
    { "ammo",         0x137d9600ULL, 0, 0 },  // ToggleInfiniteAmmo
    { "stamina",      0x137d98a0ULL, 0, 0 },  // ToggleInfiniteStamina
    { "freecam",      0x137d8fe0ULL, 0, 0 },  // ToggleFreeCamera
    { "buildmats",    0x137daf60ULL, 0, 0 },  // ToggleUnlimitedBuildMaterials
    { "nocooldown",   0x137da240ULL, 0, 0 },  // ToggleNoCoolDown
    { "durability",   0x137d97c0ULL, 0, 0 },  // ToggleInfiniteDurability
    { "consumables",  0x137d96e0ULL, 0, 0 },  // ToggleInfiniteConsumables
    { "gofast",       0x137b6bd8ULL, 0, 0 },  // GoFast
    { "clearfog",     0x137a7f68ULL, 0, 0 },  // ClearMapFog
    { "cannon",       0, 0, 0, 15 },                                            // toggle: only teleport while seated in a cannon
    { "perf",         0, 0, 0, 16 },                                            // toggle the graphics/perf preset (console-unlocker style cvars)
    { "esp",          0, 0, 0, 17 },                                            // toggle the cannon ESP (boxes + distance)
    { "pesp",         0, 0, 0, 19 },                                            // toggle the player ESP (name + BOT/PLAYER)
    { "vesp",         0, 0, 0, 20 },                                            // toggle the vehicle ESP (box + tower)
    { "instant",      0, 0, 0, 21 },                                            // toggle INSTANT teleport mode (no flight)
    { "hpbar",        0, 0, 0, 22 },                                            // toggle player health/shield bars
    { "skel",         0, 0, 0, 23 },                                            // toggle the player skeleton
    { "chestesp",     0, 0, 0, 24 },                                            // toggle chest ESP
    { "snap",         0, 0, 0, 25 },                                            // toggle snaplines
    { "aim",          0, 0, 0, 26 },                                            // toggle the L2 aimbot
    { "aimpart",      0, 0, 0, 27 },                                            // cycle the aimbot body part
    { "aimfov",       0, 0, 0, 28 },                                            // cycle the aimbot FOV
    { "aimsmooth",    0, 0, 0, 32 },                                            // cycle the aimbot smoothing
    { "fov",          0, 0, 0, 33 },                                            // cycle the camera FOV
    { "gotocannon",   0, 0, 0, 18 },                                            // fly to the nearest cannon (no gravity, no snap)
    { "kickguard",     0, 0, 0, 34 },                                            // toggle the anti cannon kick (auto re-seat)
    { "waterguard",    0, 0, 0, 35 },                                            // toggle the water guard (hold the cannon above water)
    { "seatlock",      0, 0, 0, 36 },                                            // toggle the seat lock (block every ejection call)
    { "tower",         0, 0, 0, 37 },                                            // own impl: hold the cannon above every player (fly or instant)
    { "towerheight",   0, 0, 0, 38 },                                            // tower: how far above the player the cannon sits
    { "ghost",         0, 0, 0, 39 },                                            // hide the ridden cannon (OFF by default)
    { "silent",        0, 0, 0, 40 },                                            // toggle silent aim (vtable GetPlayerViewPoint + shot UFunctions)
    { "silentpart",    0, 0, 0, 41 },                                            // cycle silent aim bone
    { "silentfov",     0, 0, 0, 42 },                                            // cycle silent aim FOV
    { "silentmode",    0, 0, 0, 43 },                                            // toggle silent trigger mode (ON FIRE / ALWAYS)
    { "fly",           0x11837790ULL, 0, 0 },                                    // CheatManager.Fly
    { "ghostmove",     0x11837b08ULL, 0, 0 },                                    // CheatManager.Ghost
    { "walk",          0x118397b8ULL, 0, 0 },                                    // CheatManager.walk
    { "fullkit",       0x137b3da0ULL, 0, 0 },                                    // FortCheatManager.GiveAthenaFullKit
    { "goodweapons",   0x137b5050ULL, 0, 0 },                                    // FortCheatManager.GiveGoodWeapons
    { "givemats",      0, 0, 0, 44 },                                            // FortCheatManager.GiveResources(999)
    { "tpzone",        0x137d6498ULL, 0, 0 },                                    // FortCheatManager.TeleportToSafeZone
    { "respawn",       0x137c1ca0ULL, 0, 0 },                                    // FortCheatManager.RespawnPlayer
    { "bighead",       0x137d82c0ULL, 0, 0 },                                    // FortCheatManager.ToggleBigHead
    { "revive",        0x137b1bf8ULL, 0, 0 },                                    // FortCheatManager.ForceReviveFromDBNO
    { "ammosp",        0, 0, 0, 45 },                                            // toggle Ammo Box ESP
    { "dropesp",       0, 0, 0, 46 },                                            // toggle Supply Drop / Llama ESP
    { "lootesp",       0, 0, 0, 47 },                                            // toggle Loot Pickup ESP
    { "fpsboost",      0, 0, 0, 48 },                                            // apply safe PS4 FPS boost cvars
    { "skinapply",     0, 0, 0, 49 },                                            // refresh / apply selected match skin
    { "skinreset",     0, 0, 0, 50 },                                            // restore original player skin
    { "fpsunlock",     0, 0, 0, 51 },                                            // unlock FPS (GameUserSettings + Engine + cvars)
    { "thankbus",      0, 0, 0, 52 },                                            // ServerThankBusDriver
    { "tpmarker",      0, 0, 0, 53 },                                            // Teleport/Warp to active map marker
    { "trophies",      0, 0, 0, 54 },                                            // ShowPlatformSpecificAchievementsScreen
    { "destroytgt",    0, 0, 0, 55 },                                            // K2_DestroyActor on aimed world object
    { "hidetgt",       0, 0, 0, 56 },                                            // SetActorHiddenInGame on aimed world object
    { "conexec",       0, 0, 0, 57 },                                            // Execute selected console command
    { "gfxcustom",     0, 0, 0, 58 },                                            // Apply custom resolution + view scale
    { "tour5",         0, 0, 0, 59 },                                            // Quick 5-chest tour
    { "scannow",       0, 0, 0, 60 },                                            // Rescan level actors now
};
#define NFNS (sizeof FNS / sizeof FNS[0])

// ---- plumbing -------------------------------------------------------------------------------------------
static void logf_(const char *fmt, ...) {
    char buf[512];
    va_list ap; va_start(ap, fmt); int n = vsnprintf(buf, sizeof buf - 1, fmt, ap); va_end(ap);
    if (n < 0) return;
    if (n > (int)sizeof buf - 2) n = sizeof buf - 2;
    buf[n++] = '\n';
    int fd = sceKernelOpen(g_log_path, 0x0001 | 0x0200 | 0x0008, 0666);   // WRONLY | CREAT | APPEND
    if (fd < 0) return;
    sceKernelWrite(fd, buf, n);
    sceKernelClose(fd);
}
static uint64_t now_ms(void) { return sceKernelGetProcessTime() / 1000; }

// ---- first-run filesystem bootstrap ---------------------------------------------------------------------
// A .sprx copied onto a console that never ran this plugin must not need anything prepared by hand, so on
// load it creates the directories it writes into, picks the first writable log location (with a fallback if
// /data is read-only), rotates a log that grew too large, and writes a documented default config file once.
// Everything here is best-effort: a failure only costs a log line, never the plugin.
static const char CFG_DEFAULT[] =
    "# fn_chests plugin options - one flag per line. '#' starts a comment; an empty file means all defaults.\n"
    "#   off      - install nothing at all (the plugin is completely inert, like not loaded)\n"
    "#   nocvars  - never touch console cvars (no Graphics presets)\n"
    "#   nohud    - never patch the AHUD PostRender vtable (no menu / ESP / watermark)\n"
    "#   nopad    - never patch the libScePad stubs (no R1+Square menu, no tapout)\n"
    "#   nogvp    - never redirect the GetPlayerViewPoint vtable slot (no native silent aim)\n"
    "# Delete this file to have it recreated on the next boot.\n";
static int readable(uint64_t p, uint64_t n);        // defined with the object walk, used to check argv
static int fs_try(const char *p, int trunc) {
    int fd = sceKernelOpen(p, 0x0001 | 0x0200 | (trunc ? 0x0400 : 0x0008), 0666);   // WRONLY|CREAT|(TRUNC|APPEND)
    if (fd < 0) return 0;
    sceKernelClose(fd);
    return 1;
}
// on the console /data/GoldHEN and /data/goldhen are distinct paths: keep both, so a plugins.ini written for
// either of them keeps working after this build is dropped in
static void fs_mkdirs(void) {
    sceKernelMkdir("/data", 0777);
    sceKernelMkdir("/data/GoldHEN", 0777);
    sceKernelMkdir("/data/GoldHEN/plugins", 0777);
    sceKernelMkdir("/data/goldhen", 0777);
    sceKernelMkdir("/data/goldhen/plugins", 0777);
    sceKernelMkdir("/user", 0777);
    sceKernelMkdir("/user/data", 0777);
    sceKernelMkdir("/user/data/GoldHEN", 0777);
    sceKernelMkdir("/user/data/GoldHEN/plugins", 0777);
}
// One line per stage of plugin_load. The GoldHEN loader gives the plugin no console of its own, so if the
// game dies before the first log line this file is the only trace of how far the plugin got.
static void boot_mark(char stage) {
    int fd = sceKernelOpen(BOOT_PATH, 0x0001 | 0x0200 | 0x0008, 0666);           // WRONLY|CREAT|APPEND
    if (fd < 0) fd = sceKernelOpen("/data/goldhen/fn_chests_boot.txt", 0x0001 | 0x0200 | 0x0008, 0666);
    if (fd < 0) return;
    char b[2]; b[0] = stage; b[1] = '\n';
    sceKernelWrite(fd, b, 2);
    sceKernelClose(fd);
}
// Last stage letter written by a PREVIOUS start (0 if the file is missing or empty). 'F' means that start
// reached the end of plugin_load; anything else means it died while loading.
static int boot_last_stage(char *out) {
    int fd = sceKernelOpen(BOOT_PATH, 0x0000, 0);
    if (fd < 0) return 0;                                  // first start with this build
    char buf[256];
    int64_t end = sceKernelLseek(fd, 0, 2);
    if (end <= 0) { sceKernelClose(fd); return 0; }
    int64_t from = end > (int64_t)sizeof buf ? end - (int64_t)sizeof buf : 0;
    sceKernelLseek(fd, from, 0);
    int r = (int)sceKernelRead(fd, buf, sizeof buf);
    sceKernelClose(fd);
    if (r <= 0) return 0;
    int i = r - 1;
    while (i >= 0 && (buf[i] == '\n' || buf[i] == '\r')) i--;   // last non-empty line
    if (i < 0) return 0;
    *out = buf[i];                                              // lines are one letter: "A\n"
    return 1;
}
// v126: the crash-loop marker belongs to one build. A marker left by an older sprx (or a copy dropped over
// an existing one) must not make the new build inert on its first start.
static int boot_same_build(void) {
    int fd = sceKernelOpen(BOOT_PATH, 0x0000, 0);
    if (fd < 0) fd = sceKernelOpen("/data/goldhen/fn_chests_boot.txt", 0x0000, 0);
    if (fd < 0) return 0;
    char b[96];
    int r = (int)sceKernelRead(fd, b, sizeof b - 1);
    sceKernelClose(fd);
    if (r <= 0) return 0;
    b[r] = 0;
    int n = 0;
    while (n < r && b[n] != '\n' && b[n] != '\r') n++;
    b[n] = 0;
    return !strcmp(b, BUILD_TAG);
}
static void boot_reset(void) {
    int fd = sceKernelOpen(BOOT_PATH, 0x0001 | 0x0200 | 0x0400, 0666);      // WRONLY|CREAT|TRUNC
    if (fd < 0) fd = sceKernelOpen("/data/goldhen/fn_chests_boot.txt", 0x0001 | 0x0200 | 0x0400, 0666);
    if (fd < 0) return;
    sceKernelWrite(fd, BUILD_TAG "\n", sizeof(BUILD_TAG));   // tag + newline (sizeof includes the NUL)
    sceKernelClose(fd);
}
// "dir" + "name" into dst, no stdio at all: this runs on the GoldHEN loader thread, before anything else
static void path_join(char *dst, int n, const char *dir, const char *name) {
    int d = 0, k = 0;
    while (dir[d] && d < n - 1) { dst[d] = dir[d]; d++; }
    while (name[k] && d + k < n - 1) { dst[d + k] = name[k]; k++; }
    dst[d + k] = 0;
}
static void bootstrap_fs(void) {
    boot_mark('a');
    fs_mkdirs();
    boot_mark('b');
    boot_mark('c');
    const char *dirs[6]; int nd = 0;
    // The old path is the default again: everything this plugin has always written lives in /data/GoldHEN.
    // The lowercase spelling is only used when the uppercase folder is not writable, so a console that spells
    // it /data/goldhen still works - the file is never moved away from the path it has always had.
    // /user/data/GoldHEN is where GoldHEN actually lives on this console (/data/GoldHEN is the same folder,
    // it is just the shorter spelling), so that spelling is tried first and everything else follows.
    dirs[nd++] = "/user/data/GoldHEN";
    dirs[nd++] = "/data/GoldHEN";
    dirs[nd++] = "/user/data/goldhen";
    dirs[nd++] = "/data/goldhen";
    dirs[nd++] = "/data";
    dirs[nd++] = "/dev_hdd0/tmp";
    char cand[128]; int chosen = -1;
    for (int i = 0; i < nd; i++) {
        if (strlen(dirs[i]) > 80) continue;
        path_join(cand, (int)sizeof cand, dirs[i], "/fn_chests_log.txt");
        if (!fs_try(cand, 0)) continue;
        chosen = i;
        path_join(g_log_path, (int)sizeof g_log_path, dirs[i], "/fn_chests_log.txt");
        path_join(g_crash_path, (int)sizeof g_crash_path, dirs[i], "/fn_chests_crash.txt");
        path_join(g_cfg_path, (int)sizeof g_cfg_path, dirs[i], "/fn_chests_cfg.txt");
        path_join(g_settings_path, (int)sizeof g_settings_path, dirs[i], "/fn_chests_settings.cfg");
        path_join(g_fs_base, (int)sizeof g_fs_base, dirs[i], "");
        break;
    }
    boot_mark(chosen < 0 ? 'z' : 'd');      // z = no folder was writable at all
    int fell = (chosen > 3);                // 0..3 = a GoldHEN folder, 4+ = /data, /dev_hdd0/tmp or the plugin's own dir
    int fd = sceKernelOpen(g_log_path, 0x0001 | 0x0200 | 0x0008, 0666);   // rotate a log that grew too big
    if (fd >= 0) {
        int64_t sz = sceKernelLseek(fd, 0, 2);
        sceKernelClose(fd);
        if (sz > (16 << 20)) {
            if (fs_try(g_log_path, 1)) logf_("fs: log rotated (was %ld MB)", (long)(sz >> 20));
        }
    }
    boot_mark('e');
    logf_("fs: base %s", g_fs_base);
    logf_("fs: log %s%s", g_log_path, fell ? " (fallback - neither GoldHEN folder is writable)" : "");
    fd = sceKernelOpen(g_cfg_path, 0x0000, 0);               // documented default config, only when missing
    if (fd >= 0) {
        sceKernelClose(fd);
    } else {
        fd = sceKernelOpen(g_cfg_path, 0x0001 | 0x0200 | 0x0400, 0666);
        if (fd < 0) { logf_("fs: cannot create %s", g_cfg_path); }
        else {
            sceKernelWrite(fd, CFG_DEFAULT, sizeof CFG_DEFAULT - 1);
            sceKernelClose(fd);
            logf_("fs: wrote default config %s", g_cfg_path);
        }
    }
    settings_load(1);
    boot_mark('f');
}

// ---- per-frame cost instrumentation (v80) ---------------------------------------------------------------
// RDTSC on the PS4 Jaguar is good enough to compare menu/ESP cost against the frame budget. Counters are
// raw cycles; ui_stats_log derives MHz from cycles/ms between two reports, so no clock assumption is needed.
static inline uint64_t rcyc(void) { return __builtin_ia32_rdtsc(); }
static volatile uint64_t g_cy_menu, g_cy_menu_max, g_cy_esp, g_cy_esp_max, g_cy_scan, g_cy_scan_max;
static volatile uint32_t g_n_menu, g_n_esp, g_n_scan;
static uint64_t g_stat_cyc0, g_stat_ms0, g_stat_draw0, g_stat_frame0;

static int writable(uint64_t p, uint64_t n) {          // is this range safe to store into?
    void *st = 0, *en = 0; int prot = 0;
    if (sceKernelQueryMemoryProtection((void *)p, &st, &en, &prot) != 0 || (uint64_t)st > p) return 0;
    return (prot & 2) && (uint64_t)en - p >= n;
}
static int readable(uint64_t p, uint64_t n) {
    while (n) {
        void *st = 0, *en = 0; int prot = 0;
        if (sceKernelQueryMemoryProtection((void *)p, &st, &en, &prot) != 0 || (uint64_t)st > p || !(prot & 1)) return 0;
        uint64_t left = (uint64_t)en - p;
        if (!left) return 0;          // a zero-length range would spin this loop forever (game frozen, not crashed)
        if (left >= n) return 1;
        n -= left; p = (uint64_t)en;
    }
    return 1;
}
static uint64_t rd64(uint64_t a) { return readable(a, 8) ? *(volatile uint64_t *)a : 0; }
static uint64_t frd64(uint64_t a);                 // cached-range read, defined with the object walk
static int fast_ok(uint64_t p, uint64_t n);        // cached readable-range check, same place
static int plausible(uint64_t p) { return (p >= 0x400000ULL && p < 0x16000000ULL) || (p >= 0x1000000000ULL && p < 0x4000000000ULL); }
// The Athena island fits well inside these bounds. Anything outside is a misread pointer, not a chest:
// teleporting there is what dropped the player out of the map.
static int in_world(double x, double y, double z) {
    if (!(x == x && y == y && z == z)) return 0;
    if (x == 0 && y == 0 && z == 0) return 0;
    double ax = x < 0 ? -x : x, ay = y < 0 ? -y : y;
    return ax < 400000.0 && ay < 400000.0 && z > -60000.0 && z < 60000.0;
}

static inline int ld(volatile int *v) { return __atomic_load_n(v, __ATOMIC_ACQUIRE); }
static inline void st(volatile int *v, int x) { __atomic_store_n(v, x, __ATOMIC_RELEASE); }

// ---- game objects ---------------------------------------------------------------------------------------
typedef void (*pe_t)(void *self, void *fn, void *params);
static Detour g_det;
static void *g_stub = 0;                 // trampoline into the original ProcessEvent
static volatile int g_hooked = 0, g_busy = 0;
static uint64_t g_pc = 0, g_eng = 0;

static int resolve_engine(void) {
    if (g_eng && rd64(g_eng + OBJ_CLASS)) return 1;
    const uint64_t globals[2] = { A_GENGINE_A, A_GENGINE_B };
    for (int i = 0; i < 2; i++) {
        uint64_t e = rd64(globals[i]);
        if (plausible(e) && rd64(e + OBJ_CLASS) == A_CLS_FORTENGINE) { g_eng = e; return 1; }
    }
    return 0;
}

static int resolve_pc(void) {
    static int rp_n = 0;
    if (rp_n < 3) logf_("resolve_pc: enter %d (eng %lx pc %lx)", ++rp_n, g_eng, g_pc);
    // Always re-walk the chain: the PlayerController is replaced when a match is loaded, and a stale
    // pointer must never reach ProcessEvent (that crashed the title during map travel).
    if (!resolve_engine()) { if (!g_pc) logf_("GEngine not found at %lx / %lx", A_GENGINE_A, A_GENGINE_B); return 0; }
    uint64_t eng = g_eng;
    uint64_t gi = frd64(eng + 0x10f8);                 // GameEngine.GameInstance fast path
    if (!plausible(gi) || frd64(gi + OBJ_CLASS) != A_CLS_GAMEINSTANCE) {
        gi = 0;
        if (!readable(eng, ENGINE_SCAN_SIZE)) { if (!g_pc) logf_("engine %lx not readable", eng); return 0; }
        for (uint64_t o = 0; o < ENGINE_SCAN_SIZE; o += 8) {
            uint64_t p = frd64(eng + o);
            if (plausible(p) && frd64(p + OBJ_CLASS) == A_CLS_GAMEINSTANCE) { gi = p; break; }
        }
    }
    if (!gi) { if (!g_pc) logf_("GameInstance not found inside engine %lx", eng); return 0; }
    uint64_t data = rd64(gi + GI_LOCALPLAYERS);
    if (!plausible(data)) return 0;
    uint64_t lp = rd64(data);
    if (!plausible(lp)) return 0;
    uint64_t pc = rd64(lp + LP_CONTROLLER);
    if (!plausible(pc) || !rd64(pc + OBJ_CLASS)) { if (!g_pc) logf_("no PlayerController yet"); return 0; }
    if (pc != g_pc) {
        g_pc = pc;
        logf_("chain ok: engine %lx gi %lx lp %lx pc %lx", eng, gi, lp, pc);
    }
    return 1;
}

static void call_pe(uint64_t self, uint64_t fn) {
    uint8_t params[64] __attribute__((aligned(16)));
    memset(params, 0, sizeof params);
    ((pe_t)g_stub)((void *)self, (void *)fn, params);
}
static void call_pe_f32(uint64_t self, uint64_t fn, float val) {
    uint8_t params[64] __attribute__((aligned(16)));
    memset(params, 0, sizeof params);
    *(float *)params = val;
    ((pe_t)g_stub)((void *)self, (void *)fn, params);
}
static void call_pe_i32(uint64_t self, uint64_t fn, int32_t val) {
    uint8_t params[64] __attribute__((aligned(16)));
    memset(params, 0, sizeof params);
    *(int32_t *)params = val;
    ((pe_t)g_stub)((void *)self, (void *)fn, params);
}
static void call_pe_u8(uint64_t self, uint64_t fn, uint8_t val) {
    uint8_t params[64] __attribute__((aligned(16)));
    memset(params, 0, sizeof params);
    params[0] = val;
    ((pe_t)g_stub)((void *)self, (void *)fn, params);
}
static void call_pe_vec3(uint64_t self, uint64_t fn, double x, double y, double z) {
    uint8_t params[64] __attribute__((aligned(16)));
    memset(params, 0, sizeof params);
    double *v = (double *)params;
    v[0] = x; v[1] = y; v[2] = z;
    ((pe_t)g_stub)((void *)self, (void *)fn, params);
}
static void send_server_cheat(const char *cmd) {
    if (!g_pc || !cmd || !cmd[0] || !readable(0x13802a50ULL, 8)) return;
    static uint16_t w[128];
    int n = 0; while (cmd[n] && n < 120) { w[n] = (uint16_t)(uint8_t)cmd[n]; n++; } w[n] = 0;
    uint8_t p[32] __attribute__((aligned(16))); memset(p, 0, sizeof p);
    *(uint64_t *)p = (uint64_t)w; *(int32_t *)(p + 8) = n + 1; *(int32_t *)(p + 12) = 128;
    ((pe_t)g_stub)((void *)g_pc, (void *)0x13802a50ULL, p);
}


// Locate CheatManager; if null in networked play, call EnableCheats then fallback to local SpawnObject(FortCheatManager, PC)
static uint64_t find_cm(void) {
    uint64_t v = rd64(g_pc + PC_CHEATMANAGER);
    if (plausible(v) && plausible(rd64(v + OBJ_CLASS))) return v;
    return 0;
}
static uint64_t ensure_cm(void) {
    uint64_t cm = find_cm();
    if (cm || !g_pc) return cm;
    if (readable(FNS[0].addr, 8)) {
        call_pe(g_pc, FNS[0].addr);
        cm = find_cm();
        if (cm) return cm;
    }
    // Multiplayer/client fallback: spawn FortCheatManager locally via GameplayStatics::SpawnObject
    if (readable(0x11955bd8ULL + 0x118ULL, 8) && readable(0x11948560ULL, 8) && readable(0x137de018ULL, 8)) {
        uint64_t gs_cdo = rd64(0x11955bd8ULL + 0x118ULL);
        if (plausible(gs_cdo)) {
            uint8_t p[32] __attribute__((aligned(16))); memset(p, 0, sizeof p);
            *(uint64_t *)(p + 0x00) = 0x137de018ULL;  // ObjectClass = FortCheatManager
            *(uint64_t *)(p + 0x08) = g_pc;           // Outer = PlayerController
            ((pe_t)g_stub)((void *)gs_cdo, (void *)0x11948560ULL, p);
            cm = *(uint64_t *)(p + 0x10);
            if (plausible(cm) && plausible(frd64(cm + OBJ_CLASS))) {
                *(volatile uint64_t *)(g_pc + PC_CHEATMANAGER) = cm;
                logf_("cheat: spawned local FortCheatManager %lx on pc %lx", cm, g_pc);
                return cm;
            }
        }
    }
    return 0;
}
static void dump_pc_words(void) {
    for (uint64_t o = 0x3a0; o < 0x420; o += 8) {
        uint64_t p = rd64(g_pc + o);
        logf_("pc+%lx = %lx (class %lx)", o, p, plausible(p) ? rd64(p + OBJ_CLASS) : 0);
    }
}


// ---- own chest logic ------------------------------------------------------------------------------------
static int g_super_off = 0x40;           // UStruct::SuperStruct, verified/searched in find_super_off()
static int g_dbl = 1;                    // FVector = 3 doubles (UE5) or 3 floats; decided from a live read
static uint64_t g_visited[512]; static int g_nvis = 0;

// cached readable-range read (the scan touches ~700k objects).
// The cache is only trusted inside the game tick that created it (g_fast_gen is bumped once per tick): a range
// that was mapped a second ago proves nothing - the game returns freed heap to the OS all the time, and reading
// through a stale cached range is precisely how a walk over ~300k objects faults (crash of 2026-11-20).
static volatile uint32_t g_fast_gen = 1;
static uint64_t g_rs = 0, g_re = 0; static uint32_t g_rs_gen = 0;
static int fast_ok(uint64_t p, uint64_t n) {
    if (g_rs_gen == g_fast_gen && p >= g_rs && p + n <= g_re) return 1;
    void *st_ = 0, *en = 0; int prot = 0;
    if (sceKernelQueryMemoryProtection((void *)p, &st_, &en, &prot) != 0 || (uint64_t)st_ > p || !(prot & 1)) return 0;
    g_rs = (uint64_t)st_; g_re = (uint64_t)en; g_rs_gen = g_fast_gen;
    return p + n <= g_re;
}
static uint64_t g_esp_world;                        // world identity, set by world_guard (defined further down)
// GObjects item array: 65536 entries of 24 bytes (1.5 MB) per chunk. The game owns that memory and can free it
// while we walk it - or while a resumable ESP walk is paused between two ticks - so each 16 KB page is verified
// as the walk crosses it (one query per page, not one unchecked 1.5 MB range per chunk).
static int items_ok(uint64_t chunk, int i) {
    uint64_t it = chunk + (uint64_t)i * 24;
    uint64_t page = it & ~0xffffULL;
    uint64_t span = 0x10000ULL - (it & 0xffffULL);              // to the end of the page
    uint64_t left = 65536ULL * 24 - (uint64_t)i * 24;           // to the end of the array
    return readable(page, span < left ? span : left);
}
static uint64_t frd64(uint64_t a) { return fast_ok(a, 8) ? *(volatile uint64_t *)a : 0; }
// An actor that is safe to hand to ProcessEvent: valid object, valid class, not pending kill / already destroyed.
static int actor_alive(uint64_t a) {
    if (!plausible(a)) return 0;
    uint64_t cls = frd64(a + OBJ_CLASS);
    if (!plausible(cls)) return 0;
    return !(frd64(a + 8) & 0x18000ULL);
}

static int is_sub_of(uint64_t cls, uint64_t base) {
    for (int i = 0; i < 40 && plausible(cls); i++) {
        if (cls == base) return 1;
        cls = frd64(cls + g_super_off);
    }
    return 0;
}
static void find_super_off(void) {       // locate SuperStruct using the live CheatManager's class chain
    uint64_t cm = find_cm(); if (!cm) return;
    uint64_t cls = rd64(cm + OBJ_CLASS);
    for (int o = 0x30; o <= 0x70; o += 8) {
        uint64_t c = cls; int hit = 0;
        for (int i = 0; i < 6 && plausible(c); i++) { if (c == A_CLS_CHEATMANAGER) { hit = 1; break; } c = rd64(c + o); }
        if (hit) { g_super_off = o; logf_("SuperStruct offset = %x", o); return; }
    }
    logf_("SuperStruct offset not found, keeping %x", g_super_off);
}


#define A_NAMEPOOL 0x15c16040ULL
static int fname_str(uint32_t idx, char *out, int max) {      // FNamePool entry -> ascii (no number suffix)
    uint64_t blk = rd64(A_NAMEPOOL + 0x10 + 8ULL * (idx >> 16));
    if (!plausible(blk)) return 0;
    uint64_t e = blk + (uint64_t)(idx & 0xFFFF) * 2;
    if (!readable(e, 2)) return 0;
    uint16_t h = *(volatile uint16_t *)e; int ln = h >> 6;
    if (!ln || ln >= max || (h & 1)) return 0;
    if (!readable(e + 2, (uint64_t)ln)) return 0;
    memcpy(out, (const void *)(e + 2), ln); out[ln] = 0;
    return ln;
}
static int class_name(uint64_t cls, char *out, int max) {
    if (!plausible(cls)) return 0;
    uint64_t v = rd64(cls + 0x18);
    return fname_str((uint32_t)v, out, max);
}
static uint64_t g_fc[96]; static signed char g_fv[96]; static int g_nfc = 0;
static int class_wanted(uint64_t cls) {                        // chests only (no ammo boxes)
    for (int i = 0; i < g_nfc; i++) if (g_fc[i] == cls) return g_fv[i];
    char nm[96]; int ok = 0;
    if (class_name(cls, nm, sizeof nm)) ok = strstr(nm, "Chest") != NULL;
    if (g_nfc < 96) { g_fc[g_nfc] = cls; g_fv[g_nfc++] = ok; }
    return ok;
}
// direct-mapped cache: the object walk visits ~300k objects, and the SuperStruct walk per object was the
// biggest cost of a scan (every 10 s it froze the game thread for several frames).
static uint64_t g_ck[4096]; static signed char g_cv[4096];
static int class_is_container(uint64_t cls) {
    unsigned h = (unsigned)(((cls >> 4) ^ (cls >> 13)) & 4095u);
    if (g_ck[h] == cls) return g_cv[h];
    int ok = is_sub_of(cls, A_CLS_CONTAINER) && class_wanted(cls);
    g_ck[h] = cls; g_cv[h] = (signed char)ok;
    return ok;
}

// ---- trace: log interaction-related ProcessEvent calls while the player opens a chest by hand ------------
static volatile int g_trace = 0; static int g_trace_n = 0;
static uint64_t g_tf[1024]; static signed char g_tv[1024];
static int trace_fn_wanted(uint64_t fn) {
    unsigned h = (unsigned)((fn >> 4) ^ (fn >> 14)) & 1023;
    if (g_tf[h] == fn) return g_tv[h];
    char nm[96]; int ok = 0;
    if (plausible(fn) && fname_str((uint32_t)rd64(fn + 0x18), nm, sizeof nm))
        ok = (strstr(nm, "Interact") || strstr(nm, "Search") || strstr(nm, "Container") || strstr(nm, "OpenChest") || strstr(nm, "Loot")) && !strstr(nm, "GetMinDistance") && !strstr(nm, "GetMin");
    g_tf[h] = fn; g_tv[h] = ok;
    return ok;
}
static uint8_t g_tc[1024];
static void trace_call(uint64_t self, uint64_t fn, uint8_t *params) {
    if (g_trace_n >= 300 || !trace_fn_wanted(fn)) return;
    unsigned h = (unsigned)((fn >> 4) ^ (fn >> 14)) & 1023;
    if (g_tc[h] >= 6) return; g_tc[h]++;
    g_trace_n++;
    char fnm[96] = "?", cnm[96] = "?";
    fname_str((uint32_t)rd64(fn + 0x18), fnm, sizeof fnm);
    if (plausible(self)) class_name(rd64(self + OBJ_CLASS), cnm, sizeof cnm);
    uint64_t q[4] = {0,0,0,0}; if (readable((uint64_t)params, 32)) memcpy(q, params, 32);
    logf_("TRACE %s on %s(%lx): %lx %lx %lx %lx", fnm, cnm, self, q[0], q[1], q[2], q[3]);
}
// learned ServerAttemptInteract call (captured when the player opens a real chest)
static uint64_t g_tpl[8]; static int g_have_tpl = 1, g_comp_off = 0x1b0, g_learn_n = 0;
static void learn_interact(uint64_t self, uint8_t *params) {
    if (g_learn_n >= 12) return; g_learn_n++;
    uint64_t q[8]; for (int i = 0; i < 8; i++) q[i] = *(uint64_t *)(params + i * 8);
    char nm[96] = "?"; if (plausible(q[0])) class_name(rd64(q[0] + OBJ_CLASS), nm, sizeof nm);
    logf_("LEARN interact self %lx actor %lx (%s) p: %lx %lx %lx %lx %lx %lx", self, q[0], nm, q[1], q[2], q[3], q[4], q[5], q[6]);
    if (!plausible(q[0]) || !class_wanted(rd64(q[0] + OBJ_CLASS))) return;     // only chests teach us
    memcpy(g_tpl, q, sizeof q);
    if (plausible(q[1]) && readable(q[0], 0x1000))
        for (int o = 0; o < 0x1000; o += 8) if (*(volatile uint64_t *)(q[0] + o) == q[1]) { g_comp_off = o; logf_("LEARN component is at actor+%x", o); break; }
    if (g_comp_off < 0) logf_("LEARN component pointer not found inside the actor (it is probably a subobject; comp class %lx)", plausible(q[1]) ? rd64(q[1] + OBJ_CLASS) : 0);
}

typedef struct { uint64_t obj; double x, y, z; uint64_t cls; uint8_t open; uint64_t open_next; } Cont;
static Cont g_cont[MAX_CONT]; static int g_ncont = 0;
static uint64_t g_interact = 0;          // interaction component of our controller

static void call_pe2(uint64_t self, uint64_t fn, void *params) { ((pe_t)g_stub)((void *)self, (void *)fn, params); }

static int get_vec(uint64_t actor, uint64_t fn, double *o) {
    uint8_t p[96] __attribute__((aligned(16))); memset(p, 0, sizeof p);
    call_pe2(actor, fn, p);
    double *d = (double *)p; float *f = (float *)p;
    int dbl_ok = 1;
    for (int i = 0; i < 3; i++) if (!(d[i] == d[i]) || d[i] > 1e8 || d[i] < -1e8 || (d[i] != 0 && d[i] < 1e-6 && d[i] > -1e-6)) dbl_ok = 0;
    g_dbl = dbl_ok;
    if (dbl_ok) { o[0] = d[0]; o[1] = d[1]; o[2] = d[2]; } else { o[0] = f[0]; o[1] = f[1]; o[2] = f[2]; }
    return 1;
}
// Read an actor's position from AActor.RootComponent->RelativeLocation instead of calling
// K2_GetActorLocation through ProcessEvent for every container (that was thousands of events per scan).
// Calibrated against the engine on the first use; falls back to ProcessEvent if the layout does not match.
static int g_pos_fast = -1;
static int frdvec3(uint64_t a, double *o) {
    if (!fast_ok(a, 24)) return 0;
    double x = *(volatile double *)(a), y = *(volatile double *)(a + 8), z = *(volatile double *)(a + 16);
    if (!(x == x && y == y && z == z) || x < -1e8 || x > 1e8 || y < -1e8 || y > 1e8 || z < -1e8 || z > 1e8) return 0;
    o[0] = x; o[1] = y; o[2] = z;
    return 1;
}
// RootComponent (+0x198) -> AttachParent (+0xc8) & RelativeLocation (+0x138).
// When attached to a vehicle/cannon/zipline, RelativeLocation is local, so fall back to K2_GetActorLocation.
static int actor_pos_mem(uint64_t actor, double *o) {
    if (g_pos_fast == 0) return 0;
    uint64_t root = frd64(actor + ACTOR_ROOT);
    if (plausible(root)) {
        if (fast_ok(root + 0xc8, 8) && frd64(root + 0xc8) != 0) {
            if (g_gt && (uint64_t)scePthreadSelf() == g_gt && readable(A_FN_GETLOC, 8)) {
                double p[3];
                uint8_t pr[0x20] __attribute__((aligned(16))); memset(pr, 0, sizeof pr);
                call_pe2(actor, A_FN_GETLOC, pr);
                p[0] = *(double *)pr; p[1] = *(double *)(pr + 8); p[2] = *(double *)(pr + 16);
                if (in_world(p[0], p[1], p[2])) { o[0] = p[0]; o[1] = p[1]; o[2] = p[2]; return 1; }
            }
        }
        double v[3];
        if (frdvec3(root + SCENE_REL_LOC, v)) {
            o[0] = v[0]; o[1] = v[1]; o[2] = v[2];
            return 1;
        }
    }
    return 0;
}
static int actor_pos(uint64_t actor, double *o) {
    if (g_pos_fast != 0) {
        uint64_t root = frd64(actor + ACTOR_ROOT);
        double v[3];
        if (plausible(root) && frdvec3(root + SCENE_REL_LOC, v)) {
            if (g_pos_fast < 0) {                              // one-time calibration
                double p[3]; get_vec(actor, A_FN_GETLOC, p);
                double dx = p[0]-v[0], dy = p[1]-v[1], dz = p[2]-v[2], d = dx*dx+dy*dy+dz*dz;
                g_pos_fast = (d < 4.0);
                logf_("pos: root->RelativeLocation %s K2_GetActorLocation (root %lx, d=%.2f)",
                      g_pos_fast ? "matches" : "does NOT match", root, __builtin_sqrt(d));
                if (g_pos_fast) { o[0] = v[0]; o[1] = v[1]; o[2] = v[2]; return 1; }
                o[0] = p[0]; o[1] = p[1]; o[2] = p[2]; return 1;
            }
            o[0] = v[0]; o[1] = v[1]; o[2] = v[2];
            return 1;
        }
    }
    get_vec(actor, A_FN_GETLOC, o);
    return 1;
}
static int looks_like_pawn(uint64_t p) {
    if (!plausible(p)) return 0;
    uint64_t cls = rd64(p + OBJ_CLASS);
    if (!plausible(cls)) return 0;
    char nm[96];
    if (!class_name(cls, nm, sizeof nm)) return 0;
    if (strstr(nm, "Controller") || strstr(nm, "Component") || strstr(nm, "State")) return 0;
    return strstr(nm, "Pawn") || strstr(nm, "Character") || strstr(nm, "Player") || strstr(nm, "Vehicle");
}
// pawn from the controller fields only (no resolve_pc / no engine walk): safe to call every tick
static uint64_t pawn_fast(void) {
    if (!g_pc) return 0;
    uint64_t pw = frd64(g_pc + 0x2a8);
    if (!looks_like_pawn(pw)) pw = frd64(g_pc + 0x310);
    return looks_like_pawn(pw) ? pw : 0;
}
static uint64_t get_pawn(void) {
    // AController::Pawn (0x2a8) / APlayerController::AcknowledgedPawn (0x310). Plain field reads only:
    // a nested ProcessEvent(K2_GetPawn) on a controller that the map travel just destroyed crashed the title.
    uint64_t pw = g_pc ? rd64(g_pc + 0x2a8) : 0;
    if (!looks_like_pawn(pw)) pw = g_pc ? rd64(g_pc + 0x310) : 0;
    if (!looks_like_pawn(pw)) {
        if (resolve_pc() && g_pc) {                      // controller from a previous map?
            pw = rd64(g_pc + 0x2a8);
            if (!looks_like_pawn(pw)) pw = rd64(g_pc + 0x310);
        }
    }
    if (looks_like_pawn(pw)) {
        static int src = 0;
        if (!src) { src = 1; char nm[64] = "?"; class_name(rd64(pw + OBJ_CLASS), nm, sizeof nm); logf_("pawn: %lx (%s) read from pc fields", pw, nm); }
        return pw;
    }
    static uint64_t last_note = 0;                        // in the lobby there is no pawn: say why, slowly
    if (g_pc && now_ms() - last_note > 5000) {
        last_note = now_ms();
        char n1[64] = "?", n2[64] = "?";
        uint64_t p1 = rd64(g_pc + 0x2a8), p2 = rd64(g_pc + 0x310);
        if (plausible(p1)) class_name(rd64(p1 + OBJ_CLASS), n1, sizeof n1);
        if (plausible(p2)) class_name(rd64(p2 + OBJ_CLASS), n2, sizeof n2);
        logf_("pawn: none (pc %lx +2a8 %lx %s, +310 %lx %s)", g_pc, p1, n1, p2, n2);
    }
    return 0;
}

// walk GObjects: collect BuildingContainer instances, find our interaction component
static void scan_objects(void) {
    g_ncont = 0; g_interact = 0;
    g_fast_gen++;                                       // this walk gets its own readable-range cache generation
    uint64_t chunks = rd64(A_GOBJECTS);
    if (!plausible(chunks)) { logf_("GObjects chunk table not readable"); return; }
    // snapshot the table first: the game can grow/reallocate it while we are in the middle of the walk
    uint64_t ctab[64];
    for (int ci = 0; ci < 64; ci++) ctab[ci] = rd64(chunks + (uint64_t)ci * 8);
    uint64_t world = g_esp_world;
    for (int ci = 0; ci < 64; ci++) {
        uint64_t chunk = ctab[ci];
        if (!plausible(chunk)) break;
        uint64_t cur_page = 0;
        for (int i = 0; i < 65536; i++) {
            const uint8_t *it = (const uint8_t *)(chunk + (uint64_t)i * 24);
            uint64_t pg = (uint64_t)it & ~0xffffULL;
            if (pg != cur_page) { if (!items_ok(chunk, i)) break; cur_page = pg; }   // freed under us: stop this chunk
            uint64_t q0 = *(const uint64_t *)it;
            if (!q0 || (q0 & 0x1020000000000000ULL)) continue;
            uint64_t obj = ((q0 & 0x3fff00000000ULL) | *(const uint32_t *)(it + 8)) << 3;
            if (!plausible(obj)) continue;
            uint64_t cls = frd64(obj + OBJ_CLASS);
            if (!plausible(cls)) continue;
            if (cls == A_CLS_INTERACTION) { if (frd64(obj + OBJ_OUTER) == g_pc) g_interact = obj; continue; }
            if (g_ncont < MAX_CONT && class_is_container(cls)) { g_cont[g_ncont].obj = obj; g_cont[g_ncont].cls = cls; g_cont[g_ncont].open = 0; g_cont[g_ncont].open_next = 0; g_ncont++; }
        }
        if (world && world != g_esp_world) { g_ncont = 0; g_interact = 0; return; }   // world replaced mid-walk
    }
}
static void fill_positions(void) {
    int n = 0;
    for (int i = 0; i < g_ncont; i++) {
        if (frd64(g_cont[i].obj + OBJ_CLASS) != g_cont[i].cls) continue;    // freed / retyped object
        double v[3];
        actor_pos(g_cont[i].obj, v);
        if (!in_world(v[0], v[1], v[2])) continue;                          // garbage / off-map read
        g_cont[n] = g_cont[i]; g_cont[n].x = v[0]; g_cont[n].y = v[1]; g_cont[n].z = v[2]; n++;
    }
    g_ncont = n;
}
static int was_visited(uint64_t o) { for (int i = 0; i < g_nvis; i++) if (g_visited[i] == o) return 1; return 0; }
static int nearest(double *me, int skip_visited) {
    int best = -1; double bd = 1e300;
    for (int i = 0; i < g_ncont; i++) {
        if (skip_visited && was_visited(g_cont[i].obj)) continue;
        double dx = g_cont[i].x - me[0], dy = g_cont[i].y - me[1], dz = g_cont[i].z - me[2], d = dx*dx + dy*dy + dz*dz;
        if (d < bd) { bd = d; best = i; }
    }
    return best;
}
static uint64_t get_vehicle(uint64_t pawn) {
    if (!actor_alive(pawn)) return 0;
    uint8_t p[32] __attribute__((aligned(16))); memset(p, 0, sizeof p);
    call_pe2(pawn, A_FN_GETVEHICLE, p);
    uint64_t v = *(uint64_t *)p;
    return actor_alive(v) ? v : 0;
}

// ---- cannon gate -----------------------------------------------------------------------------------------
// Fortnite's teleport only works reliably while the local player is seated in a cannon (the plugin moves the
// vehicle the player is riding). Before every teleport we verify that the player really is in a cannon; if
// not, the running sequence pauses and resumes automatically as soon as the player is back on a cannon.
static int g_need_cannon = 0;          // off by default unless turned on via menu/command
static int g_player_fly = 0, g_fly_spd = 2500;
static uint64_t g_fly_applied_pawn = 0;
static volatile float g_pad_lx = 0.0f, g_pad_ly = 0.0f;
static volatile int g_pad_cross = 0, g_pad_l3 = 0;
static int g_cannon_paused = 0;        // sequence is waiting for a cannon
static uint64_t g_cannon_note = 0;
// perf preset disabled (cvars caused screen-blocking texture artifacts on PS4)
static int g_perf = 0, g_perf_on_done = 0; static uint64_t g_perf_pc = 0;

static int is_cannon(uint64_t actor) {
    if (!plausible(actor)) return 0;
    char nm[96];
    if (!class_name(frd64(actor + OBJ_CLASS), nm, sizeof nm)) return 0;
    return strstr(nm, "Cannon") != NULL;     // AFortMountedCannon, AFortAthenaSKPushCannon, BP_Cannon_* ...
}
static int in_cannon(uint64_t pawn) {
    if (!plausible(pawn)) return 0;
    uint64_t veh = get_vehicle(pawn);        // Controller/Pawn.GetVehicleActor()
    if (veh && is_cannon(veh)) return 1;
    return is_cannon(pawn);                  // push cannons keep the character as the outer actor
}
// cached: the hover now calls this every 16 ms, and GetVehicleActor is a ProcessEvent - 5x/second is plenty
static uint64_t g_ck_t = 0, g_ck_pawn = 0; static int g_ck_ok = 0;
static int cannon_ok(uint64_t pawn) {
    if (!g_need_cannon) { g_cannon_paused = 0; return 1; }
    uint64_t now = now_ms();
    int ok;
    if (pawn && pawn == g_ck_pawn && now - g_ck_t < 200) ok = g_ck_ok;
    else { ok = in_cannon(pawn); g_ck_pawn = pawn; g_ck_t = now; g_ck_ok = ok; }
    if (ok) {
        if (g_cannon_paused) {
            g_cannon_paused = 0;
            logf_("cannon: seated again, resuming");
        }
        return 1;
    }
    if (!g_cannon_paused || now_ms() - g_cannon_note > 10000) {
        g_cannon_paused = 1; g_cannon_note = now_ms();
        logf_("cannon: player is not in a cannon -> paused");
    }
    return 0;
}
static int g_tp_logged = 0;
static uint64_t g_tc_pawn = 0, g_tc_tgt = 0, g_tc_t = 0;
// Facing is captured ONCE per run (per ridden actor) and re-sent unchanged with every teleport. It is never
// re-read between legs, so the cannon cannot snap to a new yaw mid-run: the rotation stays exactly the one it
// had when the run started, for the whole flight and every hover.
static double g_tp_rot[3]; static int g_tp_rot_ok = 0;
static uint64_t g_rot_actor = 0;
static int g_rotlog = 0;
static int rot_sane(const double *r) {
    return r[0] == r[0] && r[1] == r[1] && r[2] == r[2] &&
           r[0] > -89.9 && r[0] < 89.9 && r[1] > -1e5 && r[1] < 1e5 && r[2] > -180.1 && r[2] < 180.1;
}
static uint64_t teleport_target(uint64_t pawn) {          // the actor that must move: the cannon when seated
    uint64_t veh = get_vehicle(pawn);
    return (veh && actor_alive(veh) && veh != pawn) ? veh : pawn;
}
static void hold_rotation(uint64_t pawn) {
    if (!actor_alive(pawn)) return;
    uint64_t tgt = teleport_target(pawn);
    if (tgt == pawn && g_tp_rot_ok && g_rot_actor && g_rot_actor != pawn)
        return;                                           // GetVehicleActor failed for one frame: keep the cannon facing
    if (g_tp_rot_ok && tgt == g_rot_actor) return;        // already frozen for this actor: DO NOT re-read it
    double r[3];
    if (!get_vec(tgt, A_FN_GETROT, r) || !rot_sane(r)) return;      // unreadable: keep the last good facing
    g_tp_rot[0] = r[0]; g_tp_rot[1] = r[1]; g_tp_rot[2] = r[2];
    g_tp_rot_ok = 1; g_rot_actor = tgt;
    if (g_rotlog++ < 8) logf_("fly: rotation frozen %.0f %.0f %.0f (%s)", r[0], r[1], r[2], tgt == pawn ? "pawn" : "cannon");
}
static void rotation_forget(void) { g_tp_rot_ok = 0; g_rot_actor = 0; }
// gravity off while flying: ACharacter.CharacterMovement (0x2f0) -> UCharacterMovementComponent.GravityScale (0x198)
static uint64_t g_grav_comp = 0; static float g_grav_saved = 1.0f; static int g_grav_zeroed = 0;
static void fly_gravity(uint64_t pawn, int zero) {
    if (zero) {
        if (!actor_alive(pawn)) return;
        uint64_t cm = frd64(pawn + 0x2f0);
        if (!plausible(cm) || !readable(cm + 0x198, 4)) return;
        if (g_grav_zeroed && g_grav_comp != cm) {                // the pawn was replaced: give the old one its gravity back
            if (plausible(g_grav_comp) && readable(g_grav_comp + 0x198, 4))
                *(volatile float *)(g_grav_comp + 0x198) = g_grav_saved;
            g_grav_zeroed = 0; g_grav_comp = 0;
        }
        if (!g_grav_zeroed) {
            g_grav_saved = *(volatile float *)(cm + 0x198);
            g_grav_comp = cm; g_grav_zeroed = 1;
            logf_("fly: pawn gravity 0 (comp %lx, was %.2f)", cm, g_grav_saved);
        }
        *(volatile float *)(cm + 0x198) = 0.0f;
    } else if (g_grav_zeroed) {
        if (plausible(g_grav_comp) && readable(g_grav_comp + 0x198, 4))
            *(volatile float *)(g_grav_comp + 0x198) = g_grav_saved;
        logf_("fly: pawn gravity restored (%.2f)", g_grav_saved);
        g_grav_zeroed = 0; g_grav_comp = 0;
    }
}
// The cannon is a vehicle (not a Character), so its fall comes from physics: SetEnableGravity(false) on the
// root primitive is what makes "vehicle flying" possible. Resolved by name once a match is live.
static uint64_t g_fn_setgrav = 0, g_fn_zerovel = 0, g_fn_angvel = 0, g_prim_cls = 0;
static uint64_t g_nograv[2]; static int g_nograv_n = 0;
static void prim_call(uint64_t actor, uint64_t fn, int byte) {
    if (!fn || !actor_alive(actor)) return;
    uint64_t root = frd64(actor + ACTOR_ROOT);
    if (!plausible(root) || !plausible(frd64(root + OBJ_CLASS))) return;
    uint8_t p[48] __attribute__((aligned(16))); memset(p, 0, sizeof p);
    p[0] = (uint8_t)byte;
    call_pe2(root, fn, p);
}
static void fly_nograv(uint64_t actor, int on) {
    if (!actor_alive(actor)) return;
    for (int i = 0; i < g_nograv_n; i++) if (g_nograv[i] == actor) {
        if (!on) { prim_call(actor, g_fn_setgrav, 1); g_nograv[i] = g_nograv[--g_nograv_n]; logf_("fly: gravity back on %lx", actor); }
        return;
    }
    if (on && g_nograv_n < 2) {
        prim_call(actor, g_fn_setgrav, 0);
        prim_call(actor, g_fn_zerovel, 0);                       // zeroed params = velocity 0, no add
        prim_call(actor, g_fn_angvel, 0);                        // and no residual spin: the frozen facing holds
        g_nograv[g_nograv_n++] = actor;
        logf_("fly: vehicle gravity off + velocity 0 (%lx)", actor);
    }
}
static void fly_nograv_all(int on) {
    while (g_nograv_n) {
        uint64_t a = g_nograv[--g_nograv_n];
        prim_call(a, g_fn_setgrav, on);
    }
}
// noclip: SetActorEnableCollision(false) on the pawn and the cannon while the run is flying, so walls,
// terrain and props cannot stop or push the flight. Restored at the end / on stop.
static uint64_t g_fn_noclip = 0;
static uint64_t g_noclip[4]; static int g_noclip_n = 0;
static void actor_bool(uint64_t a, uint64_t fn, int v) {
    if (!fn || !actor_alive(a)) return;
    uint8_t p[16] __attribute__((aligned(16))); memset(p, 0, sizeof p);
    p[0] = (uint8_t)v;
    call_pe2(a, fn, p);
}
static void fly_noclip(uint64_t a, int on) {
    if (!a || !g_fn_noclip || !actor_alive(a)) return;
    for (int i = 0; i < g_noclip_n; i++) if (g_noclip[i] == a) {
        if (!on) { actor_bool(a, g_fn_noclip, 1); g_noclip[i] = g_noclip[--g_noclip_n]; logf_("fly: collision back on %lx", a); }
        return;
    }
    if (on && g_noclip_n < 4) {
        actor_bool(a, g_fn_noclip, 0);
        g_noclip[g_noclip_n++] = a;
        logf_("fly: noclip %lx", a);
    }
}
static void fly_noclip_all(void) {
    while (g_noclip_n) {
        uint64_t a = g_noclip[--g_noclip_n];
        actor_bool(a, g_fn_noclip, 1);
    }
}
// after a map load the old pawn and cannon are gone: forget them instead of writing into freed memory
static void fly_forget(void) {
    if (g_grav_zeroed) logf_("fly: new match, forgot the old pawn gravity");
    g_grav_zeroed = 0; g_grav_comp = 0;
    g_nograv_n = 0; g_noclip_n = 0;
}
static int g_tmode;                                       // 0 = chest tour, 1 = plain goto (defined with the tour)
static int teleport_pawn(uint64_t pawn, double x, double y, double z) {
    if (!in_world(x, y, z)) {                                       // never jump to a garbage/off-map point
        static int n = 0;
        if (n++ < 6) logf_("teleport: refused off-map target %.0f %.0f %.0f", x, y, z);
        return 0;
    }
    uint64_t t = now_ms();
    if (pawn != g_tc_pawn || t - g_tc_t > 250 || !actor_alive(g_tc_tgt)) {
        g_tc_pawn = pawn;                                           // re-resolve the ridden actor 4x/second, never per step
        uint64_t tgt = teleport_target(pawn);
        if (tgt != g_tc_tgt) {                                      // switched cannon: follow the NEW one
            g_tc_tgt = tgt;
            if (tgt != pawn && tgt != g_rot_actor) {                // only a new VEHICLE re-captures the facing;
                g_tp_rot_ok = 0; hold_rotation(pawn);               // a one-frame pawn fallback never does
            }
        }
        g_tc_t = t;
        if (g_tp_logged < 12) {
            g_tp_logged++;
            char tn[96] = "?"; class_name(rd64(g_tc_tgt + OBJ_CLASS), tn, sizeof tn);
            logf_("teleport target: %s %lx %s", g_tc_tgt == pawn ? "pawn" : "VEHICLE", g_tc_tgt, tn);
        }
    }
    if (!actor_alive(g_tc_tgt)) return 0;                           // actor died between resolve and use: skip this tick
    if (g_tc_tgt == pawn && g_need_cannon && g_tmode == 0) return 0;   // never drag the bare pawn out of the cannon
    if (!g_tp_rot_ok) {
        hold_rotation(pawn);                                        // never send a zeroed rotation: that is what spun the view
        if (!g_tp_rot_ok) return 0;                                 // facing not readable yet: wait a tick instead
    }
    uint8_t p[96] __attribute__((aligned(16))); memset(p, 0, sizeof p);
    if (g_dbl) { double *d = (double *)p; d[0] = x; d[1] = y; d[2] = z; d[3] = g_tp_rot[0]; d[4] = g_tp_rot[1]; d[5] = g_tp_rot[2]; }
    else { float *f = (float *)p; f[0] = (float)x; f[1] = (float)y; f[2] = (float)z; f[3] = (float)g_tp_rot[0]; f[4] = (float)g_tp_rot[1]; f[5] = (float)g_tp_rot[2]; }
    call_pe2(g_tc_tgt, A_FN_TELEPORT, p);
    return 1;
}
// One flight step towards (x,y,z) from the virtual position g_flypos: CONSTANT speed, straight line.
// There is no easing and no snap teleport, and the residual velocity of the character is zeroed on every
// step, so nothing (gravity, physics drift, server correction) bends the line.
static double g_flypos[3]; static int g_flypos_ok = 0; static uint64_t g_fly_t = 0;
static void fly_hold(uint64_t pawn) {
    if (!plausible(pawn)) return;
    uint64_t cm = frd64(pawn + 0x2f0);                           // UCharacterMovementComponent
    if (!plausible(cm)) return;
    if (g_tmode == 0 && !get_vehicle(pawn) && fast_ok(cm + 0x231, 1))
        *(volatile uint8_t *)(cm + 0x231) = 5;                   // MOVE_Flying on bare pawn so floor snap does not fight teleport
    if (!fast_ok(cm + 0xd0, 24)) return;
    *(volatile double *)(cm + 0xd0) = 0.0;                       // UMovementComponent.Velocity (FVector, doubles)
    *(volatile double *)(cm + 0xd8) = 0.0;
    *(volatile double *)(cm + 0xe0) = 0.0;
}
static int fly_step(uint64_t pawn, double x, double y, double z, double near) {
    uint64_t t = now_ms();
    if (!g_flypos_ok) { get_vec(pawn, A_FN_GETLOC, g_flypos); g_flypos_ok = 1; g_fly_t = t; }
    double dt = (t - g_fly_t) / 1000.0; g_fly_t = t;
    if (dt <= 0.0) dt = 0.016;
    if (dt > 0.20) dt = 0.20;
    double dx = x - g_flypos[0], dy = y - g_flypos[1], dz = z - g_flypos[2];
    double d = __builtin_sqrt(dx*dx + dy*dy + dz*dz);
    if (d <= near) return 1;                                     // arrived: stop exactly here, no jump
    double step = FLY_SPEED_UU * dt;                             // same distance every tick = smooth
    if (step < 4.0) step = 4.0;
    if (step > FLY_STEP_UU) step = FLY_STEP_UU;
    if (step > d) step = d;
    double f = step / d;
    double nx = g_flypos[0] + dx*f, ny = g_flypos[1] + dy*f, nz = g_flypos[2] + dz*f;
    if (!teleport_pawn(pawn, nx, ny, nz)) return 0;               // not sent (facing not ready): keep the plan
    g_flypos[0] = nx; g_flypos[1] = ny; g_flypos[2] = nz;
    fly_hold(pawn);
    return 0;
}
static void fly_sync(uint64_t pawn) { get_vec(pawn, A_FN_GETLOC, g_flypos); g_flypos_ok = 1; g_fly_t = now_ms(); }
static void fly_resync(uint64_t pawn) {                          // only if the real pawn drifted far from the plan
    double real[3]; get_vec(pawn, A_FN_GETLOC, real);
    if (!in_world(real[0], real[1], real[2])) return;
    double dx = real[0] - g_flypos[0], dy = real[1] - g_flypos[1], dz = real[2] - g_flypos[2];
    if (dx*dx + dy*dy + dz*dz > 400.0*400.0) { g_flypos[0] = real[0]; g_flypos[1] = real[1]; g_flypos[2] = real[2]; g_fly_t = now_ms(); }
}
static void interact(uint64_t actor) {
    if (!g_interact) { logf_("no interaction component (outer == controller) found"); return; }
    uint64_t comp = rd64(actor + g_comp_off);                             // learned live: component at actor+1b0 for the chest classes
    if (!plausible(comp)) { logf_("interact: no component at %lx+%x, skipped", actor, g_comp_off); return; }
    uint8_t p[64] __attribute__((aligned(16))); memset(p, 0, sizeof p);
    *(uint64_t *)p = actor;                                               // ReceivingActor
    *(uint64_t *)(p + 8) = comp;                                          // InteractComponent
    p[16] = 2;                                                            // ETInteractionType seen on real chest opens
    call_pe2(g_interact, A_FN_INTERACT, p);                               // OptionalObjectData = 0, InteractionBeingAttempted = 0
}
// ---- chest checker: never waste a teleport (or 2.5 s) on a container that is already open ----------------
static uint64_t g_fn_searched = 0;            // ABuildingContainer::IsAlreadySearched (resolved once in a live match)
static int chest_open(uint64_t obj) {
    if (!plausible(obj)) return 1;
    if (frd64(obj + 8) & 0x18000ULL) return 1;                            // pending kill / destroyed
    if (!g_fn_searched) return 0;
    uint8_t p[16] __attribute__((aligned(16))); memset(p, 0, sizeof p);
    call_pe2(obj, g_fn_searched, p);
    return p[0] != 0;
}

// 'chests' and 'tour' both run through the fly engine below (do_tour_start / tour_tick)
static void do_probe(void) {
    find_super_off();
    uint64_t pawn = get_pawn();
    double v[3] = {0,0,0}; if (pawn) get_vec(pawn, A_FN_GETLOC, v);
    logf_("probe: pawn %lx loc %f %f %f (%s), in_cannon %d (check %s)", pawn, v[0], v[1], v[2], g_dbl ? "double" : "float", in_cannon(pawn), g_need_cannon ? "ON" : "OFF");
    scan_objects(); int raw = g_ncont; fill_positions();
    logf_("probe: containers %d (with position %d), interaction comp %lx", raw, g_ncont, g_interact);
    for (int i = 0; i < g_nfc; i++) { char nm[96] = "?"; class_name(g_fc[i], nm, sizeof nm); logf_("  class %lx %s wanted=%d", g_fc[i], nm, g_fv[i]); if (i > 40) break; }
    for (int i = 0; i < g_ncont && i < 6; i++) logf_("  #%d obj %lx class %lx at %.0f %.0f %.0f", i, g_cont[i].obj, g_cont[i].cls, g_cont[i].x, g_cont[i].y, g_cont[i].z);
}
static void do_tour_start(int limit, int ret_home);
static int level_walk_now(int containers, int max_ms);   // v132: synchronous level walk for explicit commands
static void do_tpchest(void) { do_tour_start(1, 0); }                 // one chest, flown to (never a snap teleport)
static void do_chests_start(int limit) { do_tour_start(limit, 1); }   // 'chests' = tour + go back home

static double g_aura_r = AURA_RADIUS;
static int g_aura = 0; static uint64_t g_aura_next = 0, g_aura_scan = 0, g_aura_retry = 0, g_aura_log = 0; static int g_aura_n = 0;
static void aura_tick(void) {
    uint64_t t = now_ms();
    if (t < g_aura_next) return;
    g_aura_next = t + AURA_TICK_MS;
    static int dbg = 0;
    int trace = dbg < 8;
    if (dbg < 1000000) dbg++;
    if (trace) logf_("aura: tick");
    uint64_t pawn = get_pawn(); if (!pawn) { if (trace) logf_("aura: no pawn"); return; }
    if (!g_ncont || t - g_aura_scan > AURA_SCAN_MS) {
        if (t < g_aura_retry) return;              // last walk found nothing usable: do not repeat it every tick
        int raw = 0;
        if (!level_walk_now(1, 50)) scan_objects();
        raw = g_ncont;
        fill_positions();
        g_aura_scan = t;
        // The walk reads ~300k game objects and is the most delicate thing this plugin does. When it found no
        // usable container it used to repeat on EVERY 300 ms tick; that is what ended up touching a page the
        // game had just returned to the OS. Nothing usable -> retry in 5 s, and log at most once per 5 s.
        g_aura_retry = t + (g_ncont ? AURA_SCAN_MS : 5000);
        if (trace) logf_("aura: scan -> %d containers (%d usable)", raw, g_ncont);
        if (t - g_aura_log > 5000) { g_aura_log = t; logf_("aura: %d containers, %d with position", raw, g_ncont); }
    }
    double me[3]; get_vec(pawn, A_FN_GETLOC, me);
    int best = -1; double bd = g_aura_r * g_aura_r;
    for (int i = 0; i < g_ncont; i++) {
        if (was_visited(g_cont[i].obj)) continue;
        double dx = g_cont[i].x - me[0], dy = g_cont[i].y - me[1], dz = g_cont[i].z - me[2], d = dx*dx + dy*dy + dz*dz;
        if (d < bd) { bd = d; best = i; }
    }
    if (best < 0) return;
    Cont *c = &g_cont[best];
    if (!plausible(c->obj) || rd64(c->obj + OBJ_CLASS) != c->cls || (rd64(c->obj + 8) & 0x18000)) { if (g_nvis < 512) g_visited[g_nvis++] = c->obj; return; }
    if (trace) logf_("aura: interact %lx at %.0f", c->obj, __builtin_sqrt(bd));
    interact(c->obj);
    if (trace) logf_("aura: interact returned");
    if (g_nvis >= 512) g_nvis = 0;
    g_visited[g_nvis++] = c->obj;
    g_aura_n++;
    if (g_aura_n <= 60) logf_("aura: %lx at %.0f (radius %.0f)", c->obj, __builtin_sqrt(bd), g_aura_r);
}
static int g_tauto; static void tour_tick(void);
static int g_esp = 0;                          // cannon ESP on/off
static int g_esp_plr = 0, g_esp_veh = 0;       // player ESP (name + bot flag) / vehicle ESP (box + tower)
static int g_esp_hp = 1, g_esp_skel = 1, g_esp_chest = 0, g_esp_snap = 0;   // health bars / skeleton / chests / snaplines (0=off,1=bot,2=ctr,3=top)
static int g_esp_box = 1, g_esp_head = 1, g_esp_chams = 0; // player box style (0=off, 1=corner, 2=full) / head dot / chams (0=off,1=outline,2=glow,3=wire)
static int g_esp_plr_dist = 300, g_esp_world_dist = 300;   // ESP max distances in meters
static int g_esp_ammo = 0, g_esp_drop = 0, g_esp_loot = 0;   // world ESP: ammo boxes / supply drops + llamas / loot pickups
static int g_autopick = 0, g_autodoor = 0;
static int esp_any_world(void) { return g_esp || g_esp_veh || g_esp_chest || g_esp_ammo || g_esp_drop || g_esp_loot || g_autopick || g_autodoor; }
static int esp_any(void) { return esp_any_world() || g_esp_plr || g_esp_chams; }
static void esp_tick(void);
static void fov_tick(void);
static void esp_draw(uint64_t cv);
static int hud_draw_wanted_any(void);
static void world_guard(void);
static void match_quick(void);
static void life_gate(void);
static void suspend_all(const char *why);
static int ui_wanted(void);
static int ui_mark(void);
static int install_hud_hook(void);
static uint64_t find_hud(void);
static int g_hud_hooked;
static uint64_t hud_try_ms;
// Everything gameplay-related (ESP, tour, aura, canvas drawing) only runs in a live match with an alive,
// non-spectator local pawn. In the lobby, while dead, or during map travel the features are suspended and
// re-armed automatically when the pawn is back.
static int g_ingame = 0; static uint64_t g_pawn_lost = 0;
#define CTRL_ROT  0x2e0                         // AController::ControlRotation (3 doubles)
#define AIM_PARTS 4
static const char *const AIM_PART_NAME[AIM_PARTS] = { "HEAD", "CHEST", "PELVIS", "NEAREST" };
#define AIM_KEYS 7
static const char *const AIM_KEY_NAMES[AIM_KEYS] = { "L2", "R2", "L1", "R1", "L3", "R3", "ALWAYS" };
static int g_aim = 0, g_aim_key = 0, g_aim_part = 0, g_aim_fov = 12, g_aim_smooth = 1;
static int g_aim_mode = 0, g_aim_bone_off = 0, g_aim_prio = 0;           // 0=Normal 1=Silent | cm Z off | 0=Crosshair 1=Dist
static int g_silent = 0, g_silent_part = 0, g_silent_fov = 45, g_silent_mode = 0; // silent aim (0=ON FIRE, 1=ALWAYS; 180=360deg)
static int g_aim_vis = 1, g_aim_skip_bot = 0, g_aim_skip_dbno = 1, g_team_check = 1; // combat filters
static int g_fov_circle = 1, g_fov_thick = 2, g_fov_col = 0, g_crosshair = 0; // HUD reticle helpers (fov 0=off,1=always,2=ads)
static int g_ch_sz = 10, g_ch_gap = 4, g_ch_thk = 2, g_ch_col = 0, g_dmg_nums = 1;
static int g_enemy_hud = 1, g_hitmarker = 1;                             // nearby enemy counter + center hitmarker/damage popup
static int g_triggerbot = 0, g_trig_mode = 0;                            // 0=ON AIM KEY, 1=ALWAYS
static int g_spinbot = 0, g_spinbot_spd = 720;                           // deg/s
static int g_esp_fill = 0, g_rainbow = 0, g_esp_thick = 2;               // box fill, rainbow cycle, line thickness 1..5
static int g_esp_name = 1, g_esp_dist_lbl = 1, g_arrow_esp = 0, g_clean_lbl = 1;
static int g_vis_col = 0, g_nvis_col = 1, g_snap_thk = 1, g_rgb_chams = 0, g_stencil_id = 2;
static int g_skel_dist = 160, g_name_dist = 300, g_wpn_dist = 200, g_arrow_dist = 300, g_simp_dist = 0;
static int g_loot_dist = 150, g_loot_heal = 1, g_loot_wpn = 1, g_loot_min_rar = 0, g_autopick_r = 280;
static int g_pk_mod = 0, g_pk_mult = 15, g_autopk = 0;                   // pickaxe multiplier (15 = 1.5x .. 50 = 5.0x)
static int g_inst_revive = 0;                                            // auto/instant revive
static int g_esp_wpn = 1, g_esp_kills = 0, g_streamer = 0;               // held weapon, kill count, streamer privacy
static int g_wm_on = 1, g_wm_x = 2, g_wm_y = 2, g_fps_show = 1;          // HUD watermark ON + % screen pos + FPS
static int g_bullet_tp = 1, g_open_bind = 0, g_esp_preview = 1, g_cfg_slot = 0; // v161: BulletTP, Share+Opts default, Preview, Config slot
static uint64_t g_fn_setloc = 0x117b0058ULL, g_fn_iskeydown = 0x11ab67b8ULL, g_cls_proj = 0x135d1798ULL;
static int g_btp_hits = 0;
static uint32_t g_fn_sp_l = 0, g_fn_sp_r = 0;
static int g_menu_scale = 100, g_text_scale = 100, g_menu_pos = 0, g_menu_bg_op = 94; // 0=Custom,1=Center,2=Left,3=Right
static int g_feat_list = 1, g_fl_x = 98, g_fl_y = 2;                     // Active Feature List (ArrayList) + % screen pos
static int g_eh_x = 50, g_eh_y = 2;                                      // Enemy Counter HUD % screen pos
static int g_menu_x = 10, g_menu_y = 14;                                 // Menu % screen pos
static int g_wpn_rate = 100, g_no_overheat = 0;                          // weapon rate % (100..300) + turret overheat off
static int g_veh_fly = 0, g_marker_spd = 4500, g_marker_fly = 0;         // vehicle fly + fly vehicle to map marker
static int g_move_style = 0, g_hold_move = 0;                            // 0=Walk,1=Fly,2=Ghost + keep asserting movement style
static int g_esp_filter = 0, g_show_opened = 1;                          // container filter & searched state toggle
static int g_gfx_res = 100, g_gfx_view = 100, g_console_sel = 0;
static int g_adv_mode = 0, g_adv_tab = 0, g_menu_lvl = 0;                // 2-level nested nav (Main 11 <-> Tools 10 <-> Settings)
static int g_fps_boost = 0, g_fps_shadows = 0, g_fps_foliage = 0;        // Safe PS4 FPS Boost settings
static int g_fps_applied_lvl = -1;
static int g_fps_unlock = 0, g_fps_unlock_applied = -1, g_fps_unlock_cvars = 0; // 0=OFF, 1=120 FPS, 2=UNLIMITED
static int g_fps_orig_saved = 0;
static uint8_t g_fps_orig_eng_flags = 0, g_fps_orig_vsync = 1, g_fps_orig_unlock = 0, g_fps_orig_120 = 0;
static float g_fps_orig_limit = 60.0f;
static volatile int g_live_fps = 0;
#define MAX_SKINS 48
#define SKIN_PARTS 7
typedef struct {
    uint64_t def;
    uint64_t parts[SKIN_PARTS];   // resolved USkinnedAsset* per EFortCustomPartType (0..6)
    uint64_t base_mesh;           // fallback Character.Mesh (+0x2e8)->SkeletalMesh (+0x5d0)
    int nparts;
    char name[28];
} SkinEntry;
static SkinEntry g_skins[MAX_SKINS];
static int g_skin_count = 0, g_skin_sel = 0;
static uint64_t g_skin_orig = 0, g_skin_orig_base = 0;
static uint64_t g_skin_orig_parts[SKIN_PARTS];
static uint64_t g_skin_orig_body = 0, g_skin_pawn = 0;
static int g_skin_swapped = 0;
static void fps_boost_apply(void);
static void fps_unlock_apply(void);
static void skin_collect(void);
static void skin_apply(int idx);
static void skin_reset(void);
static uint64_t g_hit_ms = 0; static float g_hit_dmg = 0.0f; static int g_hit_crit = 0, g_hit_shield = 0;
static int combat_any(void) { return g_aim || g_silent || g_triggerbot || g_spinbot; }
static int g_size_pct = 100, g_self_hidden = 0, g_fast_build = 0, g_turn_pct = 100;
static int g_no_recoil = 0, g_no_spread = 0, g_autofire = 0, g_ads_air = 0;
static int g_cfg_autoload = 1;
static char g_cfg_status[24] = "READY";
static uint64_t g_scale_pawn = 0, g_hid_pawn = 0, g_cur_wpn = 0;
static uint64_t g_build_pc = 0; static float g_tb_int = 0.05f, g_tp_int = 0.15f; static int g_build_mod = 0;
static uint64_t g_turn_pc = 0; static float g_yaw_saved = 2.5f, g_pitch_saved = -1.75f; static int g_turn_mod = 0;
static int g_size_applied = 100, g_hid_applied = 0, g_af_applied = 0, g_ads_air_applied = 0;
static uint64_t g_fn_cur_wpn = 0, g_cls_ranged = 0, g_fn_pc_fov = 0;
static uint64_t g_fn_mesh_vis = 0, g_fn_comp_hide = 0, g_fn_rendered = 0, g_fn_kills = 0;
static int g_fov_applied = 0, g_fov_force = 0, g_wpn_logged = 0, g_fov_fn_tries = 0, g_wpn_fn_tries = 0, g_kills_tries = 0;
static int g_gpvp_tries = 0, g_hide_tries = 0;
static float g_fov_min_orig = 0.0f, g_fov_max_orig = 0.0f; static int g_fov_mm_saved = 0;
static int g_theme = 0, g_mscroll = 0;
static void movement_tick(void);
static void weapon_tick(void);
static uint64_t get_active_weapon(uint64_t pawn);
static uint64_t g_aim_write_last = 0;
static uint64_t g_fn_gpvp = 0, g_fn_hitnotify = 0;  // GetPlayerViewPoint / OnDisplayHitNotify UFunctions
static uint64_t g_gpvp_hits = 0, g_hitnotify_hits = 0;
static int g_fov_chg = 0, g_fov_orig = 0, g_fov_done = 0, g_fov_logged = 0;   // camera FOV changer
static volatile uint64_t g_pad_r2_until = 0;    // keep silent aim alive ~200 ms after the trigger
static volatile uint32_t g_pad_buttons = 0;
static uint64_t g_viewpt_calls = 0, g_viewpt_hits = 0;
static uint64_t g_aim_lock_ps = 0, g_aim_lock_until = 0;
static int g_aim_was = 0;
static int g_hold_on = 0;                       // last aim rotation must keep winning over the game's input
static double g_hold_rot[2];
static double g_silent_prev[3], g_silent_ret_from[3];
static int g_silent_sw = 0, g_silent_returning = 0;
static uint64_t g_silent_ret_start = 0;
static int g_hp_bar_logged = 0;
static int g_aim_locks = 0;                      // v125: aim-lock acquisition log budget (per match)
static uint64_t g_fn_dmg = 0;                    // AFortPlayerController::ClientAddDamageNumber UFunction
static uint64_t g_fn_los = 0;                    // AController::LineOfSightTo UFunction (aimbot visibility)
static int g_los_tries = 0, g_los_log = 0, g_ren_tries = 0;
static int g_dmg_tries = 0, g_dmg_hits = 0;
static int g_skel_logged = 0;                    // skeleton draw log is once per match, never per frame
typedef void (*hn_t)(void *self, float dmg, uint8_t crit, uint8_t fatal, uint8_t shield, uint64_t actor, void *tags, double lx, double ly, double lz);
static hn_t g_hn_orig = 0;
static Detour g_det_hn;
typedef void (*viewpt_t)(void *self, double *loc, double *rot);
static viewpt_t g_viewpt_orig = 0;
// v97: the real silent-aim hook. AFortPlayerController::GetPlayerViewPoint is the virtual the shot
// trace asks for its view; it sits in vtable slot 0x7e8 (verified in the CUSA07022 memory dump:
// APlayerController 0x298078e, FortPlayerController 0x9374f20). The rendered camera does NOT go
// through it - ULocalPlayer::GetViewPoint copies APLayerCameraManager's CameraCachePrivate directly -
// so rewriting only the out rotation leaves the screen exactly where the player is looking.
typedef void (*gvp_nat_t)(void *self, double *loc, double *rot);
static gvp_nat_t g_gvp_nat_orig = 0;
static uint64_t g_gvp_nat_fn = 0, g_gvp_nat_calls = 0;
static int g_view_ok = 0, g_view_bad = 0;       // slot verified once per process
static int g_view_ro = 0;                       // call sites whose rotation is not writable
static void gvp_nat_hook(void *self, double *loc, double *rot);
static void install_gvp_native(void);
static Detour g_det_vp;
static double g_silent_rot[2];                  // pitch/yaw applied only inside ProcessEvent
static double g_silent_proj_spd = 0.0;
static float g_silent_proj_grav = 0.0f;
static int silent_trigger_ok(void);
static double g_silent_pt[3];                   // world position of the silent-aim target
static uint64_t g_fn_firerot = 0, g_fn_projvals = 0, g_fn_projvals_tgt = 0, g_fn_lw_dmg = 0;
static uint64_t g_fn_pawn_tgt = 0, g_fn_pawn_defrot = 0, g_fn_cam_tgt = 0;
static volatile uint32_t g_shot_hits[6];
static int g_fire_stage = 0;                    // 0..3: resolve the shot-path UFunctions one walk per tick
static uint64_t g_fire_try = 0;
static int g_silent_ok = 0, g_silent_applied = 0;
static uint64_t g_lwp_wpn = 0;
static uint64_t g_pcm = 0;                      // APlayerCameraManager (cached by cam_cache_read)
static int g_pov_off = -1;                      // winning CameraCachePrivate offset inside +0x1550
static uint64_t g_fn_suc = 0;                   // APlayerController::ServerUpdateCamera
static int g_suc_tries = 0;
static volatile int g_pad_l2 = 0, g_pad_r2 = 0; // live trigger state, sampled by pad_tick
static volatile uint64_t g_pad_inj_until = 0;
static volatile uint32_t g_pad_inj_btn = 0;
static int g_aim_logged = 0, g_silent_logged = 0;
static int g_silent_bad = 0, g_suc_seen = 0;

// virtual button press (the game's own input path): used to re-enter the cannon after a game-side ejection
static void pad_inject(uint32_t btn, int ms);
static void pad_inject_cancel(void);
static uint64_t g_reseat_next = 0; static int g_reseat_n = 0;
static void reseat_tick(void) {
    if (g_reseat_n >= 8) return;
    uint64_t t = now_ms();
    if (t < g_reseat_next) return;
    g_reseat_next = t + 1800;
    g_reseat_n++;
    pad_inject(ORBIS_PAD_BUTTON_SQUARE, 180);
    logf_("tour: re-seat attempt %d (Square)", g_reseat_n);
}
static void tour_stop_gravity(uint64_t pawn);
static void water_guard_tick(void);
static void seatlock_tick(void);
// Everything that touches the cannon (gravity, collision, velocity, position/rotation) belongs to an ACTIVE
// run only. When no run is flying - stopped, finished, never started - the cannon is a plain vehicle again
// and the plugin writes nothing to it, so driving it by hand behaves exactly like vanilla.
// ---- cannon ghost: hide the cannon we are riding ---------------------------------------------------------
// SetActorHiddenInGame on the VEHICLE actor only (never on the pawn: push cannons keep the character as
// the outer actor, and hiding that would hide the player). No collision change is made, so the cannon
// keeps behaving exactly as before - it just no longer renders in front of the camera while riding/flying.
static uint64_t g_fn_hide = 0;                                 // AActor::SetActorHiddenInGame
static uint64_t g_ghost = 0;                                   // cannon currently hidden by us
static uint64_t g_ghost_t = 0;
static int g_ghost_on = 0;                                     // off by default (removed from UI)

static void cannon_ghost_restore(void) {
    if (!g_ghost) return;
    if (actor_alive(g_ghost) && g_fn_hide) actor_bool(g_ghost, g_fn_hide, 0);
    logf_("cannon: visible again %lx", g_ghost);
    g_ghost = 0;
}
static void cannon_ghost_tick(void) {
    if (!g_ghost_on) { if (g_ghost) cannon_ghost_restore(); return; }   // v126: toggle with "ghost"
    uint64_t t = now_ms();
    if (t - g_ghost_t < 300) return;
    g_ghost_t = t;
    if (!g_ingame) { cannon_ghost_restore(); return; }
    uint64_t pawn = pawn_fast();
    uint64_t veh = pawn ? get_vehicle(pawn) : 0;
    if (!veh || veh == pawn || !is_cannon(veh)) { cannon_ghost_restore(); return; }
    if (veh == g_ghost) return;
    cannon_ghost_restore();
    if (!g_fn_hide) return;
    actor_bool(veh, g_fn_hide, 1);
    g_ghost = veh;
    logf_("cannon: hidden in game %lx", veh);
}

// ---- anti cannon kick: put the local player straight back in the seat --------------------------------
// The title ejects the rider on its own in a few situations that this plugin provokes (seat validation after
// a teleport, the physics wake-up of a hidden/no-clip vehicle, damage while flying). Fighting the ejection
// function would only desync the client from the server, so the seat is reclaimed through the game's own
// input path instead: while the cannon is still next to the player, Square is injected until the game seats
// him again. It only runs while a cannon was occupied a moment ago, gives up after 8 s or when the player
// walks away, and stands down immediately when the player presses Square himself (he wants to get out).
static int g_kickguard = 1;                       // menu / 'kickguard' command
static uint64_t g_kg_veh = 0;                     // cannon we are watching
static uint64_t g_kg_seen = 0;                    // last time the player was actually seated in it
static uint64_t g_kg_next = 0;                    // next Square injection
static uint64_t g_kg_t = 0;                       // tick throttle
static uint64_t g_kg_pawn = 0;
static volatile uint64_t g_pad_sq_ms = 0;         // last real Square press, sampled by pad_tick
static int g_kg_tries = 0, g_kg_logged = 0, g_kg_out = 0;

static void kick_guard_forget(void) {
    g_kg_veh = 0; g_kg_seen = 0; g_kg_tries = 0; g_kg_logged = 0;
}
static void kick_guard_tick(void) {
    if (!g_kickguard) { if (g_kg_veh) kick_guard_forget(); return; }
    uint64_t t = now_ms();
    if (t - g_kg_t < 200) return;                 // 5 Hz is enough: seat loss is reported within a frame or two
    g_kg_t = t;
    if (!g_ingame) { kick_guard_forget(); return; }
    uint64_t pawn = pawn_fast();
    if (!pawn || !actor_alive(pawn)) { kick_guard_forget(); return; }
    if (pawn != g_kg_pawn) { kick_guard_forget(); g_kg_pawn = pawn; }
    uint64_t veh = get_vehicle(pawn);             // Controller/Pawn.GetVehicleActor()
    if (!veh && is_cannon(pawn)) veh = pawn;      // push cannons keep the character as the outer actor
    if (veh && is_cannon(veh)) {                  // seated: remember which cannon to reclaim
        if (g_kg_veh != veh) {
            kick_guard_forget();
            logf_("kick: guarding cannon %lx", veh);
        }
        g_kg_veh = veh; g_kg_seen = t; g_kg_tries = 0;
        if (g_kg_out) { g_kg_out = 0; logf_("kick: seated again in cannon %lx", veh); }
        return;
    }
    if (!g_kg_veh) return;
    if (!actor_alive(g_kg_veh) || !is_cannon(g_kg_veh)) { kick_guard_forget(); return; }
    if (t - g_kg_seen > 8000) {                   // the player really left (or died): stop pushing Square
        logf_("kick: out of the cannon for 8 s - standing down");
        kick_guard_forget(); return;
    }
    if (g_pad_sq_ms && t - g_pad_sq_ms < 1500) {  // the player pressed Square himself: let him out
        logf_("kick: Square by the player - standing down");
        kick_guard_forget(); return;
    }
    double a2[3], b2[3];
    if (actor_pos(pawn, a2) && actor_pos(g_kg_veh, b2)) {
        double dx = a2[0] - b2[0], dy = a2[1] - b2[1], dz = a2[2] - b2[2];
        if (dx * dx + dy * dy + dz * dz > 1200.0 * 1200.0) { kick_guard_forget(); return; }   // walked away
    }
    if (t < g_kg_next) return;
    if (g_kg_tries >= 40) {
        logf_("kick: gave up after %d attempts", g_kg_tries);
        kick_guard_forget(); return;
    }
    g_kg_next = t + 250;
    g_kg_tries++;
    g_kg_out = 1;
    if (!g_kg_logged) { g_kg_logged = 1; logf_("kick: ejected - re-seating via Square (cannon %lx)", g_kg_veh); }
    pad_inject(ORBIS_PAD_BUTTON_SQUARE, 150);
}
static void flight_guard(void) {
    if (g_tauto || g_player_fly) return;
    if (!g_grav_zeroed && !g_nograv_n && !g_noclip_n) return;
    logf_("fly: no run active - gravity/collision restored (pawn %lx, veh %d, noclip %d)", get_pawn(), g_nograv_n, g_noclip_n);
    tour_stop_gravity(0);
}
static void umg_ensure(void);
static void share_options_poll_gt(void);
static void auto_tick(void) {
    ph(PH_TICK);
    life_gate();                                        // death / lobby: suspend before anything else
    match_quick();
    if (g_open_bind == 0) share_options_poll_gt();
    ph(PH_WORLD);
    world_guard();
    ph(PH_TICK);
    // The HUD hook is removed while nothing needs drawing (see hud_render_hook); put it back the moment a
    // feature asks for it again. Only this branch costs a clock read, and only while it is unhooked.
    if (!g_hud_hooked && ui_wanted()) {
        uint64_t n = now_ms();
        if (n - hud_try_ms > 250) {
            hud_try_ms = n;
            if (resolve_pc()) { find_hud(); install_hud_hook(); }
        }
    }
    umg_ensure();
    if (!g_ingame) { sub("idle"); ph(PH_IDLE); return; }             // lobby / dead / travelling: no ESP, no aim, no tour
    sub("auto:ghost"); cannon_ghost_tick();
    kick_guard_tick();
    water_guard_tick();
    seatlock_tick();
    flight_guard();
    sub("auto:move"); movement_tick();
    sub("auto:wpn"); weapon_tick();
    if (g_fov_chg || (g_fov_orig && !g_fov_done)) { sub("auto:fov"); fov_tick(); }   // also run once to restore on OFF
    if (esp_any() || combat_any() || hud_draw_wanted_any()) { ph(PH_ESP); sub("auto:esp"); esp_tick(); }
    if (g_tauto) { ph(PH_TOUR); sub("auto:tour"); tour_tick(); sub("idle"); ph(PH_IDLE); return; }
    if (g_aura) { ph(PH_ESP); sub("auto:aura"); aura_tick(); }
    sub("idle"); ph(PH_IDLE);
}


// ---- tour: fly to every chest, open it, and keep flying ------------------------------------------------
// There is no snap teleport anywhere in the tour: every move is a flight step (see fly_step), the pawn's
// gravity and the vehicle's physics gravity are switched off for the WHOLE run, and both are restored once
// the run ends. The cannon is never "parked": after a chest is opened the run keeps holding the flight
// (gravity off, collisions off) for one short dwell and then goes straight on to the next chest, so being
// on the cannon never turns the flight off. Every chest is checked with ABuildingContainer::IsAlreadySearched
// before we spend the trip.
static double g_tour[512][3]; static uint64_t g_tobj[512], g_tcls[512];
static uint64_t g_tstep = TOUR_STEP_MS;
static int g_tn = 0, g_ti = 0, g_tphase = 0, g_tauto = 0, g_topen = 0, g_tskip = 0, g_tret = 0;
static int g_tmode = 0;                     // 0 = chest tour, 1 = plain goto (cannon), 2 = player tower
static uint64_t g_tnext = 0, g_tchest = 0;
static int g_instant = 0;                   // 1 = instant teleport mode: no flight, one physics teleport per chest
static int g_tp_tries = 0;                  // instant mode: teleport attempts for the current chest (max 8)
static double g_thome[3]; static int g_have_home = 0; static int g_flyn = 0; static uint64_t g_tpawn = 0;
static double g_last_good[3]; static int g_have_good = 0;
// hover: after arriving at a chest the pawn keeps "flying" in place (gravity still off, velocity pinned to 0)
// until the next chest starts streaming in, so it never sinks, slides or falls off the chest between stops.
static double g_hover[3]; static int g_hover_ok = 0; static uint64_t g_hover_next = 0;
// ---- tower: the same engine, but the targets are players ------------------------------------------------
// Every leg parks the cannon g_tower_h units straight above one player, nearest first, and the dwell keeps
// tracking that player so the cannon stays above them while they move. FLY / INSTANT and the stop time are
// the chest tour's own settings, so both modes behave exactly like the chest run.
#define TOWER_MAX   64
#define TOWER_H_DEF 900                           // default height above the player (uu)
static int g_tower = 0, g_tower_h = TOWER_H_DEF;  // run armed / height above the player
static uint64_t g_track = 0;                      // player pawn the current dwell is sitting above
static char g_tnm[TOWER_MAX][26];                 // target names, copied when the list is built
static void players_refresh(void);                // the ESP owns the player list and its live positions
static void players_positions(void);
static void tower_build(uint64_t pawn);           // defined with the ESP, where Plr/g_plr live
static void do_tower_start(void);
static void do_tower_stop(void);
static void tour_stop_gravity(uint64_t pawn);
// ---- water guard: keep the cannon out of the water -------------------------------------------------------
// AFortAthenaVehicle throws the rider out (and kills the hull) once it sits in water deep enough - the
// vehicle blueprint gets AFortAthenaVehicle::OnWaterTooDeep() for that. Letting that happen and only
// re-seating afterwards is pointless when the cannon is already gone, so the hull is kept dry instead.
// Two SDK-true offsets and two native helpers make the state readable without guessing:
//   WaterLevel        @0x0e94 (float)  world Z of the water surface the hull overlaps
//   WaterOverlapCount @0x0e98 (int32)  0 = hull not in water
//   IsInWater() / GetWaterLevel()      resolved by name on the cannon class (fallback when the fields are 0)
// While the local player rides a cannon that reports water, the hull - and the rider attached to it - is
// teleported just above the surface; the flight/hover height is raised in the same tick so nothing drags
// it back in. Nothing is written while the cannon is dry, and the whole guard can be switched off.
static int g_waterguard = 0;
static uint64_t g_wg_t = 0, g_wg_log = 0, g_wg_veh = 0, g_wg_rt = 0;
static uint64_t g_fn_isinwater = 0, g_fn_waterlvl = 0, g_fn_waterdeep = 0;
static int g_wg_res = 0, g_wg_logx = 0, g_wg_lift = 0;

static int veh_water_state(uint64_t veh, double *surf) {
    if (fast_ok(veh + VEH_WATER_LEVEL, 8)) {                 // cheap path: the vehicle's own bookkeeping
        uint64_t w = frd64(veh + VEH_WATER_LEVEL);
        float wl; memcpy(&wl, &w, 4);
        int32_t cnt = (int32_t)(uint32_t)(w >> 32);
        if (wl == wl && wl > -60000.f && wl < 60000.f && cnt > 0) { *surf = (double)wl; return 1; }
    }
    if (g_fn_isinwater) {                                    // fallback: ask the vehicle
        uint8_t p[32] __attribute__((aligned(16))); memset(p, 0, sizeof p);
        call_pe2(veh, g_fn_isinwater, p);
        if (!p[0]) return 0;
        if (g_fn_waterlvl) {
            uint8_t q[32] __attribute__((aligned(16))); memset(q, 0, sizeof q);
            call_pe2(veh, g_fn_waterlvl, q);
            float f; memcpy(&f, q, 4);
            if (f == f && f > -60000.f && f < 60000.f) { *surf = (double)f; return 1; }
        }
        *surf = 0.0; return 1;
    }
    return 0;
}
static void water_guard_tick(void) {
    if (!g_waterguard) { g_wg_veh = 0; g_wg_lift = 0; return; }
    uint64_t t = now_ms();
    if (t - g_wg_t < 200) return;                             // 5 Hz: the hull state only changes while moving
    g_wg_t = t;
    if (!g_ingame) { g_wg_veh = 0; g_wg_lift = 0; return; }
    uint64_t pawn = pawn_fast();
    if (!pawn) return;
    uint64_t veh = get_vehicle(pawn);                         // Controller/Pawn.GetVehicleActor()
    if (!veh || veh == pawn || !is_cannon(veh) || !actor_alive(veh)) { g_wg_veh = 0; g_wg_lift = 0; return; }
    g_wg_veh = veh;                                           // pe_hook swallows OnWaterTooDeep for this actor
    if (!g_wg_res && t - g_wg_rt > 1500) {                     // one GObjects walk per 1.5 s until it lands
        g_wg_rt = t;
        const char *nm[3] = { "IsInWater", "GetWaterLevel", "OnWaterTooDeep" };
        uint64_t o[3] = { 0, 0, 0 };
        find_methods_on(frd64(veh + OBJ_CLASS), nm, o, 3);
        g_fn_isinwater = o[0]; g_fn_waterlvl = o[1]; g_fn_waterdeep = o[2];
        g_wg_res = (g_fn_isinwater || g_fn_waterdeep) ? 1 : 0;
        logf_("water: guard armed (IsInWater %lx, level %lx, tooDeep %lx)", g_fn_isinwater, g_fn_waterlvl, g_fn_waterdeep);
    }
    double surf = 0;
    if (!veh_water_state(veh, &surf)) { g_wg_lift = 0; return; }
    double p[3];
    if (!actor_pos(veh, p)) return;
    double want = surf + 320.0;                               // hull above the surface, rider comes with it
    if (p[2] >= want) return;
    if (!g_wg_lift || t - g_wg_log > 2000) {
        g_wg_log = t; g_wg_lift = 1;
        logf_("water: lifting cannon out of the water (surface %.0f, hull %.0f -> %.0f)", surf, p[2], want);
    }
    if (g_flypos_ok && g_flypos[2] < want) g_flypos[2] = want;
    if (g_hover_ok && g_hover[2] < want) g_hover[2] = want;    // otherwise the next hover tick pulls it back in
    teleport_pawn(pawn, p[0], p[1], want);
}
// ---- seat lock: nothing the game calls may take the local player out of the cannon ------------------------
// The water guard only covers the one water path. This is the blanket version: every UFunction this title
// uses to eject a rider is resolved by name once per cannon and swallowed while the player is seated.
//   vehicle side : EjectAllPlayers, EjectPlayerPawn(InPawn), EjectSeat(Index), OnPawnExitVehicle(Pawn, ...)
//   pawn side    : ServerOnExitVehicle, ServerVehicleEjectForZiplining
//   controller   : ServerAttemptExitVehicle
// Only calls that target the cannon we ride / our own pawn / our own controller are touched; every other
// vehicle in the match keeps its exact engine behaviour. The player keeps control: a real Square press opens
// a 1.5 s window in which the exit calls are let through (the guard's own injected Square never counts,
// because g_pad_sq_ms is only sampled from the untouched pad state).
#define SL_VEH_N   4
#define SL_PAWN_N  2
#define SL_PC_N    1
static int g_seatlock = 0;
static uint64_t g_sl_t = 0, g_sl_veh_act = 0, g_sl_pawn_act = 0, g_sl_pc_act = 0;
static uint64_t g_sl_veh_fn[SL_VEH_N], g_sl_pawn_fn[SL_PAWN_N], g_sl_pc_fn[SL_PC_N];
static int g_sl_stage = 0, g_sl_blocks = 0;
static const char *const SL_VEH_NAMES[SL_VEH_N] = { "EjectAllPlayers", "EjectPlayerPawn", "EjectSeat", "OnPawnExitVehicle" };
static const char *const SL_PAWN_NAMES[SL_PAWN_N] = { "ServerOnExitVehicle", "ServerVehicleEjectForZiplining" };
static const char *const SL_PC_NAMES[SL_PC_N] = { "ServerAttemptExitVehicle" };

static int sl_has(const uint64_t *v, int n, uint64_t fn) {
    for (int i = 0; i < n; i++) if (v[i] && v[i] == fn) return 1;
    return 0;
}
// called for every ProcessEvent: a handful of compares, a clock read only when the function matches
static int seatlock_block(uint64_t self, uint64_t fn) {
    if (!g_seatlock || !self || !fn) return 0;
    int hit = 0;
    if (g_sl_veh_act && self == g_sl_veh_act && sl_has(g_sl_veh_fn, SL_VEH_N, fn)) hit = 1;
    else if (g_sl_pawn_act && self == g_sl_pawn_act && sl_has(g_sl_pawn_fn, SL_PAWN_N, fn)) hit = 1;
    else if (g_sl_pc_act && self == g_sl_pc_act && sl_has(g_sl_pc_fn, SL_PC_N, fn)) hit = 1;
    if (!hit) return 0;
    if (g_pad_sq_ms && now_ms() - g_pad_sq_ms < 1500) return 0;   // he pressed Square himself: let him out
    if (g_sl_blocks < 24) { g_sl_blocks++; logf_("seat: blocked ejection call on %lx (fn %lx)", self, fn); }
    return 1;
}
static void seatlock_tick(void) {
    if (!g_seatlock) { g_sl_veh_act = g_sl_pawn_act = g_sl_pc_act = 0; g_sl_stage = 0; return; }
    uint64_t t = now_ms();
    if (t - g_sl_t < 250) return;
    g_sl_t = t;
    if (!g_ingame) { g_sl_veh_act = g_sl_pawn_act = g_sl_pc_act = 0; g_sl_stage = 0; return; }
    uint64_t pawn = pawn_fast();
    uint64_t veh = pawn ? get_vehicle(pawn) : 0;
    if (!pawn || !veh || veh == pawn || !is_cannon(veh) || !actor_alive(veh)) {
        g_sl_veh_act = g_sl_pawn_act = g_sl_pc_act = 0; g_sl_stage = 0; return;
    }
    g_sl_veh_act = veh; g_sl_pawn_act = pawn; g_sl_pc_act = g_pc;
    if (g_sl_stage >= 3) return;
    static uint64_t next = 0;
    if (t < next) return;                       // one GObjects walk per 700 ms, never a stall
    next = t + 700;
    if (g_sl_stage == 0) {                      // cannon: the four ejection entry points
        uint64_t o[SL_VEH_N] = { 0, 0, 0, 0 };
        find_methods_on(frd64(veh + OBJ_CLASS), SL_VEH_NAMES, o, SL_VEH_N);
        for (int i = 0; i < SL_VEH_N; i++) g_sl_veh_fn[i] = o[i];
        g_sl_stage = 1;
        return;
    }
    if (g_sl_stage == 1) {                      // our pawn: the two exit RPCs
        uint64_t o[SL_PAWN_N] = { 0, 0 };
        find_methods_on(frd64(pawn + OBJ_CLASS), SL_PAWN_NAMES, o, SL_PAWN_N);
        for (int i = 0; i < SL_PAWN_N; i++) g_sl_pawn_fn[i] = o[i];
        g_sl_stage = 2;
        return;
    }
    {                                           // our controller: the "let me out" request
        uint64_t o[SL_PC_N] = { 0 };
        if (g_pc) find_methods_on(frd64(g_pc + OBJ_CLASS), SL_PC_NAMES, o, SL_PC_N);
        g_sl_pc_fn[0] = o[0];
    }
    g_sl_stage = 3;
    logf_("seat: lock armed (veh %lx/%lx/%lx/%lx pawn %lx/%lx pc %lx)", g_sl_veh_fn[0], g_sl_veh_fn[1],
          g_sl_veh_fn[2], g_sl_veh_fn[3], g_sl_pawn_fn[0], g_sl_pawn_fn[1], g_sl_pc_fn[0]);
}
static void tour_hover(uint64_t t) {
    if (!g_hover_ok || !g_tauto) return;
    if (t < g_hover_next) return;
    g_hover_next = t + FLY_STEP_MS;                                  // every tick (~60 Hz), not "only on drift"
    uint64_t pawn = get_pawn();
    if (!pawn || pawn != g_tpawn) return;
    static uint64_t hov_bad_t = 0;
    if (!cannon_ok(pawn)) {                                          // a short GetVehicleActor miss is NOT "left the
        if (!hov_bad_t) hov_bad_t = t;                               // cannon": while a chest streams in it can fail
        if (t - hov_bad_t < 1200) return;                            // for a moment - keep flying straight through
        hov_bad_t = 0;
        g_hover_ok = 0;
        tour_stop_gravity(pawn);                                     // really out: gravity + collisions back
        logf_("tour: hover off (not in a cannon)");
        return;
    }
    hov_bad_t = 0;
    if (g_tmode == 2 && g_track) {                                   // tower: stay above the player, not the spot
        double v[3];
        if (actor_alive(g_track) && actor_pos(g_track, v) && in_world(v[0], v[1], v[2])) {
            g_hover[0] = v[0]; g_hover[1] = v[1]; g_hover[2] = v[2] + (double)g_tower_h;
        } else g_track = 0;                                          // died mid-dwell: hold the last spot
    }
    fly_hold(pawn);                                                  // kill any velocity the engine added
    teleport_pawn(pawn, g_hover[0], g_hover[1], g_hover[2]);          // ALWAYS set position AND rotation while in the
                                                                     // cannon: the game can never drift or unseat us
}

static void tour_recover(uint64_t pawn) {                            // emergency: back to the last known-good spot
    if (g_have_good) { logf_("tour: recovering to last good %.0f %.0f %.0f", g_last_good[0], g_last_good[1], g_last_good[2]); teleport_pawn(pawn, g_last_good[0], g_last_good[1], g_last_good[2]); }
    else if (g_have_home) { logf_("tour: recovering to home"); teleport_pawn(pawn, g_thome[0], g_thome[1], g_thome[2]); }
}
static void tour_stop_gravity(uint64_t pawn) {
    fly_gravity(pawn, 0);                                            // character gravity
    fly_nograv_all(1);                                               // vehicle physics gravity
    fly_noclip_all();                                                // collisions back on
}
static void do_tour_start(int limit, int ret_home) {
    find_super_off();
    fly_gravity(0, 0); fly_nograv_all(1); fly_noclip_all();          // a previous run may have left physics off
    uint64_t pawn = get_pawn(); if (!pawn) { logf_("tour: no pawn"); return; }
    get_vec(pawn, A_FN_GETLOC, g_thome);
    g_have_home = in_world(g_thome[0], g_thome[1], g_thome[2]);
    if (!g_have_home) logf_("tour: home position not readable, the run will not return home");
    g_tret = ret_home && g_have_home;
    g_have_good = 0;
    g_track = 0;
    g_flyn = 0;
    g_flypos_ok = 0;
    g_hover_ok = 0;
    g_tmode = 0;
    rotation_forget(); g_reseat_n = 0; g_reseat_next = 0;
    if (!level_walk_now(1, 80)) { scan_objects(); fill_positions(); }
    uint64_t saved[512]; int ns = g_nvis; memcpy(saved, g_visited, sizeof saved); if (!limit) g_nvis = 0;
    double cur[3] = { g_thome[0], g_thome[1], g_thome[2] }; int n = 0;
    for (int k = 0; k < g_ncont && n < 512 && (!limit || n < limit); k++) {
        int b = nearest(cur, 1); if (b < 0) break;
        g_tour[n][0] = g_cont[b].x; g_tour[n][1] = g_cont[b].y; g_tour[n][2] = g_cont[b].z;
        g_tobj[n] = g_cont[b].obj; g_tcls[n] = g_cont[b].cls; n++;
        if (g_nvis < 512) g_visited[g_nvis++] = g_cont[b].obj;
        cur[0] = g_cont[b].x; cur[1] = g_cont[b].y; cur[2] = g_cont[b].z;
    }
    if (!limit) { memcpy(g_visited, saved, sizeof saved); g_nvis = ns; }
    g_tn = n; g_ti = 0; g_tphase = 0; g_topen = 0; g_tskip = 0; g_tauto = n > 0; g_tnext = now_ms();
    g_tpawn = pawn;
    logf_("tour: %d chests, %s mode (%.0f ms at each chest)%s", n, g_instant ? "INSTANT teleport" : "continuous flight",
          g_tstep / 1.0, ret_home ? ", back home" : "");
    if (!g_have_tpl) logf_("tour: no interact call learned yet - open one chest by hand first");
}
static void tour_tick(void) {
    uint64_t t = now_ms();
    if (t < g_tnext) { tour_hover(t); return; }
    uint64_t pawn = get_pawn();
    if (!pawn) { g_tauto = 0; g_tower = 0; g_tmode = 0; g_track = 0; tour_stop_gravity(0); logf_("tour: pawn lost, stopped"); return; }
    if (pawn != g_tpawn) {                                           // respawned / new pawn: never fly from the old spot
        logf_("tour: pawn changed (%lx -> %lx), resyncing", g_tpawn, pawn);
        g_tpawn = pawn; g_flypos_ok = 0; g_flyn = 0; g_tphase = 0; g_have_good = 0; g_hover_ok = 0;
        fly_gravity(pawn, 1);
        g_tnext = t; return;
    }

    if (g_ti >= g_tn && g_tauto && g_tmode == 2 && g_tower && g_tphase != 4) {   // tower: a pass is done, refresh and go again
        tower_build(pawn);
        if (g_tn) {
            static uint64_t pass_log = 0;
            if (t - pass_log > 5000) { pass_log = t; logf_("tower: pass done, %d players again", g_tn); }
            g_tnext = t; return;
        }
        g_tower = 0;                                                            // nobody left: go home
        if (g_tret && g_have_home) { g_tauto = 1; g_ti = g_tn; g_tphase = 4; g_tnext = t; logf_("tower: no players left, flying home"); return; }
    }
    if (g_ti >= g_tn && g_tauto && g_tret && g_tphase != 4 && g_tmode != 1) {   // last target: fly home instead of jumping
        g_tphase = 4;
        fly_sync(pawn);
        g_tnext = t;
        if (g_tmode == 2) logf_("tower: run done, flying home");
        else logf_("tour: %d chests done, flying home", g_topen);
        return;
    }
    if (g_ti >= g_tn) {
        if (g_tphase == 4 && g_instant) {                            // instant mode: jump home, no flight
            uint64_t hv = get_vehicle(pawn);
            fly_gravity(pawn, 1);
            if (hv) fly_nograv(hv, 1);
            fly_noclip(pawn, 1);
            if (hv) fly_noclip(hv, 1);
            fly_hold(pawn);
            teleport_pawn(pawn, g_thome[0], g_thome[1], g_thome[2] + TP_LIFT);
            g_flypos[0] = g_thome[0]; g_flypos[1] = g_thome[1]; g_flypos[2] = g_thome[2] + TP_LIFT; g_flypos_ok = 1;
            logf_("tour: home (instant)");
        }
        else if (g_tphase == 4) {
            if (!fly_step(pawn, g_thome[0], g_thome[1], g_thome[2], 90.0)) {
                if (++g_flyn % 10 == 0) fly_resync(pawn);
                g_tnext = t + FLY_STEP_MS; return;
            }
            logf_("tour: home");
        }
        g_tphase = 0; g_tauto = 0; g_tower = 0; g_track = 0; g_hover_ok = 0;
        tour_stop_gravity(pawn);                                     // always give gravity back
        if (g_tret && g_have_home) logf_("%s back at the start position (%.0f %.0f %.0f)",
                                         g_tmode == 2 ? "tower:" : "tour:", g_thome[0], g_thome[1], g_thome[2]);
        if (g_tmode == 1) { logf_("gotocannon: arrived (%.0f %.0f %.0f)", g_flypos[0], g_flypos[1], g_flypos[2]);  g_tmode = 0; return; }
        if (g_tmode == 2) logf_("tower: done, %d players visited%s", g_tn, g_tret ? ", back home" : "");
        else logf_("tour: done, %d opened, %d already open, %d points%s", g_topen, g_tskip, g_tn, g_tret ? ", back home" : "");
        g_tmode = 0;
        return;
    }
    if (g_tphase != 4 && g_tmode != 1 && !cannon_ok(pawn)) {       // paused: try to seat the player again ourselves
        reseat_tick();
        if (g_grav_zeroed || g_nograv_n || g_noclip_n) tour_stop_gravity(pawn);   // not flying: cannon back to normal
        g_tnext = t + 800; return;
    }
    g_reseat_n = 0;
    g_track = 0;                                                     // a new leg: stop tracking the last player
    double *p = g_tour[g_ti];
    uint64_t o = g_tobj[g_ti];
    if (g_tmode == 2 && g_tphase == 0) {                             // tower: chase the player, not the stale point
        double v[3];
        if (!o || !actor_alive(o) || !actor_pos(o, v) || !in_world(v[0], v[1], v[2])) { g_ti++; g_tnext = t; return; }
        p[0] = v[0]; p[1] = v[1]; p[2] = v[2] + (double)g_tower_h - TP_LIFT;
    }

    if (g_tphase == 0) {                                             // validate the point, then the chest checker
        g_tchest = t;
        if (g_tmode == 1) {                                          // plain goto: no chest, no cannon gate
            if (!in_world(p[0], p[1], p[2])) { g_ti++; g_tnext = t; return; }
            fly_sync(pawn); g_flyn = 0; g_hover_ok = 0;
            hold_rotation(pawn);                                     // keep the facing this leg started with
            fly_gravity(pawn, 1);
            uint64_t v = get_vehicle(pawn);
            if (v) fly_nograv(v, 1);
            fly_noclip(pawn, 1);
            if (v) fly_noclip(v, 1);
            g_tp_tries = 0;
            g_tphase = 1; g_tnext = t; return;
        }
        if (g_tmode != 2) {                                          // chest-only checks
            if (!(plausible(o) && rd64(o + OBJ_CLASS) == g_tcls[g_ti] && !(rd64(o + 8) & 0x18000)) || !in_world(p[0], p[1], p[2])) {
                // The actor streamed out while we were far away. Re-finding it means a full GObjects walk, which is a
                // visible hitch in the middle of the flight - the one thing that used to make the tour stutter. Skip
                // the point instead; the run has 100+ of them and the chest is gone from the stream anyway.
                o = 0;
            }
            if (!o || !in_world(p[0], p[1], p[2])) { logf_("tour: %d/%d no chest near point", g_ti + 1, g_tn); g_ti++; g_tnext = t; return; }
            if (chest_open(o)) {                                     // already looted: skip it without a detour
                g_tobj[g_ti] = 0; g_tskip++; g_ti++; g_tnext = t;
                if (g_tskip <= 8 || (g_tskip % 25) == 0) logf_("tour: %d/%d chest %lx already open, skipped (%d so far)", g_ti, g_tn, o, g_tskip);
                return;
            }
        }
        fly_sync(pawn); g_flyn = 0; g_hover_ok = 0;
        hold_rotation(pawn);                                         // keep the facing this leg started with
        if (!in_world(g_flypos[0], g_flypos[1], g_flypos[2])) {
            logf_("tour: %d/%d pawn position unreadable, skipped", g_ti + 1, g_tn);
            g_ti++; g_tnext = t + 200; return;
        }
        if (g_tmode != 2) {                                          // chest-only sanity checks
            if (p[2] < -2500.0) {                                    // chest under the island floor: teleporting there kills the player
                logf_("tour: %d/%d chest at %.0f z is under the map, skipped", g_ti + 1, g_tn, p[2]);
                g_ti++; g_tnext = t; return;
            }
            if (p[2] < g_flypos[2] - 8000.0) {                       // chest far below us: almost certainly under the map
                logf_("tour: %d/%d chest %.0f uu below the player, skipped", g_ti + 1, g_tn, g_flypos[2] - p[2]);
                g_ti++; g_tnext = t; return;
            }
        }
        fly_gravity(pawn, 1);                                        // character gravity off
        uint64_t veh = get_vehicle(pawn);
        if (veh) fly_nograv(veh, 1);                                 // vehicle physics gravity off + velocity 0
        fly_noclip(pawn, 1);                                         // no collision walls/terrain while flying
        if (veh) fly_noclip(veh, 1);
        g_tp_tries = 0;
        g_tphase = 1; g_tnext = t; return;
    }

    if (g_tphase == 1 && g_instant) {                                // instant mode: straight physics teleport
        if (g_tp_tries >= 8) {                                       // the game refused 8 times: give up on this chest
            logf_("tour: %d/%d instant teleport refused, skipped", g_ti + 1, g_tn);
            tour_recover(pawn);
            g_ti++; g_tphase = 0; g_tnext = t; return;
        }
        g_tp_tries++;
        // the same physics state the flight uses: no gravity on the character, no gravity + no collisions on
        // the cannon, no residual velocity. Re-asserted every attempt because the game can reset them.
        fly_gravity(pawn, 1);
        uint64_t iv = get_vehicle(pawn);
        if (iv) { fly_nograv(iv, 1); fly_noclip(iv, 1); }
        fly_noclip(pawn, 1);
        fly_hold(pawn);
        teleport_pawn(pawn, p[0], p[1], p[2] + TP_LIFT);              // position AND frozen rotation, physics teleport
        g_flypos[0] = p[0]; g_flypos[1] = p[1]; g_flypos[2] = p[2] + TP_LIFT; g_flypos_ok = 1; g_fly_t = t;
        g_tphase = 2; g_tnext = t + 90;                               // verify the landing on the next step
        return;
    }

    if (g_tphase == 1) {                                             // fly: one short hop per step, no snap
        if (t - g_tchest > 15000) {                                  // teleports rejected (no cannon / anti-cheat): drop it
            logf_("tour: %d/%d fly timed out at %.0f %.0f %.0f", g_ti + 1, g_tn, p[0], p[1], p[2]);
            tour_recover(pawn);
            g_ti++; g_tphase = 0; g_tnext = t; return;
        }
        if (fly_step(pawn, p[0], p[1], p[2] + TP_LIFT, 90.0)) {
            g_hover[0] = p[0]; g_hover[1] = p[1]; g_hover[2] = p[2] + TP_LIFT;
            g_hover_ok = 1; g_hover_next = t;
            g_tphase = 2; g_tnext = t + FLY_SETTLE_MS; return;
        }
        if (++g_flyn % 10 == 0) {
            fly_resync(pawn);
            static uint64_t fl_bad_t = 0;
            if (g_tmode == 0 && g_need_cannon && !cannon_ok(pawn)) {  // ejected mid-flight: freeze the run (do not keep
                if (!fl_bad_t) fl_bad_t = t;                          // teleporting a cannon nobody rides)
                if (t - fl_bad_t < 700) { g_tnext = t + FLY_STEP_MS; return; }   // give a streaming hiccup time
                fl_bad_t = 0;
                logf_("tour: ejected mid-flight - pausing to re-enter the cannon");   // teleporting a cannon nobody rides)
                g_tphase = 0; g_hover_ok = 0; g_flyn = 0; g_flypos_ok = 0;
                tour_stop_gravity(pawn);
                g_tnext = t + 400;
                return;
            }
        }
        g_tnext = t + FLY_STEP_MS; return;
    }

    {                                                                 // phase 2: verify the landing, then open it
        double pp[3]; get_vec(pawn, A_FN_GETLOC, pp);
        double dx = p[0] - pp[0], dy = p[1] - pp[1], dz = (p[2] + TP_LIFT) - pp[2];
        double d = __builtin_sqrt(dx*dx + dy*dy + dz*dz);
        int under = (pp[2] < p[2] - 1200.0) || (pp[2] < -3000.0 && p[2] > -1000.0);   // fell through the floor
        if (!in_world(pp[0], pp[1], pp[2]) || d > 6000.0 || under) {
            if (g_instant && g_tp_tries < 8) { g_tphase = 1; g_tnext = t + 60; return; }
            if (!g_instant && g_tp_tries < 3) {
                g_tp_tries++;
                fly_hold(pawn);
                teleport_pawn(pawn, p[0], p[1], p[2] + TP_LIFT);
                g_hover[0] = p[0]; g_hover[1] = p[1]; g_hover[2] = p[2] + TP_LIFT;
                g_hover_ok = 1; g_hover_next = t;
                g_tnext = t + 45;
                return;
            }
            logf_("tour: %d/%d bad landing (pawn %.0f %.0f %.0f, chest %.0f %.0f %.0f, %.0f uu%s)",
                  g_ti + 1, g_tn, pp[0], pp[1], pp[2], p[0], p[1], p[2], d, under ? ", UNDER THE MAP" : "");
            tour_recover(pawn);
            g_ti++; g_tphase = 0; g_tnext = t + 400; return;
        }
        g_last_good[0] = pp[0]; g_last_good[1] = pp[1]; g_last_good[2] = pp[2]; g_have_good = 1;
        // keep flying: gravity stays off, the cannon keeps its noclip, and hover pins position AND rotation
        // every tick - the run never "lands" (landing is what un-flew the cannon and ejected the player).
        g_hover[0] = pp[0]; g_hover[1] = pp[1]; g_hover[2] = pp[2]; g_hover_ok = 1; g_hover_next = 0;
        if (g_tmode == 2) g_track = o;                               // stay above this player while we dwell
    }
    if (o && g_tmode != 2) { interact(o); g_topen++; }
    if (g_tmode == 1) {                                              // cannon goto: finish right away
        g_ti++; g_tphase = 0; g_tnext = t; return;
    }
    if (g_ti < 12 || (g_ti % 20) == 0) {
        if (g_tmode == 2) logf_("tower: %d/%d above '%s' (+%d uu)", g_ti + 1, g_tn, g_tnm[g_ti], g_tower_h);
        else logf_("tour: %d/%d %s %lx", g_ti + 1, g_tn, o ? "opened" : "no chest", o);
    }
    g_ti++; g_tphase = 0;
    g_tnext = t + g_tstep;                                           // short dwell only, then fly on
    if (g_tnext < t + 40) g_tnext = t + 40;
}
static char g_sc_text[128];
static void do_near(void) {
    find_super_off();
    uint64_t pawn = get_pawn(); if (!pawn) { logf_("near: no pawn"); return; }
    double me[3]; get_vec(pawn, A_FN_GETLOC, me);
    if (!level_walk_now(1, 50)) { scan_objects(); fill_positions(); }
    int b = nearest(me, 0);
    if (b < 0) { logf_("near: no container"); return; }
    double dx = g_cont[b].x - me[0], dy = g_cont[b].y - me[1], dz = g_cont[b].z - me[2];
    logf_("near: nearest %lx at distance %.0f (xy %.0f z %.0f)", g_cont[b].obj, __builtin_sqrt(dx*dx + dy*dy + dz*dz), __builtin_sqrt(dx*dx + dy*dy), dz);
    interact(g_cont[b].obj);
    logf_("near: interact sent");
}
static void do_servercheat(void) {
    if (!g_sc_text[0]) { logf_("sc: empty"); return; }
    static uint16_t w[128];
    int n = 0; for (; g_sc_text[n] && n < 120; n++) w[n] = (uint16_t)(uint8_t)g_sc_text[n];
    w[n] = 0;
    uint8_t p[32] __attribute__((aligned(16))); memset(p, 0, sizeof p);
    *(uint64_t *)p = (uint64_t)w; *(int32_t *)(p + 8) = n + 1; *(int32_t *)(p + 12) = 128;
    call_pe2(g_pc, A_FN_SERVERCHEAT, p);
    logf_("sc: sent '%s'", g_sc_text);
}
static int g_menu = 0, g_msel = 0, g_mtab = 0;
static int ui_wanted(void);

// ---- in-game canvas menu (AHUD::ReceiveDrawHUD) ----------------------------------------------------------
// A plugin cannot create a GPU overlay, but Fortnite's HUD is a Blueprint event that is executed through
// ProcessEvent every frame and draws onto a UCanvas. The ProcessEvent detour below watches for that
// UFUNCTION (matched by its FName index) and then draws the menu with UCanvas::K2_DrawLine / K2_DrawBox /
// K2_DrawText. Font, canvas and the canvas functions are all resolved from live objects, so no build
// specific address is needed for the drawing itself.
#define OBJ_NAME          0x18
#define USTRUCT_CHILDREN  0x48
#define UFIELD_NEXT       0x28
#define HUD_CANVAS        0x2b8            // AHUD.canvas (scanned for if the layout moved)
#define ENG_SMALLFONT     0x50             // UEngine.SmallFont
typedef struct { double x, y; } V2;
typedef struct { float r, g, b, a; } LC;

static uint32_t g_draw_idx = 0;            // FName index of "ReceiveDrawHUD" (0 = hook off)
static int g_canvas_off = HUD_CANVAS;
static uint64_t g_canvas = 0, g_font = 0;
static uint64_t g_cfn_text = 0, g_cfn_box = 0, g_cfn_line = 0, g_cfn_project = 0;
static uint64_t g_esp_cv = 0;
static int g_fov_calib_log = 0;
static double g_cb_f[3], g_cb_r[3], g_cb_u[3], g_cb_k;
static int g_cb_w = 0, g_cb_h = 0, g_cb_ok = 0;
static uint64_t g_umg_w = 0, g_umg_pc = 0, g_umg_paint_ms = 0, g_umg_try_ms = 0, g_endplay_ms = 0;
static int fn_matches(uint64_t fn, uint64_t obj);
static void umg_detach(void);
static int g_draw_n = 0, g_draw_ok = 0, g_in_draw = 0;
static uint64_t g_menu_since = 0;
static volatile uint64_t g_tapout_until = 0;   // keep the game deaf for a moment after the menu closes
static volatile uint32_t g_pad_neutralised = 0;// pad reads the game did not see while the menu was open

static int streqi(const char *a, const char *b) {
    for (; *a && *b; a++, b++) {
        char x = *a, y = *b;
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y) return 0;
    }
    return *a == 0 && *b == 0;
}
static int obj_name(uint64_t o, char *out, int max) { return fname_str((uint32_t)rd64(o + OBJ_NAME), out, max); }
static int obj_is_class(uint64_t o, const char *want) {
    char nm[64];
    return plausible(o) && class_name(rd64(o + OBJ_CLASS), nm, sizeof nm) && streqi(nm, want);
}

// FName index for a string: scan the name pool blocks (entries are 2-byte aligned, 2-byte header + chars).
static uint32_t find_fname_index(const char *name) {
    size_t L = strlen(name);
    for (int b = 0; b < 256; b++) {
        uint64_t blk = rd64(A_NAMEPOOL + 0x10 + (uint64_t)b * 8);
        if (!plausible(blk) || !readable(blk, 0x20000)) break;
        const uint8_t *p = (const uint8_t *)blk;
        for (uint32_t o = 0; o + 2 + L < 0x20000; o += 2) {
            uint16_t h = *(const uint16_t *)(p + o);
            if ((h & 1) || (h >> 6) != (int)L) continue;
            if (memcmp(p + o + 2, name, L) == 0) return (uint32_t)((b << 16) | (o >> 1));
        }
    }
    return 0;
}
// fallback: find an object by its FName in GObjects (only used if the class walk fails)
static uint64_t scan_object_named(const char *want) {
    uint64_t chunks = rd64(A_GOBJECTS);
    if (!plausible(chunks)) return 0;
    for (int ci = 0; ci < 64; ci++) {
        uint64_t chunk = rd64(chunks + ci * 8);
        if (!plausible(chunk) || !readable(chunk, 65536ULL * 24)) break;
        for (int i = 0; i < 65536; i++) {
            const uint8_t *it = (const uint8_t *)(chunk + (uint64_t)i * 24);
            uint64_t q0 = *(const uint64_t *)it;
            if (!q0 || (q0 & 0x1020000000000000ULL)) continue;
            uint64_t obj = ((q0 & 0x3fff00000000ULL) | *(const uint32_t *)(it + 8)) << 3;
            if (!plausible(obj) || !fast_ok(obj + OBJ_NAME, 8)) continue;
            char nm[64];
            if (!fname_str((uint32_t)frd64(obj + OBJ_NAME), nm, sizeof nm)) continue;
            if (strcmp(nm, want) == 0) return obj;
        }
    }
    return 0;
}
static uint32_t scan_function_fname(const char *want) {
    uint64_t obj = scan_object_named(want);
    if (!obj) return 0;
    uint32_t idx = (uint32_t)frd64(obj + OBJ_NAME);
    logf_("menu: %s object %lx idx %u", want, obj, idx);
    return idx;
}
static uint64_t find_font(void) {
    if (!g_eng && !resolve_engine()) return 0;
    const uint64_t offs[6] = { 0x70, ENG_SMALLFONT, 0x30, 0x90, 0xb0, 0xd0 };
    for (int i = 0; i < 6; i++) { uint64_t f = rd64(g_eng + offs[i]); if (obj_is_class(f, "Font")) { logf_("menu: font at engine+%lx", offs[i]); return f; } }
    for (uint64_t o = 0x28; o < 0x400; o += 8) { uint64_t f = rd64(g_eng + o); if (obj_is_class(f, "Font")) { logf_("menu: font at engine+%lx (scan)", o); return f; } }
    return 0;
}
static uint64_t find_canvas(uint64_t hud) {
    uint64_t c = rd64(hud + g_canvas_off);
    if (obj_is_class(c, "canvas")) return c;
    for (uint64_t o = 0x28; o < 0x400; o += 8) {
        uint64_t p = rd64(hud + o);
        if (obj_is_class(p, "canvas")) { g_canvas_off = (int)o; logf_("menu: canvas at hud+%lx", o); return p; }
    }
    return 0;
}
static int g_fn_scan_done = 0;
static void resolve_canvas_fns(uint64_t canvas) {
    if (!g_cfn_project && plausible(canvas) && readable(0x11b29a00ULL, 8) && fn_matches(0x11b29a00ULL, canvas))
        g_cfn_project = 0x11b29a00ULL;
    if (g_cfn_text && g_cfn_line && g_cfn_project) return;
    uint64_t cls = rd64(canvas + OBJ_CLASS);
    if (!plausible(cls)) return;
    uint64_t f = rd64(cls + USTRUCT_CHILDREN);
    for (int n = 0; f && n < 4000; n++) {
        char nm[64];
        if (obj_name(f, nm, sizeof nm)) {
            if (!strcmp(nm, "K2_DrawText")) g_cfn_text = f;
            else if (!strcmp(nm, "K2_DrawBox")) g_cfn_box = f;
            else if (!strcmp(nm, "K2_DrawLine")) g_cfn_line = f;
            else if (!strcmp(nm, "K2_Project")) g_cfn_project = f;
            if (g_cfn_text && g_cfn_line && g_cfn_project) return;
        }
        uint64_t nx = rd64(f + UFIELD_NEXT);
        if (nx == f) break;
        f = nx;
    }
    if (!g_fn_scan_done) {                       // class layout not as expected: search all objects once
        g_fn_scan_done = 1;
        if (!g_cfn_text) g_cfn_text = scan_object_named("K2_DrawText");
        if (!g_cfn_box) g_cfn_box = scan_object_named("K2_DrawBox");
        if (!g_cfn_line) g_cfn_line = scan_object_named("K2_DrawLine");
        if (!g_cfn_project) g_cfn_project = scan_object_named("K2_Project");
        logf_("menu: canvas functions children %lx -> text %lx box %lx line %lx proj %lx", rd64(cls + USTRUCT_CHILDREN), g_cfn_text, g_cfn_box, g_cfn_line, g_cfn_project);
    }
}

static void get_cv_size(uint64_t cv, int *sw, int *sh) {
    int w = cv ? *(volatile int *)(cv + 0x40) : 1920;
    int h = cv ? *(volatile int *)(cv + 0x44) : 1080;
    if (w < 640 || w > 7680) w = 1920;
    if (h < 360 || h > 4320) h = 1080;
    *sw = w; *sh = h;
}
static void c_line_raw(double x1, double y1, double x2, double y2, double th, LC c, int aa) {
    (void)aa;
    uint8_t p[0x38] __attribute__((aligned(16))); memset(p, 0, sizeof p);
    V2 a = { x1, y1 }, b = { x2, y2 };
    *(V2 *)(p + 0x00) = a; *(V2 *)(p + 0x10) = b;
    *(float *)(p + 0x20) = (float)th; *(LC *)(p + 0x24) = c;
    call_pe2(g_canvas, g_cfn_line, p);
}
static void c_line(double x1, double y1, double x2, double y2, double th, LC c) {
    c_line_raw(x1, y1, x2, y2, th, c, 1);
}
static void c_box(double x, double y, double w, double h, double th, LC c) {
    uint8_t p[0x38] __attribute__((aligned(16))); memset(p, 0, sizeof p);
    V2 a = { x, y }, b = { w, h };
    *(V2 *)(p + 0x00) = a; *(V2 *)(p + 0x10) = b;
    *(float *)(p + 0x20) = (float)th; *(LC *)(p + 0x24) = c;
    call_pe2(g_canvas, g_cfn_box, p);
}
static void c_text_ex(const char *s, double x, double y, double scale, LC c, LC sh, int cx, int cy) {
    static uint16_t wbuf[256];
    int n = 0; while (s[n] && n < 250) { wbuf[n] = (uint16_t)(uint8_t)s[n]; n++; } wbuf[n] = 0;
    double draw_x = x;
    if (cx == 2) draw_x -= (double)n * 8.1 * scale;
    uint8_t p[0x88] __attribute__((aligned(16))); memset(p, 0, sizeof p);
    *(uint64_t *)(p + 0x00) = g_font;
    *(uint64_t *)(p + 0x08) = (uint64_t)wbuf; *(int32_t *)(p + 0x10) = n + 1; *(int32_t *)(p + 0x14) = 256;
    *(double *)(p + 0x18) = draw_x; *(double *)(p + 0x20) = y;
    *(double *)(p + 0x28) = scale; *(double *)(p + 0x30) = scale;
    *(LC *)(p + 0x38) = c;
    *(float *)(p + 0x48) = 0.0f;
    *(LC *)(p + 0x4c) = sh;
    *(double *)(p + 0x60) = 1.0; *(double *)(p + 0x68) = 1.0;
    p[0x70] = (uint8_t)(cx == 1 ? 1 : 0);
    p[0x71] = (uint8_t)(cy ? 1 : 0);
    p[0x72] = 0;
    call_pe2(g_canvas, g_cfn_text, p);
}
static void c_text(const char *s, double x, double y, double scale, LC c, LC sh) {
    c_text_ex(s, x, y, scale, c, sh, 0, 0);
}

static void c_fill(double x, double y, double w, double h, LC c) {
    if (w <= 0.0 || h <= 0.0 || !g_cfn_line) return;
    double step = h < 12.0 ? h : 12.0;
    double pad = (w > step) ? (step * 0.5) : 0.0;
    double x1 = x + pad, x2 = x + w - pad;
    if (x2 <= x1) { x1 = x; x2 = x + w; }
    for (double yy = y; yy < y + h; yy += step) {
        double rem = (y + h) - yy;
        double th = rem < step ? rem : step;
        double cy = yy + th * 0.5;
        c_line(x1, cy, x2, cy, th, c);
    }
}
static void c_fill_round(double x, double y, double w, double h, double r, LC c) {
    if (w <= 0.0 || h <= 0.0 || !g_cfn_line) return;
    if (r < 1.5) { c_fill(x, y, w, h, c); return; }
    if (r > w * 0.48) r = w * 0.48;
    if (r > h * 0.48) r = h * 0.48;
    c_fill(x, y + r, w, h - r * 2.0, c);
    int ir = (int)(r + 0.5);
    if (ir < 1) ir = 1;
    double strip_h = r / (double)ir;
    for (int i = 0; i < ir; i++) {
        double dy = r - ((double)i + 0.5) * strip_h;
        double dx = r - __builtin_sqrt(r * r - dy * dy > 0.0 ? r * r - dy * dy : 0.0);
        double sx1 = x + dx, sx2 = x + w - dx;
        if (sx2 > sx1) {
            c_line(sx1, y + ((double)i + 0.5) * strip_h, sx2, y + ((double)i + 0.5) * strip_h, strip_h + 0.45, c);
            c_line(sx1, y + h - ((double)i + 0.5) * strip_h, sx2, y + h - ((double)i + 0.5) * strip_h, strip_h + 0.45, c);
        }
    }
}
static void c_box_round(double x, double y, double w, double h, double r, double th, LC c) {
    if (w <= 0.0 || h <= 0.0 || !g_cfn_line) return;
    if (r < 1.5) { c_box(x, y, w, h, th, c); return; }
    if (r > w * 0.48) r = w * 0.48;
    if (r > h * 0.48) r = h * 0.48;
    c_line(x + r, y, x + w - r, y, th, c);
    c_line(x + r, y + h, x + w - r, y + h, th, c);
    c_line(x, y + r, x, y + h - r, th, c);
    c_line(x + w, y + r, x + w, y + h - r, th, c);
    static const double S4[5] = { 0.0, 0.38268343, 0.70710678, 0.92387953, 1.0 };
    static const double C4[5] = { 1.0, 0.92387953, 0.70710678, 0.38268343, 0.0 };
    double cx0 = x + r, cx1 = x + w - r, cy0 = y + r, cy1 = y + h - r;
    for (int i = 0; i < 4; i++) {
        c_line(cx0 - r * C4[i], cy0 - r * S4[i], cx0 - r * C4[i+1], cy0 - r * S4[i+1], th, c);
        c_line(cx1 + r * S4[i], cy0 - r * C4[i], cx1 + r * S4[i+1], cy0 - r * C4[i+1], th, c);
        c_line(cx1 + r * C4[i], cy1 + r * S4[i], cx1 + r * C4[i+1], cy1 + r * S4[i+1], th, c);
        c_line(cx0 - r * S4[i], cy1 + r * C4[i], cx0 - r * S4[i+1], cy1 + r * C4[i+1], th, c);
    }
}
static void c_corner_box(double x, double y, double w, double h, double th, LC c) {
    double cw = w * 0.28, ch = h * 0.24;
    if (cw < 4.0) cw = 4.0;
    if (ch < 4.0) ch = 4.0;
    c_line(x, y, x + cw, y, th, c);                     c_line(x, y, x, y + ch, th, c);
    c_line(x + w - cw, y, x + w, y, th, c);             c_line(x + w, y, x + w, y + ch, th, c);
    c_line(x, y + h, x + cw, y + h, th, c);             c_line(x, y + h - ch, x, y + h, th, c);
    c_line(x + w - cw, y + h, x + w, y + h, th, c);     c_line(x + w, y + h - ch, x + w, y + h, th, c);
}

static const Fn *find_fn(const char *n);
static volatile int g_menu_dir = 1;
static int g_cm_freecam = 0;

static void settings_apply_kv(const char *k, int v) {
    if (!strcmp(k, "autoload"))           g_cfg_autoload = v ? 1 : 0;
    else if (!strcmp(k, "theme"))         g_theme = (v >= 0 && v < 5) ? v : 0;
    else if (!strcmp(k, "aim"))           g_aim = v ? 1 : 0;
    else if (!strcmp(k, "aim_key"))       g_aim_key = (v >= 0 && v < AIM_KEYS) ? v : 0;
    else if (!strcmp(k, "silent"))        g_silent = v ? 1 : 0;
    else if (!strcmp(k, "silent_mode"))   g_silent_mode = v ? 1 : 0;
    else if (!strcmp(k, "aim_part"))      g_aim_part = (v >= 0 && v < AIM_PARTS) ? v : 0;
    else if (!strcmp(k, "silent_part"))   g_silent_part = (v >= 0 && v < AIM_PARTS) ? v : 0;
    else if (!strcmp(k, "aim_fov"))       g_aim_fov = (v >= 1 && v <= 180) ? v : 12;
    else if (!strcmp(k, "silent_fov"))    g_silent_fov = (v >= 1 && v <= 180) ? v : 45;
    else if (!strcmp(k, "aim_smooth"))    g_aim_smooth = (v >= 0 && v <= 10) ? v : 1;
    else if (!strcmp(k, "aim_vis"))       g_aim_vis = v ? 1 : 0;
    else if (!strcmp(k, "team_check"))    g_team_check = v ? 1 : 0;
    else if (!strcmp(k, "skip_bot"))      g_aim_skip_bot = v ? 1 : 0;
    else if (!strcmp(k, "skip_dbno"))     g_aim_skip_dbno = v ? 1 : 0;
    else if (!strcmp(k, "no_recoil"))     g_no_recoil = v ? 1 : 0;
    else if (!strcmp(k, "no_spread"))     g_no_spread = v ? 1 : 0;
    else if (!strcmp(k, "autofire"))      g_autofire = v ? 1 : 0;
    else if (!strcmp(k, "ads_air"))       g_ads_air = v ? 1 : 0;
    else if (!strcmp(k, "aim_mode"))      { g_aim_mode = (v >= 0 && v <= 1) ? v : 0; g_aim_key = g_aim_key; }
    else if (!strcmp(k, "aim_bone_off"))  g_aim_bone_off = (v >= -20 && v <= 20) ? v : 0;
    else if (!strcmp(k, "aim_prio"))      g_aim_prio = (v >= 0 && v <= 1) ? v : 0;
    else if (!strcmp(k, "fov_thick"))     g_fov_thick = (v >= 1 && v <= 5) ? v : 2;
    else if (!strcmp(k, "fov_col"))       g_fov_col = (v >= 0 && v <= 6) ? v : 0;
    else if (!strcmp(k, "esp_plr"))       g_esp_plr = v ? 1 : 0;
    else if (!strcmp(k, "esp_box"))       g_esp_box = (v >= 0 && v <= 2) ? v : 1;
    else if (!strcmp(k, "esp_hp"))        g_esp_hp = v ? 1 : 0;
    else if (!strcmp(k, "esp_skel"))      g_esp_skel = v ? 1 : 0;
    else if (!strcmp(k, "esp_head"))      g_esp_head = v ? 1 : 0;
    else if (!strcmp(k, "esp_name"))      g_esp_name = v ? 1 : 0;
    else if (!strcmp(k, "esp_dist_lbl"))  g_esp_dist_lbl = v ? 1 : 0;
    else if (!strcmp(k, "arrow_esp"))     g_arrow_esp = v ? 1 : 0;
    else if (!strcmp(k, "clean_lbl"))     g_clean_lbl = v ? 1 : 0;
    else if (!strcmp(k, "vis_col"))       g_vis_col = (v >= 0 && v <= 7) ? v : 0;
    else if (!strcmp(k, "nvis_col"))      g_nvis_col = (v >= 0 && v <= 7) ? v : 1;
    else if (!strcmp(k, "snap_thk"))      g_snap_thk = (v >= 1 && v <= 4) ? v : 1;
    else if (!strcmp(k, "rgb_chams"))     g_rgb_chams = v ? 1 : 0;
    else if (!strcmp(k, "stencil_id"))    g_stencil_id = (v >= 1 && v <= 7) ? v : 2;
    else if (!strcmp(k, "skel_dist"))     g_skel_dist = (v >= 0 && v <= 1000) ? v : 160;
    else if (!strcmp(k, "name_dist"))     g_name_dist = (v >= 0 && v <= 1500) ? v : 300;
    else if (!strcmp(k, "wpn_dist"))      g_wpn_dist = (v >= 0 && v <= 1000) ? v : 200;
    else if (!strcmp(k, "arrow_dist"))    g_arrow_dist = (v >= 0 && v <= 1000) ? v : 300;
    else if (!strcmp(k, "simp_dist"))     g_simp_dist = (v >= 0 && v <= 800) ? v : 0;
    else if (!strcmp(k, "loot_dist"))     g_loot_dist = (v >= 30 && v <= 500) ? v : 150;
    else if (!strcmp(k, "loot_heal"))     g_loot_heal = v ? 1 : 0;
    else if (!strcmp(k, "loot_wpn"))      g_loot_wpn = v ? 1 : 0;
    else if (!strcmp(k, "loot_min_rar"))  g_loot_min_rar = (v >= 0 && v <= 4) ? v : 0;
    else if (!strcmp(k, "autopick"))      g_autopick = v ? 1 : 0;
    else if (!strcmp(k, "autopick_r"))    g_autopick_r = (v >= 150 && v <= 500) ? v : 280;
    else if (!strcmp(k, "pk_mod"))        g_pk_mod = v ? 1 : 0;
    else if (!strcmp(k, "pk_mult"))       g_pk_mult = (v >= 10 && v <= 50) ? v : 15;
    else if (!strcmp(k, "autopk"))        g_autopk = v ? 1 : 0;
    else if (!strcmp(k, "ch_sz"))         g_ch_sz = (v >= 4 && v <= 24) ? v : 10;
    else if (!strcmp(k, "ch_gap"))        g_ch_gap = (v >= 0 && v <= 12) ? v : 4;
    else if (!strcmp(k, "ch_thk"))        g_ch_thk = (v >= 1 && v <= 4) ? v : 2;
    else if (!strcmp(k, "ch_col"))        g_ch_col = (v >= 0 && v <= 6) ? v : 0;
    else if (!strcmp(k, "dmg_nums"))      g_dmg_nums = v ? 1 : 0;
    else if (!strcmp(k, "inst_revive"))   g_inst_revive = v ? 1 : 0;
    else if (!strcmp(k, "autodoor"))      g_autodoor = v ? 1 : 0;
    else if (!strcmp(k, "menu_scale"))    g_menu_scale = (v >= 70 && v <= 130) ? v : 100;
    else if (!strcmp(k, "text_scale"))    g_text_scale = (v >= 80 && v <= 140) ? v : 100;
    else if (!strcmp(k, "menu_pos"))      g_menu_pos = (v >= 0 && v <= 3) ? v : 0;
    else if (!strcmp(k, "menu_bg_op"))    g_menu_bg_op = (v >= 55 && v <= 100) ? v : 94;
    else if (!strcmp(k, "fps_show"))      g_fps_show = v ? 1 : 0;
    else if (!strcmp(k, "wpn_rate"))      g_wpn_rate = (v >= 100 && v <= 300) ? v : 100;
    else if (!strcmp(k, "no_overheat"))   g_no_overheat = v ? 1 : 0;
    else if (!strcmp(k, "veh_fly"))       g_veh_fly = v ? 1 : 0;
    else if (!strcmp(k, "marker_spd"))    g_marker_spd = (v >= 1500 && v <= 8000) ? v : 4500;
    else if (!strcmp(k, "move_style"))    g_move_style = (v >= 0 && v <= 2) ? v : 0;
    else if (!strcmp(k, "hold_move"))     g_hold_move = v ? 1 : 0;
    else if (!strcmp(k, "esp_filter"))    g_esp_filter = (v >= 0 && v <= 4) ? v : 0;
    else if (!strcmp(k, "show_opened"))   g_show_opened = v ? 1 : 0;
    else if (!strcmp(k, "gfx_res"))       g_gfx_res = (v >= 50 && v <= 100) ? v : 100;
    else if (!strcmp(k, "gfx_view"))      g_gfx_view = (v >= 50 && v <= 150) ? v : 100;
    else if (!strcmp(k, "esp_snap"))      g_esp_snap = (v >= 0 && v <= 3) ? v : 0;
    else if (!strcmp(k, "esp_plr_dist"))  g_esp_plr_dist = (v == 0 || (v >= 50 && v <= 2000)) ? v : 300;
    else if (!strcmp(k, "enemy_hud"))     g_enemy_hud = v ? 1 : 0;
    else if (!strcmp(k, "hitmarker"))     g_hitmarker = v ? 1 : 0;
    else if (!strcmp(k, "fov_circle"))    g_fov_circle = (v >= 0 && v <= 2) ? v : 1;
    else if (!strcmp(k, "crosshair"))     g_crosshair = (v >= 0 && v <= 3) ? v : 0;
    else if (!strcmp(k, "fov_chg"))       g_fov_chg = (v == 0 || (v >= 60 && v <= 140)) ? v : 0;
    else if (!strcmp(k, "esp_chest"))     g_esp_chest = v ? 1 : 0;
    else if (!strcmp(k, "esp_ammo"))      g_esp_ammo = v ? 1 : 0;
    else if (!strcmp(k, "esp_drop"))      g_esp_drop = v ? 1 : 0;
    else if (!strcmp(k, "esp_loot"))      g_esp_loot = v ? 1 : 0;
    else if (!strcmp(k, "esp_veh"))       g_esp_veh = v ? 1 : 0;
    else if (!strcmp(k, "esp_cannon"))    g_esp = v ? 1 : 0;
    else if (!strcmp(k, "esp_wld_dist"))  g_esp_world_dist = (v >= 50 && v <= 800) ? v : 300;
    else if (!strcmp(k, "size_pct"))      g_size_pct = (v >= 35 && v <= 300) ? v : 100;
    else if (!strcmp(k, "player_fly"))    g_player_fly = v ? 1 : 0;
    else if (!strcmp(k, "fly_spd"))       g_fly_spd = (v >= 1000 && v <= 6000) ? v : 2500;
    else if (!strcmp(k, "self_hidden"))   g_self_hidden = v ? 1 : 0;
    else if (!strcmp(k, "fast_build"))    g_fast_build = v ? 1 : 0;
    else if (!strcmp(k, "turn_pct"))      g_turn_pct = (v >= 100 && v <= 300) ? v : 100;
    else if (!strcmp(k, "aura"))          g_aura = v ? 1 : 0;
    else if (!strcmp(k, "aura_r"))        g_aura_r = (v >= 100 && v <= 2000) ? (double)v : 320.0;
    else if (!strcmp(k, "instant"))       g_instant = v ? 1 : 0;
    else if (!strcmp(k, "tstep"))         g_tstep = (v >= 100 && v <= 5000) ? (uint64_t)v : 200ULL;
    else if (!strcmp(k, "need_cannon"))   g_need_cannon = v ? 1 : 0;
    else if (!strcmp(k, "kickguard"))     g_kickguard = v ? 1 : 0;
    else if (!strcmp(k, "trig"))          g_triggerbot = v ? 1 : 0;
    else if (!strcmp(k, "trig_mode"))     g_trig_mode = v ? 1 : 0;
    else if (!strcmp(k, "spin"))          g_spinbot = v ? 1 : 0;
    else if (!strcmp(k, "spin_spd"))      g_spinbot_spd = (v >= 180 && v <= 3600) ? v : 720;
    else if (!strcmp(k, "esp_fill"))      g_esp_fill = v ? 1 : 0;
    else if (!strcmp(k, "rainbow"))       g_rainbow = v ? 1 : 0;
    else if (!strcmp(k, "esp_thick"))     g_esp_thick = (v >= 1 && v <= 5) ? v : 2;
    else if (!strcmp(k, "esp_wpn"))       g_esp_wpn = v ? 1 : 0;
    else if (!strcmp(k, "esp_chams"))     g_esp_chams = (v >= 0 && v <= 3) ? v : 0;
    else if (!strcmp(k, "esp_kills"))     g_esp_kills = v ? 1 : 0;
    else if (!strcmp(k, "streamer"))      g_streamer = v ? 1 : 0;
    else if (!strcmp(k, "wm_on"))         g_wm_on = v ? 1 : 0;
    else if (!strcmp(k, "wm_x"))          g_wm_x = (v >= 0 && v <= 100) ? v : 2;
    else if (!strcmp(k, "wm_y"))          g_wm_y = (v >= 0 && v <= 100) ? v : 2;
    else if (!strcmp(k, "feat_list"))     g_feat_list = v ? 1 : 0;
    else if (!strcmp(k, "fl_x"))          g_fl_x = (v >= 0 && v <= 100) ? v : 98;
    else if (!strcmp(k, "fl_y"))          g_fl_y = (v >= 0 && v <= 100) ? v : 2;
    else if (!strcmp(k, "eh_x"))          g_eh_x = (v >= 0 && v <= 100) ? v : 50;
    else if (!strcmp(k, "eh_y"))          g_eh_y = (v >= 0 && v <= 100) ? v : 2;
    else if (!strcmp(k, "menu_x"))        g_menu_x = (v >= 0 && v <= 100) ? v : 10;
    else if (!strcmp(k, "menu_y"))        g_menu_y = (v >= 0 && v <= 100) ? v : 14;
    else if (!strcmp(k, "fps_boost"))     g_fps_boost = (v >= 0 && v <= 2) ? v : 0;
    else if (!strcmp(k, "fps_shad"))      g_fps_shadows = v ? 1 : 0;
    else if (!strcmp(k, "fps_fol"))       g_fps_foliage = v ? 1 : 0;
    else if (!strcmp(k, "fps_unlock"))    { g_fps_unlock = (v >= 0 && v <= 2) ? v : 0; g_fps_unlock_applied = -1; g_fps_unlock_cvars = 0; }
    else if (!strcmp(k, "bullet_tp"))     g_bullet_tp = v ? 1 : 0;
    else if (!strcmp(k, "open_bind"))     g_open_bind = (v >= 0 && v < 4) ? v : 0;
    else if (!strcmp(k, "esp_preview"))   g_esp_preview = v ? 1 : 0;
}
static void settings_slot_path(int slot, char *out, size_t max) {
    if (slot == 1)      snprintf(out, max, "%s/fn_chests_legit.cfg", g_fs_base);
    else if (slot == 2) snprintf(out, max, "%s/fn_chests_rage.cfg", g_fs_base);
    else                snprintf(out, max, "%s", g_settings_path);
}
static char s_cfg_buf[4096];
static int settings_save_slot(int slot) {
    int n = snprintf(s_cfg_buf, sizeof s_cfg_buf,
        "autoload=%d\ntheme=%d\naim=%d\naim_mode=%d\naim_key=%d\nsilent=%d\nsilent_mode=%d\nbullet_tp=%d\n"
        "open_bind=%d\nesp_preview=%d\n"
        "aim_part=%d\nsilent_part=%d\naim_fov=%d\nsilent_fov=%d\naim_smooth=%d\naim_bone_off=%d\naim_prio=%d\n"
        "aim_vis=%d\nteam_check=%d\nskip_bot=%d\nskip_dbno=%d\nfov_circle=%d\nfov_thick=%d\nfov_col=%d\n"
        "trig=%d\ntrig_mode=%d\nspin=%d\nspin_spd=%d\nwpn_rate=%d\nno_overheat=%d\n"
        "no_recoil=%d\nno_spread=%d\nautofire=%d\nads_air=%d\n"
        "esp_plr=%d\nesp_box=%d\nesp_fill=%d\nrainbow=%d\nesp_thick=%d\n"
        "esp_hp=%d\nesp_skel=%d\nesp_head=%d\nesp_name=%d\nesp_dist_lbl=%d\narrow_esp=%d\nclean_lbl=%d\n"
        "vis_col=%d\nnvis_col=%d\nsnap_thk=%d\nrgb_chams=%d\nstencil_id=%d\n"
        "esp_snap=%d\nesp_wpn=%d\nesp_kills=%d\nesp_chams=%d\nesp_plr_dist=%d\n"
        "skel_dist=%d\nname_dist=%d\nwpn_dist=%d\narrow_dist=%d\nsimp_dist=%d\n"
        "loot_dist=%d\nloot_heal=%d\nloot_wpn=%d\nloot_min_rar=%d\nautopick=%d\nautopick_r=%d\n"
        "pk_mod=%d\npk_mult=%d\nautopk=%d\n"
        "crosshair=%d\nch_sz=%d\nch_gap=%d\nch_thk=%d\nch_col=%d\nhitmarker=%d\ndmg_nums=%d\n"
        "fps_boost=%d\nfps_shad=%d\nfps_fol=%d\nfps_unlock=%d\ngfx_res=%d\ngfx_view=%d\n"
        "wm_on=%d\nwm_x=%d\nwm_y=%d\nfps_show=%d\nfeat_list=%d\nfl_x=%d\nfl_y=%d\n"
        "enemy_hud=%d\neh_x=%d\neh_y=%d\nmenu_x=%d\nmenu_y=%d\nmenu_scale=%d\ntext_scale=%d\nmenu_pos=%d\nmenu_bg_op=%d\n"
        "fov_chg=%d\nstreamer=%d\ninst_revive=%d\nautodoor=%d\n"
        "esp_chest=%d\nesp_ammo=%d\nesp_drop=%d\nesp_loot=%d\nesp_veh=%d\nesp_cannon=%d\nesp_wld_dist=%d\nesp_filter=%d\nshow_opened=%d\n"
        "size_pct=%d\nplayer_fly=%d\nfly_spd=%d\nveh_fly=%d\nmarker_spd=%d\nmove_style=%d\nhold_move=%d\nself_hidden=%d\nfast_build=%d\nturn_pct=%d\n"
        "aura=%d\naura_r=%d\ninstant=%d\ntstep=%u\nneed_cannon=%d\nkickguard=%d\n",
        g_cfg_autoload, g_theme, g_aim, g_aim_mode, g_aim_key, g_silent, g_silent_mode, g_bullet_tp,
        g_open_bind, g_esp_preview,
        g_aim_part, g_silent_part, g_aim_fov, g_silent_fov, g_aim_smooth, g_aim_bone_off, g_aim_prio,
        g_aim_vis, g_team_check, g_aim_skip_bot, g_aim_skip_dbno, g_fov_circle, g_fov_thick, g_fov_col,
        g_triggerbot, g_trig_mode, g_spinbot, g_spinbot_spd, g_wpn_rate, g_no_overheat,
        g_no_recoil, g_no_spread, g_autofire, g_ads_air,
        g_esp_plr, g_esp_box, g_esp_fill, g_rainbow, g_esp_thick,
        g_esp_hp, g_esp_skel, g_esp_head, g_esp_name, g_esp_dist_lbl, g_arrow_esp, g_clean_lbl,
        g_vis_col, g_nvis_col, g_snap_thk, g_rgb_chams, g_stencil_id,
        g_esp_snap, g_esp_wpn, g_esp_kills, g_esp_chams, g_esp_plr_dist,
        g_skel_dist, g_name_dist, g_wpn_dist, g_arrow_dist, g_simp_dist,
        g_loot_dist, g_loot_heal, g_loot_wpn, g_loot_min_rar, g_autopick, g_autopick_r,
        g_pk_mod, g_pk_mult, g_autopk,
        g_crosshair, g_ch_sz, g_ch_gap, g_ch_thk, g_ch_col, g_hitmarker, g_dmg_nums,
        g_fps_boost, g_fps_shadows, g_fps_foliage, g_fps_unlock, g_gfx_res, g_gfx_view,
        g_wm_on, g_wm_x, g_wm_y, g_fps_show, g_feat_list, g_fl_x, g_fl_y,
        g_enemy_hud, g_eh_x, g_eh_y, g_menu_x, g_menu_y, g_menu_scale, g_text_scale, g_menu_pos, g_menu_bg_op,
        g_fov_chg, g_streamer, g_inst_revive, g_autodoor,
        g_esp_chest, g_esp_ammo, g_esp_drop, g_esp_loot, g_esp_veh, g_esp, g_esp_world_dist, g_esp_filter, g_show_opened,
        g_size_pct, g_player_fly, g_fly_spd, g_veh_fly, g_marker_spd, g_move_style, g_hold_move, g_self_hidden, g_fast_build, g_turn_pct,
        g_aura, (int)g_aura_r, g_instant, (unsigned)g_tstep, g_need_cannon, g_kickguard);
    if (n <= 0 || n >= (int)sizeof s_cfg_buf) return 0;
    char spath[128];
    settings_slot_path(slot, spath, sizeof spath);
    int fd = sceKernelOpen(spath, 0x0001 | 0x0200 | 0x0400, 0666);
    if (fd < 0 && slot == 0) fd = sceKernelOpen("/data/GoldHEN/fn_chests_settings.cfg", 0x0001 | 0x0200 | 0x0400, 0666);
    if (fd < 0) { snprintf(g_cfg_status, sizeof g_cfg_status, "ERR SAVE"); return 0; }
    int w = (int)sceKernelWrite(fd, s_cfg_buf, (size_t)n);
    sceKernelClose(fd);
    snprintf(g_cfg_status, sizeof g_cfg_status, w == n ? "SAVED" : "SHORT");
    logf_("cfg: saved %d bytes to %s", n, spath);
    return w == n;
}
static int settings_save(void) { return settings_save_slot(g_cfg_slot); }
static void settings_load_slot(int startup, int slot) {
    char spath[128];
    settings_slot_path(slot, spath, sizeof spath);
    int fd = sceKernelOpen(spath, 0x0000, 0);
    if (fd < 0 && slot == 0) fd = sceKernelOpen("/data/GoldHEN/fn_chests_settings.cfg", 0x0000, 0);
    if (fd < 0) { snprintf(g_cfg_status, sizeof g_cfg_status, "NONE"); return; }
    int r = (int)sceKernelRead(fd, s_cfg_buf, sizeof s_cfg_buf - 1);
    sceKernelClose(fd);
    if (r <= 0) { snprintf(g_cfg_status, sizeof g_cfg_status, "EMPTY"); return; }
    s_cfg_buf[r] = 0;
    int auto_val = 1;
    char *p = s_cfg_buf;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
        if (!*p) break;
        char *eq = strchr(p, '=');
        char *nl = strchr(p, '\n');
        if (!nl) nl = p + strlen(p);
        if (eq && eq < nl) {
            *eq = 0;
            int neg = 0, val = 0;
            const char *vp = eq + 1;
            if (*vp == '-') { neg = 1; vp++; }
            while (*vp >= '0' && *vp <= '9') { val = val * 10 + (*vp - '0'); vp++; }
            if (neg) val = -val;
            if (!strcmp(p, "autoload")) auto_val = val ? 1 : 0;
            else if (!startup || auto_val) settings_apply_kv(p, val);
        }
        p = *nl ? nl + 1 : nl;
    }
    g_cfg_autoload = auto_val;
    if (startup && !auto_val) {
        snprintf(g_cfg_status, sizeof g_cfg_status, "SKIPPED");
        logf_("cfg: auto-load disabled in %s", g_settings_path);
        return;
    }
    if (g_fov_chg) { g_fov_orig = 0; g_fov_applied = 0; g_fov_logged = 0; }
    snprintf(g_cfg_status, sizeof g_cfg_status, "LOADED");
    logf_("cfg: loaded settings from %s (aim=%d silent=%d plr=%d size=%d)", spath, g_aim, g_silent, g_esp_plr, g_size_pct);
}
static void settings_load(int startup) { settings_load_slot(startup, 0); }
static void settings_reset_defaults(void) {
    g_theme = 0; g_bullet_tp = 1; g_open_bind = 0; g_esp_preview = 1;
    g_aim = 0; g_aim_mode = 0; g_aim_key = 0; g_silent = 0; g_silent_mode = 0;
    g_aim_part = 0; g_silent_part = 0; g_aim_fov = 12; g_silent_fov = 45; g_aim_smooth = 1;
    g_aim_bone_off = 0; g_aim_prio = 0;
    g_aim_vis = 1; g_team_check = 1; g_aim_skip_bot = 0; g_aim_skip_dbno = 1;
    g_no_recoil = 0; g_no_spread = 0; g_autofire = 0; g_ads_air = 0; g_wpn_rate = 100; g_no_overheat = 0;
    g_triggerbot = 0; g_trig_mode = 0; g_spinbot = 0; g_spinbot_spd = 720;
    g_esp_plr = 0; g_esp_box = 1; g_esp_fill = 0; g_rainbow = 0; g_esp_thick = 2;
    g_esp_hp = 1; g_esp_skel = 1; g_esp_head = 1; g_esp_name = 1; g_esp_dist_lbl = 1; g_arrow_esp = 0; g_clean_lbl = 1;
    g_vis_col = 0; g_nvis_col = 1; g_snap_thk = 1; g_rgb_chams = 0; g_stencil_id = 2;
    g_esp_snap = 0; g_esp_wpn = 1; g_esp_kills = 0; g_esp_chams = 0; g_esp_plr_dist = 300;
    g_skel_dist = 160; g_name_dist = 300; g_wpn_dist = 200; g_arrow_dist = 300; g_simp_dist = 0;
    g_loot_dist = 150; g_loot_heal = 1; g_loot_wpn = 1; g_loot_min_rar = 0; g_autopick = 0; g_autopick_r = 280;
    g_pk_mod = 0; g_pk_mult = 15; g_autopk = 0;
    g_fps_boost = 0; g_fps_shadows = 0; g_fps_foliage = 0; g_fps_applied_lvl = -1;
    g_fps_unlock = 0; g_fps_unlock_applied = -1; g_fps_unlock_cvars = 0; g_gfx_res = 100; g_gfx_view = 100;
    g_wm_on = 1; g_wm_x = 2; g_wm_y = 2; g_fps_show = 1; g_feat_list = 1; g_fl_x = 98; g_fl_y = 2;
    g_eh_x = 50; g_eh_y = 2; g_menu_x = 10; g_menu_y = 14; g_menu_scale = 100; g_text_scale = 100; g_menu_pos = 0; g_menu_bg_op = 94;
    g_enemy_hud = 1; g_hitmarker = 1; g_dmg_nums = 1; g_fov_circle = 1; g_fov_thick = 2; g_fov_col = 0;
    g_crosshair = 0; g_ch_sz = 10; g_ch_gap = 4; g_ch_thk = 2; g_ch_col = 0; g_fov_chg = 0; g_streamer = 0;
    g_inst_revive = 0; g_autodoor = 0;
    g_esp_chest = 0; g_esp_ammo = 0; g_esp_drop = 0; g_esp_loot = 0; g_esp_veh = 0; g_esp = 0; g_esp_world_dist = 300;
    g_esp_filter = 0; g_show_opened = 1;
    g_size_pct = 100; g_player_fly = 0; g_fly_spd = 2500; g_veh_fly = 0; g_marker_spd = 4500; g_marker_fly = 0;
    g_move_style = 0; g_hold_move = 0; g_self_hidden = 0; g_fast_build = 0; g_turn_pct = 100; g_cm_freecam = 0;
    g_aura = 0; g_aura_r = 320.0; g_instant = 0; g_tstep = 200ULL; g_need_cannon = 0; g_kickguard = 1;
    snprintf(g_cfg_status, sizeof g_cfg_status, "RESET");
}

enum { MI_TOGGLE = 0, MI_VALUE = 1, MI_ACTION = 2 };
enum {
    // 1. AIM
    ACT_AIM = 0, ACT_AIM_MODE, ACT_AIM_KEY, ACT_AIM_PART, ACT_AIM_SMOOTH, ACT_AIM_BONE_OFF,
    ACT_AIM_VIS, ACT_AIM_PRIO, ACT_TEAM_CHK, ACT_SKIP_BOT, ACT_SKIP_DBNO, ACT_TRIG, ACT_TRIG_MODE,
    // 2. AIM FOV
    ACT_AIM_FOV, ACT_SILENT_FOV, ACT_FOV_CIRCLE, ACT_FOV_THICK, ACT_FOV_COL, ACT_SPINBOT, ACT_SPIN_SPD,
    // 3. PLAYER ESP
    ACT_ESP_PLR, ACT_ESP_BOX, ACT_ESP_SKEL, ACT_ESP_HEAD, ACT_ESP_NAME, ACT_ESP_DIST_LBL,
    ACT_ESP_HP, ACT_ESP_WPN, ACT_ESP_KILLS, ACT_ARROW_ESP, ACT_ESP_SNAP, ACT_CLEAN_LBL,
    // 4. ESP STYLE
    ACT_VIS_COL, ACT_NVIS_COL, ACT_RAINBOW, ACT_ESP_THICK, ACT_SNAP_THK, ACT_ESP_CHAMS, ACT_RGB_CHAMS, ACT_ESP_FILL,
    // 5. ESP RANGE
    ACT_ESP_DIST, ACT_SKEL_DIST, ACT_NAME_DIST, ACT_WPN_DIST, ACT_ARROW_DIST, ACT_SIMP_DIST,
    // 6. LOOT
    ACT_ESP_LOOT, ACT_LOOT_DIST, ACT_ESP_AMMO, ACT_LOOT_HEAL, ACT_LOOT_WPN, ACT_LOOT_RAR,
    ACT_AUTOPICK, ACT_AUTOPICK_R, ACT_ESP_CHEST, ACT_ESP_DROP, ACT_AURA,
    // 7. PICKAXE
    ACT_PK_MOD, ACT_PK_MULT, ACT_AUTOPK,
    // 8. CROSSHAIR
    ACT_CROSSHAIR, ACT_CH_SZ, ACT_CH_GAP, ACT_CH_THK, ACT_CH_COL, ACT_HITMARKER, ACT_DMG_NUMS,
    // 9. PLAYER
    ACT_INST_REVIVE, ACT_CAM_FOV, ACT_AUTODOOR, ACT_PLAYER_FLY, ACT_FLY_SPD, ACT_SIZE_MULT,
    ACT_SELF_HIDE, ACT_FAST_BUILD, ACT_TURN_SPD,
    // 10. INTERFACE
    ACT_MENU_SCALE, ACT_TEXT_SCALE, ACT_MENU_POS, ACT_MENU_BG_OP, ACT_FPS_SHOW, ACT_MENU_THEME,
    ACT_WM_ON, ACT_FL_ON, ACT_ENEMY_HUD, ACT_STREAMER,
    ACT_WM_X, ACT_WM_Y, ACT_FL_X, ACT_FL_Y, ACT_EH_X, ACT_EH_Y, ACT_MENU_X, ACT_MENU_Y,
    // 11. ADVANCED entry + Tools 1..10
    ACT_OPEN_ADV,
    // ADV 1: WEAPONS
    ACT_WPN_RATE, ACT_NO_RECOIL, ACT_NO_OVERHEAT, ACT_NO_SPREAD, ACT_AUTOFIRE, ACT_ADS_AIR,
    // ADV 2: VEHICLE
    ACT_VEH_FLY, ACT_FLY_VEH_MARKER, ACT_MARKER_SPD, ACT_WARP_VEH_MARKER, ACT_TP_FOOT_MARKER,
    ACT_GOTO_CANNON, ACT_CANNON_REQ, ACT_KICK_GUARD, ACT_WATER_GUARD, ACT_SEAT_LOCK,
    // ADV 3: WORLD
    ACT_MOVE_STYLE, ACT_HOLD_MOVE, ACT_DESTROY_TGT, ACT_HIDE_TGT,
    ACT_TOUR, ACT_TOUR_MODE, ACT_CHEST_SPD, ACT_TP_CHEST, ACT_AURA_R,
    // ADV 4: GRAPHICS
    ACT_FPS_BOOST, ACT_GFX_RES, ACT_GFX_VIEW, ACT_GFX_APPLY, ACT_FPS_UNLOCK, ACT_FPS_SHAD, ACT_FPS_FOL,
    // ADV 5: CONTAINER ESP
    ACT_ESP_FILTER, ACT_STENCIL_ID, ACT_SHOW_OPENED, ACT_WORLD_DIST, ACT_ESP_VEH, ACT_ESP_CANNON,
    // ADV 6: CONSOLE
    ACT_CON_SEL, ACT_CON_RUN,
    // ADV 7: SERVER REQUEST
    ACT_TROPHIES, ACT_THANK_BUS, ACT_GIVE_MATS, ACT_FULL_KIT, ACT_GOOD_WPNS, ACT_TP_ZONE,
    ACT_FORCE_REVIVE, ACT_GOD_MODE, ACT_INF_AMMO, ACT_INF_MATS,
    // ADV 8: LOBBY / MAPS
    ACT_FREECAM, ACT_RESPAWN, ACT_CLEAR_FOG, ACT_CFG_SAVE, ACT_CFG_LOAD, ACT_CFG_AUTOLOAD, ACT_CFG_RESET, ACT_STOP_ALL,
    // ADV 9: COSMETICS
    ACT_SKIN_SEL, ACT_SKIN_APPLY, ACT_SKIN_RESET, ACT_BIG_HEAD,
    // ADV 10: LEVEL SEQUENCE
    ACT_TOWER, ACT_TOWER_H, ACT_RESET_VIS, ACT_SCAN_NOW, ACT_TOUR5
};
typedef struct {
    const char *label;
    const char *hint;
    uint8_t kind;
    uint8_t act;
} MenuItem;

#define MENU_TABS      11
#define ADV_TABS       10
#define MENU_VIEW_ROWS 11
#define MENU_THEMES    5
static const char *const MENU_THEME_NAMES[MENU_THEMES] = { "SMACKD", "CYBER", "CRIMSON", "EMERALD", "GOLD" };
static const char *const MENU_TAB_NAMES[MENU_TABS] = {
    "AIM", "AIM FOV", "PLAYER ESP", "ESP STYLE", "ESP RANGE", "LOOT", "PICKAXE", "CROSSHAIR", "PLAYER", "INTERFACE", "ADVANCED"
};
static const char *const ADV_TAB_NAMES[ADV_TABS] = {
    "WEAPONS", "VEHICLE", "WORLD", "GRAPHICS", "CONTAINER ESP", "CONSOLE", "SERVER REQUEST", "LOBBY / MAPS", "COSMETICS", "LEVEL SEQUENCE"
};
static const char *const COLOR_NAMES[8] = { "THEME", "WHITE", "GREEN", "CYAN", "YELLOW", "PINK", "ORANGE", "RED" };
static const char *const RET_COL_NAMES[7] = { "THEME", "WHITE", "CYAN", "RED", "GREEN", "YELLOW", "RGB" };
static const char *const RARITY_NAMES[5] = { "ALL", "UNCOMMON+", "RARE+", "EPIC+", "LEGEND+" };
static const char *const MENU_POS_NAMES[4] = { "CUSTOM", "CENTER", "LEFT", "RIGHT" };
static const char *const CONSOLE_CMDS[] = {
    "stat fps", "t.MaxFPS 120", "t.MaxFPS 0", "r.ViewDistanceScale 1",
    "r.Fog 0", "r.BloomQuality 0", "r.ShadowQuality 0", "foliage.DensityScale 0",
    "EnableCheats", "TeleportToSafeZone", "ClearMapFog"
};
#define N_CONSOLE_CMDS ((int)(sizeof CONSOLE_CMDS / sizeof CONSOLE_CMDS[0]))

// ---- 11 Main Tabs ----
static const MenuItem MENU_AIM[] = {
    { "Aimbot (Players + Bots)", "Master aim lock toggle (Normal camera or Silent aim)", MI_TOGGLE, ACT_AIM },
    { "Aim Mode",                "Normal drives camera rotation; Silent redirects shots", MI_VALUE,  ACT_AIM_MODE },
    { "Aim Activation",          "Controller trigger key or ALWAYS active",               MI_VALUE,  ACT_AIM_KEY },
    { "Aim Bone",                "Target bone: Head, Chest, Pelvis, or Nearest",          MI_VALUE,  ACT_AIM_PART },
    { "Aim Smooth",              "Lower = snappier lock (INST = instant snap)",           MI_VALUE,  ACT_AIM_SMOOTH },
    { "Bone Offset (cm)",        "Vertical Z offset applied cleanly to chosen bone",      MI_VALUE,  ACT_AIM_BONE_OFF },
    { "Visibility Check",        "Ignore occluded enemies behind builds or walls",        MI_TOGGLE, ACT_AIM_VIS },
    { "Target Priority",         "Pick enemy closest to Crosshair or closest Distance",   MI_VALUE,  ACT_AIM_PRIO },
    { "Team Check",              "Exclude squadmates from Aimbot & ESP",                  MI_TOGGLE, ACT_TEAM_CHK },
    { "Skip Bots",               "Ignore AI bots when acquiring targets",                 MI_TOGGLE, ACT_SKIP_BOT },
    { "Skip Knocked",            "Ignore DBNO / downed enemies",                          MI_TOGGLE, ACT_SKIP_DBNO },
    { "Triggerbot",              "Auto-fire R2 when crosshair rests on visible enemy",    MI_TOGGLE, ACT_TRIG },
    { "Triggerbot Mode",         "Fire only while Aim Key held or ALWAYS",                MI_VALUE,  ACT_TRIG_MODE },
};
static const MenuItem MENU_AIMFOV[] = {
    { "Aimbot FOV",              "Acquisition cone in degrees for camera Aimbot",         MI_VALUE,  ACT_AIM_FOV },
    { "Silent FOV",              "Silent redirect cone (180 = 360 around player)",       MI_VALUE,  ACT_SILENT_FOV },
    { "FOV Circle",              "Show screen FOV ring: Off, Always, or ADS only",        MI_VALUE,  ACT_FOV_CIRCLE },
    { "Circle Thickness (px)",   "Stroke width of screen FOV ring",                       MI_VALUE,  ACT_FOV_THICK },
    { "Circle Color",            "Ring accent color preset or live RGB cycle",            MI_VALUE,  ACT_FOV_COL },
    { "Spinbot",                 "Continuous idle anti-aim yaw rotation",                 MI_TOGGLE, ACT_SPINBOT },
    { "Spinbot Speed",           "Rotation speed in degrees per second",                  MI_VALUE,  ACT_SPIN_SPD },
};
static const MenuItem MENU_PLRESP[] = {
    { "Player ESP",              "Master switch for enemy & bot ESP overlays",            MI_TOGGLE, ACT_ESP_PLR },
    { "Box ESP",                 "Bounding box style (Off / Corner / Full)",              MI_VALUE,  ACT_ESP_BOX },
    { "Skeleton ESP",            "16-bone anatomical skeleton overlay",                   MI_TOGGLE, ACT_ESP_SKEL },
    { "Head Dot",                "Draw head marker dot on visible skeletons",             MI_TOGGLE, ACT_ESP_HEAD },
    { "Name ESP",                "Show player/bot display names above box",               MI_TOGGLE, ACT_ESP_NAME },
    { "Distance ESP",            "Show distance in meters next to targets",               MI_TOGGLE, ACT_ESP_DIST_LBL },
    { "Health & Shield Bars",    "Fixed Green HP & Blue Shield bars on players",          MI_TOGGLE, ACT_ESP_HP },
    { "Equipped Weapon ESP",     "Show active weapon tag beneath player box",             MI_TOGGLE, ACT_ESP_WPN },
    { "Kill Count ESP",          "Append match elimination count to player tag",          MI_TOGGLE, ACT_ESP_KILLS },
    { "Off-Screen Arrows",       "Directional threat chevrons around center crosshair",   MI_TOGGLE, ACT_ARROW_ESP },
    { "Enemy Snaplines",         "Tracer origin (Off / Bottom / Center / Top)",           MI_VALUE,  ACT_ESP_SNAP },
    { "Clean Label Spacing",     "Vertically separate labels cleanly to prevent overlap", MI_TOGGLE, ACT_CLEAN_LBL },
};
static const MenuItem MENU_STYLE[] = {
    { "Visible ESP Color",       "Color used when enemy passes line-of-sight check",      MI_VALUE,  ACT_VIS_COL },
    { "Non-Visible ESP Color",   "Color used when enemy is behind cover",                 MI_VALUE,  ACT_NVIS_COL },
    { "RGB ESP Cycle",           "Smooth rainbow color cycle across boxes & skeletons",   MI_TOGGLE, ACT_RAINBOW },
    { "Skeleton / Box Width",    "Stroke thickness in pixels (1 - 5 px)",                 MI_VALUE,  ACT_ESP_THICK },
    { "Snapline Thickness",      "Tracer line thickness in pixels (1 - 4 px)",            MI_VALUE,  ACT_SNAP_THK },
    { "Player Chams",            "Highlight player meshes through walls",                 MI_VALUE,  ACT_ESP_CHAMS },
    { "RGB Chams Stencil",       "Cycle chams stencil depth index smoothly",              MI_TOGGLE, ACT_RGB_CHAMS },
    { "Filled Box",              "Draw subtle translucent fill inside player boxes",      MI_TOGGLE, ACT_ESP_FILL },
};
static const MenuItem MENU_RANGE[] = {
    { "ESP Max Range (m)",       "Global max render distance (UNLIM or 50 - 2000m)",     MI_VALUE,  ACT_ESP_DIST },
    { "Skeleton Range (m)",      "Max distance to trace 16-bone skeletons",               MI_VALUE,  ACT_SKEL_DIST },
    { "Name / Bar Range (m)",    "Max distance to draw names & health/shield bars",       MI_VALUE,  ACT_NAME_DIST },
    { "Weapon Tag Range (m)",    "Max distance for held weapon tags",                     MI_VALUE,  ACT_WPN_DIST },
    { "Arrow Range (m)",         "Max distance for off-screen threat arrows",             MI_VALUE,  ACT_ARROW_DIST },
    { "Simplify Beyond (m)",     "Simplify distant players to compact box + dist",        MI_VALUE,  ACT_SIMP_DIST },
};
static const MenuItem MENU_LOOT[] = {
    { "Loot Pickup ESP",         "Highlight dropped weapons, consumables & items",        MI_TOGGLE, ACT_ESP_LOOT },
    { "Loot Range (m)",          "Max distance for dropped item ESP",                     MI_VALUE,  ACT_LOOT_DIST },
    { "Loot Ammo ESP",           "Highlight ammo crates & dropped ammo stacks",           MI_TOGGLE, ACT_ESP_AMMO },
    { "Show Healing / Items",    "Include shield/med consumables in Loot ESP",            MI_TOGGLE, ACT_LOOT_HEAL },
    { "Show Weapons",            "Include ranged & melee pickups in Loot ESP",            MI_TOGGLE, ACT_LOOT_WPN },
    { "Minimum Loot Rarity",     "Filter pickups by tier (All .. Legendary+)",            MI_VALUE,  ACT_LOOT_RAR },
    { "Auto Pickup",             "Automatically collect nearby filtered ground loot",     MI_TOGGLE, ACT_AUTOPICK },
    { "Pickup Range (cm)",       "Auto-pickup reach around your character",               MI_VALUE,  ACT_AUTOPICK_R },
    { "Chest ESP",               "Show unopened and searched map chests",                 MI_TOGGLE, ACT_ESP_CHEST },
    { "Drop & Llama ESP",        "Mark Supply Drops and Loot Llamas across map",          MI_TOGGLE, ACT_ESP_DROP },
    { "Chest Aura",              "Auto-open nearby chests automatically as you move",     MI_TOGGLE, ACT_AURA },
};
static const MenuItem MENU_PICKAXE[] = {
    { "Pickaxe Speed Mod",       "Scale swing rate when holding your pickaxe",            MI_TOGGLE, ACT_PK_MOD },
    { "Pickaxe Multiplier",      "Time dilation multiplier (1.0x - 5.0x)",                MI_VALUE,  ACT_PK_MULT },
    { "Auto Pickaxe (Silent)",   "Auto-swing pickaxe on close chests & targets",          MI_TOGGLE, ACT_AUTOPK },
};
static const MenuItem MENU_CROSSHAIR[] = {
    { "Custom Crosshair",        "Static screen reticle (Off / Cross / Dot / Cross+Dot)", MI_VALUE,  ACT_CROSSHAIR },
    { "Crosshair Size (px)",     "Arm length or dot size in pixels",                      MI_VALUE,  ACT_CH_SZ },
    { "Crosshair Gap (px)",      "Center cutout spacing in pixels",                       MI_VALUE,  ACT_CH_GAP },
    { "Crosshair Width (px)",    "Line thickness in pixels",                              MI_VALUE,  ACT_CH_THK },
    { "Crosshair Color",         "Crosshair color preset or live RGB",                    MI_VALUE,  ACT_CH_COL },
    { "Confirmed Hit Markers",   "Show crosshair hit X confirmation flash",               MI_TOGGLE, ACT_HITMARKER },
    { "Confirmed Damage Popups", "Display dealt damage number & CRIT indicator",          MI_TOGGLE, ACT_DMG_NUMS },
};
static const MenuItem MENU_PLAYER[] = {
    { "Instant / Auto Revive",   "Auto-interact & force revive downed DBNO state",        MI_TOGGLE, ACT_INST_REVIVE },
    { "Camera FOV Changer",      "Override camera FOV cleanly (Off or 60 - 140 deg)",      MI_VALUE,  ACT_CAM_FOV },
    { "Auto Open Doors",         "Automatically swing open closed doors ahead of you",    MI_TOGGLE, ACT_AUTODOOR },
    { "Player Fly",              "Free 3D flight (L-Stick move, X up, L3 down)",          MI_TOGGLE, ACT_PLAYER_FLY },
    { "Fly Speed",               "Player flight velocity (1000 - 6000 uu/s)",              MI_VALUE,  ACT_FLY_SPD },
    { "Player Scale",            "Scale pawn mesh & hitbox via SetActorScale3D",          MI_VALUE,  ACT_SIZE_MULT },
    { "Hide Local Pawn",         "Hide local character mesh & actor locally",             MI_TOGGLE, ACT_SELF_HIDE },
    { "Fast Turbo Build",        "Set TurboBuild & Place intervals to 1ms",               MI_TOGGLE, ACT_FAST_BUILD },
    { "Turn Speed Boost",        "Scale controller look sensitivity percentage",          MI_VALUE,  ACT_TURN_SPD },
};
static const MenuItem MENU_INTERFACE[] = {
    { "Menu Scale (%)",          "Scale menu card dimensions cleanly (70% - 130%)",        MI_VALUE,  ACT_MENU_SCALE },
    { "Text Size (%)",           "Scale menu font readability (80% - 140%)",               MI_VALUE,  ACT_TEXT_SCALE },
    { "Menu Position Preset",    "Anchor preset (Custom / Center / Left / Right)",        MI_VALUE,  ACT_MENU_POS },
    { "Background Opacity (%)",  "Menu card obsidian backdrop opacity (55% - 100%)",      MI_VALUE,  ACT_MENU_BG_OP },
    { "FPS Counter",             "Show live rendered frame rate in watermark",            MI_TOGGLE, ACT_FPS_SHOW },
    { "Menu Theme",              "Switch #Get Smackd accent color palette",               MI_VALUE,  ACT_MENU_THEME },
    { "Watermark",               "Show #Get Smackd HUD banner on top of screen",          MI_TOGGLE, ACT_WM_ON },
    { "Feature Pills",           "Show cascading active modules ArrayList HUD",           MI_TOGGLE, ACT_FL_ON },
    { "Enemy Counter HUD",       "Show nearby / visible / closest threat banner",         MI_TOGGLE, ACT_ENEMY_HUD },
    { "Streamer Mode",           "Hide player names, kills, and #Get Smackd watermark",   MI_TOGGLE, ACT_STREAMER },
    { "Watermark Pos X",         "Fine horizontal watermark offset (%)",                  MI_VALUE,  ACT_WM_X },
    { "Watermark Pos Y",         "Fine vertical watermark offset (%)",                    MI_VALUE,  ACT_WM_Y },
    { "Feature Pills Pos X",     "Fine horizontal feature list offset (%)",               MI_VALUE,  ACT_FL_X },
    { "Feature Pills Pos Y",     "Fine vertical feature list offset (%)",                 MI_VALUE,  ACT_FL_Y },
    { "Counter Pos X",           "Fine horizontal enemy counter offset (%)",              MI_VALUE,  ACT_EH_X },
    { "Counter Pos Y",           "Fine vertical enemy counter offset (%)",                MI_VALUE,  ACT_EH_Y },
    { "Custom Menu Pos X",       "Horizontal menu offset when Position = CUSTOM",         MI_VALUE,  ACT_MENU_X },
    { "Custom Menu Pos Y",       "Vertical menu offset when Position = CUSTOM",           MI_VALUE,  ACT_MENU_Y },
};
static const MenuItem MENU_ADVANCED[] = {
    { "Open Advanced Tools ->",  "Press X or Right to open the 10 Advanced Tool tabs",    MI_ACTION, ACT_OPEN_ADV },
};

// ---- 10 Advanced Tool Tabs ----
static const MenuItem ADV_WEAPONS[] = {
    { "Fire / Reload Rate (%)",  "Scale weapon rate via CustomTimeDilation (100-300%)",   MI_VALUE,  ACT_WPN_RATE },
    { "No Recoil",               "Disable Athena camera & weapon offset recoil",          MI_TOGGLE, ACT_NO_RECOIL },
    { "No Overheat",             "Clear overheating state on mounted turrets/weapons",    MI_TOGGLE, ACT_NO_OVERHEAT },
    { "No Bullet Spread",        "Lock accuracy & clear per-shot spread multiplier",      MI_TOGGLE, ACT_NO_SPREAD },
    { "Auto-Fire Trigger",       "Hardware auto-fire flag when aimed on enemy",           MI_TOGGLE, ACT_AUTOFIRE },
    { "ADS Mid-Air",             "Allow targeting Down-Sights while jumping or flying",     MI_TOGGLE, ACT_ADS_AIR },
};
static const MenuItem ADV_VEHICLE[] = {
    { "Vehicle Fly",             "3D vehicle flight (L-Stick move, X up, L3 down)",       MI_TOGGLE, ACT_VEH_FLY },
    { "Vehicle Fly Speed",       "Flight velocity (1000 - 6000 uu/s)",                    MI_VALUE,  ACT_FLY_SPD },
    { "Fly Vehicle to Marker",   "Auto-fly current vehicle straight to map ping marker",  MI_TOGGLE, ACT_FLY_VEH_MARKER },
    { "Marker Flight Speed",     "Speed used when auto-flying to map marker",             MI_VALUE,  ACT_MARKER_SPD },
    { "Warp Vehicle to Marker",  "Instant-teleport vehicle directly onto active marker",  MI_ACTION, ACT_WARP_VEH_MARKER },
    { "Teleport to Marker (Foot)","Teleport pawn directly to placed map marker",          MI_ACTION, ACT_TP_FOOT_MARKER },
    { "Fly to Cannon",           "Auto-fly smoothly to nearest cannon on island",         MI_ACTION, ACT_GOTO_CANNON },
    { "Require Cannon for Tour", "Pause chest tour if ejected from cannon seat",          MI_TOGGLE, ACT_CANNON_REQ },
    { "Anti Cannon Kick",        "Auto re-seat via Square if ejected mid-tour",           MI_TOGGLE, ACT_KICK_GUARD },
    { "Water Guard",             "Keep cannon hull lifted safely above waterlines",       MI_TOGGLE, ACT_WATER_GUARD },
    { "Seat Lock",               "Block ejection calls while mounted in vehicle",         MI_TOGGLE, ACT_SEAT_LOCK },
};
static const MenuItem ADV_WORLD[] = {
    { "Movement Style",          "Apply CheatManager Walk / Fly / Ghost physics mode",    MI_VALUE,  ACT_MOVE_STYLE },
    { "Hold Movement Style",     "Re-assert selected movement mode every tick",           MI_TOGGLE, ACT_HOLD_MOVE },
    { "Destroy Target Under Aim","Call K2_DestroyActor on world actor at crosshair",      MI_ACTION, ACT_DESTROY_TGT },
    { "Hide Target Under Aim",   "Locally hide world actor under crosshair",              MI_ACTION, ACT_HIDE_TGT },
    { "Tour All Chests",         "Auto-visit & open every chest across the island",       MI_TOGGLE, ACT_TOUR },
    { "Tour Travel Mode",        "Smooth constant-speed flight or instant teleport",      MI_VALUE,  ACT_TOUR_MODE },
    { "Chest Dwell Time",        "Pause duration at each chest during tour",              MI_VALUE,  ACT_CHEST_SPD },
    { "TP Nearest Chest",        "Fly once to the closest unopened chest",                MI_ACTION, ACT_TP_CHEST },
    { "Aura Radius (uu)",        "Chest Aura auto-open reach radius",                     MI_VALUE,  ACT_AURA_R },
};
static const MenuItem ADV_GRAPHICS[] = {
    { "PS4 FPS Boost Preset",    "Safe render scaler & blur/cloud optimization",          MI_VALUE,  ACT_FPS_BOOST },
    { "Resolution Scale (%)",    "Dynamic ScreenPercentage target (50% - 100%)",          MI_VALUE,  ACT_GFX_RES },
    { "View Distance Scale (%)", "Landscape & prop draw distance (50% - 150%)",           MI_VALUE,  ACT_GFX_VIEW },
    { "Apply Resolution & View", "Push Resolution & View Distance console vars now",      MI_ACTION, ACT_GFX_APPLY },
    { "Unlock FPS",              "Disable VSync & unlock 120 / Unlimited FPS",            MI_VALUE,  ACT_FPS_UNLOCK },
    { "Disable Shadows",         "Disable dynamic & contact shadows for higher FPS",      MI_TOGGLE, ACT_FPS_SHAD },
    { "Disable Grass",           "Hide dense foliage & grass terrain layers",             MI_TOGGLE, ACT_FPS_FOL },
};
static const MenuItem ADV_CONTAINER[] = {
    { "ESP Target Filter",       "Filter world overlays (All/Chests/Ammo/Drops/Veh)",    MI_VALUE,  ACT_ESP_FILTER },
    { "Chams Stencil Style",     "CustomDepth stencil outline ID (1 - 7)",                MI_VALUE,  ACT_STENCIL_ID },
    { "Show Searched Containers","Keep showing already-opened chests in dimmer tint",     MI_TOGGLE, ACT_SHOW_OPENED },
    { "World Max Distance (m)",  "Max render distance for world containers & vehicles",   MI_VALUE,  ACT_WORLD_DIST },
    { "Vehicle ESP",             "Highlight nearby cars, boats & vehicles with beacons",  MI_TOGGLE, ACT_ESP_VEH },
    { "Cannon ESP",              "Highlight cannons and mounted state",                   MI_TOGGLE, ACT_ESP_CANNON },
};
static const MenuItem ADV_CONSOLE[] = {
    { "Console Command Preset",  "Cycle verified Unreal console commands",               MI_VALUE,  ACT_CON_SEL },
    { "Run Selected Command",    "Execute chosen command via ExecuteConsoleCommand",      MI_ACTION, ACT_CON_RUN },
};
static const MenuItem ADV_SERVER[] = {
    { "Unlock / Show Trophies",  "Open platform achievements overlay screen",             MI_ACTION, ACT_TROPHIES },
    { "Thank Bus Driver",        "Send ServerThankBusDriver RPC immediately",             MI_ACTION, ACT_THANK_BUS },
    { "Give Resources (999)",    "Request 999 wood, brick, and metal",                    MI_ACTION, ACT_GIVE_MATS },
    { "Give Full Athena Kit",    "Call FortCheatManager::GiveAthenaFullKit",              MI_ACTION, ACT_FULL_KIT },
    { "Give Good Weapons",       "Call FortCheatManager::GiveGoodWeapons",                MI_ACTION, ACT_GOOD_WPNS },
    { "TP Safe Zone",            "Call FortCheatManager::TeleportToSafeZone",             MI_ACTION, ACT_TP_ZONE },
    { "Force Revive DBNO",       "Call FortCheatManager::ForceReviveFromDBNO",            MI_ACTION, ACT_FORCE_REVIVE },
    { "Toggle God Mode",         "Call ToggleUnlimitedHealth",                            MI_ACTION, ACT_GOD_MODE },
    { "Infinite Ammo",           "Call ToggleInfiniteAmmo",                               MI_ACTION, ACT_INF_AMMO },
    { "Infinite Build Mats",     "Call ToggleUnlimitedBuildMaterials",                    MI_ACTION, ACT_INF_MATS },
};
static const MenuItem ADV_LOBBY[] = {
    { "Free Camera",             "Toggle detached spectator free-camera",                 MI_TOGGLE, ACT_FREECAM },
    { "Respawn Player",          "Call FortCheatManager::RespawnPlayer",                  MI_ACTION, ACT_RESPAWN },
    { "Clear Map Fog",           "Reveal entire minimap & map fog of war",                MI_ACTION, ACT_CLEAR_FOG },
    { "Save Config",             "Save all #Get Smackd settings to disk cleanly",         MI_ACTION, ACT_CFG_SAVE },
    { "Load Config",             "Reload saved settings immediately from disk",           MI_ACTION, ACT_CFG_LOAD },
    { "Auto-Load on Boot",       "Apply saved config automatically at match start",       MI_TOGGLE, ACT_CFG_AUTOLOAD },
    { "Reset Defaults",          "Restore all menu values back to safe defaults",         MI_ACTION, ACT_CFG_RESET },
    { "Stop All Mods",           "Abort tours/aura and reset local physics overrides",    MI_ACTION, ACT_STOP_ALL },
};
static const MenuItem ADV_COSMETICS[] = {
    { "Match Skin Selector",     "Cycle outfits loaded by players in current match",      MI_VALUE,  ACT_SKIN_SEL },
    { "Scan & Apply Skin",       "Collect loaded skins & equip chosen outfit",            MI_ACTION, ACT_SKIN_APPLY },
    { "Reset Default Skin",      "Restore your original character outfit",                MI_ACTION, ACT_SKIN_RESET },
    { "Big Head Mode",           "Toggle FortCheatManager::ToggleBigHead",                MI_ACTION, ACT_BIG_HEAD },
};
static const MenuItem ADV_LEVELSEQ[] = {
    { "Player Tower Loop",       "Continuously hover/teleport above players",             MI_TOGGLE, ACT_TOWER },
    { "Tower Height (+uu)",      "Height offset above target players",                    MI_VALUE,  ACT_TOWER_H },
    { "Clear Visited Chests",    "Reset visited container cache so all chests re-open",   MI_ACTION, ACT_RESET_VIS },
    { "Rescan World Actors Now", "Force immediate level walk across all streaming levels",MI_ACTION, ACT_SCAN_NOW },
    { "Quick 5-Chest Tour",      "Auto-visit next 5 unopened chests & return home",       MI_ACTION, ACT_TOUR5 },
};

static const MenuItem *const MENU_TAB_LISTS[MENU_TABS] = {
    MENU_AIM, MENU_AIMFOV, MENU_PLRESP, MENU_STYLE, MENU_RANGE, MENU_LOOT,
    MENU_PICKAXE, MENU_CROSSHAIR, MENU_PLAYER, MENU_INTERFACE, MENU_ADVANCED
};
static const int MENU_TAB_COUNTS[MENU_TABS] = {
    (int)(sizeof MENU_AIM       / sizeof MENU_AIM[0]),
    (int)(sizeof MENU_AIMFOV    / sizeof MENU_AIMFOV[0]),
    (int)(sizeof MENU_PLRESP    / sizeof MENU_PLRESP[0]),
    (int)(sizeof MENU_STYLE     / sizeof MENU_STYLE[0]),
    (int)(sizeof MENU_RANGE     / sizeof MENU_RANGE[0]),
    (int)(sizeof MENU_LOOT      / sizeof MENU_LOOT[0]),
    (int)(sizeof MENU_PICKAXE   / sizeof MENU_PICKAXE[0]),
    (int)(sizeof MENU_CROSSHAIR / sizeof MENU_CROSSHAIR[0]),
    (int)(sizeof MENU_PLAYER    / sizeof MENU_PLAYER[0]),
    (int)(sizeof MENU_INTERFACE / sizeof MENU_INTERFACE[0]),
    (int)(sizeof MENU_ADVANCED  / sizeof MENU_ADVANCED[0]),
};
static const MenuItem *const ADV_TAB_LISTS[ADV_TABS] = {
    ADV_WEAPONS, ADV_VEHICLE, ADV_WORLD, ADV_GRAPHICS, ADV_CONTAINER,
    ADV_CONSOLE, ADV_SERVER, ADV_LOBBY, ADV_COSMETICS, ADV_LEVELSEQ
};
static const int ADV_TAB_COUNTS[ADV_TABS] = {
    (int)(sizeof ADV_WEAPONS   / sizeof ADV_WEAPONS[0]),
    (int)(sizeof ADV_VEHICLE   / sizeof ADV_VEHICLE[0]),
    (int)(sizeof ADV_WORLD     / sizeof ADV_WORLD[0]),
    (int)(sizeof ADV_GRAPHICS  / sizeof ADV_GRAPHICS[0]),
    (int)(sizeof ADV_CONTAINER / sizeof ADV_CONTAINER[0]),
    (int)(sizeof ADV_CONSOLE   / sizeof ADV_CONSOLE[0]),
    (int)(sizeof ADV_SERVER    / sizeof ADV_SERVER[0]),
    (int)(sizeof ADV_LOBBY     / sizeof ADV_LOBBY[0]),
    (int)(sizeof ADV_COSMETICS / sizeof ADV_COSMETICS[0]),
    (int)(sizeof ADV_LEVELSEQ  / sizeof ADV_LEVELSEQ[0]),
};

static void menu_format_badge(const MenuItem *it, char *badge, int bn, int *state) {
    *state = 0; // 0 = action, 1 = ON (green), 2 = OFF (dim), 3 = value (accent)
    badge[0] = 0;
    switch (it->act) {
    // AIM
    case ACT_AIM:          { int on = (g_aim || g_silent); snprintf(badge, bn, "%s", on ? "ON" : "OFF"); *state = on ? 1 : 2; } break;
    case ACT_AIM_MODE:     snprintf(badge, bn, "< %s >", g_aim_mode ? "SILENT" : "NORMAL"); *state = 3; break;
    case ACT_AIM_KEY:      snprintf(badge, bn, "< %s >", AIM_KEY_NAMES[g_aim_key % AIM_KEYS]); *state = 3; break;
    case ACT_AIM_PART:     snprintf(badge, bn, "< %s >", AIM_PART_NAME[g_aim_part % AIM_PARTS]); *state = 3; break;
    case ACT_AIM_SMOOTH:   if (g_aim_smooth) snprintf(badge, bn, "< %.1f >", (double)g_aim_smooth); else snprintf(badge, bn, "< INST >"); *state = 3; break;
    case ACT_AIM_BONE_OFF: snprintf(badge, bn, "< %+d cm >", g_aim_bone_off); *state = g_aim_bone_off ? 1 : 3; break;
    case ACT_AIM_VIS:      snprintf(badge, bn, "%s", g_aim_vis ? "ON" : "OFF"); *state = g_aim_vis ? 1 : 2; break;
    case ACT_AIM_PRIO:     snprintf(badge, bn, "< %s >", g_aim_prio ? "DISTANCE" : "CROSSHAIR"); *state = 3; break;
    case ACT_TEAM_CHK:     snprintf(badge, bn, "%s", g_team_check ? "ON" : "OFF"); *state = g_team_check ? 1 : 2; break;
    case ACT_SKIP_BOT:     snprintf(badge, bn, "%s", g_aim_skip_bot ? "ON" : "OFF"); *state = g_aim_skip_bot ? 1 : 2; break;
    case ACT_SKIP_DBNO:    snprintf(badge, bn, "%s", g_aim_skip_dbno ? "ON" : "OFF"); *state = g_aim_skip_dbno ? 1 : 2; break;
    case ACT_TRIG:         snprintf(badge, bn, "%s", g_triggerbot ? "ON" : "OFF"); *state = g_triggerbot ? 1 : 2; break;
    case ACT_TRIG_MODE:    snprintf(badge, bn, "< %s >", g_trig_mode ? "ALWAYS" : "ON AIM"); *state = 3; break;
    // AIM FOV
    case ACT_AIM_FOV:      snprintf(badge, bn, "< %d deg >", g_aim_fov); *state = 3; break;
    case ACT_SILENT_FOV:   if (g_silent_fov >= 180) snprintf(badge, bn, "< 360 ALL >"); else snprintf(badge, bn, "< %d deg >", g_silent_fov); *state = 3; break;
    case ACT_FOV_CIRCLE:   snprintf(badge, bn, "< %s >", g_fov_circle == 0 ? "OFF" : (g_fov_circle == 1 ? "ALWAYS" : "ADS ONLY")); *state = g_fov_circle ? 3 : 2; break;
    case ACT_FOV_THICK:    snprintf(badge, bn, "< %d px >", g_fov_thick); *state = 3; break;
    case ACT_FOV_COL:      snprintf(badge, bn, "< %s >", RET_COL_NAMES[g_fov_col % 7]); *state = 3; break;
    case ACT_SPINBOT:      snprintf(badge, bn, "%s", g_spinbot ? "ON" : "OFF"); *state = g_spinbot ? 1 : 2; break;
    case ACT_SPIN_SPD:     snprintf(badge, bn, "< %d >", g_spinbot_spd); *state = 3; break;
    // PLAYER ESP
    case ACT_ESP_PLR:      snprintf(badge, bn, "%s", g_esp_plr ? "ON" : "OFF"); *state = g_esp_plr ? 1 : 2; break;
    case ACT_ESP_BOX:      snprintf(badge, bn, "< %s >", g_esp_box == 0 ? "OFF" : (g_esp_box == 1 ? "CORNER" : "FULL")); *state = g_esp_box ? 3 : 2; break;
    case ACT_ESP_SKEL:     snprintf(badge, bn, "%s", g_esp_skel ? "ON" : "OFF"); *state = g_esp_skel ? 1 : 2; break;
    case ACT_ESP_HEAD:     snprintf(badge, bn, "%s", g_esp_head ? "ON" : "OFF"); *state = g_esp_head ? 1 : 2; break;
    case ACT_ESP_NAME:     snprintf(badge, bn, "%s", g_esp_name ? "ON" : "OFF"); *state = g_esp_name ? 1 : 2; break;
    case ACT_ESP_DIST_LBL: snprintf(badge, bn, "%s", g_esp_dist_lbl ? "ON" : "OFF"); *state = g_esp_dist_lbl ? 1 : 2; break;
    case ACT_ESP_HP:       snprintf(badge, bn, "%s", g_esp_hp ? "ON" : "OFF"); *state = g_esp_hp ? 1 : 2; break;
    case ACT_ESP_WPN:      snprintf(badge, bn, "%s", g_esp_wpn ? "ON" : "OFF"); *state = g_esp_wpn ? 1 : 2; break;
    case ACT_ESP_KILLS:    snprintf(badge, bn, "%s", g_esp_kills ? "ON" : "OFF"); *state = g_esp_kills ? 1 : 2; break;
    case ACT_ARROW_ESP:    snprintf(badge, bn, "%s", g_arrow_esp ? "ON" : "OFF"); *state = g_arrow_esp ? 1 : 2; break;
    case ACT_ESP_SNAP:     snprintf(badge, bn, "< %s >", g_esp_snap == 0 ? "OFF" : (g_esp_snap == 1 ? "BOTTOM" : (g_esp_snap == 2 ? "CENTER" : "TOP"))); *state = g_esp_snap ? 3 : 2; break;
    case ACT_CLEAN_LBL:    snprintf(badge, bn, "%s", g_clean_lbl ? "ON" : "OFF"); *state = g_clean_lbl ? 1 : 2; break;
    // ESP STYLE
    case ACT_VIS_COL:      snprintf(badge, bn, "< %s >", COLOR_NAMES[g_vis_col % 8]); *state = 3; break;
    case ACT_NVIS_COL:     snprintf(badge, bn, "< %s >", COLOR_NAMES[g_nvis_col % 8]); *state = 3; break;
    case ACT_RAINBOW:      snprintf(badge, bn, "%s", g_rainbow ? "ON" : "OFF"); *state = g_rainbow ? 1 : 2; break;
    case ACT_ESP_THICK:    snprintf(badge, bn, "< %d px >", g_esp_thick); *state = 3; break;
    case ACT_SNAP_THK:     snprintf(badge, bn, "< %d px >", g_snap_thk); *state = 3; break;
    case ACT_ESP_CHAMS:    snprintf(badge, bn, "< %s >", g_esp_chams == 0 ? "OFF" : (g_esp_chams == 1 ? "OUTLINE" : (g_esp_chams == 2 ? "GLOW" : "WIRE"))); *state = g_esp_chams ? 1 : 2; break;
    case ACT_RGB_CHAMS:    snprintf(badge, bn, "%s", g_rgb_chams ? "ON" : "OFF"); *state = g_rgb_chams ? 1 : 2; break;
    case ACT_ESP_FILL:     snprintf(badge, bn, "%s", g_esp_fill ? "ON" : "OFF"); *state = g_esp_fill ? 1 : 2; break;
    // ESP RANGE
    case ACT_ESP_DIST:     if (!g_esp_plr_dist) snprintf(badge, bn, "< UNLIM >"); else snprintf(badge, bn, "< %dm >", g_esp_plr_dist); *state = 3; break;
    case ACT_SKEL_DIST:    if (!g_skel_dist) snprintf(badge, bn, "< UNLIM >"); else snprintf(badge, bn, "< %dm >", g_skel_dist); *state = 3; break;
    case ACT_NAME_DIST:    if (!g_name_dist) snprintf(badge, bn, "< UNLIM >"); else snprintf(badge, bn, "< %dm >", g_name_dist); *state = 3; break;
    case ACT_WPN_DIST:     if (!g_wpn_dist) snprintf(badge, bn, "< UNLIM >"); else snprintf(badge, bn, "< %dm >", g_wpn_dist); *state = 3; break;
    case ACT_ARROW_DIST:   if (!g_arrow_dist) snprintf(badge, bn, "< UNLIM >"); else snprintf(badge, bn, "< %dm >", g_arrow_dist); *state = 3; break;
    case ACT_SIMP_DIST:    if (!g_simp_dist) snprintf(badge, bn, "< OFF >"); else snprintf(badge, bn, "< %dm >", g_simp_dist); *state = g_simp_dist ? 3 : 2; break;
    // LOOT
    case ACT_ESP_LOOT:     snprintf(badge, bn, "%s", g_esp_loot ? "ON" : "OFF"); *state = g_esp_loot ? 1 : 2; break;
    case ACT_LOOT_DIST:    snprintf(badge, bn, "< %dm >", g_loot_dist); *state = 3; break;
    case ACT_ESP_AMMO:     snprintf(badge, bn, "%s", g_esp_ammo ? "ON" : "OFF"); *state = g_esp_ammo ? 1 : 2; break;
    case ACT_LOOT_HEAL:    snprintf(badge, bn, "%s", g_loot_heal ? "ON" : "OFF"); *state = g_loot_heal ? 1 : 2; break;
    case ACT_LOOT_WPN:     snprintf(badge, bn, "%s", g_loot_wpn ? "ON" : "OFF"); *state = g_loot_wpn ? 1 : 2; break;
    case ACT_LOOT_RAR:     snprintf(badge, bn, "< %s >", RARITY_NAMES[g_loot_min_rar % 5]); *state = 3; break;
    case ACT_AUTOPICK:     snprintf(badge, bn, "%s", g_autopick ? "ON" : "OFF"); *state = g_autopick ? 1 : 2; break;
    case ACT_AUTOPICK_R:   snprintf(badge, bn, "< %d cm >", g_autopick_r); *state = 3; break;
    case ACT_ESP_CHEST:    snprintf(badge, bn, "%s", g_esp_chest ? "ON" : "OFF"); *state = g_esp_chest ? 1 : 2; break;
    case ACT_ESP_DROP:     snprintf(badge, bn, "%s", g_esp_drop ? "ON" : "OFF"); *state = g_esp_drop ? 1 : 2; break;
    case ACT_AURA:         snprintf(badge, bn, "%s", g_aura ? "ON" : "OFF"); *state = g_aura ? 1 : 2; break;
    // PICKAXE
    case ACT_PK_MOD:       snprintf(badge, bn, "%s", g_pk_mod ? "ON" : "OFF"); *state = g_pk_mod ? 1 : 2; break;
    case ACT_PK_MULT:      snprintf(badge, bn, "< %.1fx >", g_pk_mult / 10.0); *state = 3; break;
    case ACT_AUTOPK:       snprintf(badge, bn, "%s", g_autopk ? "ON" : "OFF"); *state = g_autopk ? 1 : 2; break;
    // CROSSHAIR
    case ACT_CROSSHAIR:    snprintf(badge, bn, "< %s >", g_crosshair == 0 ? "OFF" : (g_crosshair == 1 ? "CROSS" : (g_crosshair == 2 ? "DOT" : "BOTH"))); *state = g_crosshair ? 3 : 2; break;
    case ACT_CH_SZ:        snprintf(badge, bn, "< %d px >", g_ch_sz); *state = 3; break;
    case ACT_CH_GAP:       snprintf(badge, bn, "< %d px >", g_ch_gap); *state = 3; break;
    case ACT_CH_THK:       snprintf(badge, bn, "< %d px >", g_ch_thk); *state = 3; break;
    case ACT_CH_COL:       snprintf(badge, bn, "< %s >", RET_COL_NAMES[g_ch_col % 7]); *state = 3; break;
    case ACT_HITMARKER:    snprintf(badge, bn, "%s", g_hitmarker ? "ON" : "OFF"); *state = g_hitmarker ? 1 : 2; break;
    case ACT_DMG_NUMS:     snprintf(badge, bn, "%s", g_dmg_nums ? "ON" : "OFF"); *state = g_dmg_nums ? 1 : 2; break;
    // PLAYER
    case ACT_INST_REVIVE:  snprintf(badge, bn, "%s", g_inst_revive ? "ON" : "OFF"); *state = g_inst_revive ? 1 : 2; break;
    case ACT_CAM_FOV:      if (g_fov_chg) { snprintf(badge, bn, "< %d deg >", g_fov_chg); *state = 1; } else { snprintf(badge, bn, "OFF"); *state = 2; } break;
    case ACT_AUTODOOR:     snprintf(badge, bn, "%s", g_autodoor ? "ON" : "OFF"); *state = g_autodoor ? 1 : 2; break;
    case ACT_PLAYER_FLY:   snprintf(badge, bn, "%s", g_player_fly ? "ON" : "OFF"); *state = g_player_fly ? 1 : 2; break;
    case ACT_FLY_SPD:      snprintf(badge, bn, "< %d >", g_fly_spd); *state = 3; break;
    case ACT_SIZE_MULT:    snprintf(badge, bn, "< %d%% >", g_size_pct); *state = (g_size_pct != 100) ? 1 : 3; break;
    case ACT_SELF_HIDE:    snprintf(badge, bn, "%s", g_self_hidden ? "ON" : "OFF"); *state = g_self_hidden ? 1 : 2; break;
    case ACT_FAST_BUILD:   snprintf(badge, bn, "%s", g_fast_build ? "ON" : "OFF"); *state = g_fast_build ? 1 : 2; break;
    case ACT_TURN_SPD:     snprintf(badge, bn, "< %d%% >", g_turn_pct); *state = (g_turn_pct != 100) ? 1 : 3; break;
    // INTERFACE
    case ACT_MENU_SCALE:   snprintf(badge, bn, "< %d%% >", g_menu_scale); *state = 3; break;
    case ACT_TEXT_SCALE:   snprintf(badge, bn, "< %d%% >", g_text_scale); *state = 3; break;
    case ACT_MENU_POS:     snprintf(badge, bn, "< %s >", MENU_POS_NAMES[g_menu_pos % 4]); *state = 3; break;
    case ACT_MENU_BG_OP:   snprintf(badge, bn, "< %d%% >", g_menu_bg_op); *state = 3; break;
    case ACT_FPS_SHOW:     snprintf(badge, bn, "%s", g_fps_show ? "ON" : "OFF"); *state = g_fps_show ? 1 : 2; break;
    case ACT_MENU_THEME:   snprintf(badge, bn, "< %s >", MENU_THEME_NAMES[g_theme % MENU_THEMES]); *state = 3; break;
    case ACT_WM_ON:        snprintf(badge, bn, "%s", g_wm_on ? "ON" : "OFF"); *state = g_wm_on ? 1 : 2; break;
    case ACT_FL_ON:        snprintf(badge, bn, "%s", g_feat_list ? "ON" : "OFF"); *state = g_feat_list ? 1 : 2; break;
    case ACT_ENEMY_HUD:    snprintf(badge, bn, "%s", g_enemy_hud ? "ON" : "OFF"); *state = g_enemy_hud ? 1 : 2; break;
    case ACT_STREAMER:     snprintf(badge, bn, "%s", g_streamer ? "ON" : "OFF"); *state = g_streamer ? 1 : 2; break;
    case ACT_WM_X:         snprintf(badge, bn, "< %d%% >", g_wm_x); *state = 3; break;
    case ACT_WM_Y:         snprintf(badge, bn, "< %d%% >", g_wm_y); *state = 3; break;
    case ACT_FL_X:         snprintf(badge, bn, "< %d%% >", g_fl_x); *state = 3; break;
    case ACT_FL_Y:         snprintf(badge, bn, "< %d%% >", g_fl_y); *state = 3; break;
    case ACT_EH_X:         snprintf(badge, bn, "< %d%% >", g_eh_x); *state = 3; break;
    case ACT_EH_Y:         snprintf(badge, bn, "< %d%% >", g_eh_y); *state = 3; break;
    case ACT_MENU_X:       snprintf(badge, bn, "< %d%% >", g_menu_x); *state = 3; break;
    case ACT_MENU_Y:       snprintf(badge, bn, "< %d%% >", g_menu_y); *state = 3; break;
    // ADVANCED ENTRY & TOOLS
    case ACT_OPEN_ADV:     snprintf(badge, bn, "10 TOOLS >"); *state = 0; break;
    case ACT_WPN_RATE:     snprintf(badge, bn, "< %d%% >", g_wpn_rate); *state = (g_wpn_rate != 100) ? 1 : 3; break;
    case ACT_NO_RECOIL:    snprintf(badge, bn, "%s", g_no_recoil ? "ON" : "OFF"); *state = g_no_recoil ? 1 : 2; break;
    case ACT_NO_OVERHEAT:  snprintf(badge, bn, "%s", g_no_overheat ? "ON" : "OFF"); *state = g_no_overheat ? 1 : 2; break;
    case ACT_NO_SPREAD:    snprintf(badge, bn, "%s", g_no_spread ? "ON" : "OFF"); *state = g_no_spread ? 1 : 2; break;
    case ACT_AUTOFIRE:     snprintf(badge, bn, "%s", g_autofire ? "ON" : "OFF"); *state = g_autofire ? 1 : 2; break;
    case ACT_ADS_AIR:      snprintf(badge, bn, "%s", g_ads_air ? "ON" : "OFF"); *state = g_ads_air ? 1 : 2; break;
    case ACT_VEH_FLY:      snprintf(badge, bn, "%s", g_veh_fly ? "ON" : "OFF"); *state = g_veh_fly ? 1 : 2; break;
    case ACT_FLY_VEH_MARKER:snprintf(badge, bn, "%s", g_marker_fly ? "FLYING" : "OFF"); *state = g_marker_fly ? 1 : 2; break;
    case ACT_MARKER_SPD:   snprintf(badge, bn, "< %d >", g_marker_spd); *state = 3; break;
    case ACT_WARP_VEH_MARKER:snprintf(badge, bn, "WARP"); *state = 0; break;
    case ACT_TP_FOOT_MARKER: snprintf(badge, bn, "TP"); *state = 0; break;
    case ACT_GOTO_CANNON:  snprintf(badge, bn, "GO"); *state = 0; break;
    case ACT_CANNON_REQ:   snprintf(badge, bn, "%s", g_need_cannon ? "ON" : "OFF"); *state = g_need_cannon ? 1 : 2; break;
    case ACT_KICK_GUARD:   snprintf(badge, bn, "%s", g_kickguard ? "ON" : "OFF"); *state = g_kickguard ? 1 : 2; break;
    case ACT_WATER_GUARD:  snprintf(badge, bn, "%s", g_waterguard ? "ON" : "OFF"); *state = g_waterguard ? 1 : 2; break;
    case ACT_SEAT_LOCK:    snprintf(badge, bn, "%s", g_seatlock ? "ON" : "OFF"); *state = g_seatlock ? 1 : 2; break;
    case ACT_MOVE_STYLE:   snprintf(badge, bn, "< %s >", g_move_style == 0 ? "WALK" : (g_move_style == 1 ? "FLY" : "GHOST")); *state = 3; break;
    case ACT_HOLD_MOVE:    snprintf(badge, bn, "%s", g_hold_move ? "ON" : "OFF"); *state = g_hold_move ? 1 : 2; break;
    case ACT_DESTROY_TGT:  snprintf(badge, bn, "DESTROY"); *state = 0; break;
    case ACT_HIDE_TGT:     snprintf(badge, bn, "HIDE"); *state = 0; break;
    case ACT_TOUR:         if (g_tauto && g_tmode == 0) { snprintf(badge, bn, "ON %d/%d", g_ti, g_tn); *state = 1; } else { snprintf(badge, bn, "OFF"); *state = 2; } break;
    case ACT_TOUR_MODE:    snprintf(badge, bn, "< %s >", g_instant ? "INSTANT" : "FLY"); *state = 3; break;
    case ACT_CHEST_SPD:    snprintf(badge, bn, "< %.1fs >", g_tstep / 1000.0); *state = 3; break;
    case ACT_TP_CHEST:     snprintf(badge, bn, "RUN"); *state = 0; break;
    case ACT_AURA_R:       snprintf(badge, bn, "< %d uu >", (int)g_aura_r); *state = 3; break;
    case ACT_FPS_BOOST:    snprintf(badge, bn, "< %s >", g_fps_boost == 0 ? "OFF" : (g_fps_boost == 1 ? "BOOST" : "ULTRA")); *state = g_fps_boost ? 1 : 2; break;
    case ACT_GFX_RES:      snprintf(badge, bn, "< %d%% >", g_gfx_res); *state = 3; break;
    case ACT_GFX_VIEW:     snprintf(badge, bn, "< %d%% >", g_gfx_view); *state = 3; break;
    case ACT_GFX_APPLY:    snprintf(badge, bn, "APPLY"); *state = 0; break;
    case ACT_FPS_UNLOCK:   snprintf(badge, bn, "< %s >", g_fps_unlock == 0 ? "OFF" : (g_fps_unlock == 1 ? "120 FPS" : "UNLIMITED")); *state = g_fps_unlock ? 1 : 2; break;
    case ACT_FPS_SHAD:     snprintf(badge, bn, "%s", g_fps_shadows ? "ON" : "OFF"); *state = g_fps_shadows ? 1 : 2; break;
    case ACT_FPS_FOL:      snprintf(badge, bn, "%s", g_fps_foliage ? "ON" : "OFF"); *state = g_fps_foliage ? 1 : 2; break;
    case ACT_ESP_FILTER:   snprintf(badge, bn, "< %s >", g_esp_filter == 0 ? "ALL" : (g_esp_filter == 1 ? "CHESTS" : (g_esp_filter == 2 ? "AMMO" : (g_esp_filter == 3 ? "DROPS" : "VEHICLES")))); *state = 3; break;
    case ACT_STENCIL_ID:   snprintf(badge, bn, "< ID %d >", g_stencil_id); *state = 3; break;
    case ACT_SHOW_OPENED:  snprintf(badge, bn, "%s", g_show_opened ? "ON" : "OFF"); *state = g_show_opened ? 1 : 2; break;
    case ACT_WORLD_DIST:   snprintf(badge, bn, "< %dm >", g_esp_world_dist); *state = 3; break;
    case ACT_ESP_VEH:      snprintf(badge, bn, "%s", g_esp_veh ? "ON" : "OFF"); *state = g_esp_veh ? 1 : 2; break;
    case ACT_ESP_CANNON:   snprintf(badge, bn, "%s", g_esp ? "ON" : "OFF"); *state = g_esp ? 1 : 2; break;
    case ACT_CON_SEL:      snprintf(badge, bn, "< %s >", CONSOLE_CMDS[g_console_sel % N_CONSOLE_CMDS]); *state = 3; break;
    case ACT_CON_RUN:      snprintf(badge, bn, "RUN"); *state = 0; break;
    case ACT_TROPHIES:     snprintf(badge, bn, "UNLOCK"); *state = 0; break;
    case ACT_THANK_BUS:    snprintf(badge, bn, "SEND"); *state = 0; break;
    case ACT_GIVE_MATS:    snprintf(badge, bn, "999"); *state = 0; break;
    case ACT_FULL_KIT:     snprintf(badge, bn, "GIVE"); *state = 0; break;
    case ACT_GOOD_WPNS:    snprintf(badge, bn, "GIVE"); *state = 0; break;
    case ACT_TP_ZONE:      snprintf(badge, bn, "TP"); *state = 0; break;
    case ACT_FORCE_REVIVE: snprintf(badge, bn, "REVIVE"); *state = 0; break;
    case ACT_GOD_MODE:     snprintf(badge, bn, "TOGGLE"); *state = 0; break;
    case ACT_INF_AMMO:     snprintf(badge, bn, "TOGGLE"); *state = 0; break;
    case ACT_INF_MATS:     snprintf(badge, bn, "TOGGLE"); *state = 0; break;
    case ACT_FREECAM:      snprintf(badge, bn, "%s", g_cm_freecam ? "ON" : "OFF"); *state = g_cm_freecam ? 1 : 2; break;
    case ACT_RESPAWN:      snprintf(badge, bn, "RUN"); *state = 0; break;
    case ACT_CLEAR_FOG:    snprintf(badge, bn, "CLEAR"); *state = 0; break;
    case ACT_CFG_SAVE:     snprintf(badge, bn, "%s", g_cfg_status); *state = 0; break;
    case ACT_CFG_LOAD:     snprintf(badge, bn, "LOAD"); *state = 0; break;
    case ACT_CFG_AUTOLOAD: snprintf(badge, bn, "%s", g_cfg_autoload ? "ON" : "OFF"); *state = g_cfg_autoload ? 1 : 2; break;
    case ACT_CFG_RESET:    snprintf(badge, bn, "RESET"); *state = 0; break;
    case ACT_STOP_ALL:     snprintf(badge, bn, "STOP"); *state = 0; break;
    case ACT_SKIN_SEL:
        if (!g_skin_count) { snprintf(badge, bn, "NONE"); *state = 2; }
        else { int si = (g_skin_sel % g_skin_count + g_skin_count) % g_skin_count; snprintf(badge, bn, "%s", g_skins[si].name); *state = g_skin_swapped ? 1 : 3; }
        break;
    case ACT_SKIN_APPLY:   snprintf(badge, bn, "APPLY (%d)", g_skin_count); *state = 0; break;
    case ACT_SKIN_RESET:   snprintf(badge, bn, "RESET"); *state = 0; break;
    case ACT_BIG_HEAD:     snprintf(badge, bn, "TOGGLE"); *state = 0; break;
    case ACT_TOWER:        if (g_tauto && g_tmode == 2) { snprintf(badge, bn, "ON %d/%d", g_ti, g_tn); *state = 1; } else { snprintf(badge, bn, "OFF"); *state = 2; } break;
    case ACT_TOWER_H:      snprintf(badge, bn, "< %d uu >", g_tower_h); *state = 3; break;
    case ACT_RESET_VIS:    snprintf(badge, bn, "CLR (%d)", g_nvis); *state = 0; break;
    case ACT_SCAN_NOW:     snprintf(badge, bn, "SCAN"); *state = 0; break;
    case ACT_TOUR5:        snprintf(badge, bn, "RUN 5"); *state = 0; break;
    }
}

typedef struct { LC p1, p2, border, sel; } ThemePal;
static void menu_theme_pal(ThemePal *out) {
    static const LC P1[MENU_THEMES] = {
        { 1.000f, 0.239f, 0.651f, 1.00f }, // SMACKD pink
        { 0.140f, 0.900f, 0.950f, 1.00f }, // CYBER cyan
        { 0.980f, 0.220f, 0.280f, 1.00f }, // CRIMSON red
        { 0.220f, 0.940f, 0.560f, 1.00f }, // EMERALD green
        { 1.000f, 0.780f, 0.180f, 1.00f }, // GOLD amber
    };
    static const LC P2[MENU_THEMES] = {
        { 0.220f, 0.659f, 1.000f, 1.00f },
        { 0.580f, 0.340f, 1.000f, 1.00f },
        { 1.000f, 0.560f, 0.200f, 1.00f },
        { 0.180f, 0.740f, 0.920f, 1.00f },
        { 0.980f, 0.440f, 0.180f, 1.00f },
    };
    static const LC BD[MENU_THEMES] = {
        { 0.220f, 0.285f, 0.460f, 0.95f },
        { 0.160f, 0.420f, 0.520f, 0.95f },
        { 0.480f, 0.160f, 0.210f, 0.95f },
        { 0.160f, 0.440f, 0.300f, 0.95f },
        { 0.480f, 0.380f, 0.140f, 0.95f },
    };
    static const LC SL[MENU_THEMES] = {
        { 0.125f, 0.165f, 0.275f, 0.96f },
        { 0.100f, 0.220f, 0.290f, 0.96f },
        { 0.240f, 0.095f, 0.125f, 0.96f },
        { 0.090f, 0.220f, 0.155f, 0.96f },
        { 0.230f, 0.185f, 0.085f, 0.96f },
    };
    int t = g_theme;
    if (t < 0 || t >= MENU_THEMES) t = 0;
    out->p1 = P1[t]; out->p2 = P2[t]; out->border = BD[t]; out->sel = SL[t];
}

static LC rainbow_lc(void);
static LC palette_color(int idx, const ThemePal *pal, LC rb) {
    switch (idx) {
    default:
    case 0: return pal->p1;
    case 1: return (LC){ 0.98f, 0.99f, 1.00f, 1.0f };
    case 2: return (LC){ 0.20f, 0.96f, 0.42f, 1.0f };
    case 3: return (LC){ 0.16f, 0.88f, 1.00f, 1.0f };
    case 4: return (LC){ 1.00f, 0.86f, 0.18f, 1.0f };
    case 5: return (LC){ 1.00f, 0.28f, 0.68f, 1.0f };
    case 6: return (LC){ 1.00f, 0.56f, 0.14f, 1.0f };
    case 7: return (LC){ 1.00f, 0.22f, 0.26f, 1.0f };
    }
    (void)rb;
}
static LC reticle_color(int idx, const ThemePal *pal, LC rb) {
    switch (idx) {
    default:
    case 0: return pal->p1;
    case 1: return (LC){ 0.98f, 0.99f, 1.00f, 1.0f };
    case 2: return (LC){ 0.16f, 0.88f, 1.00f, 1.0f };
    case 3: return (LC){ 1.00f, 0.22f, 0.26f, 1.0f };
    case 4: return (LC){ 0.20f, 0.96f, 0.42f, 1.0f };
    case 5: return (LC){ 1.00f, 0.86f, 0.18f, 1.0f };
    case 6: return rb;
    }
}

static void menu_render_preview(double px, double py, double pw, double ph, double S, double tS, const ThemePal *pal, LC rb) {
    double r = 9.0 * S, bw = pw - 20.0 * S;
    float alpha = (float)g_menu_bg_op / 100.0f; if (alpha < 0.55f) alpha = 0.55f; if (alpha > 1.0f) alpha = 1.0f;
    LC bg     = { 0.028f, 0.035f, 0.062f, alpha };
    LC hdr_bg = { 0.044f, 0.056f, 0.096f, 0.98f };
    LC grid_c = { 0.120f, 0.155f, 0.245f, 0.55f };
    LC wtx    = { 1.00f, 1.00f, 1.00f, 1.0f };
    LC shd    = { 0.00f, 0.00f, 0.00f, 0.95f };
    c_fill_round(px, py, pw, ph, r, bg);
    c_fill_round(px, py, pw, 36.0 * S, r, hdr_bg);
    c_fill(px, py + 24.0 * S, pw, 12.0 * S, hdr_bg);
    c_fill(px + r, py, (pw - 2.0 * r), 3.0 * S, pal->p2);
    c_line(px + 2.0 * S, py + 36.0 * S, px + pw - 2.0 * S, py + 36.0 * S, 1.0 * S, pal->border);
    c_text_ex("LIVE PREVIEW", px + 14.0 * S, py + 18.0 * S, 0.86 * tS, pal->p2, shd, 0, 1);
    c_text_ex("#Get Smackd", px + pw - 14.0 * S, py + 18.0 * S, 0.78 * tS, pal->p1, shd, 2, 1);

    // Subtle preview grid
    double gx0 = px + 14.0 * S, gy0 = py + 48.0 * S, gw = pw - 28.0 * S, gh = ph - 96.0 * S;
    c_fill_round(gx0, gy0, gw, gh, 6.0 * S, (LC){ 0.018f, 0.024f, 0.044f, 0.92f });
    for (int k = 1; k < 4; k++) {
        c_line(gx0, gy0 + gh * k / 4.0, gx0 + gw, gy0 + gh * k / 4.0, 0.8 * S, grid_c);
        c_line(gx0 + gw * k / 4.0, gy0, gx0 + gw * k / 4.0, gy0 + gh, 0.8 * S, grid_c);
    }

    // Simulated enemy silhouette in center of preview pane
    double pcx = gx0 + gw * 0.5, btop = gy0 + 42.0 * S, bh = gh - 84.0 * S, bwid = bh * 0.48;
    double bx = pcx - bwid * 0.5, by = btop;
    LC esp_c = g_rainbow ? rb : palette_color(g_vis_col, pal, rb);
    double thk = (double)(g_esp_thick >= 1 && g_esp_thick <= 5 ? g_esp_thick : 2) * S;

    if (g_esp_box && g_esp_fill)
        c_fill(bx, by, bwid, bh, (LC){ esp_c.r * 0.16f, esp_c.g * 0.16f, esp_c.b * 0.16f, 0.34f });
    if (g_esp_box == 1) { c_corner_box(bx, by, bwid, bh, thk, esp_c); }
    else if (g_esp_box == 2) { c_box(bx, by, bwid, bh, thk, esp_c); }

    if (g_esp_skel) {
        double hx = pcx, hy = by + bh * 0.12, nk_y = by + bh * 0.22, pl_y = by + bh * 0.55;
        double sl_x = pcx - bwid * 0.32, sr_x = pcx + bwid * 0.32, sy = by + bh * 0.26;
        double el_x = pcx - bwid * 0.40, er_x = pcx + bwid * 0.40, ey = by + bh * 0.42;
        double hl_x = pcx - bwid * 0.22, hr_x = pcx + bwid * 0.22, ky = by + bh * 0.76, fy = by + bh * 0.96;
        c_line(hx, hy, pcx, nk_y, thk * 0.85, esp_c);
        c_line(pcx, nk_y, pcx, pl_y, thk * 0.85, esp_c);
        c_line(sl_x, sy, sr_x, sy, thk * 0.85, esp_c);
        c_line(sl_x, sy, el_x, ey, thk * 0.85, esp_c);
        c_line(sr_x, sy, er_x, ey, thk * 0.85, esp_c);
        c_line(pcx, pl_y, hl_x, ky, thk * 0.85, esp_c);
        c_line(pcx, pl_y, hr_x, ky, thk * 0.85, esp_c);
        c_line(hl_x, ky, hl_x - 3.0 * S, fy, thk * 0.85, esp_c);
        c_line(hr_x, ky, hr_x + 3.0 * S, fy, thk * 0.85, esp_c);
        if (g_esp_head) c_box_round(hx - 6.0 * S, hy - 6.0 * S, 12.0 * S, 12.0 * S, 6.0 * S, 1.5 * S, esp_c);
    }
    if (g_esp_hp) {
        double hbx = bx - 8.0 * S, shx = hbx - 6.5 * S;
        c_fill(hbx, by, 4.5 * S, bh, (LC){ 0.05f, 0.05f, 0.05f, 0.9f });
        c_fill(hbx + 1.0 * S, by + bh * 0.15, 2.5 * S, bh * 0.85, (LC){ 0.14f, 0.94f, 0.32f, 1.0f });
        c_fill(shx, by, 4.5 * S, bh, (LC){ 0.05f, 0.05f, 0.05f, 0.9f });
        c_fill(shx + 1.0 * S, by + bh * 0.35, 2.5 * S, bh * 0.65, (LC){ 0.16f, 0.58f, 1.00f, 1.0f });
    }
    if (g_esp_name) {
        char nbuf[32];
        snprintf(nbuf, sizeof nbuf, "%s%s", g_streamer ? "Player" : "EnemyTag", g_esp_kills ? " 4K" : "");
        c_text_ex(nbuf, pcx, by - 14.0 * S, 0.82 * tS, esp_c, shd, 1, 1);
    }
    if (g_esp_wpn)
        c_text_ex("Pump Shotgun", pcx, by + bh + 14.0 * S, 0.78 * tS, pal->p2, shd, 1, 1);
    if (g_esp_dist_lbl)
        c_text_ex("42m", bx + bwid + 8.0 * S, by + bh - 6.0 * S, 0.78 * tS, wtx, shd, 0, 1);
    if (g_crosshair) {
        LC cc = reticle_color(g_ch_col, pal, rb);
        double cs = (double)g_ch_sz * S, cg = (double)g_ch_gap * S, ct = (double)g_ch_thk * S;
        double cy_m = gy0 + gh * 0.5;
        if (g_crosshair != 2) {
            c_line(pcx - cg - cs, cy_m, pcx - cg, cy_m, ct, cc);
            c_line(pcx + cg, cy_m, pcx + cg + cs, cy_m, ct, cc);
            c_line(pcx, cy_m - cg - cs, pcx, cy_m - cg, ct, cc);
            c_line(pcx, cy_m + cg, pcx, cy_m + cg + cs, ct, cc);
        }
        if (g_crosshair >= 2)
            c_fill_round(pcx - (ct + 1.0 * S), cy_m - (ct + 1.0 * S), (ct + 1.0 * S) * 2.0, (ct + 1.0 * S) * 2.0, ct + 1.0 * S, cc);
    }
    char meta[48];
    snprintf(meta, sizeof meta, "Range: %s | Theme: %s",
             g_esp_plr_dist ? (g_simp_dist ? "Custom+Simp" : "Custom") : "Unlimited",
             MENU_THEME_NAMES[g_theme % MENU_THEMES]);
    c_text_ex(meta, px + pw * 0.5, py + ph - 22.0 * S, 0.76 * tS, (LC){ 0.74f, 0.80f, 0.90f, 1.0f }, shd, 1, 1);
    c_box_round(px, py, pw, ph, r, 1.4 * S, pal->border);
    (void)bw;
}

static void menu_render(uint64_t canvas) {
    g_canvas = canvas;
    int sw, sh; get_cv_size(canvas, &sw, &sh);
    double S0 = sw / 1920.0; if (S0 < 0.5) S0 = 0.5; if (S0 > 2.0) S0 = 2.0;
    double S = S0 * ((double)g_menu_scale / 100.0);
    double tS = S * ((double)g_text_scale / 100.0);

    int tab_cnt = g_adv_mode ? ADV_TABS : MENU_TABS;
    int cur_tab = g_adv_mode ? g_adv_tab : g_mtab;
    if (cur_tab < 0 || cur_tab >= tab_cnt) cur_tab = 0;
    const MenuItem *items = g_adv_mode ? ADV_TAB_LISTS[cur_tab] : MENU_TAB_LISTS[cur_tab];
    int count = g_adv_mode ? ADV_TAB_COUNTS[cur_tab] : MENU_TAB_COUNTS[cur_tab];
    if (g_msel < 0 || g_msel >= count) g_msel = 0;
    int vis_rows = count < MENU_VIEW_ROWS ? count : MENU_VIEW_ROWS;
    if (g_msel < g_mscroll) g_mscroll = g_msel;
    if (g_msel >= g_mscroll + vis_rows) g_mscroll = g_msel - vis_rows + 1;
    if (g_mscroll < 0) g_mscroll = 0;
    if (count > vis_rows && g_mscroll > count - vis_rows) g_mscroll = count - vis_rows;

    int show_preview = (!g_adv_mode && (cur_tab == 2 || cur_tab == 3 || cur_tab == 4 || cur_tab == 7 || cur_tab == 9));
    const double w = 880.0 * S, side_w = 192.0 * S;
    const double prev_w = show_preview ? (310.0 * S) : 0.0;
    const double prev_gap = show_preview ? (12.0 * S) : 0.0;
    const double tot_w = w + prev_gap + prev_w;
    const double hdr_h = 48.0 * S, sub_h = 32.0 * S, row_h = 35.0 * S, pad_y = 8.0 * S, ftr_h = 34.0 * S;
    const double body_h = MENU_VIEW_ROWS * row_h;
    const double h = hdr_h + sub_h + pad_y + body_h + pad_y + ftr_h;

    double px_pct = (double)g_menu_x / 100.0, py_pct = (double)g_menu_y / 100.0;
    if (g_menu_pos == 1) { px_pct = 0.50; py_pct = 0.50; }
    else if (g_menu_pos == 2) { px_pct = 0.03; py_pct = 0.25; }
    else if (g_menu_pos == 3) { px_pct = 0.97; py_pct = 0.25; }
    double x = ((double)sw - tot_w) * px_pct;
    double y = ((double)sh - h) * py_pct;
    if (x < 8.0 * S0) x = 8.0 * S0; if (x + tot_w > sw - 8.0 * S0) x = sw - tot_w - 8.0 * S0;
    if (y < 8.0 * S0) y = 8.0 * S0; if (y + h > sh - 8.0 * S0) y = sh - h - 8.0 * S0;

    const double body_y = y + hdr_h;
    const double cx_main = x + side_w;
    const double main_w = w - side_w;
    const double list_y = body_y + sub_h + pad_y;
    const double ftr_y = y + h - ftr_h;

    ThemePal pal; menu_theme_pal(&pal);
    LC rb = rainbow_lc();
    float alpha = (float)g_menu_bg_op / 100.0f; if (alpha < 0.55f) alpha = 0.55f; if (alpha > 1.0f) alpha = 1.0f;
    LC bg       = { 0.030f, 0.038f, 0.066f, alpha };
    LC side_bg  = { 0.022f, 0.028f, 0.050f, alpha < 0.98f ? alpha + 0.02f : 0.98f };
    LC hdr_bg   = { 0.046f, 0.058f, 0.098f, 0.98f };
    LC card_bg  = { 0.040f, 0.050f, 0.084f, 0.95f };
    LC row_alt  = { 0.048f, 0.060f, 0.100f, 0.85f };
    LC row_sel  = pal.sel;
    LC pink     = g_rainbow ? rb : pal.p1;
    LC blue     = pal.p2;
    LC border   = pal.border;
    LC div_c    = { 0.145f, 0.185f, 0.300f, 0.85f };
    LC sw_on    = { 0.130f, 0.720f, 0.480f, 1.00f };
    LC sw_off   = { 0.130f, 0.150f, 0.215f, 1.00f };
    LC pill_val = { 0.095f, 0.210f, 0.380f, 0.96f };
    LC pill_act = { 0.340f, 0.105f, 0.240f, 0.96f };
    LC wtx      = { 1.00f, 1.00f, 1.00f, 1.0f };
    LC dim      = { 0.82f, 0.87f, 0.94f, 1.0f };
    LC dim_f    = { 0.68f, 0.75f, 0.86f, 1.0f };
    LC on_tx    = { 0.48f, 1.00f, 0.80f, 1.0f };
    LC val_tx   = { 0.60f, 0.90f, 1.00f, 1.0f };
    LC act_tx   = { 1.00f, 0.68f, 0.88f, 1.0f };
    LC shd      = { 0.00f, 0.00f, 0.00f, 0.95f };

    // Rounded outer frame + sidebar + header + footer
    double rad = 11.0 * S, r_sm = 6.0 * S, r_pill = 5.0 * S;
    c_fill_round(x, y, w, h, rad, bg);
    c_fill_round(x + 2.0 * S, body_y, side_w - 4.0 * S, (ftr_y - body_y) - 2.0 * S, r_sm, side_bg);
    c_fill_round(x, y, w, hdr_h, rad, hdr_bg);
    c_fill(x, y + hdr_h - rad, w, rad, hdr_bg);
    c_fill_round(x, ftr_y, w, ftr_h, rad, hdr_bg);
    c_fill(x, ftr_y, w, rad, hdr_bg);
    c_fill(x + rad, y, (w - rad * 2.0) * 0.5, 3.0 * S, pink);
    c_fill(x + w * 0.5, y, (w - rad * 2.0) * 0.5, 3.0 * S, blue);
    c_line(cx_main, body_y, cx_main, ftr_y, 1.2 * S, div_c);
    c_line(x + 2.0 * S, body_y, x + w - 2.0 * S, body_y, 1.0 * S, div_c);
    c_line(x + 2.0 * S, ftr_y, x + w - 2.0 * S, ftr_y, 1.0 * S, div_c);

    // Header brand + live status/FPS badge
    c_text_ex("#Get Smackd", x + 16.0 * S, y + hdr_h * 0.5, 0.95 * tS, pink, shd, 0, 1);
    c_text_ex("FORTNITE v05.31 // PS4 14.05", x + side_w + 16.0 * S, y + hdr_h * 0.5, 0.88 * tS, wtx, shd, 0, 1);
    char status[48];
    snprintf(status, sizeof status, "%s | %d FPS | %s", g_ingame ? "IN-GAME" : "LOBBY", g_live_fps, BUILD_VER);
    c_text_ex(status, x + w - 16.0 * S, y + hdr_h * 0.5, 0.84 * tS, g_ingame ? on_tx : val_tx, shd, 2, 1);

    // Left vertical sidebar tabs (2-level: Tabs 1/11 or Tools 1/10)
    char rail_hdr[32];
    snprintf(rail_hdr, sizeof rail_hdr, g_adv_mode ? "Tools %d/%d" : "Tabs %d/%d", cur_tab + 1, tab_cnt);
    c_text_ex(rail_hdr, x + 16.0 * S, body_y + 16.0 * S, 0.80 * tS, g_menu_lvl == 0 ? pink : dim_f, shd, 0, 1);

    double ty0 = body_y + 30.0 * S, th = ((ftr_y - ty0) - 8.0 * S) / (double)tab_cnt;
    for (int t = 0; t < tab_cnt; t++) {
        double ty = ty0 + t * th;
        int act_t = (t == cur_tab);
        const char *tnm = g_adv_mode ? ADV_TAB_NAMES[t] : MENU_TAB_NAMES[t];
        if (act_t) {
            c_fill_round(x + 8.0 * S, ty + 2.0 * S, side_w - 16.0 * S, th - 4.0 * S, r_sm, row_sel);
            c_fill_round(x + 8.0 * S, ty + 5.0 * S, 4.0 * S, th - 10.0 * S, 2.0 * S, (g_menu_lvl == 0) ? pink : blue);
        }
        c_text_ex(tnm, x + 20.0 * S, ty + th * 0.5, 0.86 * tS, act_t ? wtx : dim, shd, 0, 1);
    }

    // Content subheader
    c_fill(cx_main + 2.0 * S, body_y, main_w - 4.0 * S, sub_h, card_bg);
    c_line(cx_main, body_y + sub_h, x + w - 2.0 * S, body_y + sub_h, 1.0 * S, div_c);
    char sect[80];
    if (g_adv_mode)
        snprintf(sect, sizeof sect, "ADVANCED > %s  (%d/%d)", ADV_TAB_NAMES[cur_tab], g_msel + 1, count);
    else
        snprintf(sect, sizeof sect, "%s SETTINGS  (%d/%d)", MENU_TAB_NAMES[cur_tab], g_msel + 1, count);
    c_text_ex(sect, cx_main + 16.0 * S, body_y + sub_h * 0.5, 0.86 * tS, val_tx, shd, 0, 1);
    c_text_ex(g_menu_lvl ? "SETTINGS FOCUS" : "TAB RAIL FOCUS", x + w - 16.0 * S, body_y + sub_h * 0.5, 0.76 * tS,
              g_menu_lvl ? on_tx : pink, shd, 2, 1);

    // Option rows (rounded toggle switches & value pills)
    int has_sb = (count > vis_rows);
    double row_w = main_w - (has_sb ? 34.0 : 24.0) * S;
    for (int r = 0; r < vis_rows; r++) {
        int i = g_mscroll + r;
        const MenuItem *it = &items[i];
        double ry = list_y + r * row_h;
        double rx = cx_main + 12.0 * S;
        int is_sel = (g_menu_lvl && i == g_msel);
        if (is_sel) {
            c_fill_round(rx, ry + 2.0 * S, row_w, row_h - 4.0 * S, r_sm, row_sel);
            c_fill_round(rx + 2.0 * S, ry + 6.0 * S, 3.5 * S, row_h - 12.0 * S, 1.5 * S, blue);
        } else if (i & 1) {
            c_fill_round(rx, ry + 2.0 * S, row_w, row_h - 4.0 * S, r_sm, row_alt);
        }

        c_text_ex(it->label, rx + 14.0 * S, ry + row_h * 0.5, 0.88 * tS, is_sel ? wtx : dim, shd, 0, 1);

        char bdg[28]; int st = 0;
        menu_format_badge(it, bdg, sizeof bdg, &st);
        if (it->kind == MI_TOGGLE) {
            int on = (st == 1);
            double tw_ = 46.0 * S, th_ = 19.0 * S;
            double sx_ = rx + row_w - 10.0 * S - tw_, sy_ = ry + (row_h - th_) * 0.5;
            c_fill_round(sx_, sy_, tw_, th_, th_ * 0.5, on ? sw_on : sw_off);
            c_box_round(sx_, sy_, tw_, th_, th_ * 0.5, 1.0 * S, is_sel ? wtx : border);
            double kx = on ? (sx_ + tw_ - 15.5 * S) : (sx_ + 3.0 * S);
            c_fill_round(kx, sy_ + 3.0 * S, 12.5 * S, th_ - 6.0 * S, (th_ - 6.0 * S) * 0.5, wtx);
            c_text_ex(on ? "ON" : "OFF", sx_ - 10.0 * S, ry + row_h * 0.5, 0.84 * tS, on ? on_tx : dim_f, shd, 2, 1);
        } else if (bdg[0]) {
            double bw = 154.0 * S, bh = row_h - 9.0 * S;
            double bx = rx + row_w - 10.0 * S - bw, by = ry + 4.5 * S;
            LC pbg = (st == 1) ? sw_on : ((st == 2) ? sw_off : ((st == 3) ? pill_val : pill_act));
            LC ptx = (st == 1) ? wtx   : ((st == 2) ? dim    : ((st == 3) ? val_tx   : act_tx));
            c_fill_round(bx, by, bw, bh, r_pill, pbg);
            c_box_round(bx, by, bw, bh, r_pill, 1.0 * S, is_sel ? blue : border);
            c_text_ex(bdg, bx + bw * 0.5, by + bh * 0.5, 0.82 * tS, ptx, shd, 1, 1);
        }
    }
    if (has_sb) {
        double sx = x + w - 13.0 * S, sy = list_y + 4.0 * S, sh_t = body_h - 8.0 * S;
        c_fill_round(sx, sy, 4.0 * S, sh_t, 2.0 * S, sw_off);
        double thumb_h = sh_t * ((double)vis_rows / (double)count);
        if (thumb_h < 20.0 * S) thumb_h = 20.0 * S;
        double thumb_y = sy + (sh_t - thumb_h) * ((double)g_mscroll / (double)(count - vis_rows));
        c_fill_round(sx, thumb_y, 4.0 * S, thumb_h, 2.0 * S, pink);
    }

    char hint_buf[140];
    if (g_tauto && g_tmode == 0) {
        snprintf(hint_buf, sizeof hint_buf, "Tour running: %d/%d (%d opened, %d skipped)", g_ti, g_tn, g_topen, g_tskip);
        c_text_ex(hint_buf, x + 16.0 * S, ftr_y + ftr_h * 0.5, 0.80 * tS, on_tx, shd, 0, 1);
    } else if (g_tauto && g_tmode == 2) {
        snprintf(hint_buf, sizeof hint_buf, "Tower active: target %d/%d (+%d uu)", g_ti + 1, g_tn, g_tower_h);
        c_text_ex(hint_buf, x + 16.0 * S, ftr_y + ftr_h * 0.5, 0.80 * tS, on_tx, shd, 0, 1);
    } else if (!g_menu_lvl) {
        c_text_ex(g_adv_mode ? "Select Advanced Tool | X Enter Tool | O Back to Main Tabs"
                             : "Select Category | X Enter Settings | L1/R1 Quick Tab | O Close",
                  x + 16.0 * S, ftr_y + ftr_h * 0.5, 0.80 * tS, val_tx, shd, 0, 1);
    } else {
        c_text_ex(items[g_msel].hint, x + 16.0 * S, ftr_y + ftr_h * 0.5, 0.80 * tS, val_tx, shd, 0, 1);
    }
    c_text_ex(g_menu_lvl ? "L/R Adj | X Toggle | O Tabs" : "Up/Dn Tab | X Open | O Back",
              x + w - 16.0 * S, ftr_y + ftr_h * 0.5, 0.76 * tS, dim_f, shd, 2, 1);
    c_box_round(x, y, w, h, rad, 1.5 * S, border);

    if (show_preview)
        menu_render_preview(x + w + prev_gap, y, prev_w, h, S, tS, &pal, rb);
}
static void banner_render(uint64_t canvas) {
    g_canvas = canvas;
    int sw, sh; get_cv_size(canvas, &sw, &sh); (void)sh;
    double S = sw / 1920.0; if (S < 0.5) S = 0.5; if (S > 2.0) S = 2.0;
    LC bg = { 0.45f, 0.05f, 0.05f, 0.92f }, br = { 0.95f, 0.25f, 0.25f, 1.0f }, wtx = { 1, 1, 1, 1 }, shd = { 0, 0, 0, 1 };
    double x = 44 * S, y = 40 * S, w = 360 * S, h = 32 * S;
    c_fill_round(x, y, w, h, 7.0 * S, bg);
    c_box_round(x, y, w, h, 7.0 * S, 1.8 * S, br);
    c_text_ex("PAUSED - get in a cannon", x + w * 0.5, y + h * 0.5, 0.98 * S, wtx, shd, 1, 1);
}
static void draw_ui_on_canvas(uint64_t canvas) {
    g_canvas = canvas;                               // K2_Draw* always need THIS frame's canvas
    if (!g_font) g_font = find_font();
    if (!g_font) { if (g_draw_n < 8) logf_("menu: no Font object (engine %lx)", g_eng); return; }
    resolve_canvas_fns(canvas);
    if (!g_cfn_text || !g_cfn_line) return;
    if (g_menu) menu_render(canvas);
    if (g_ingame && hud_draw_wanted_any()) esp_draw(canvas);
    if (g_cannon_paused && g_need_cannon) banner_render(canvas);
    g_draw_ok++;
}
static void hud_draw(uint64_t hud) {
    if (!ui_wanted()) return;
    int n = g_draw_n++;
    uint64_t canvas = find_canvas(hud);
    if (!canvas) { if (n < 8) logf_("menu: hud %lx has no canvas", hud); return; }
    if (n < 8) logf_("menu: draw hud %lx canvas %lx", hud, canvas);
    draw_ui_on_canvas(canvas);
}

// ---- v28: text menu through UKismetSystemLibrary::PrintString ------------------------------------------
// The shipping HUD never dispatches AHUD::ReceiveDrawHUD (v27 log proof), so the canvas path above stays
// silent. PrintString is the engine's own "print string" node: it feeds the on-screen debug message list,
// which is gated by two globals the shipping build keeps cleared. Flip them back on and push one
// multi-line message every ~250 ms. If Fortnite ever draws through a UCanvas we also piggyback on that
// canvas object (see pe_hook), which turns the same text menu into boxes/lines for free.
#define UI_FLAG_ENABLED  0x15cd7728ULL      // checked by PrintString before adding a screen message (v05.31)
#define UI_FLAG_AUX      0x15cd771fULL      // second flag PrintString tests right after (v05.31)
static uint64_t g_ps_fn = 0;                // PrintString UFunction object
static uint32_t g_ps_name = 0, g_ps_key = 0;
static int g_ps_state = 0, g_ps_ok = 0, g_ui_flags = 0;
static uint64_t g_ps_next = 0, g_ps_calls = 0;
static uint64_t g_canvas_cls = 0, g_canvas_events = 0, g_canvas_last = 0;
static uint64_t g_hud_obj = 0, g_hud_cls = 0;
static int g_hud_idle_frames = 0;
static uint16_t g_ui_wbuf[800];

static void ui_unlock_messages(void) {
    if (g_ui_flags) return;
    g_ui_flags = 1;
    int a = -1, b = -1;
    if (readable(UI_FLAG_ENABLED, 1)) { a = *(volatile uint8_t *)UI_FLAG_ENABLED; *(volatile uint8_t *)UI_FLAG_ENABLED = 1; }
    if (readable(UI_FLAG_AUX, 1)) { b = *(volatile uint8_t *)UI_FLAG_AUX; *(volatile uint8_t *)UI_FLAG_AUX = 1; }
    logf_("ui: screen message flags were %d/%d, set to 1/1", a, b);
}

static uint64_t find_object_with_name(uint32_t idx, const char *cls) {
    uint64_t chunks = rd64(A_GOBJECTS);
    if (!plausible(chunks)) return 0;
    for (int ci = 0; ci < 64; ci++) {
        uint64_t chunk = rd64(chunks + ci * 8);
        if (!plausible(chunk) || !readable(chunk, 65536ULL * 24)) break;
        for (int i = 0; i < 65536; i++) {
            const uint8_t *it = (const uint8_t *)(chunk + (uint64_t)i * 24);
            uint64_t q0 = *(const uint64_t *)it;
            if (!q0 || (q0 & 0x1020000000000000ULL)) continue;
            uint64_t obj = ((q0 & 0x3fff00000000ULL) | *(const uint32_t *)(it + 8)) << 3;
            if (!plausible(obj) || !fast_ok(obj + OBJ_NAME, 8)) continue;
            if ((uint32_t)frd64(obj + OBJ_NAME) != idx) continue;
            if (!cls || obj_is_class(obj, cls)) return obj;
        }
    }
    return 0;
}

static uint64_t find_object_by_text(const char *want, const char *cls) {
    uint64_t chunks = rd64(A_GOBJECTS);
    if (!plausible(chunks)) return 0;
    for (int ci = 0; ci < 64; ci++) {
        uint64_t chunk = rd64(chunks + ci * 8);
        if (!plausible(chunk) || !readable(chunk, 65536ULL * 24)) break;
        for (int i = 0; i < 65536; i++) {
            const uint8_t *it = (const uint8_t *)(chunk + (uint64_t)i * 24);
            uint64_t q0 = *(const uint64_t *)it;
            if (!q0 || (q0 & 0x1020000000000000ULL)) continue;
            uint64_t obj = ((q0 & 0x3fff00000000ULL) | *(const uint32_t *)(it + 8)) << 3;
            if (!plausible(obj) || !fast_ok(obj + OBJ_NAME, 8)) continue;
            char nm[64];
            if (!obj_name(obj, nm, sizeof nm) || strcmp(nm, want)) continue;
            if (!cls || obj_is_class(obj, cls)) return obj;
        }
    }
    return 0;
}

// ---- chest checker: ABuildingContainer::IsAlreadySearched resolved by name --------------------------------
// The UFunction is not at a fixed address in this build, so it is looked up once the match is live: a Function
// object with that name whose outer class derives from BuildingContainer. Called through ProcessEvent it
// returns the bAlreadySearched flag the server keeps for every container.
static uint64_t find_class_fn(const char *want, uint64_t base) {
    uint32_t idx = find_fname_index(want);
    if (!idx) return 0;
    uint64_t chunks = rd64(A_GOBJECTS);
    if (!plausible(chunks)) return 0;
    for (int ci = 0; ci < 64; ci++) {
        uint64_t chunk = rd64(chunks + ci * 8);
        if (!plausible(chunk) || !readable(chunk, 65536ULL * 24)) break;
        for (int i = 0; i < 65536; i++) {
            const uint8_t *it = (const uint8_t *)(chunk + (uint64_t)i * 24);
            uint64_t q0 = *(const uint64_t *)it;
            if (!q0 || (q0 & 0x1020000000000000ULL)) continue;
            uint64_t obj = ((q0 & 0x3fff00000000ULL) | *(const uint32_t *)(it + 8)) << 3;
            if (!plausible(obj) || !fast_ok(obj + OBJ_NAME, 8)) continue;
            if ((uint32_t)frd64(obj + OBJ_NAME) != idx) continue;
            if (!obj_is_class(obj, "Function")) continue;
            if (!is_sub_of(frd64(obj + OBJ_OUTER), base)) continue;
            return obj;
        }
    }
    return 0;
}

// ---- perf: the graphics preset the console unlocker applies (fn.gfx perf) --------------------------------
// UKismetSystemLibrary::ExecuteConsoleCommand is also resolved by name (its address is not in the dump).
static uint64_t g_fn_exec = 0;            // ExecuteConsoleCommand UFunction

static const char *PERF_ON[] = {
    "t.MaxFPS 60", "r.ScreenPercentage 100", "r.DynamicRes.OperationMode 1",
    "r.DynamicRes.MinScreenPercentage 55", "r.DynamicRes.MaxScreenPercentage 100",
    "r.ViewDistanceScale 0.7", "r.DetailMode 2", "r.MotionBlurQuality 0", "r.DefaultFeature.MotionBlur 0",
    "r.DepthOfFieldQuality 0", "r.BloomQuality 0", "r.SSR.Quality 0", "r.VolumetricFog 0",
    "r.VolumetricCloud 0", "r.LightShaftQuality 0", "r.ContactShadows 0", "r.CapsuleShadows 0",
    "r.Shadow.MaxResolution 1024", "r.Shadow.CSM.MaxCascades 2", "r.MaxAnisotropy 2",
    "r.SkeletalMeshLODBias 1", "r.StaticMeshLODDistanceScale 1.5", "r.LandscapeLODDistributionScale 0.5",
    "r.Streaming.MipBias 1", "r.RefractionQuality 0", "r.SceneColorFringeQuality 0", "r.DisableDistortion 1",
    "r.ParticleLightQuality 0", "r.EyeAdaptationQuality 0", "grass.Enable 0", "foliage.DensityScale 0",
    "fx.Niagara.QualityLevel 0", "sg.ShadowQuality 1", "sg.EffectsQuality 1", "sg.PostProcessQuality 1",
    "sg.FoliageQuality 0", "sg.ReflectionQuality 0", "sg.GlobalIlluminationQuality 0", "sg.LandscapeQuality 1",
    "r.Tonemapper.Sharpen 0", "r.LensFlareQuality 0", "r.Tonemapper.Quality 1",
};
static const char *PERF_OFF[] = {
    // absolute defaults: every cvar PERF/LOW touches is put back here, so toggling the menu repeatedly
    // can never leave the game in a mixed state (that is what made it feel laggy after several toggles)
    "t.MaxFPS 0", "r.ScreenPercentage 100", "r.DynamicRes.OperationMode 1",
    "r.DynamicRes.MinScreenPercentage 100", "r.DynamicRes.MaxScreenPercentage 100",
    "r.ViewDistanceScale 1", "r.DetailMode 2", "r.MotionBlurQuality 4", "r.DefaultFeature.MotionBlur 1",
    "r.DepthOfFieldQuality 2", "r.BloomQuality 5", "r.SSR.Quality 3", "r.VolumetricFog 1",
    "r.VolumetricCloud 1", "r.LightShaftQuality 1", "r.ContactShadows 1", "r.CapsuleShadows 1",
    "r.Shadow.MaxResolution 2048", "r.Shadow.CSM.MaxCascades 4", "r.MaxAnisotropy 4",
    "r.SkeletalMeshLODBias 0", "r.StaticMeshLODDistanceScale 1", "r.LandscapeLODDistributionScale 1",
    "r.Streaming.MipBias 0", "r.RefractionQuality 1", "r.SceneColorFringeQuality 1", "r.DisableDistortion 0",
    "r.ParticleLightQuality 1", "r.EyeAdaptationQuality 1", "grass.Enable 1", "foliage.DensityScale 1",
    "fx.Niagara.QualityLevel 3", "sg.ShadowQuality 3", "sg.EffectsQuality 3", "sg.PostProcessQuality 3",
    "sg.FoliageQuality 3", "sg.ReflectionQuality 3", "sg.GlobalIlluminationQuality 3", "sg.LandscapeQuality 3",
    // the texture settings (this is all OFF should ever have to repair)
    "sg.TextureQuality 3", "sg.ViewDistanceQuality 3", "r.MaterialQualityLevel 1",
    "r.PostProcessAAQuality 6", "r.AmbientOcclusionLevels 3", "r.Shadow.DistanceScale 1",
    "r.DistanceFieldShadowing 1", "r.DistanceFieldAO 1", "r.Tonemapper.Sharpen 1",
    "r.DefaultFeature.AntiAliasing 2", "r.LensFlareQuality 1", "r.Tonemapper.Quality 3",
    "r.DefaultFeature.AutoExposure 1", "r.Streaming.LimitPoolSizeToVRAM 0",
};
static const char *PERF_LOW[] = {
    "t.MaxFPS 60", "r.ScreenPercentage 50", "r.DynamicRes.OperationMode 0",
    "r.DynamicRes.MinScreenPercentage 50", "r.DynamicRes.MaxScreenPercentage 50",
    "r.ViewDistanceScale 0.35", "r.DetailMode 0", "r.MaterialQualityLevel 0",
    "r.MotionBlurQuality 0", "r.DefaultFeature.MotionBlur 0", "r.DepthOfFieldQuality 0",
    "r.BloomQuality 0", "r.AmbientOcclusionLevels 0", "r.SSR.Quality 0",
    "r.VolumetricFog 0", "r.VolumetricCloud 0", "r.LightShaftQuality 0",
    "r.ContactShadows 0", "r.CapsuleShadows 0", "r.ParticleLightQuality 0",
    "r.EyeAdaptationQuality 0", "r.Shadow.MaxResolution 256", "r.Shadow.CSM.MaxCascades 1",
    "r.Shadow.DistanceScale 0.5", "r.DistanceFieldShadowing 0", "r.DistanceFieldAO 0",
    "r.SkeletalMeshLODBias 3", "r.StaticMeshLODDistanceScale 3", "r.LandscapeLODDistributionScale 0",
    "r.Streaming.MipBias 2", "r.MaxAnisotropy 0", "r.RefractionQuality 0",
    "r.SceneColorFringeQuality 0", "r.DisableDistortion 1", "r.Tonemapper.Sharpen 0",
    "r.PostProcessAAQuality 0", "grass.Enable 0", "foliage.DensityScale 0",
    "fx.Niagara.QualityLevel 0", "sg.ShadowQuality 0", "sg.EffectsQuality 0",
    "sg.PostProcessQuality 0", "sg.FoliageQuality 0", "sg.ReflectionQuality 0",
    "sg.GlobalIlluminationQuality 0", "sg.LandscapeQuality 0", "sg.TextureQuality 1",
    "sg.ViewDistanceQuality 0", "r.LensFlareQuality 0", "r.Tonemapper.Quality 0",
    "r.DefaultFeature.AutoExposure 0",
};

static void exec_cmd(uint64_t world, const char *cmd) {
    if (!g_fn_exec || !g_pc) return;
    static uint16_t w[160];
    int n = 0; while (cmd[n] && n < 150) { w[n] = (uint16_t)(uint8_t)cmd[n]; n++; } w[n] = 0;
    uint8_t p[48] __attribute__((aligned(16))); memset(p, 0, sizeof p);
    *(uint64_t *)(p + 0x00) = world;                 // WorldContextObject
    *(uint64_t *)(p + 0x08) = (uint64_t)w;           // Command (FString data)
    *(int32_t  *)(p + 0x10) = n + 1;
    *(int32_t  *)(p + 0x14) = 160;
    *(uint64_t *)(p + 0x18) = 0;                     // SpecificPlayer
    call_pe2(g_pc, g_fn_exec, p);
}
static void perf_run(const char **arr, size_t n) {
    for (size_t i = 0; i < n; i++) exec_cmd(g_pc, arr[i]);
}
static void perf_apply(void) {
    if (cfg_off || cfg_nocvars) { static int once = 0; if (!once) { once = 1; logf_("perf: skipped (cfg)"); } return; }
    if (!g_fn_exec) { logf_("perf: no ExecuteConsoleCommand (%s not applied)", g_perf == 0 ? "OFF" : (g_perf == 1 ? "PERF" : "LOW")); return; }
    const char **arr; size_t n; const char *label;
    if (g_perf == 0)      { arr = PERF_OFF; n = sizeof PERF_OFF / sizeof PERF_OFF[0]; label = "OFF"; }
    else if (g_perf == 1) { arr = PERF_ON;  n = sizeof PERF_ON  / sizeof PERF_ON[0];  label = "PERF"; }
    else                  { arr = PERF_LOW; n = sizeof PERF_LOW / sizeof PERF_LOW[0]; label = "LOW"; }
    // Always start from the untouched defaults. Toggling OFF -> LOW -> PERF -> OFF used to leave cvars from
    // the previous preset behind (min/max dynamic res, texture quality, detail mode), and that mixed state is
    // what makes the game feel laggy/ugly after a few toggles.
    if (g_perf != 0) perf_run(PERF_OFF, sizeof PERF_OFF / sizeof PERF_OFF[0]);
    perf_run(arr, n);
    logf_("perf: %s (%u cvars applied, defaults reset first)", label, (unsigned)n);
}

static void fps_boost_apply(void) {
    if (cfg_off || cfg_nocvars || !g_fn_exec || !g_pc) return;
    static const char *const BASE_RESET[] = {
        "r.ViewDistanceScale 1", "r.ShadowQuality 2", "r.Shadow.MaxResolution 1024",
        "r.Shadow.CSM.MaxCascades 3", "r.ContactShadows 1", "r.CapsuleShadows 1",
        "r.MotionBlurQuality 4", "r.DepthOfFieldQuality 2", "r.BloomQuality 5",
        "r.LensFlareQuality 1", "r.LightShaftQuality 1", "r.SSR.Quality 2",
        "r.AmbientOcclusionLevels 2", "r.VolumetricFog 1", "r.VolumetricCloud 1",
        "r.ParticleLightQuality 1", "r.SkeletalMeshLODBias 0", "r.StaticMeshLODDistanceScale 1",
        "r.DynamicRes.MinScreenPercentage 100", "grass.Enable 1", "foliage.DensityScale 1",
        "fx.Niagara.QualityLevel 2", "sg.ShadowQuality 2", "sg.EffectsQuality 2",
        "sg.FoliageQuality 2", "sg.ReflectionQuality 2"
    };
    perf_run((const char **)BASE_RESET, sizeof BASE_RESET / sizeof BASE_RESET[0]);
    if (g_fps_boost == 1) {
        static const char *const BOOST1[] = {
            "r.MotionBlurQuality 0", "r.DepthOfFieldQuality 0", "r.BloomQuality 0",
            "r.LensFlareQuality 0", "r.LightShaftQuality 0", "r.SSR.Quality 0", "r.AmbientOcclusionLevels 0",
            "r.ViewDistanceScale 0.72", "r.DynamicRes.OperationMode 1", "r.DynamicRes.MinScreenPercentage 60",
            "sg.EffectsQuality 1", "sg.ReflectionQuality 0"
        };
        perf_run((const char **)BOOST1, sizeof BOOST1 / sizeof BOOST1[0]);
    } else if (g_fps_boost == 2) {
        static const char *const BOOST2[] = {
            "r.MotionBlurQuality 0", "r.DepthOfFieldQuality 0", "r.BloomQuality 0",
            "r.LensFlareQuality 0", "r.LightShaftQuality 0", "r.SSR.Quality 0", "r.AmbientOcclusionLevels 0",
            "r.VolumetricFog 0", "r.VolumetricCloud 0", "r.ParticleLightQuality 0", "fx.Niagara.QualityLevel 0",
            "r.SkeletalMeshLODBias 1", "r.StaticMeshLODDistanceScale 1.6", "r.ViewDistanceScale 0.50",
            "r.DynamicRes.OperationMode 1", "r.DynamicRes.MinScreenPercentage 50",
            "sg.EffectsQuality 0", "sg.ReflectionQuality 0", "sg.PostProcessQuality 0"
        };
        perf_run((const char **)BOOST2, sizeof BOOST2 / sizeof BOOST2[0]);
    }
    if (g_fps_shadows) {
        static const char *const SHAD0[] = {
            "r.ShadowQuality 0", "r.Shadow.MaxResolution 256", "r.Shadow.CSM.MaxCascades 1",
            "r.ContactShadows 0", "r.CapsuleShadows 0", "sg.ShadowQuality 0"
        };
        perf_run((const char **)SHAD0, sizeof SHAD0 / sizeof SHAD0[0]);
    }
    if (g_fps_foliage) {
        static const char *const FOL0[] = { "grass.Enable 0", "foliage.DensityScale 0", "sg.FoliageQuality 0" };
        perf_run((const char **)FOL0, sizeof FOL0 / sizeof FOL0[0]);
    }
    if (g_fps_unlock > 0) fps_unlock_apply();
    else exec_cmd(g_pc, "t.MaxFPS 60");
    g_fps_applied_lvl = (g_fps_boost) | (g_fps_shadows << 3) | (g_fps_foliage << 4);
    logf_("fps: boost=%d shadows=%d foliage=%d unlock=%d applied", g_fps_boost, g_fps_shadows, g_fps_foliage, g_fps_unlock);
}

// Resolve the two runtime functions once a live match exists (needs the GameInstance + SuperStruct chain).
static void resolve_extras(void) {
    static int super_try = 0, chest_try = 0, exec_try = 0, grav_try = 0;
    if (!super_try) { find_super_off(); super_try = 1; }
    if ((!g_fn_setgrav || !g_fn_zerovel || !g_fn_noclip || !g_fn_angvel) && grav_try < 5) {
        grav_try++;
        if (!g_fn_setgrav) g_fn_setgrav = find_object_by_text("SetEnableGravity", "Function");
        if (!g_fn_zerovel) g_fn_zerovel = find_object_by_text("SetPhysicsLinearVelocity", "Function");
        if (!g_fn_noclip) g_fn_noclip = find_object_by_text("SetActorEnableCollision", "Function");
        if (!g_fn_angvel) g_fn_angvel = find_object_by_text("SetPhysicsAngularVelocityInDegrees", "Function");
        if (!g_fn_hide) g_fn_hide = find_object_by_text("SetActorHiddenInGame", "Function");
        logf_("fly: gravity %lx, linvel %lx, angvel %lx, noclip %lx (%s)", g_fn_setgrav, g_fn_zerovel, g_fn_angvel, g_fn_noclip,
              (g_fn_setgrav && g_fn_zerovel) ? "vehicle gravity control ok" : (grav_try < 5 ? "retrying" : "partial"));
    }
    if (!g_fn_searched && chest_try < 5) {
        chest_try++;
        g_fn_searched = find_class_fn("IsAlreadySearched", A_CLS_CONTAINER);
        if (!g_fn_searched) g_fn_searched = find_class_fn("BP_IsAlreadySearched", A_CLS_CONTAINER);
        logf_("chest: IsAlreadySearched %lx (checker %s)", g_fn_searched, g_fn_searched ? "active" : (chest_try < 5 ? "retrying" : "inactive"));
    }
    if (!g_fn_exec && exec_try < 5) {
        exec_try++;
        g_fn_exec = find_object_by_text("ExecuteConsoleCommand", "Function");
        logf_("perf: ExecuteConsoleCommand %lx (%s)", g_fn_exec, g_fn_exec ? "convar access ok" : (exec_try < 5 ? "retrying" : "not found"));
    }
}

// ---- cannon ESP + fly-to-cannon ---------------------------------------------------------------------------
// The cannons are ordinary AActor instances whose class name contains "Cannon". They are collected with the
// same GObjects walk the containers use. The projection is computed here, in plain math, from the live
// APlayerCameraManager (location + rotation + FOV) - no native code address and no Project UFunction is called,
// because the native ProjectWorldToScreen crashed the title the moment the ESP ran. Screen positions are cached
// on the game thread at ~8 Hz; the render hook only draws boxes.
// ---- ESP: cannons, players (name + bot flag) and every vehicle (box + tower beacon) -----------------------
// The projection is plain math from the live APlayerCameraManager (location + rotation + FOV); no native code
// and no Project UFunction is called (calling that crashed the title). The actor lists come from ONE GObjects
// walk when the ESP is switched on and then at most every 30 s; every other tick only re-reads cached
// positions, so the overlay never hitches. Players are NOT walked: they come from
// UWorld->GameState->PlayerArray (a handful of reads, so a joining player shows up within 400 ms).
#define MAX_ENT 128
#define MAX_PLR 100
#define NBONES  16
#define MAX_AMMO 192
#define MAX_DROP 48
#define MAX_LOOT 128
#define MAX_DOORS 48
#define A_CLS_PICKUP 0x13124168ULL   // FortPickup (verified CUSA07022 v05.31)
#define A_CLS_WALL   0x12bd5978ULL   // BuildingWall (verified CUSA07022 v05.31)
typedef struct { uint64_t obj; double x, y, z; uint8_t kind, rar; char nm[20]; } Ent;
static Ent g_cann[MAX_ENT]; static int g_ncann = 0;
static Ent g_veh[MAX_ENT];  static int g_nveh = 0;
static Ent g_ammo[MAX_AMMO]; static int g_nammo = 0;
static Ent g_drops[MAX_DROP]; static int g_ndrop = 0;
static Ent g_loot[MAX_LOOT]; static int g_nloot = 0;
static Ent g_doors[MAX_DOORS]; static int g_ndoors = 0;
static uint64_t g_pickup_cls = 0, g_wall_cls = 0;
typedef struct {
    uint64_t ps, pawn, seen;
    double x, y, z;
    double vx, vy, vz;                              // smoothed velocity (uu/s) for projectile lead
    uint64_t vel_t;
    char name[26];
    int named, bot, bot_known, local, have, logged;
    int alive, hpk, hp_live;                         // alive: pawn alive and health > 0; hpk: hp/hpmax valid; hp_live: seen with hp > 0
    float hp, hpmax, sh, shmax;
    float hp_est, sh_est;                           // damage-tracked estimate when the title does not replicate HP
    float d2;                                       // v130: squared distance to the local player
    unsigned char hp_guess;                         // 1 = bar comes from hit notifications, not the health set
    unsigned char hp_init;                          // estimate has been seeded (0 HP is a valid value)
    unsigned char vis_ok, vis;                      // v126: cached LineOfSightTo result for the aimbot
    uint64_t vis_t;
    uint64_t hp_next;                               // next health poll for this player
    double bone[NBONES][3];                         // 16-bone anatomical skeleton in world space
    double bone_anchor[3];                          // pawn position captured when bones were sampled
    unsigned bones_ok;                              // bit per bone
    uint64_t bone_next;
    uint64_t pe_next;
    uint8_t team, dbno;                             // TeamIndex (+0xfd1 on FortPlayerStateAthena), bIsDBNO (+0x880 bit 7)
    uint8_t kills_ok;
    int kills;
    uint64_t wpn_next;
    char wpn_nm[20];
    uint64_t cham_pawn;
    int cham_mode;
} Plr;
static Plr g_plr[MAX_PLR]; static int g_nplr = 0;
static Plr *g_silent_lp = 0;
static uint8_t local_team(void) {
    if (!g_pc || !plausible(g_pc)) return 255;
    uint64_t ps = frd64(g_pc + 0x270);
    if (!plausible(ps) || !fast_ok(ps + 0xfd1, 1)) return 255;
    return *(volatile uint8_t *)(ps + 0xfd1);
}
static int same_team(const Plr *p) {
    if (!g_team_check || !p || p->team == 255) return 0;
    uint8_t lt = local_team();
    if (lt == 255) return 0;
    return p->team == lt;
}
static uint64_t g_cann_scan = 0, g_cann_cls = 0, g_veh_cls = 0, g_ps_cls = 0;
static uint64_t g_ps_cache[128]; static int g_nps_cache = 0;       // APlayerState objects seen by the last walk
static int g_plr_logs = 0;
static double g_esp_me[3]; static int g_esp_me_ok = 0;
static double g_cam_loc[3], g_cam_rot[3], g_cam_me[3];
static float g_cam_fov = 90.0f; static int g_cam_ok = 0;
static uint64_t g_fn_camloc = 0, g_fn_camrot = 0, g_fn_fov = 0;
static int g_cam_try = 0, g_cam_logged = 0, g_esp_logged = 0;
static uint64_t g_esp_upd = 0, g_esp_pos = 0, g_esp_cur = 0;

static int strstri(const char *h, const char *needle) {
    size_t L = strlen(needle);
    if (!L) return 1;
    for (; *h; h++) {
        size_t i = 0;
        for (; i < L && h[i]; i++) {
            char a = h[i], b = needle[i];
            if (a >= 'A' && a <= 'Z') a += 32;
            if (b >= 'A' && b <= 'Z') b += 32;
            if (a != b) break;
        }
        if (i == L) return 1;
    }
    return 0;
}
// "FortAthenaAntelopeVehicle" -> "Antelope", "BP_Cannon_C" -> "Cannon"
static void short_name(const char *cls, char *out, int max) {
    char t[96];
    snprintf(t, sizeof t, "%s", cls);
    char *p = t;
    if (!strncmp(p, "BP_", 3)) p += 3;
    if (!strncmp(p, "FortAthena", 10)) p += 10;
    else if (!strncmp(p, "Fort", 4)) p += 4;
    int L = (int)strlen(p);
    if (L > 2 && p[L - 2] == '_' && p[L - 1] == 'C') { p[L - 2] = 0; L -= 2; }
    if (L > 7 && !strcmp(p + L - 7, "Vehicle")) p[L - 7] = 0;
    snprintf(out, max, "%s", p[0] ? p : cls);
}
// class object of the first superclass called `want` (name compare, ~10 levels): used ONCE to learn the
// AActor UClass pointer from the local controller, so the ESP never has to do a second GObjects walk.
static uint64_t class_in_chain_named(uint64_t cls, const char *want) {
    char nm[96];
    for (int i = 0; i < 48 && plausible(cls); i++) {
        if (class_name(cls, nm, sizeof nm) && !strcmp(nm, want)) return cls;
        cls = frd64(cls + g_super_off);
    }
    return 0;
}
// one SuperStruct walk tells us what a class is: 1 = AActor, 2 = AFortAthenaVehicle, 4 = APlayerState
static int cls_kind(uint64_t cls) {
    int k = 0;
    for (int i = 0; i < 48 && plausible(cls); i++) {
        if (cls == g_cann_cls) k |= 1;
        else if (g_veh_cls && cls == g_veh_cls) k |= 2;
        else if (g_ps_cls && cls == g_ps_cls) k |= 4;
        cls = frd64(cls + g_super_off);
    }
    return k;
}
// One SuperStruct walk + one name read per distinct class - never per object. The walk visits ~700k object
// headers; before this cache every one of them re-walked the class chain and re-copied the class name, and
// that was the one-second freeze on every scan.
typedef struct { uint64_t cls; unsigned char kind, cannon, veh, junk, vlike, ammo, drop, loot, door, ok; } ClsC;
static ClsC g_clsc[2048];
static ClsC *classify(uint64_t cls) {
    unsigned h = (unsigned)(((cls >> 4) ^ (cls >> 13)) & 511u) * 4u;   // 4-way set, no thrash between hot classes
    unsigned slot = h;
    for (unsigned i = 0; i < 4; i++) {
        ClsC *e = &g_clsc[h + i];
        if (e->cls == cls) return e;                               // hit (or a cached miss: cls == 0 never matches)
        if (!e->ok && !e->cls) slot = h + i;                        // first free slot wins
    }
    ClsC *e = &g_clsc[slot];
    char nm[96];
    e->cls = 0; e->ok = 0; e->kind = e->cannon = e->veh = e->junk = e->vlike = e->ammo = e->drop = e->loot = e->door = 0;
    if (!class_name(cls, nm, sizeof nm)) return e;                 // retry on the next object of this class
    if (!g_pickup_cls && readable(A_CLS_PICKUP, 8)) g_pickup_cls = A_CLS_PICKUP;
    if (!g_wall_cls && readable(A_CLS_WALL, 8)) g_wall_cls = A_CLS_WALL;
    e->kind = (unsigned char)cls_kind(cls);
    e->cannon = (unsigned char)(strstri(nm, "Cannon") && !strstri(nm, "Ball") && !strstri(nm, "Weapon"));
    e->junk = (unsigned char)(strstri(nm, "Projectile") || strstri(nm, "Preview") || strstri(nm, "Anim") ||
                              strstri(nm, "Spawner") || strstri(nm, "Manager") || strstri(nm, "Component"));
    e->vlike = (unsigned char)(strstri(nm, "Vehicle") || strstri(nm, "Car") || strstri(nm, "Truck") ||
                               strstri(nm, "Boat") || strstri(nm, "Chopper"));
    e->veh = (unsigned char)(!e->cannon && ((e->kind & 2) != 0));
    e->ammo = (unsigned char)(!e->junk && is_sub_of(cls, A_CLS_CONTAINER) && strstri(nm, "Ammo"));
    e->drop = (unsigned char)(!e->junk && (strstri(nm, "SupplyDrop") || strstri(nm, "LootLlama") || strstri(nm, "AthenaLlama")));
    e->loot = (unsigned char)(!e->junk && g_pickup_cls && is_sub_of(cls, g_pickup_cls));
    e->door = (unsigned char)(!e->junk && g_wall_cls && is_sub_of(cls, g_wall_cls));
    e->cls = cls; e->ok = 1;
    return e;
}
static int dup_in(const Ent *l, int n, const double *v) {
    for (int k = 0; k < n; k++) {
        double dx = l[k].x - v[0], dy = l[k].y - v[1], dz = l[k].z - v[2];
        if (dx*dx + dy*dy + dz*dz < 200.0*200.0) return 1;
    }
    return 0;
}
// positions only, no GObjects walk: cheap enough for every ESP tick
static void refresh_ent_list(Ent *list, int *count) {
    int n = 0;
    for (int i = 0; i < *count; i++) {
        uint64_t o = list[i].obj;
        if (!plausible(o) || !frd64(o + OBJ_CLASS) || (frd64(o + 8) & 0x18000)) continue;
        double v[3];
        if (actor_pos_mem(o, v) && in_world(v[0], v[1], v[2])) {   // a failed read keeps the last good position
            list[i].x = v[0]; list[i].y = v[1]; list[i].z = v[2];
        }
        list[n++] = list[i];
    }
    *count = n;
}
static void refresh_esp(void) {
    if (g_esp) refresh_ent_list(g_cann, &g_ncann);
    if (g_esp_veh) refresh_ent_list(g_veh, &g_nveh);
    if (g_esp_drop) refresh_ent_list(g_drops, &g_ndrop);
    if (g_esp_loot) refresh_ent_list(g_loot, &g_nloot);
}
// The GObjects walk (~4M headers) is the only expensive part of the ESP. It is now RESUMABLE: a few
// milliseconds per game tick, spread over ~20 frames, and the previous lists stay published until the new
// walk finishes. No frame ever stalls, and the ESP never blanks out between scans.
#define SCAN_BUDGET_MS 2
static int g_scan_active = 0, g_scan_ci = 0, g_scan_i = 0;
static uint64_t g_scan_chunks = 0;
static int g_sc_nc = 0, g_sc_nv = 0, g_sc_nps = 0, g_sc_learned = 0;
static int g_sc_nam = 0, g_sc_ndp = 0, g_sc_nl = 0, g_sc_ndr = 0;
static Ent g_sc_cann[MAX_ENT], g_sc_veh[MAX_ENT];
static Ent g_sc_ammo[MAX_AMMO], g_sc_drops[MAX_DROP], g_sc_loot[MAX_LOOT], g_sc_doors[MAX_DOORS];
static uint64_t g_sc_ps[128];

// v131: every actor the ESP needs is already in the level actor arrays, so the GObjects table (4.2 million
// headers) is no longer walked for the normal case. From the CUSA07022 v05.27 SDK dump:
//   AActor.Outer -> ULevel, ULevel.OwningWorld @0x0c8 -> UWorld, UWorld.PersistentLevel @0x030,
//   UWorld.Levels @0x1c0 (TArray<ULevel*>).
// ULevel.Actors itself is NOT typed in the dump (it sits in a MISSED OFFSET pad), so its offset is learned
// from live memory and verified - a wrong slot is rejected. The walk is resumable (about 1 ms per slice),
// stages into the same g_sc_* buffers as the old walk, and keeps the published lists live until it finishes.
// The old walk stays as the fallback.
static int g_lw_active = 0, g_lw_containers = 0, g_lw_fail = 0, g_lw_actors = 0, g_lw_log = 0;
static uint64_t g_lw_lv[512]; static int g_lw_nl = 0, g_lw_li = 0, g_lw_i = 0;
static int g_lw_ncont = 0;
static Cont g_lw_cont[MAX_CONT];
static int g_lvl_off = 0;                                   // learned ULevel.Actors offset (0 = not learned)
static uint64_t g_lvl_off_world = 0;
static int walk_wanted(void) { return esp_any_world(); }

static void scan_obj(uint64_t obj, uint64_t cls, ClsC *ce) {
    if (ce->kind & 4) {                                            // APlayerState: cache for the player ESP
        if (g_sc_nps >= 128) return;
        for (int k = 0; k < g_sc_nps; k++) if (g_sc_ps[k] == obj) return;
        g_sc_ps[g_sc_nps++] = obj;
        return;
    }
    if (ce->junk) return;
    if (!g_veh_cls && ce->vlike) {                                 // learn AFortAthenaVehicle from a real one
        g_veh_cls = class_in_chain_named(cls, "FortAthenaVehicle");
        if (g_veh_cls) {
            logf_("esp: vehicle base class %lx", g_veh_cls);
            g_sc_learned = 1;
            memset(g_clsc, 0, sizeof g_clsc);                      // re-classify the types already passed
            ce->veh = 1;
        }
    }
    int cannon = ce->cannon;
    int veh = ce->veh && !cannon;
    int ammo = ce->ammo && g_esp_ammo;
    int drop = ce->drop && g_esp_drop;
    int loot = ce->loot && (g_esp_loot || g_autopick);
    int door = ce->door && g_autodoor;
    if (!cannon && !veh && !ammo && !drop && !loot && !door) return;
    double v[3]; actor_pos(obj, v);
    if (!in_world(v[0], v[1], v[2])) return;
    if (cannon) {
        if (g_sc_nc >= MAX_ENT || dup_in(g_sc_cann, g_sc_nc, v)) return;
        Ent *e = &g_sc_cann[g_sc_nc++];
        e->obj = obj; e->x = v[0]; e->y = v[1]; e->z = v[2]; e->kind = 0; e->rar = 0;
        snprintf(e->nm, sizeof e->nm, "Cannon");
    } else if (veh) {
        if (g_sc_nv >= MAX_ENT || dup_in(g_sc_veh, g_sc_nv, v)) return;
        Ent *e = &g_sc_veh[g_sc_nv++];
        e->obj = obj; e->x = v[0]; e->y = v[1]; e->z = v[2]; e->kind = 0; e->rar = 0;
        char cn[96] = "Vehicle", sn[28];
        if (class_name(cls, cn, sizeof cn)) short_name(cn, sn, sizeof sn); else sn[0] = 0;
        snprintf(e->nm, sizeof e->nm, "%s", sn[0] ? sn : "Vehicle");
    } else if (ammo) {
        if (g_sc_nam >= MAX_AMMO) return;
        Ent *e = &g_sc_ammo[g_sc_nam++];
        e->obj = obj; e->x = v[0]; e->y = v[1]; e->z = v[2]; e->kind = 3; e->rar = 0;
        snprintf(e->nm, sizeof e->nm, "Ammo");
    } else if (drop) {
        if (g_sc_ndp >= MAX_DROP || dup_in(g_sc_drops, g_sc_ndp, v)) return;
        Ent *e = &g_sc_drops[g_sc_ndp++];
        e->obj = obj; e->x = v[0]; e->y = v[1]; e->z = v[2]; e->kind = 0; e->rar = 4;
        char cn[96] = "Drop";
        class_name(cls, cn, sizeof cn);
        snprintf(e->nm, sizeof e->nm, "%s", strstri(cn, "Llama") ? "Llama" : "Supply Drop");
    } else if (loot) {
        if (g_sc_nl >= MAX_LOOT) return;
        if (fast_ok(obj + 0x284, 1) && ((*(volatile uint8_t *)(obj + 0x284) >> 2) & 1)) return; // bPickedUp
        uint8_t rar = 0, lkind = 0;
        char dnm[28] = "";
        uint64_t idef = fast_ok(obj + 0x370, 8) ? frd64(obj + 0x370) : 0; // PrimaryPickupItemEntry (+0x360) + ItemDefinition (+0x10)
        if (plausible(idef) && fast_ok(idef + OBJ_CLASS, 8)) {
            uint64_t dcls = frd64(idef + OBJ_CLASS);
            char dcn[96] = "";
            if (class_name(dcls, dcn, sizeof dcn)) {
                if (strstri(dcn, "Weapon")) lkind = 1;
                else if (strstri(dcn, "Consumable") || strstri(dcn, "Med") || strstri(dcn, "Shield")) lkind = 2;
                else if (strstri(dcn, "Ammo")) lkind = 3;
            }
            if (readable(0x13108dd8ULL, 8) && fn_matches(0x13108dd8ULL, idef)) {
                uint8_t rp[4] __attribute__((aligned(4))); memset(rp, 0, sizeof rp);
                call_pe2(idef, 0x13108dd8ULL, rp); // FortItemDefinition::GetRarity
                rar = rp[0];
                if (rar > 6) rar = 0;
            }
            if (obj_name(idef, dnm, sizeof dnm)) short_name(dnm, dnm, sizeof dnm);
        }
        Ent *e = &g_sc_loot[g_sc_nl++];
        e->obj = obj; e->x = v[0]; e->y = v[1]; e->z = v[2];
        e->kind = lkind; e->rar = rar;
        if (dnm[0]) snprintf(e->nm, sizeof e->nm, "%s", dnm);
        else {
            char cn[96] = "Loot", sn[28];
            if (class_name(cls, cn, sizeof cn)) short_name(cn, sn, sizeof sn); else sn[0] = 0;
            snprintf(e->nm, sizeof e->nm, "%s", sn[0] ? sn : "Loot");
        }
    } else if (door) {
        if (g_sc_ndr >= MAX_DOORS) return;
        if (!fast_ok(obj + 0xc58, 8) || !plausible(frd64(obj + 0xc58))) return; // only walls with DoorBoxComponent
        Ent *e = &g_sc_doors[g_sc_ndr++];
        e->obj = obj; e->x = v[0]; e->y = v[1]; e->z = v[2]; e->kind = 0; e->rar = 0;
        snprintf(e->nm, sizeof e->nm, "Door");
    }
}
// Process up to SCAN_BUDGET_MS of entries. Returns 1 when the walk is complete.
static int scan_step(void) {
    uint64_t t0 = now_ms();
    g_fast_gen++;                                       // every 2 ms slice starts with a fresh cache generation
    while (g_scan_ci < 64) {
        uint64_t chunk = frd64(g_scan_chunks + (uint64_t)g_scan_ci * 8);
        if (!plausible(chunk) || !fast_ok(chunk, 65536ULL * 24)) return 1;
        const uint8_t *base = (const uint8_t *)chunk;
        uint64_t cur_page = 0;
        for (; g_scan_i < 65536; g_scan_i++) {
            const uint8_t *it = base + (uint64_t)g_scan_i * 24;
            uint64_t pg = (uint64_t)it & ~0xffffULL;               // resumable walk: re-checked on every resume
            if (pg != cur_page) { if (!items_ok(chunk, g_scan_i)) return 1; cur_page = pg; }
            uint64_t q0 = *(const uint64_t *)it;
            if (q0 && !(q0 & 0x1020000000000000ULL)) {
                uint64_t obj = ((q0 & 0x3fff00000000ULL) | *(const uint32_t *)(it + 8)) << 3;
                if (plausible(obj) && fast_ok(obj + OBJ_NAME, 8)) {
                    uint64_t cls = frd64(obj + OBJ_CLASS);
                    if (plausible(cls) && !(frd64(obj + 8) & 0x18000)) {
                        ClsC *ce = classify(cls);
                        if (ce->ok && (ce->kind & 1)) scan_obj(obj, cls, ce);
                    }
                }
            }
            // Time budget checked every 1024 entries instead of 8192: a single batch was measured at ~8 ms,
            // which is exactly the kind of frame-time lump the overlay must not create.
            if ((g_scan_i & 1023) == 0 && now_ms() - t0 >= SCAN_BUDGET_MS) return 0;
        }
        g_scan_i = 0; g_scan_ci++;
    }
    return 1;
}
static void scan_publish(int force) {
    memcpy(g_cann, g_sc_cann, sizeof(Ent) * (size_t)g_sc_nc); g_ncann = g_sc_nc;
    memcpy(g_veh,  g_sc_veh,  sizeof(Ent) * (size_t)g_sc_nv); g_nveh  = g_sc_nv;
    memcpy(g_ammo, g_sc_ammo, sizeof(Ent) * (size_t)g_sc_nam); g_nammo = g_sc_nam;
    memcpy(g_drops,g_sc_drops,sizeof(Ent) * (size_t)g_sc_ndp); g_ndrop = g_sc_ndp;
    memcpy(g_loot, g_sc_loot, sizeof(Ent) * (size_t)g_sc_nl);  g_nloot = g_sc_nl;
    memcpy(g_doors,g_sc_doors,sizeof(Ent) * (size_t)g_sc_ndr); g_ndoors = g_sc_ndr;
    memcpy(g_ps_cache, g_sc_ps, sizeof(uint64_t) * (size_t)g_sc_nps); g_nps_cache = g_sc_nps;
    g_scan_active = 0;
    g_cann_scan = now_ms();
    if (force || g_sc_learned)
        logf_("esp: %d cannons, %d veh, %d ammo, %d drops, %d loot, %d states",
              g_sc_nc, g_sc_nv, g_sc_nam, g_sc_ndp, g_sc_nl, g_sc_nps);
    g_sc_learned = 0;
}
// ---- v131: direct level walk -----------------------------------------------------------------------------
// ULevel.Actors is not typed by the dumper, so find the TArray<AActor*> slot that really is the actor list:
// the persistent level must contain our own controller and/or the game state, and almost every entry must
// dereference to a plausible object. A wrong candidate fails one of those and is skipped.
static int lvl_learn_actor_off(uint64_t plvl, uint64_t world) {
    static const int cand[] = {
        0x98, 0xa0, 0xa8, 0xb0, 0x90, 0xb8,
        0x250, 0x248, 0x258, 0x260, 0x268, 0x270, 0x278, 0x280,
        0x288, 0x290, 0x298, 0x2a0, 0x2a8, 0x2b0
    };
    uint64_t gs = frd64(world + 0x1b0);                                // UWorld.GameState (v05.31)
    for (unsigned k = 0; k < sizeof cand / sizeof cand[0]; k++) {
        int off = cand[k];
        if (!fast_ok(plvl + off, 0x10)) continue;
        uint64_t arr = frd64(plvl + off);
        int32_t num = *(volatile int32_t *)(plvl + off + 8);
        int32_t max = *(volatile int32_t *)(plvl + off + 12);
        if (!plausible(arr) || num < 1 || num > 300000 || max < num) continue;
        if (!readable(arr, (uint64_t)num * 8)) continue;
        int lim = num < 20000 ? num : 20000;                           // never probe a huge array for long
        int good = 0, bad = 0, hit = 0;
        for (int i = 0; i < lim; i++) {
            uint64_t o = *(volatile uint64_t *)(arr + (uint64_t)i * 8);
            if (!o) continue;                                          // destroyed-actor NULL holes are normal in TArray<AActor*>
            if (!plausible(o) || !fast_ok(o + OBJ_CLASS, 8) || !plausible(*(volatile uint64_t *)(o + OBJ_CLASS))) {
                bad++;
                if (bad > 8) break;
                continue;
            }
            good++;
            if (o == g_pc || (gs && o == gs)) hit = 1;
        }
        if (good < 3 || bad > 8 || !hit) continue;
        g_lvl_off = off; g_lvl_off_world = world;
        logf_("esp: level actors at +0x%x (%d actors, %d usable, %d bad)", off, num, good, bad);
        return 1;
    }
    return 0;
}
static int level_walk_start(int containers) {
    if (!g_pc) return 0;
    if (!g_cann_cls) g_cann_cls = class_in_chain_named(frd64(g_pc + OBJ_CLASS), "Actor");
    if (!g_cann_cls) return 0;                                         // controller not up yet: next tick
    if (!g_ps_cls) {                                                   // APlayerState base class
        uint64_t lps = frd64(g_pc + 0x270);
        if (plausible(lps)) g_ps_cls = class_in_chain_named(frd64(lps + OBJ_CLASS), "PlayerState");
        if (g_ps_cls) logf_("esp: player state base class %lx", g_ps_cls);
    }
    uint64_t lvl = frd64(g_pc + OBJ_OUTER);                            // AActor.Outer = the ULevel
    if (!plausible(lvl) || !fast_ok(lvl + 0xc8, 8)) return 0;
    uint64_t world = frd64(lvl + 0xc8);                                // ULevel.OwningWorld
    if (!plausible(world) || !fast_ok(world + 0x30, 8)) return 0;
    uint64_t plvl = frd64(world + 0x30);                               // UWorld.PersistentLevel (typed in the dump)
    if (!plausible(plvl)) return 0;
    if (!g_lvl_off || g_lvl_off_world != world) {
        g_lvl_off = 0;
        if (!lvl_learn_actor_off(plvl, world)) {
            g_lvl_off_world = world;
            logf_("esp: cannot locate ULevel.Actors - using the object walk");
            return 0;
        }
    }
    // all levels when UWorld.Levels validates (it must contain the persistent level), otherwise that one only
    int nl = 0;
    if (fast_ok(world + 0x1c8, 0x10)) {
        uint64_t levels = frd64(world + 0x1c8);
        int32_t n = *(volatile int32_t *)(world + 0x1d0);
        if (plausible(levels) && n >= 1 && n <= 512 && readable(levels, (uint64_t)n * 8)) {
            for (int i = 0; i < n; i++) {
                uint64_t L = *(volatile uint64_t *)(levels + (uint64_t)i * 8);
                if (plausible(L)) g_lw_lv[nl++] = L;
            }
            int has_p = 0;
            for (int i = 0; i < nl; i++) if (g_lw_lv[i] == plvl) has_p = 1;
            if (!has_p) nl = 0;                                        // not a level list we understand
        }
    }
    if (!nl) { g_lw_lv[0] = plvl; nl = 1; }
    g_sc_nc = g_sc_nv = g_sc_nps = g_sc_nam = g_sc_ndp = g_sc_nl = g_sc_ndr = 0; g_sc_learned = 0;
    if (containers) g_lw_ncont = 0;
    g_lw_containers = containers;
    g_lw_nl = nl; g_lw_li = 0; g_lw_i = 0;
    g_lw_actors = 0; g_lw_active = 1;
    return 1;
}
static void level_walk_finish(void) {
    int cont = g_lw_containers, actors = g_lw_actors;
    g_lw_active = 0;
    if (!actors) {
        g_lw_fail++;
        logf_("esp: level walk found no actors (%d levels) - falling back to the object walk", g_lw_nl);
        return;
    }
    scan_publish(0);                                               // g_cann_scan = now
    if (cont) {
        memcpy(g_cont, g_lw_cont, sizeof(Cont) * (size_t)g_lw_ncont);
        g_ncont = g_lw_ncont;
        fill_positions();
    }
    if (g_lw_log < 3) {
        g_lw_log++;
        logf_("esp: level walk: %d levels, %d actors -> %d cannons, %d vehicles, %d states (%d chests)",
              g_lw_nl, actors, g_ncann, g_nveh, g_nps_cache, g_ncont);
    }
}
// one slice: 1 = the walk is complete
static int level_walk_step(void) {
    uint64_t t0 = now_ms();
    g_fast_gen++;                                                      // fresh readable-range cache per slice
    while (g_lw_li < g_lw_nl) {
        uint64_t L = g_lw_lv[g_lw_li];
        if (!plausible(L) || !fast_ok(L + g_lvl_off, 0x10)) { g_lw_li++; g_lw_i = 0; continue; }
        uint64_t a = frd64(L + g_lvl_off);                             // ULevel.Actors
        int32_t na = *(volatile int32_t *)(L + g_lvl_off + 8);
        if (!plausible(a) || na < 1 || na > 500000 || !readable(a, (uint64_t)na * 8)) { g_lw_li++; g_lw_i = 0; continue; }
        for (; g_lw_i < na; g_lw_i++) {
            // the array range is verified above and nothing can reallocate while we hold the game thread
            uint64_t obj = *(volatile uint64_t *)(a + (uint64_t)g_lw_i * 8);
            if (plausible(obj) && fast_ok(obj + OBJ_CLASS, 8)) {
                uint64_t cls = *(volatile uint64_t *)(obj + OBJ_CLASS);
                if (plausible(cls)) {
                    g_lw_actors++;
                    ClsC *ce = classify(cls);
                    if (ce->ok && (ce->kind & 1)) scan_obj(obj, cls, ce);
                    if (g_lw_containers && g_lw_ncont < MAX_CONT && class_is_container(cls)) {
                        Cont *c = &g_lw_cont[g_lw_ncont++];
                        c->obj = obj; c->cls = cls; c->x = c->y = c->z = 0.0; c->open = 0; c->open_next = 0;
                    }
                }
            }
            if ((g_lw_i & 127) == 0 && now_ms() - t0 >= 1) { g_lw_i++; return 0; }
        }
        g_lw_i = 0; g_lw_li++;
    }
    return 1;
}
// explicit commands (chest tour, nearest chest, aura, goto cannon) need the result NOW: drain the walk,
// with a hard cap so even a huge level list cannot freeze the game for more than a few frames
static int level_walk_now(int containers, int max_ms) {
    if (g_scan_active) g_scan_active = 0;                          // this command wins over a background walk
    if (!level_walk_start(containers)) return 0;
    uint64_t t0 = now_ms();
    while (g_lw_active) {
        if (level_walk_step()) break;
        if (now_ms() - t0 >= (uint64_t)max_ms) break;
    }
    level_walk_finish();                                           // publish complete OR partial, never nothing
    return 1;
}
static void scan_world(int force) {
    uint64_t t = now_ms();
    g_fast_gen++;                                       // a new ESP walk: verify ranges again
    if (g_scan_active) { if (scan_step()) scan_publish(force); return; }
    if (g_lw_active) return;                            // the level walk is running: pump it from esp_tick
    if (!force) {
        // v130: players come from GameState.PlayerArray and never need a walk at all. Cannons/vehicles/chests
        // are in the level actor lists, so even those only need a (cheap) refresh now and then.
        if (!walk_wanted()) return;
        uint64_t every = (g_esp || g_esp_veh) ? 10000ULL : 60000ULL;
        if (g_cann_scan && t - g_cann_scan < every) return;
    }
    if (g_lw_fail < 2 && level_walk_start(0)) {         // preferred path: no object-table walk
        if (force) {                                    // a command asked for fresh lists: finish the walk here
            uint64_t t0 = now_ms();
            while (g_lw_active) {
                if (level_walk_step()) break;
                if (now_ms() - t0 >= 50) break;
            }
            level_walk_finish();                        // publish complete OR partial
        }
        return;
    }
    if (!g_cann_cls && g_pc) g_cann_cls = class_in_chain_named(frd64(g_pc + OBJ_CLASS), "Actor");
    if (!g_cann_cls) return;                                           // controller not up yet: next tick
    if (!g_ps_cls && g_pc) {                                           // APlayerState base class
        uint64_t lps = frd64(g_pc + 0x270);
        if (plausible(lps)) g_ps_cls = class_in_chain_named(frd64(lps + OBJ_CLASS), "PlayerState");
        if (g_ps_cls) logf_("esp: player state base class %lx", g_ps_cls);
    }
    uint64_t chunks = frd64(A_GOBJECTS);
    if (!plausible(chunks)) return;
    g_scan_chunks = chunks; g_scan_ci = 0; g_scan_i = 0;
    g_sc_nc = g_sc_nv = g_sc_nps = 0;
    g_scan_active = 1;
    if (scan_step()) scan_publish(force);
}
// ProcessEvent helper: call a no-arg UFunction whose return value is the first thing in the param block
static int pe_vec3(uint64_t self, uint64_t fn, double *o) {
    if (!fn || !plausible(self)) return 0;
    uint8_t p[0x30] __attribute__((aligned(16))); memset(p, 0, sizeof p);
    call_pe2(self, fn, p);
    o[0] = *(double *)(p + 0x00); o[1] = *(double *)(p + 0x08); o[2] = *(double *)(p + 0x10);
    return o[0] == o[0] && o[1] == o[1] && o[2] == o[2];
}
static int fn_matches(uint64_t fn, uint64_t obj) {                 // is this UFunction on obj's class?
    if (!fn || !obj) return 0;
    uint64_t fo = frd64(fn + OBJ_OUTER), oc = frd64(obj + OBJ_CLASS);
    if (!plausible(fo) || !plausible(oc)) return 0;
    return fo == oc || is_sub_of(oc, fo);
}
// Verified on CUSA07022: FortPlayerPawn::GetSkeletalMeshForPartType (0x13776970),
// SkinnedMeshComponent::GetSkeletalMeshAsset (0x118a8d78), SetSkinnedAssetAndUpdate (0x118b7d28).
static uint64_t skin_part_comp(uint64_t pawn, int pt) {
    if (!plausible(pawn) || !readable(0x13776970ULL, 8) || !fn_matches(0x13776970ULL, pawn)) return 0;
    uint8_t p[0x10] __attribute__((aligned(16))); memset(p, 0, sizeof p);
    p[0] = (uint8_t)pt;
    call_pe2(pawn, 0x13776970ULL, p);
    uint64_t comp = *(uint64_t *)(p + 0x08);
    return (plausible(comp) && actor_alive(comp)) ? comp : 0;
}
static uint64_t skin_comp_asset(uint64_t comp) {
    if (!plausible(comp) || !actor_alive(comp)) return 0;
    if (readable(0x118a8d78ULL, 8) && fn_matches(0x118a8d78ULL, comp)) {
        uint8_t p[0x10] __attribute__((aligned(16))); memset(p, 0, sizeof p);
        call_pe2(comp, 0x118a8d78ULL, p);
        uint64_t m = *(uint64_t *)(p + 0x00);
        if (plausible(m) && actor_alive(m)) return m;
    }
    if (fast_ok(comp + 0x5d0, 8)) {
        uint64_t m = frd64(comp + 0x5d0);
        if (plausible(m) && actor_alive(m)) return m;
    }
    return 0;
}
static int skin_set_comp_asset(uint64_t comp, uint64_t asset) {
    if (!plausible(comp) || !actor_alive(comp)) return 0;
    if (asset && (!plausible(asset) || !actor_alive(asset) ||
                  !is_sub_of(frd64(asset + OBJ_CLASS), 0x11b02a80ULL)))
        return 0;
    if (readable(0x118b7d28ULL, 8) && fn_matches(0x118b7d28ULL, comp)) {
        uint8_t p[0x10] __attribute__((aligned(16))); memset(p, 0, sizeof p);
        *(uint64_t *)(p + 0x00) = asset;
        p[0x08] = 1;                                    // bReinitPose = true
        call_pe2(comp, 0x118b7d28ULL, p);
        return 1;
    }
    if (readable(0x12ec9380ULL, 8) && fn_matches(0x12ec9380ULL, comp)) {
        uint8_t p[0x10] __attribute__((aligned(16))); memset(p, 0, sizeof p);
        *(uint64_t *)(p + 0x00) = asset;
        call_pe2(comp, 0x12ec9380ULL, p);
        return 1;
    }
    return 0;
}
static void skin_collect(void) {
    uint64_t mypawn = pawn_fast();
    uint64_t char_cls = 0x12d5d7f8ULL;
    if (!readable(char_cls, 8)) return;
    g_skin_count = 0;
    for (int i = 0; i < g_nplr && g_skin_count < MAX_SKINS; i++) {
        Plr *pl = &g_plr[i];
        if (!pl->have || !plausible(pl->pawn) || !actor_alive(pl->pawn) || pl->pawn == mypawn) continue;
        uint64_t cd = fast_ok(pl->pawn + 0x35a8 + 0x38, 8) ? frd64(pl->pawn + 0x35a8 + 0x38) : 0;
        if (!plausible(cd)) cd = fast_ok(pl->pawn + 0x3298 + 0x38, 8) ? frd64(pl->pawn + 0x3298 + 0x38) : 0;
        if (!plausible(cd) || !is_sub_of(frd64(cd + OBJ_CLASS), char_cls)) continue;
        SkinEntry ent; memset(&ent, 0, sizeof ent);
        ent.def = cd;
        for (int pt = 0; pt < SKIN_PARTS; pt++) {
            uint64_t comp = skin_part_comp(pl->pawn, pt);
            uint64_t asset = skin_comp_asset(comp);
            ent.parts[pt] = asset;
            if (asset) ent.nparts++;
        }
        uint64_t bcomp = fast_ok(pl->pawn + 0x2e8, 8) ? frd64(pl->pawn + 0x2e8) : 0;
        ent.base_mesh = skin_comp_asset(bcomp);
        if (!ent.nparts && !ent.base_mesh) continue;
        int dup = 0;
        for (int j = 0; j < g_skin_count; j++) {
            if (g_skins[j].def == cd && g_skins[j].parts[0] == ent.parts[0] && g_skins[j].parts[1] == ent.parts[1]) {
                dup = 1; break;
            }
        }
        if (dup) continue;
        char onm[64] = "";
        obj_name(cd, onm, sizeof onm);
        if (pl->named && pl->name[0]) snprintf(ent.name, sizeof ent.name, "%s", pl->name);
        else if (onm[0]) snprintf(ent.name, sizeof ent.name, "%s", onm);
        else snprintf(ent.name, sizeof ent.name, "Skin #%d", g_skin_count + 1);
        g_skins[g_skin_count++] = ent;
    }
    if (g_skin_sel >= g_skin_count) g_skin_sel = 0;
    logf_("skin: collected %d live skins (visual meshes cached)", g_skin_count);
}
static void skin_apply(int idx) {
    uint64_t pawn = pawn_fast();
    if (!plausible(pawn) || !actor_alive(pawn)) return;
    if (!g_skin_count) skin_collect();
    if (!g_skin_count) { logf_("skin: no skins found yet - look near players in spawn island / match"); return; }
    int k = (idx % g_skin_count + g_skin_count) % g_skin_count;
    SkinEntry *sk = &g_skins[k];
    if (g_skin_pawn != pawn) {
        g_skin_swapped = 0;
        g_skin_pawn = pawn;
    }
    if (!g_skin_swapped) {
        if (fast_ok(pawn + 0x35a8 + 0x38, 8)) g_skin_orig = frd64(pawn + 0x35a8 + 0x38);
        if (fast_ok(pawn + 0x3298 + 0x38, 8)) g_skin_orig_base = frd64(pawn + 0x3298 + 0x38);
        for (int pt = 0; pt < SKIN_PARTS; pt++)
            g_skin_orig_parts[pt] = skin_comp_asset(skin_part_comp(pawn, pt));
        uint64_t bcomp = fast_ok(pawn + 0x2e8, 8) ? frd64(pawn + 0x2e8) : 0;
        g_skin_orig_body = skin_comp_asset(bcomp);
    }
    int swapped = 0;
    for (int pt = 0; pt < SKIN_PARTS; pt++) {
        uint64_t comp = skin_part_comp(pawn, pt);
        if (!comp) continue;
        uint64_t nm = sk->parts[pt];
        if (nm) {
            if (skin_set_comp_asset(comp, nm)) swapped++;
        } else if (pt >= 2) {                           // clear hat/backpack/accessories absent on donor
            skin_set_comp_asset(comp, 0);
        }
    }
    if (!swapped && sk->base_mesh) {
        uint64_t bcomp = fast_ok(pawn + 0x2e8, 8) ? frd64(pawn + 0x2e8) : 0;
        if (skin_set_comp_asset(bcomp, sk->base_mesh)) swapped++;
    }
    if (plausible(sk->def) && is_sub_of(frd64(sk->def + OBJ_CLASS), 0x12d5d7f8ULL)) {
        if (writable(pawn + 0x35a8 + 0x38, 8)) *(volatile uint64_t *)(pawn + 0x35a8 + 0x38) = sk->def;
        if (writable(pawn + 0x3298 + 0x38, 8)) *(volatile uint64_t *)(pawn + 0x3298 + 0x38) = sk->def;
    }
    g_skin_swapped = (swapped > 0);
    logf_("skin: applied '%s' (%d visual parts swapped, def %lx)", sk->name, swapped, sk->def);
}
static void skin_reset(void) {
    uint64_t pawn = pawn_fast();
    if (!g_skin_swapped || !plausible(pawn) || !actor_alive(pawn)) { g_skin_swapped = 0; return; }
    for (int pt = 0; pt < SKIN_PARTS; pt++) {
        uint64_t comp = skin_part_comp(pawn, pt);
        if (comp && g_skin_orig_parts[pt]) skin_set_comp_asset(comp, g_skin_orig_parts[pt]);
    }
    if (g_skin_orig_body) {
        uint64_t bcomp = fast_ok(pawn + 0x2e8, 8) ? frd64(pawn + 0x2e8) : 0;
        skin_set_comp_asset(bcomp, g_skin_orig_body);
    }
    if (plausible(g_skin_orig) && writable(pawn + 0x35a8 + 0x38, 8)) *(volatile uint64_t *)(pawn + 0x35a8 + 0x38) = g_skin_orig;
    if (plausible(g_skin_orig_base) && writable(pawn + 0x3298 + 0x38, 8)) *(volatile uint64_t *)(pawn + 0x3298 + 0x38) = g_skin_orig_base;
    g_skin_swapped = 0;
    logf_("skin: restored original visual parts");
}
static void fps_unlock_apply(void) {
    if (!resolve_engine() || !plausible(g_eng) || frd64(g_eng + OBJ_CLASS) != A_CLS_FORTENGINE) return;
    uint64_t gus = readable(g_eng + 0x278, 8) ? frd64(g_eng + 0x278) : 0; // Engine.GameUserSettings
    int ok_gus = plausible(gus) && readable(gus + OBJ_CLASS, 8) && is_sub_of(frd64(gus + OBJ_CLASS), 0x119552a8ULL);
    int ok_fgus = ok_gus && is_sub_of(frd64(gus + OBJ_CLASS), 0x12f85520ULL);

    if (g_fps_unlock > 0) {
        if (!g_fps_orig_saved) {
            if (readable(g_eng + 0xb94, 1)) g_fps_orig_eng_flags = *(volatile uint8_t *)(g_eng + 0xb94);
            if (ok_gus && readable(gus + 0x28, 1)) g_fps_orig_vsync = *(volatile uint8_t *)(gus + 0x28);
            if (ok_gus && readable(gus + 0xf8, 4)) g_fps_orig_limit = *(volatile float *)(gus + 0xf8);
            if (ok_fgus && readable(gus + 0x1d0, 1)) g_fps_orig_unlock = *(volatile uint8_t *)(gus + 0x1d0);
            if (ok_fgus && readable(gus + 0x308, 1)) g_fps_orig_120 = *(volatile uint8_t *)(gus + 0x308);
            g_fps_orig_saved = 1;
        }
        float lim = (g_fps_unlock == 1) ? 120.0f : 0.0f;
        if (ok_gus) {
            if (writable(gus + 0x28, 1)) *(volatile uint8_t *)(gus + 0x28) = 0;         // GameUserSettings.bUseVSync
            if (writable(gus + 0xf8, 4)) *(volatile float *)(gus + 0xf8) = lim;        // GameUserSettings.FrameRateLimit
            if (ok_fgus) {
                if (writable(gus + 0x1d0, 1)) *(volatile uint8_t *)(gus + 0x1d0) = 1;  // FortGameUserSettings.UnlockConsoleFPS
                if (writable(gus + 0x1d1, 1)) *(volatile uint8_t *)(gus + 0x1d1) = 1;  // LastAppliedUnlockConsoleFPS
                if (writable(gus + 0x308, 1)) *(volatile uint8_t *)(gus + 0x308) = 1;  // b120FpsMode
            }
            if (readable(0x11953668ULL, 8) && fn_matches(0x11953668ULL, gus))
                call_pe_u8(gus, 0x11953668ULL, 0);                                     // SetVSyncEnabled(false)
            if (readable(0x11951a70ULL, 8) && fn_matches(0x11951a70ULL, gus))
                call_pe_f32(gus, 0x11951a70ULL, lim);                                  // SetFrameRateLimit(lim)
            if (readable(0x1194c3d0ULL, 8) && fn_matches(0x1194c3d0ULL, gus))
                call_pe(gus, 0x1194c3d0ULL);                                           // ApplyNonResolutionSettings()
            if (writable(gus + 0x28, 1)) *(volatile uint8_t *)(gus + 0x28) = 0;
            if (writable(gus + 0xf8, 4)) *(volatile float *)(gus + 0xf8) = lim;
            if (ok_fgus) {
                if (writable(gus + 0x1d0, 1)) *(volatile uint8_t *)(gus + 0x1d0) = 1;
                if (writable(gus + 0x1d1, 1)) *(volatile uint8_t *)(gus + 0x1d1) = 1;
                if (writable(gus + 0x308, 1)) *(volatile uint8_t *)(gus + 0x308) = 1;
            }
        }
        // Engine: clear bSmoothFrameRate (bit 0x20) & bUseFixedFrameRate (bit 0x40)
        if (writable(g_eng + 0xb94, 1)) {
            uint8_t b = *(volatile uint8_t *)(g_eng + 0xb94);
            *(volatile uint8_t *)(g_eng + 0xb94) = (uint8_t)(b & ~(0x20 | 0x40));
        }
        uint64_t cm = g_pc ? find_cm() : 0;
        if (cm && readable(0x137c55b8ULL, 8) && fn_matches(0x137c55b8ULL, cm))
            call_pe_u8(cm, 0x137c55b8ULL, 1);                                          // SetConsole60FPSMode(true)
        if (!cfg_off && !cfg_nocvars && g_fn_exec && g_pc) {
            static const char *const UNLOCK1[] = { "r.VSync 0", "rhi.SyncInterval 0", "r.GTSyncType 0", "t.MaxFPS 120" };
            static const char *const UNLOCK2[] = { "r.VSync 0", "rhi.SyncInterval 0", "r.GTSyncType 0", "t.MaxFPS 0" };
            if (g_fps_unlock == 1) perf_run((const char **)UNLOCK1, 4);
            else perf_run((const char **)UNLOCK2, 4);
            g_fps_unlock_cvars = g_fps_unlock;
        }
    } else {
        if (g_fps_orig_saved) {
            if (writable(g_eng + 0xb94, 1)) {
                uint8_t b = *(volatile uint8_t *)(g_eng + 0xb94);
                *(volatile uint8_t *)(g_eng + 0xb94) = (uint8_t)((b & ~(0x20 | 0x40)) | (g_fps_orig_eng_flags & (0x20 | 0x40)));
            }
            if (ok_gus) {
                if (writable(gus + 0x28, 1)) *(volatile uint8_t *)(gus + 0x28) = g_fps_orig_vsync;
                if (writable(gus + 0xf8, 4)) *(volatile float *)(gus + 0xf8) = g_fps_orig_limit;
                if (ok_fgus) {
                    if (writable(gus + 0x1d0, 1)) *(volatile uint8_t *)(gus + 0x1d0) = g_fps_orig_unlock;
                    if (writable(gus + 0x308, 1)) *(volatile uint8_t *)(gus + 0x308) = g_fps_orig_120;
                }
                if (readable(0x11953668ULL, 8) && fn_matches(0x11953668ULL, gus))
                    call_pe_u8(gus, 0x11953668ULL, g_fps_orig_vsync);
                if (readable(0x11951a70ULL, 8) && fn_matches(0x11951a70ULL, gus))
                    call_pe_f32(gus, 0x11951a70ULL, g_fps_orig_limit);
                if (readable(0x1194c3d0ULL, 8) && fn_matches(0x1194c3d0ULL, gus))
                    call_pe(gus, 0x1194c3d0ULL);
            }
        }
        if (!cfg_off && !cfg_nocvars && g_fn_exec && g_pc) {
            static const char *const RELOCK[] = { "r.VSync 1", "rhi.SyncInterval 1", "t.MaxFPS 60" };
            perf_run((const char **)RELOCK, 3);
        }
        g_fps_unlock_cvars = 0;
    }
    g_fps_unlock_applied = g_fps_unlock;
    logf_("fps: unlock=%d applied (gus=%lx %s cvars=%d)", g_fps_unlock, gus, ok_fgus ? "fgus" : (ok_gus ? "gus" : "none"), g_fps_unlock_cvars);
}
// ---- player ESP: APlayerState name + IsABot, position from the live pawn -------------------------------
// The list is merged from TWO sources: the GameState PlayerArray (always current) and the APlayerState
// objects cached by the GObjects walk (works even when the world chain is unreadable). Names and bot flags
// are read once per state; the POSITION is re-read from the pawn on every ESP tick, so boxes track moving
// players instead of stepping at 2.5 Hz.
static uint64_t g_fn_isbot = 0, g_fn_ps_pawn = 0;
static int g_isbot_try = 0, g_ps_pawn_try = 0;
static uint64_t g_ps_list[128]; static int g_nps_list = 0;
// FString { TCHAR* Data; int32 Num; int32 Max } -> ascii
static int read_fstring(uint64_t base, char *out, int max) {
    if (!readable(base, 16)) return 0;
    uint64_t d = rd64(base);
    int32_t num = *(volatile int32_t *)(base + 8);
    if (!plausible(d) || num < 1 || num > 48) return 0;
    if (!readable(d, (uint64_t)num * 2)) return 0;
    int n = 0;
    for (int i = 0; i < num - 1 && n < max - 1; i++) {
        uint16_t c = *(volatile uint16_t *)(d + (uint64_t)i * 2);
        if (c < 32 || c > 126) continue;                 // non-ascii / emoji: dropped
        out[n++] = (char)c;
    }
    out[n] = 0;
    return n;
}
// APlayerState::IsABot (native UFunction, resolved by name and verified against the object's class)
static int player_is_bot(uint64_t ps) {
    if (!g_fn_isbot && g_isbot_try < 3) {
        g_isbot_try++;
        g_fn_isbot = find_object_by_text("IsABot", "Function");
        logf_("esp: IsABot %lx (%s)", g_fn_isbot, g_fn_isbot ? "resolved" : "retrying");
    }
    if (!g_fn_isbot || !fn_matches(g_fn_isbot, ps)) return -1;
    uint8_t p[16] __attribute__((aligned(16))); memset(p, 0, sizeof p);
    call_pe2(ps, g_fn_isbot, p);
    return p[0] ? 1 : 0;
}
// APlayerState.GetPawn: fallback when PawnPrivate has not been filled
static uint64_t player_pawn_pe(uint64_t ps) {
    if (!g_fn_ps_pawn && g_ps_pawn_try < 3) {
        g_ps_pawn_try++;
        g_fn_ps_pawn = find_object_by_text("GetPawn", "Function");
        logf_("esp: APlayerState.GetPawn %lx (%s)", g_fn_ps_pawn, g_fn_ps_pawn ? "resolved" : "retrying");
    }
    if (!g_fn_ps_pawn || !fn_matches(g_fn_ps_pawn, ps)) return 0;
    uint8_t p[16] __attribute__((aligned(16))); memset(p, 0, sizeof p);
    call_pe2(ps, g_fn_ps_pawn, p);
    return *(uint64_t *)p;
}
// ---- v81: pawn health / death + skeleton ----------------------------------------------------------------
// Health and shield live in AFortPawn::HealthSet (0x1400). Every attribute of UFortHealthSet is a
// FFortGameplayAttributeData: BaseValue at +0x08 and CurrentValue at +0x0c (FFortGameplayAttributeData
// appends Minimum/Maximum/... after that base struct). Reading the set is two ordinary memory loads, so
// every tracked player's health can be polled on every tick without a single engine call.
// GetHealth/GetMaxHealth/GetShield/GetMaxShield/IsDead stay as the fallback for pawns whose attribute set
// is not readable yet (they are native UFunctions, resolved by name once per match).
#define ACTOR_MESH        0x2e8                  // ACharacter.Mesh (USkeletalMeshComponent*)
#define PAWN_HEALTHSET    0x1488                 // AFortPawn.HealthSet (UFortHealthSet*, v05.31)
// AFortPlayerStateZone (the base of AFortPlayerStateAthena) keeps a REPLICATED copy of health/shield.
// This is the only place enemy health actually exists on a client of this title; the pawn HealthSet is 0.
#define PS_CURHEALTH      0xd6c                  // 4-byte float, CPF_Net (v05.31)
#define PS_MAXHEALTH      0xd70
#define PS_CURSHIELD      0xd74
#define PS_MAXSHIELD      0xd78
#define HS_HEALTH         0x48                   // UFortHealthSet.Health
#define HS_MAXHEALTH      0x70                   // UFortHealthSet.MaxHealth
#define HS_SHIELD         0x98                   // UFortHealthSet.Shield
#define HS_CURSHIELD      0xc0                   // UFortHealthSet.CurrentShield
#define ATTR_CUR          0x0c                   // FGameplayAttributeData.CurrentValue
enum { PFN_HP, PFN_HPMAX, PFN_SH, PFN_SHMAX, PFN_DEAD, PFN_N };
static uint64_t g_pfn[PFN_N];
static const char *const PFN_NAMES[PFN_N] = { "GetHealth", "GetMaxHealth", "GetShield", "GetMaxShield", "IsDead" };
static uint64_t g_fn_socket = 0;                  // USceneComponent::GetSocketLocation(FName) -> FVector
static uint64_t g_fn_bone = 0;                    // USkinnedMeshComponent::GetBoneLocationByName(FName, EBoneSpaces)
static int g_dbg_bone = 0, g_dbg_hp = 0, g_dbg_hp2 = 0, g_dbg_ps = 0;
static int g_fns_tried = 0;
static uint64_t g_bone_idx[NBONES];               // FName index per skeleton point
static int g_bone_lay = -1;                       // parameter layout that validated against the pawn (-1 = untested)
static int g_probe_tries = 0;                     // bounded layout probes per match
static const char *const BONE_NAMES[NBONES][3] = {
    { "head", 0, 0 },
    { "neck_01", "neck", 0 },
    { "spine_03", "spine_02", "spine_01" },
    { "pelvis", "hips", 0 },
    { "upperarm_l", "clavicle_l", 0 },
    { "lowerarm_l", 0, 0 },
    { "hand_l", 0, 0 },
    { "upperarm_r", "clavicle_r", 0 },
    { "lowerarm_r", 0, 0 },
    { "hand_r", 0, 0 },
    { "thigh_l", 0, 0 },
    { "calf_l", 0, 0 },
    { "foot_l", 0, 0 },
    { "thigh_r", 0, 0 },
    { "calf_r", 0, 0 },
    { "foot_r", 0, 0 },
};
static float f32_at(uint64_t a) { return fast_ok(a, 4) ? *(volatile float *)a : 0.0f; }
// Health/shield from AFortPlayerStateZone (the field the game's GetHealthAndShields reads). It is marked
// replicated in the SDK, so it is tried first; on this BR title it reads 0.0/0.0 for every player, in which
// case the caller falls back to the pawn set and finally to the damage-tracked estimate.
static int ps_health(uint64_t ps, float *hp, float *hpmax, float *sh, float *shmax) {
    *sh = *shmax = 0.0f;
    if (!plausible(ps) || !fast_ok(ps + PS_CURHEALTH, 0x10)) return 0;
    float h = f32_at(ps + PS_CURHEALTH), m = f32_at(ps + PS_MAXHEALTH);
    float cs = f32_at(ps + PS_CURSHIELD), ms = f32_at(ps + PS_MAXSHIELD);
    if (g_dbg_ps < 10) {
        g_dbg_ps++;
        logf_("esp: ps health raw %.1f/%.1f sh %.1f/%.1f (ps %lx)", h, m, cs, ms, ps);
    }
    if (!(h == h && m == m && cs == cs && ms == ms)) return 0;
    if (!(m >= 1.0f && m <= 20000.0f)) return 0;
    if (!(h >= -1.0f && h <= m * 2.0f)) return 0;
    if (h < 0.0f) h = 0.0f;
    *hp = h; *hpmax = m;
    if (cs >= 0.0f && cs <= 20000.0f) {
        *sh = cs;
        *shmax = (ms >= 1.0f && ms <= 20000.0f) ? ms : (cs > 0.5f ? 100.0f : 0.0f);
    }
    return 1;
}
// health + shield straight out of the attribute set. Returns 0 when the set is missing or reads as garbage,
// so the caller can fall back instead of drawing a wrong (possibly lethal-looking) value.
static int pawn_health(uint64_t pawn, float *hp, float *hpmax, float *sh, float *shmax) {
    *sh = *shmax = 0.0f;
    uint64_t hs = frd64(pawn + PAWN_HEALTHSET);
    if (!plausible(hs) || !fast_ok(hs + HS_HEALTH, 0xc8)) return 0;
    float h = f32_at(hs + HS_HEALTH + ATTR_CUR), m = f32_at(hs + HS_MAXHEALTH + ATTR_CUR);
    // A set can replicate Health while MaxHealth is still 0 (attribute sets are conditional): a sane
    // positive Health then means "full bar of the usual 100" instead of dropping the bar entirely.
    if (!(h == h && m == m)) return 0;
    if (m < 1.0f && h > 0.5f && h <= 1000.0f) m = 100.0f;
    if (m < 1.0f || m > 1.0e5f || h < 0.0f || h > m * 4.0f) return 0;
    *hp = h; *hpmax = m;
    float cs = f32_at(hs + HS_CURSHIELD + ATTR_CUR), ms = f32_at(hs + HS_SHIELD + ATTR_CUR);
    if (cs == cs && cs >= 0.0f && cs <= 1.0e4f && cs > 0.0f) {
        *sh = cs;
        *shmax = (ms == ms && ms >= 1.0f && ms <= 1.0e4f) ? ms : (cs > 100.0f ? cs : 100.0f);
    }
    return 1;
}
// first UFunction per name that can be called on cls (declared on cls or on one of its bases)
static int find_methods_on(uint64_t cls, const char *const *names, uint64_t *out, int n) {
    if (!plausible(cls)) return 0;
    uint32_t idx[8]; int want = 0;
    for (int i = 0; i < n && i < 8; i++) { idx[i] = find_fname_index(names[i]); if (idx[i]) want++; }
    if (!want) return 0;
    uint64_t chunks = rd64(A_GOBJECTS);
    if (!plausible(chunks)) return 0;
    int found = 0;
    for (int ci = 0; ci < 64; ci++) {
        uint64_t chunk = rd64(chunks + ci * 8);
        if (!plausible(chunk) || !readable(chunk, 65536ULL * 24)) break;
        for (int i = 0; i < 65536; i++) {
            const uint8_t *it = (const uint8_t *)(chunk + (uint64_t)i * 24);
            uint64_t q0 = *(const uint64_t *)it;
            if (!q0 || (q0 & 0x1020000000000000ULL)) continue;
            uint64_t o = ((q0 & 0x3fff00000000ULL) | *(const uint32_t *)(it + 8)) << 3;
            if (!plausible(o) || !fast_ok(o + OBJ_NAME, 8)) continue;
            uint32_t nm = (uint32_t)frd64(o + OBJ_NAME);
            for (int k = 0; k < n && k < 8; k++) {
                if (!idx[k] || nm != idx[k] || out[k]) continue;
                if (!obj_is_class(o, "Function")) continue;
                uint64_t outer = frd64(o + OBJ_OUTER);
                if (plausible(outer) && is_sub_of(cls, outer)) { out[k] = o; found++; }
            }
        }
    }
    return found;
}
static int resolve_esp_fns(uint64_t pawn) {
    static uint64_t next = 0;
    static int mesh_tried = 0;
    uint64_t t = now_ms();
    if (t < next) return 0;
    next = t + 3000;
    if (!plausible(pawn)) return 0;
    // one GObjects walk per group, at most 4 times each: a walk is ~1 s of game-thread time, so it must
    // never repeat for a name that simply does not exist in this title
    if (!g_pfn[PFN_HP] && g_fns_tried < 4) {
        g_fns_tried++;
        uint64_t cls = frd64(pawn + OBJ_CLASS);
        find_methods_on(cls, PFN_NAMES, g_pfn, PFN_N);
    }
    uint64_t mesh = frd64(pawn + ACTOR_MESH);
    if (plausible(mesh) && !g_fn_socket && !g_fn_bone && mesh_tried < 4) {
        mesh_tried++;
        uint64_t mcls = frd64(mesh + OBJ_CLASS);
        const char *sn[2] = { "GetBoneLocationByName", "GetSocketLocation" };
        uint64_t so[2] = { 0, 0 };
        find_methods_on(mcls, sn, so, 2);
        if (so[0]) g_fn_bone = so[0];
        if (so[1]) g_fn_socket = so[1];
    }
    if (!g_fn_socket && plausible(mesh) && readable(0x1189c288ULL, 8) && fn_matches(0x1189c288ULL, mesh)) g_fn_socket = 0x1189c288ULL;
    for (int k = 0; k < NBONES; k++) if (!g_bone_idx[k]) {
        for (int j = 0; j < 3 && BONE_NAMES[k][j]; j++) {
            uint32_t bi = find_fname_index(BONE_NAMES[k][j]);
            if (bi) { g_bone_idx[k] = bi; break; }
        }
    }
    logf_("esp: pfns hp %lx max %lx sh %lx shmax %lx dead %lx | socket %lx bone %lx | head %lu foot %lu",
          g_pfn[PFN_HP], g_pfn[PFN_HPMAX], g_pfn[PFN_SH], g_pfn[PFN_SHMAX], g_pfn[PFN_DEAD], g_fn_socket, g_fn_bone,
          (unsigned long)g_bone_idx[0], (unsigned long)g_bone_idx[15]);
    return 1;
}
// A no-argument scalar getter returns its value in the first bytes of the parameter block. The position of
// the float is still probed once, because a double return (large-world builds) would otherwise read as
// nonsense: layout 0 = f32 @0, 1 = f32 @4, 2 = f64 @0, 3 = f64 @8.
static int g_hp_layout = -1;
static int hp_parse(const uint8_t *p, int lay, float *out) {
    if (lay == 0) { float f; memcpy(&f, p, 4); *out = f; }
    else if (lay == 1) { float f; memcpy(&f, p + 4, 4); *out = f; }
    else if (lay == 2) { double d; memcpy(&d, p, 8); *out = (float)d; }
    else { double d; memcpy(&d, p + 8, 8); *out = (float)d; }
    return (*out == *out);
}
static int pe_call(uint64_t self, uint64_t fn, uint8_t *p, int sz) {
    if (!fn || !plausible(self) || !fn_matches(fn, self)) return 0;
    memset(p, 0, (size_t)sz);
    call_pe2(self, fn, p);
    return 1;
}
// -1 = cannot tell, 0 = alive, 1 = dead
static int pe_dead(uint64_t self) {
    if (!g_pfn[PFN_DEAD]) return -1;
    uint8_t p[0x10] __attribute__((aligned(16)));
    if (!pe_call(self, g_pfn[PFN_DEAD], p, sizeof p)) return -1;
    return p[0] ? 1 : 0;
}
// ---- skeleton -------------------------------------------------------------------------------------------
// Parameter-block layouts for "FName in, FVector out". UHT puts the return value last, so
// GetSocketLocation(FName) is {FName @0x00, FVector @0x08} and GetBoneLocationByName(FName, EBoneSpaces) is
// {FName @0x00, byte @0x08, FVector @0x10}. The other two entries cover the reversed order, and which one
// is right is decided by physics (both points must sit on the pawn) rather than by trusting the dump.
typedef struct { int bone; int fname_off; int ret_off; } BLay;
static const BLay BONE_LAYS[] = {
    { 0, 0x00, 0x08 }, { 1, 0x00, 0x10 }, { 0, 0x00, 0x10 }, { 1, 0x00, 0x08 },
    { 0, 0x18, 0x00 }, { 1, 0x18, 0x00 },
};
#define N_BONE_LAYS ((int)(sizeof BONE_LAYS / sizeof BONE_LAYS[0]))
static int pe_bone_lay(uint64_t mesh, uint32_t bone, int lay, double *o) {
    if (!bone || lay < 0 || lay >= N_BONE_LAYS || !plausible(mesh)) return 0;
    const BLay *L = &BONE_LAYS[lay];
    uint64_t fn = L->bone ? g_fn_bone : g_fn_socket;
    if (!fn || !fn_matches(fn, mesh)) return 0;
    uint8_t p[0x40] __attribute__((aligned(16))); memset(p, 0, sizeof p);
    *(uint32_t *)(p + L->fname_off) = bone;           // FName: pool index in the low dword, number 0
    call_pe2(mesh, fn, p);
    const double *v = (const double *)(p + L->ret_off);
    if (!(v[0] == v[0] && v[1] == v[1] && v[2] == v[2])) return 0;
    o[0] = v[0]; o[1] = v[1]; o[2] = v[2];
    return 1;
}
static int near_point(const double *b, const double *pos, double r) {
    double dx = b[0] - pos[0], dy = b[1] - pos[1], dz = b[2] - pos[2];
    return dx*dx + dy*dy + dz*dz <= r * r;
}
// try every layout once, keep the first one whose head and foot both land on this pawn and are apart
static void probe_bone_layout(uint64_t pawn, uint64_t mesh, const double *fallback_pos) {
    double pos[3] = { fallback_pos[0], fallback_pos[1], fallback_pos[2] };
    if (plausible(pawn)) {
        double rp[3];
        if (actor_pos_mem(pawn, rp) && in_world(rp[0], rp[1], rp[2])) {
            pos[0] = rp[0]; pos[1] = rp[1]; pos[2] = rp[2];
        }
    }
    double a[3] = { 0, 0, 0 }, b[3] = { 0, 0, 0 };
    g_bone_lay = -1;
    uint32_t b_low = g_bone_idx[15] ? (uint32_t)g_bone_idx[15] : (uint32_t)g_bone_idx[3];
    for (int lay = 0; lay < N_BONE_LAYS; lay++) {
        int oka = pe_bone_lay(mesh, (uint32_t)g_bone_idx[0], lay, a);
        int okb = pe_bone_lay(mesh, b_low, lay, b);
        double dx = a[0]-b[0], dy = a[1]-b[1], dz = a[2]-b[2];
        double sep2 = dx*dx + dy*dy + dz*dz;
        int span_ok = sep2 > 400.0 && sep2 < 350.0 * 350.0;
        int near_ok = near_point(a, pos, 500.0) && near_point(b, pos, 500.0);
        int good = oka && okb && in_world(a[0], a[1], a[2]) && in_world(b[0], b[1], b[2]) && span_ok &&
                   (near_ok || (!BONE_LAYS[lay].bone && BONE_LAYS[lay].fname_off == 0 && BONE_LAYS[lay].ret_off == 8));
        if (g_dbg_bone < 8) {
            g_dbg_bone++;
            logf_("esp: bone layout %d (%s fname@%x ret@%x): head %.0f %.0f %.0f foot %.0f %.0f %.0f call %d/%d -> %s",
                  lay, BONE_LAYS[lay].bone ? "bone" : "socket", BONE_LAYS[lay].fname_off, BONE_LAYS[lay].ret_off,
                  a[0], a[1], a[2], b[0], b[1], b[2], oka, okb, good ? "USE" : "no");
        }
        if (good) { g_bone_lay = lay; return; }
    }
}

// GameState.PlayerArray + the walked states, deduped
static void ps_collect(void) {
    g_nps_list = 0;
    int from_array = 0;
    if (g_pc) {
        uint64_t lvl = frd64(g_pc + OBJ_OUTER);            // AActor.Outer = the ULevel
        if (plausible(lvl)) {
            uint64_t w = frd64(lvl + 0xc8);                // ULevel.OwningWorld
            if (plausible(w)) {
                uint64_t gs = frd64(w + 0x1b0);            // UWorld.GameState (v05.31)
                if (plausible(gs) && readable(gs + 0x280, 16)) {
                    uint64_t arr = frd64(gs + 0x280);      // AGameStateBase.PlayerArray
                    int32_t num = *(volatile int32_t *)(gs + 0x288);
                    if (plausible(arr) && num >= 0 && num <= 128 && readable(arr, (uint64_t)num * 8)) {
                        from_array = 1;
                        for (int i = 0; i < num && g_nps_list < 128; i++) {
                            uint64_t ps = rd64(arr + (uint64_t)i * 8);
                            if (!plausible(ps)) continue;
                            int dup = 0;
                            for (int k = 0; k < g_nps_list; k++) if (g_ps_list[k] == ps) { dup = 1; break; }
                            if (!dup) g_ps_list[g_nps_list++] = ps;
                        }
                    }
                }
            }
        }
    }
    if (from_array) return;                                // authoritative list
    // array unreadable: fall back to the states the last GObjects walk found
    for (int i = 0; i < g_nps_cache && g_nps_list < 128; i++) g_ps_list[g_nps_list++] = g_ps_cache[i];
}
static void players_refresh(void) {
    static uint64_t last = 0;
    uint64_t t = now_ms();
    if (t - last < 250) return;
    last = t;
    ps_collect();
    uint64_t myps = g_pc ? frd64(g_pc + 0x270) : 0;        // AController.PlayerState (local player)
    Plr out[MAX_PLR]; int n = 0;
    for (int i = 0; i < g_nps_list && n < MAX_PLR; i++) {
        uint64_t ps = g_ps_list[i];
        // a PlayerState from the previous match passes actor_alive but its class chain is gone: require the
        // full chain before any ProcessEvent, otherwise IsABot/GetPawn can call into freed memory
        if (!plausible(ps)) continue;
        if (g_ps_cls) { if (!(cls_kind(frd64(ps + OBJ_CLASS)) & 4)) continue; }
        else if (!actor_alive(ps)) continue;
        Plr e; memset(&e, 0, sizeof e); e.ps = ps;
        for (int k = 0; k < g_nplr; k++) if (g_plr[k].ps == ps) { e = g_plr[k]; e.ps = ps; break; }
        if (!e.named && read_fstring(ps + 0x2f8, e.name, sizeof e.name) > 0) e.named = 1;
        if (!e.bot_known && fast_ok(ps + 0x272, 1)) { e.bot = (*(volatile uint8_t *)(ps + 0x272) >> 3) & 1; e.bot_known = 1; }
        if (!e.bot_known) { int bo = player_is_bot(ps); if (bo >= 0) { e.bot = bo; e.bot_known = 1; } }
        if (!e.bot_known && e.named && strstri(e.name, "bot")) { e.bot = 1; e.bot_known = 1; }
        e.local = (ps == myps);
        e.seen = t;                                        // this state is listed right now
        if (!e.have) {                                     // first sight: resolve the pawn right here
            uint64_t pw = rd64(ps + 0x2e0);                // APlayerState.PawnPrivate
            if (!actor_alive(pw)) pw = player_pawn_pe(ps);
            if (actor_alive(pw)) {
                double v[3]; actor_pos(pw, v);
                if (in_world(v[0], v[1], v[2])) { e.pawn = pw; e.x = v[0]; e.y = v[1]; e.z = v[2]; e.have = 1; e.alive = 1; }
            }
        }
        // v81: a PlayerState stays in PlayerArray after the player dies, so an entry that keeps its old
        // position would keep its box forever. The pawn is the only thing that says "still in the match".
        if (e.have && (!actor_alive(e.pawn))) { e.have = 0; e.alive = 0; e.bones_ok = 0; e.hpk = 0; }
        if (!e.have) {                                     // no pawn yet: keep the entry, it appears as soon as one does
            out[n++] = e;
            continue;
        }
        if (!e.logged && g_plr_logs < 12) {
            e.logged = 1; g_plr_logs++;
            logf_("esp: player '%s' %s ps %lx pawn %lx at %.0f %.0f %.0f", e.named ? e.name : "?",
                  !e.bot_known ? "?" : (e.bot ? "BOT" : "PLAYER"), ps, e.pawn, e.x, e.y, e.z);
        }
        out[n++] = e;
    }
    memcpy(g_plr, out, sizeof(Plr) * (size_t)n); g_nplr = n;
}
// ---- tower: nearest-first list of live players, then the tour engine flies it --------------------
// Positions are refreshed right before the list is built, and every leg re-reads its player again (see
// tour_tick phase 0), so a moving target is always above its CURRENT position. g_tour[] holds the landing
// point in the tour's own convention: p[2] + TP_LIFT is where the pawn ends up, so a player at z lands at
// z + g_tower_h.
static void tower_build(uint64_t pawn) {
    players_refresh(); players_positions();
    double cur[3] = { g_thome[0], g_thome[1], g_thome[2] };
    if (g_flypos_ok) { cur[0] = g_flypos[0]; cur[1] = g_flypos[1]; cur[2] = g_flypos[2]; }
    else if (pawn) {
        double v[3];
        if (get_vec(pawn, A_FN_GETLOC, v) && in_world(v[0], v[1], v[2])) { cur[0] = v[0]; cur[1] = v[1]; cur[2] = v[2]; }
    }
    char used[128]; memset(used, 0, sizeof used);
    int n = 0;
    while (n < TOWER_MAX) {
        int b = -1; double bd = 1e30;
        for (int k = 0; k < g_nplr && k < (int)sizeof used; k++) {
            Plr *e = &g_plr[k];
            if (used[k] || !e->have || !e->alive || e->local) continue;
            if (!in_world(e->x, e->y, e->z)) continue;
            double dx = e->x - cur[0], dy = e->y - cur[1], dz = e->z - cur[2];
            double d = dx * dx + dy * dy + dz * dz;
            if (d < bd) { bd = d; b = k; }
        }
        if (b < 0) break;
        used[b] = 1;
        Plr *e = &g_plr[b];
        g_tour[n][0] = e->x; g_tour[n][1] = e->y; g_tour[n][2] = e->z + (double)g_tower_h - TP_LIFT;
        g_tobj[n] = e->pawn; g_tcls[n] = 0;
        strncpy(g_tnm[n], e->named ? e->name : "?", sizeof g_tnm[0] - 1);
        g_tnm[n][sizeof g_tnm[0] - 1] = 0;
        cur[0] = e->x; cur[1] = e->y; cur[2] = e->z;
        n++;
    }
    g_tn = n; g_ti = 0; g_tphase = 0; g_topen = 0; g_tskip = 0; g_tauto = n > 0;
}
static void do_tower_start(void) {
    find_super_off();
    fly_gravity(0, 0); fly_nograv_all(1); fly_noclip_all();       // a previous run may have left physics off
    uint64_t pawn = get_pawn(); if (!pawn) { logf_("tower: no pawn"); return; }
    get_vec(pawn, A_FN_GETLOC, g_thome);
    g_have_home = in_world(g_thome[0], g_thome[1], g_thome[2]);
    if (!g_have_home) logf_("tower: home position not readable, the run will not return home");
    g_tret = g_have_home;
    g_have_good = 0; g_track = 0; g_flyn = 0; g_flypos_ok = 0; g_hover_ok = 0;
    g_tmode = 2; g_tower = 1;
    rotation_forget(); g_reseat_n = 0; g_reseat_next = 0;
    tower_build(pawn);
    g_tpawn = pawn; g_tnext = now_ms();
    if (!g_tn) { g_tower = 0; g_tmode = 0; tour_stop_gravity(pawn); logf_("tower: no players in the list yet - start it in a match"); }
    else logf_("tower: %d players, %d uu above, %s mode (%.0f ms at each player)%s", g_tn, g_tower_h,
               g_instant ? "INSTANT teleport" : "continuous flight", g_tstep / 1.0, g_tret ? ", back home" : "");
}
static void do_tower_stop(void) {
    if (!g_tauto) { logf_("tower: not running"); return; }
    g_tower = 0; g_track = 0; g_hover_ok = 0;
    if (g_tret && g_have_home) {                                  // fly (or jump) home like the chest run
        g_ti = g_tn; g_tphase = 4; g_tnext = now_ms();
        logf_("tower: stopping - %s home", g_instant ? "teleporting" : "flying");
        return;
    }
    uint64_t pawn = get_pawn();
    g_tauto = 0; g_ti = g_tn; g_tphase = 0;
    tour_stop_gravity(pawn);
    logf_("tower: stopped");
}
static void esp_on_hit(uint64_t self, uint8_t *params);
// Native hit notification: the UFunction is never called through ProcessEvent on this build, so hook its
// native entry. Signature from the SDK: void(float, bool, bool, bool, AActor*, const FGameplayTagContainer&, FVector).
// On x64: this/rdi, float/xmm0, three bools/rsi-rdx, actor/r8, tags/r9, FVector(3 doubles)/xmm1-xmm3.
static void hn_hook(void *self, float dmg, uint8_t crit, uint8_t fatal, uint8_t shield, uint64_t actor, void *tags, double lx, double ly, double lz) {
    if (g_hn_orig) g_hn_orig(self, dmg, crit, fatal, shield, actor, tags, lx, ly, lz);
    if (g_hitnotify_hits < 5) logf_("esp: native hit notify self %lx actor %lx dmg %.1f shield %d", (uint64_t)self, actor, dmg, shield);
    uint8_t p[0x48]; memset(p, 0, sizeof p);
    *(float *)p = dmg; *(uint64_t *)(p + 8) = actor; p[6] = (uint8_t)shield;
    esp_on_hit((uint64_t)self, p);
}
// Shared estimator: this title never replicates enemy health, so start at 100/100 and apply the damage
// the game itself confirms. shield_first is the normal case (damage hits shield before HP).
static void hp_apply(Plr *p, float dmg, int shield_first) {
    if (!p || !(dmg > 0.0f && dmg < 10000.0f)) return;
    if (!p->hp_init) { p->hp_est = 100.0f; p->sh_est = 100.0f; p->hp_init = 1; }
    if (shield_first && p->sh_est > 0.0f) {
        float left = p->sh_est - dmg;
        if (left >= 0.0f) { p->sh_est = left; return; }
        p->sh_est = 0.0f;
        dmg = -left;
    }
    p->hp_est -= dmg;
    if (p->hp_est < 0.0f) p->hp_est = 0.0f;
}
// OnDisplayHitNotify(float DamageDealt, ..., AActor* HitActor, ..., bool bShieldHit, ...): the SHOOTER's
// pawn receives this when its shot lands. Enemy HealthSet values are 0 on this title, so the only enemy HP
// we can ever know is the damage we ourselves deal. Start everyone at 100 HP / 100 shield and subtract.
static void esp_on_hit(uint64_t self, uint8_t *params) {
    if (!params || !readable((uint64_t)params, 0x48)) return;
    float dmg = *(volatile float *)params;
    if (!(dmg > 0.0f && dmg < 10000.0f)) return;
    g_hit_ms = now_ms(); g_hit_dmg = dmg; g_hit_crit = 0; g_hit_shield = 0;
    uint64_t victim = frd64((uint64_t)params + 8);
    if (!plausible(victim) || victim == get_pawn()) return;
    int shield = params[6] ? 1 : 0;
    g_hit_ms = now_ms(); g_hit_dmg = dmg; g_hit_crit = params[4] ? 1 : 0; g_hit_shield = shield;
    for (int i = 0; i < g_nplr; i++) {
        Plr *p = &g_plr[i];
        if (p->pawn != victim || p->local) continue;
        hp_apply(p, dmg, shield);
        if (g_hitnotify_hits++ < 4)
            logf_("esp: hit %.0f%s on '%s' (self %lx) -> est %.0f hp / %.0f sh", dmg, shield ? " shield" : "",
                  p->name, self, p->hp_est, p->sh_est);
        return;
    }
}
// AFortPlayerController::ClientAddDamageNumber(float Damage, AActor* DamagedActor, ...) is the RPC the
// server sends to the shooter's client for every confirmed hit. Unlike OnDisplayHitNotify it is a net
// function, so it always arrives through ProcessEvent on the local controller - that makes it the one
// reliable damage feed on this build. It also gives the exact number, so the bars track real damage.
static void esp_on_damage(uint8_t *params) {
    if (!params || !readable((uint64_t)params, 0x50)) return;
    float dmg = *(volatile float *)params;
    if (!(dmg > 0.0f && dmg < 10000.0f)) return;
    g_hit_ms = now_ms(); g_hit_dmg = dmg; g_hit_crit = 0; g_hit_shield = 0;
    uint64_t victim = frd64((uint64_t)params + 8);
    if (!plausible(victim)) return;
    for (int i = 0; i < g_nplr; i++) {
        Plr *p = &g_plr[i];
        if (p->pawn != victim || p->local) continue;
        hp_apply(p, dmg, 1);
        if (g_dmg_hits++ < 6)
            logf_("esp: damage %.0f on '%s' -> est %.0f hp / %.0f sh", dmg, p->name, p->hp_est, p->sh_est);
        return;
    }
}
static uint64_t g_probe_next_ms = 0;
static uint64_t chams_overlay_mat(int mode) {
    if (mode < 2 || !resolve_engine() || !plausible(g_eng)) return 0;
    uint64_t mat = 0;
    if (mode == 3) {
        if (readable(g_eng + 0x3d8, 8)) mat = frd64(g_eng + 0x3d8); // Engine.WireframeMaterial
        if (!plausible(mat) && readable(g_eng + 0x3f0, 8)) mat = frd64(g_eng + 0x3f0); // DebugMeshMaterial
    } else {
        if (readable(g_eng + 0x428, 8)) mat = frd64(g_eng + 0x428); // Engine.EmissiveMeshMaterial
        if (!plausible(mat) && readable(g_eng + 0x460, 8)) mat = frd64(g_eng + 0x460); // LevelColorationUnlitMaterial
        if (!plausible(mat) && readable(g_eng + 0x3f0, 8)) mat = frd64(g_eng + 0x3f0); // DebugMeshMaterial
    }
    if (!plausible(mat) || !readable(mat + OBJ_CLASS, 8)) return 0;
    if (!is_sub_of(frd64(mat + OBJ_CLASS), 0x11a662a0ULL)) return 0; // MaterialInterface
    return mat;
}
static void chams_apply_comp(uint64_t comp, int mode, uint64_t mat) {
    if (!plausible(comp) || !actor_alive(comp)) return;
    int st_id = g_rgb_chams ? (1 + (int)((now_ms() / 160ULL) % 7ULL)) : (g_stencil_id >= 1 && g_stencil_id <= 7 ? g_stencil_id : 2);
    if (readable(0x11889d78ULL, 8) && fn_matches(0x11889d78ULL, comp))
        call_pe_u8(comp, 0x11889d78ULL, mode > 0 ? 1 : 0);          // PrimitiveComponent::SetRenderCustomDepth
    if (readable(0x11885938ULL, 8) && fn_matches(0x11885938ULL, comp))
        call_pe_i32(comp, 0x11885938ULL, mode > 0 ? st_id : 0);     // PrimitiveComponent::SetCustomDepthStencilValue
    if (readable(0x11870dd0ULL, 8) && fn_matches(0x11870dd0ULL, comp)) {
        uint8_t op[0x18] __attribute__((aligned(16))); memset(op, 0, sizeof op);
        *(uint64_t *)(op + 0x00) = (mode >= 2) ? mat : 0ULL;        // NewOverlayMaterial
        call_pe2(comp, 0x11870dd0ULL, op);                          // MeshComponent::SetOverlayMaterial
    }
}
static void chams_apply_pawn(uint64_t pawn, int mode, uint64_t mat) {
    if (!plausible(pawn) || !actor_alive(pawn)) return;
    uint64_t bcomp = fast_ok(pawn + ACTOR_MESH, 8) ? frd64(pawn + ACTOR_MESH) : 0;
    chams_apply_comp(bcomp, mode, mat);
    for (int pt = 0; pt < SKIN_PARTS; pt++) {
        uint64_t pc = skin_part_comp(pawn, pt);
        if (pc && pc != bcomp) chams_apply_comp(pc, mode, mat);
    }
}
static void chams_clear_all(void) {
    for (int i = 0; i < g_nplr; i++) {
        Plr *p = &g_plr[i];
        if (p->cham_mode && plausible(p->cham_pawn) && actor_alive(p->cham_pawn))
            chams_apply_pawn(p->cham_pawn, 0, 0);
        p->cham_mode = 0; p->cham_pawn = 0;
    }
}
// 25 Hz anatomical 16-bone fetch with pawn anchor recorded so esp_draw translates bones smoothly every frame
static void bones_update(Plr *p, uint64_t t) {
    sub("esp:bones");
    p->bone_next = t + 16;
    if (!actor_alive(p->pawn)) { p->bones_ok = 0; return; }
    uint64_t mesh = frd64(p->pawn + ACTOR_MESH);
    unsigned ok = 0;
    double cur[3] = { p->x, p->y, p->z };
    actor_pos_mem(p->pawn, cur);
    if (!in_world(cur[0], cur[1], cur[2])) { cur[0] = p->x; cur[1] = p->y; cur[2] = p->z; }
    if (plausible(mesh) && fast_ok(mesh + OBJ_CLASS, 8)) {
        if (g_bone_lay < 0 && t >= g_probe_next_ms) {
            g_probe_tries++;
            if (g_probe_tries >= 4) g_probe_next_ms = t + 1500;
            sub("esp:bone_probe");
            probe_bone_layout(p->pawn, mesh, cur);
        }
        if (g_bone_lay >= 0) {
            sub("esp:bone_pe");
            for (int k = 0; k < NBONES; k++) {
                double b[3];
                if (!g_bone_idx[k] || !pe_bone_lay(mesh, (uint32_t)g_bone_idx[k], g_bone_lay, b)) continue;
                double dx = b[0] - cur[0], dy = b[1] - cur[1], dz = b[2] - cur[2];
                if (dx*dx + dy*dy + dz*dz > 350.0*350.0) continue;   // not this pawn's skeleton
                p->bone[k][0] = b[0]; p->bone[k][1] = b[1]; p->bone[k][2] = b[2];
                ok |= 1u << k;
            }
        }
    }
    if (ok & (1u << 3)) {
        p->bone_anchor[0] = p->bone[3][0]; p->bone_anchor[1] = p->bone[3][1]; p->bone_anchor[2] = p->bone[3][2];
    } else {
        p->bone_anchor[0] = cur[0]; p->bone_anchor[1] = cur[1]; p->bone_anchor[2] = cur[2];
    }
    p->bones_ok = ok;
}
static int player_visible(Plr *p);
// positions on every ESP tick (memory reads only), so the boxes follow moving players
static void players_positions(void) {
    static uint64_t last = 0;
    uint64_t t = now_ms();
    if (t - last < 10) return;                                  // v130: 100 Hz, one sample per render frame
    last = t;
    double pmax = (double)g_esp_plr_dist * 100.0;
    if (pmax < 5000.0) pmax = 5000.0;
    double pmax2 = pmax * pmax;
    int pe_budget = 6;
    for (int i = 0; i < g_nplr; i++) {
        Plr *p = &g_plr[i];
        if (!p->seen || t - p->seen > 1500) continue;       // not in the current player list: do not touch it
        uint64_t pw = frd64(p->ps + 0x2e0);
        if (!actor_alive(pw) && t >= p->pe_next && pe_budget > 0) {
            pw = player_pawn_pe(p->ps);
            p->pe_next = t + 300;
            pe_budget--;
        }
        if (!actor_alive(pw)) {                             // pawn gone (death / respawn): drop the box NOW
            p->have = 0; p->alive = 0; p->bones_ok = 0; p->vis_ok = 0; p->d2 = 0.0f;
            p->vx = p->vy = p->vz = 0.0; p->vel_t = 0; p->cham_pawn = 0; p->cham_mode = 0;
            continue;
        }
        if (p->pawn && p->pawn != pw) {                    // new pawn (respawn): drop the old estimate
            p->hp_init = 0; p->hp_est = 100.0f; p->sh_est = 100.0f; p->vis_ok = 0; p->wpn_nm[0] = 0; p->kills_ok = 0;
            p->vx = p->vy = p->vz = 0.0; p->vel_t = 0; p->cham_pawn = 0; p->cham_mode = 0;
        }
        double v[3]; actor_pos(pw, v);
        if (!in_world(v[0], v[1], v[2])) continue;
        if (p->have && p->pawn == pw && p->vel_t && t > p->vel_t) {
            uint64_t dt_ms = t - p->vel_t;
            if (dt_ms >= 8 && dt_ms <= 250) {
                double inv_dt = 1000.0 / (double)dt_ms;
                double nvx = (v[0] - p->x) * inv_dt;
                double nvy = (v[1] - p->y) * inv_dt;
                double nvz = (v[2] - p->z) * inv_dt;
                double spd2 = nvx * nvx + nvy * nvy + nvz * nvz;
                if (spd2 < 3000.0 * 3000.0) {
                    p->vx = p->vx * 0.45 + nvx * 0.55;
                    p->vy = p->vy * 0.45 + nvy * 0.55;
                    p->vz = p->vz * 0.45 + nvz * 0.55;
                } else {
                    p->vx = p->vy = p->vz = 0.0;
                }
            } else if (dt_ms > 250) {
                p->vx = p->vy = p->vz = 0.0;
            }
        } else {
            p->vx = p->vy = p->vz = 0.0;
        }
        p->vel_t = t;
        p->pawn = pw; p->x = v[0]; p->y = v[1]; p->z = v[2]; p->have = 1; p->seen = t;
        p->team = fast_ok(p->ps + 0xfd1, 1) ? *(volatile uint8_t *)(p->ps + 0xfd1) : 255;
        p->dbno = fast_ok(pw + 0x880, 1) ? (uint8_t)((*(volatile uint8_t *)(pw + 0x880) >> 7) & 1) : 0;
        const double *ref = g_esp_me_ok ? g_esp_me : g_cam_loc;
        double ddx = p->x - ref[0], ddy = p->y - ref[1], ddz = p->z - ref[2];
        double far2 = ddx*ddx + ddy*ddy + ddz*ddz;
        p->d2 = (float)(far2 > 1.0 ? far2 : 1.0);
        if (far2 > pmax2) { p->hpk = 0; p->bones_ok = 0; p->alive = 1; continue; }
        if (p->hp_next <= t) {
            p->hp_next = t + 150;
            float hp = 0, hpmax = 0, sh = 0, shmax = 0;
            int got = ps_health(p->ps, &hp, &hpmax, &sh, &shmax);   // replicated: the real value
            if (!got) got = pawn_health(pw, &hp, &hpmax, &sh, &shmax);
            if (!got && !p->local && g_dbg_hp < 9 && g_dbg_hp2 < 3) {
                g_dbg_hp2++;
                uint64_t hs = frd64(pw + PAWN_HEALTHSET);
                logf_("esp: hp unavailable '%s' (ps %.1f/%.1f, pawn hs %lx readable %d)",
                      p->name, f32_at(p->ps + PS_CURHEALTH), f32_at(p->ps + PS_MAXHEALTH),
                      hs, fast_ok(hs + HS_HEALTH, 0xc8));
            }
            if (got && g_dbg_hp < 2) {
                g_dbg_hp++;
                uint64_t hs = frd64(pw + PAWN_HEALTHSET);
                logf_("esp: health set %lx -> %.1f/%.1f shield %.1f/%.1f (raw %.1f/%.1f)",
                      hs, hp, hpmax, sh, shmax, f32_at(hs + HS_HEALTH + ATTR_CUR), f32_at(hs + HS_MAXHEALTH + ATTR_CUR));
            }
            if (!got && g_pfn[PFN_HP] && fn_matches(g_pfn[PFN_HP], pw)) {
                uint8_t hr[0x10] __attribute__((aligned(16))), mr[0x10] __attribute__((aligned(16)));
                int hok = pe_call(pw, g_pfn[PFN_HP], hr, sizeof hr);
                int mok = pe_call(pw, g_pfn[PFN_HPMAX], mr, sizeof mr);
                if (hok && mok) {
                    if (g_hp_layout < 0) {
                        for (int L = 0; L < 4; L++) {
                            float h, m;
                            if (hp_parse(hr, L, &h) && hp_parse(mr, L, &m) && m >= 1.0f && h >= -1.0f && h <= m * 3.0f) { g_hp_layout = L; break; }
                        }
                        if (g_dbg_hp < 3) {
                            g_dbg_hp++;
                            float h0, h4, m0, m4;
                            memcpy(&h0, hr, 4); memcpy(&h4, hr + 4, 4); memcpy(&m0, mr, 4); memcpy(&m4, mr + 4, 4);
                            logf_("esp: health fns hp@0 %.1f hp@4 %.1f max@0 %.1f max@4 %.1f -> layout %d", h0, h4, m0, m4, g_hp_layout);
                        }
                    }
                    if (g_hp_layout >= 0) {
                        hp_parse(hr, g_hp_layout, &hp); hp_parse(mr, g_hp_layout, &hpmax);
                        got = 1;
                        uint8_t sr[0x10] __attribute__((aligned(16))), xr[0x10] __attribute__((aligned(16)));
                        if (pe_call(pw, g_pfn[PFN_SH], sr, sizeof sr) && pe_call(pw, g_pfn[PFN_SHMAX], xr, sizeof xr) &&
                            hp_parse(sr, g_hp_layout, &sh) && hp_parse(xr, g_hp_layout, &shmax) && shmax >= 1.0f) {}
                        else { sh = 0; shmax = 0; }
                    }
                }
            }
            if (!got && g_esp_hp) {
                if (!p->hp_init) { p->hp_est = 100.0f; p->sh_est = 100.0f; p->hp_init = 1; }
                p->hp = p->hp_est; p->hpmax = 100.0f;
                p->sh = p->sh_est; p->shmax = p->sh_est > 0.0f ? 100.0f : 0.0f;
                p->hpk = 1; p->hp_guess = 1;
            } else p->hp_guess = 0;
            if (got) {
                p->hp = hp; p->hpmax = hpmax; p->sh = sh; p->shmax = shmax; p->hpk = 1;
                if (hp > 0.5f) { p->alive = 1; p->hp_live = 1; }
                // Only a pawn that HAS reported a real HP value can be declared dead by a 0 reading. If the
                // title does not replicate enemy health (it reads 0 for everyone), every box would otherwise
                // vanish at once - the pawn check above is the authority in that case.
                else if (p->hp_live) { p->alive = 0; p->have = 0; p->bones_ok = 0; continue; }
            } else {
                p->alive = 1;
                if (p->hp_live && pe_dead(pw) == 1) { p->alive = 0; p->have = 0; p->bones_ok = 0; continue; }
            }
        }
        if (p->wpn_next <= t && !p->local && (g_esp_wpn || g_esp_kills || g_enemy_hud)) {
            p->wpn_next = t + 350;
            if (g_esp_wpn) {
                uint64_t wpn = get_active_weapon(pw);
                p->wpn_nm[0] = 0;
                if (plausible(wpn) && actor_alive(wpn)) {
                    char cnm[96];
                    if (class_name(frd64(wpn + OBJ_CLASS), cnm, sizeof cnm)) {
                        if (strstri(cnm, "Pickaxe")) strcpy(p->wpn_nm, "Pickaxe");
                        else if (strstri(cnm, "BuildingTool")) strcpy(p->wpn_nm, "Builds");
                        else {
                            const char *s = cnm;
                            if (!strncmp(s, "B_", 2)) s += 2;
                            if (!strncmp(s, "Prj_", 4)) s += 4;
                            if (!strncmp(s, "Ranged_", 7)) s += 7;
                            if (!strncmp(s, "Athena_", 7)) s += 7;
                            if (!strncmp(s, "FortWeapon", 10)) s += 10;
                            if (!strncmp(s, "Weap_", 5)) s += 5;
                            int o = 0;
                            while (s[o] && o < (int)sizeof p->wpn_nm - 1) {
                                if (!strncmp(s + o, "_Athena", 7) || !strncmp(s + o, "_C", 2)) break;
                                p->wpn_nm[o] = (s[o] == '_') ? ' ' : s[o];
                                o++;
                            }
                            p->wpn_nm[o] = 0;
                        }
                    }
                }
            }
            if (g_esp_kills && plausible(p->ps)) {
                if (!g_fn_kills && readable(0x129bbc50ULL, 8) && fn_matches(0x129bbc50ULL, p->ps))
                    g_fn_kills = 0x129bbc50ULL;
                if (!g_fn_kills && g_kills_tries < 3) {
                    g_kills_tries++;
                    const char *kn[1] = { "GetKillScore" };
                    find_methods_on(frd64(p->ps + OBJ_CLASS), kn, &g_fn_kills, 1);
                    logf_("esp: GetKillScore %lx", g_fn_kills);
                }
                if (g_fn_kills && fn_matches(g_fn_kills, p->ps)) {
                    uint8_t kp[16] __attribute__((aligned(16))); memset(kp, 0, sizeof kp);
                    call_pe2(p->ps, g_fn_kills, kp);
                    int ks = *(int32_t *)kp;
                    if (ks >= 0 && ks <= 200) { p->kills = ks; p->kills_ok = 1; }
                }
            }
            if (g_enemy_hud && pe_budget > 0 && (!p->vis_ok || t - p->vis_t >= 200)) {
                player_visible(p);
                pe_budget--;
            }
        }
    }
    // Staggered 16-bone updates (max 2 players per 10ms tick) for smooth 60 FPS with tight skeletons
    if (g_esp_skel && (g_fn_bone || g_fn_socket)) {
        double smax = pmax < 16000.0 ? pmax : 16000.0;
        double smax2 = smax * smax;
        int pick[12], np = 0;
        double pscore[12];
        for (int i = 0; i < g_nplr; i++) {
            Plr *p = &g_plr[i];
            if (!p->have || !p->alive || p->local) continue;
            if (g_team_check && same_team(p)) continue;
            if (!(p->d2 > 0.0f) || (double)p->d2 > smax2) continue;
            double sc = (double)p->d2;
            if (g_cam_ok && g_cb_ok) {
                double dot = (p->x - g_cam_loc[0]) * g_cb_f[0] + (p->y - g_cam_loc[1]) * g_cb_f[1] + (p->z - g_cam_loc[2]) * g_cb_f[2];
                sc *= (dot > 0.30) ? 0.15 : 8.0;
            }
            int j = np;
            while (j > 0 && pscore[j-1] > sc) { if (j < 12) { pick[j] = pick[j-1]; pscore[j] = pscore[j-1]; } j--; }
            if (j < 12) { pick[j] = i; pscore[j] = sc; if (np < 12) np++; }
        }
        int bdone = 0;
        for (int k = 0; k < np && bdone < 4; k++) {
            Plr *p = &g_plr[pick[k]];
            if (t >= p->bone_next) { bones_update(p, t); bdone++; }
        }
        if (g_aim_lock_ps && bdone < 3) {                      // the locked target always keeps fresh bones
            for (int i = 0; i < g_nplr; i++) {
                Plr *p = &g_plr[i];
                if (p->ps == g_aim_lock_ps && p->have && p->alive && t >= p->bone_next) bones_update(p, t);
            }
        }
    }
    // Chams sync (updates when mode, stencil, or RGB cycle changes)
    {
        static uint64_t last_rgb = 0;
        static int last_st = -1;
        int st_force = (g_rgb_chams && g_esp_chams && t - last_rgb >= 160) || (g_esp_chams && g_stencil_id != last_st);
        if (st_force) { last_rgb = t; last_st = g_stencil_id; }
        uint64_t mat = g_esp_chams ? chams_overlay_mat(g_esp_chams) : 0;
        int ch_done = 0;
        for (int i = 0; i < g_nplr && ch_done < 4; i++) {
            Plr *p = &g_plr[i];
            if (!p->have || !p->alive || p->local) continue;
            int want = (g_team_check && same_team(p)) ? 0 : g_esp_chams;
            if (p->cham_pawn != p->pawn || p->cham_mode != want || (want && st_force)) {
                if (want || p->cham_mode) {
                    chams_apply_pawn(p->pawn, want, want >= 2 ? mat : 0);
                    ch_done++;
                }
                p->cham_pawn = p->pawn;
                p->cham_mode = want;
            }
        }
    }
}
// FMinimalViewInfo inside FCameraCacheEntry: POV can start at +0x00 or +0x08 (float TimeStamp first),
// so both offsets are tried. Location 0x00/24, Rotation 0x18/24, FOV 0x30/float.
static int try_pov(uint64_t base, int off, double *loc, double *rot, float *fov) {
    if (!readable(base + off, 0x38)) return 0;
    const volatile uint8_t *b = (const volatile uint8_t *)(base + off);
    double lx = *(const volatile double *)(b + 0x00), ly = *(const volatile double *)(b + 0x08), lz = *(const volatile double *)(b + 0x10);
    double rp = *(const volatile double *)(b + 0x18), ry = *(const volatile double *)(b + 0x20), rr = *(const volatile double *)(b + 0x28);
    float f = *(const volatile float *)(b + 0x30);
    if (!in_world(lx, ly, lz)) return 0;
    if (!(f > 15.0f && f < 165.0f)) return 0;
    if (!(rp > -90.5 && rp < 90.5)) return 0;
    if (!(ry > -720.0 && ry < 720.0)) return 0;
    if (g_esp_me_ok) {                                              // the camera is always close to the pawn
        double dx = lx - g_esp_me[0], dy = ly - g_esp_me[1], dz = lz - g_esp_me[2];
        if (dx*dx + dy*dy + dz*dz > 3000.0*3000.0) return 0;
    }
    loc[0] = lx; loc[1] = ly; loc[2] = lz;
    rot[0] = rp; rot[1] = ry; rot[2] = rr;
    *fov = f;
    return 1;
}
static void camera_update(uint64_t pawn) {
    g_cam_ok = 0;
    const char *src = "none";
    uint64_t pcm = 0;
    if (g_pc && readable(g_pc + 0x320, 8)) pcm = frd64(g_pc + 0x320);

    // 1) direct read of APlayerCameraManager.CameraCachePrivate (0x1550) - no call at all
    if (plausible(pcm) && readable(pcm + 0x1550, 0x60)) {
        for (int off = 0; off <= 0x10 && !g_cam_ok; off += 8) {
            double l[3], r[3]; float f = 0;
            if (try_pov(pcm + 0x1550, off, l, r, &f)) {
                g_cam_loc[0] = l[0]; g_cam_loc[1] = l[1]; g_cam_loc[2] = l[2];
                g_cam_rot[0] = r[0]; g_cam_rot[1] = r[1]; g_cam_rot[2] = r[2];
                g_cam_fov = f; g_cam_ok = 1; g_pcm = pcm; g_pov_off = off; src = off ? "camera cache +8" : "camera cache";
            }
        }
    }
    // 2) GetCameraLocation / GetCameraRotation / GetFOVAngle through ProcessEvent (resolved by name)
    if (!g_cam_ok) {
        if ((!g_fn_camloc || !g_fn_camrot) && g_cam_try < 3 && g_pc) {
            g_cam_try++;
            if (!g_fn_camloc) g_fn_camloc = find_object_by_text("GetCameraLocation", "Function");
            if (!g_fn_camrot) g_fn_camrot = find_object_by_text("GetCameraRotation", "Function");
            if (!g_fn_fov) g_fn_fov = find_object_by_text("GetFOVAngle", "Function");
            logf_("esp: camera fns loc %lx rot %lx fov %lx", g_fn_camloc, g_fn_camrot, g_fn_fov);
        }
        double l[3], r[3];
        if (plausible(pcm) && fn_matches(g_fn_camloc, pcm) && fn_matches(g_fn_camrot, pcm) &&
            pe_vec3(pcm, g_fn_camloc, l) && pe_vec3(pcm, g_fn_camrot, r) && in_world(l[0], l[1], l[2])) {
            if (g_fn_fov && fn_matches(g_fn_fov, pcm)) {
                uint8_t p[0x10] __attribute__((aligned(16))); memset(p, 0, sizeof p);
                call_pe2(pcm, g_fn_fov, p);
                float f = *(float *)p;
                if (f > 30.0f && f < 140.0f) g_cam_fov = f;
            }
            g_cam_loc[0] = l[0]; g_cam_loc[1] = l[1]; g_cam_loc[2] = l[2];
            g_cam_rot[0] = r[0]; g_cam_rot[1] = r[1]; g_cam_rot[2] = r[2];
            g_cam_ok = 1; src = "camera fns";
        }
    }
    // 3) last resort: pawn position + pawn rotation
    if (!g_cam_ok && pawn) {
        get_vec(pawn, A_FN_GETLOC, g_cam_loc);
        get_vec(pawn, A_FN_GETROT, g_cam_rot);
        g_cam_ok = in_world(g_cam_loc[0], g_cam_loc[1], g_cam_loc[2]);
        src = "pawn";
    }
    if (!g_cam_logged && g_cam_ok && pawn) {
        g_cam_logged = 1;
        double dx = g_cam_loc[0] - g_esp_me[0], dy = g_cam_loc[1] - g_esp_me[1], dz = g_cam_loc[2] - g_esp_me[2];
        logf_("esp: camera %.0f %.0f %.0f yaw %.0f pitch %.0f fov %.0f (%s, %.0f uu from pawn)",
              g_cam_loc[0], g_cam_loc[1], g_cam_loc[2], g_cam_rot[1], g_cam_rot[0], g_cam_fov, src,
              __builtin_sqrt(dx*dx + dy*dy + dz*dz));
    }
}
// v130: the camera basis (forward/right/up + focal scale) is computed once per frame, not once per point.
// Skeletons used to cost 8 projections x 5 trig calls = 40 transcendentals per player per frame.
static void cam_basis(int w, int h) {
    const double R = 0.017453292519943295;
    double yaw = g_cam_rot[1] * R, pitch = g_cam_rot[0] * R, roll = g_cam_rot[2] * R;
    double cy = __builtin_cos(yaw), sy = __builtin_sin(yaw);
    double cp = __builtin_cos(pitch), sp = __builtin_sin(pitch);
    double cr = __builtin_cos(roll), sr = __builtin_sin(roll);
    g_cb_f[0] = cp * cy;
    g_cb_f[1] = cp * sy;
    g_cb_f[2] = sp;
    g_cb_r[0] = sr * sp * cy - cr * sy;
    g_cb_r[1] = sr * sp * sy + cr * cy;
    g_cb_r[2] = -sr * cp;
    g_cb_u[0] = -(cr * sp * cy + sr * sy);
    g_cb_u[1] = cy * sr - cr * sp * sy;
    g_cb_u[2] = cr * cp;
    double fov = (g_cam_fov > 15.0f && g_cam_fov < 165.0f) ? (double)g_cam_fov : 80.0;
    double t = __builtin_tan(fov * 0.5 * R);
    if (t < 0.1) t = 0.1;
    g_cb_k = (w * 0.5) / t;
    g_cb_w = w; g_cb_h = h; g_cb_ok = 1;
}
static int g_fast_proj_ok = 0, g_sv_ok = 0;
static double g_proj_cx = 0.0, g_proj_cy = 0.0, g_proj_kx = 0.0, g_proj_ky = 0.0;
static double g_sv_mat[16];
static double g_sv_clipx = 1920.0, g_sv_clipy = 1080.0;
static int sv_project(double px, double py, double pz, double *sx, double *sy) {
    if (!g_sv_ok) return 0;
    double x = px * g_sv_mat[0] + py * g_sv_mat[4] + pz * g_sv_mat[8]  + g_sv_mat[12];
    double y = px * g_sv_mat[1] + py * g_sv_mat[5] + pz * g_sv_mat[9]  + g_sv_mat[13];
    double w = px * g_sv_mat[3] + py * g_sv_mat[7] + pz * g_sv_mat[11] + g_sv_mat[15];
    if (!(w > 0.001) || !(x == x && y == y && w == w)) return 0;
    double inv_w = 1.0 / w;
    double hx = g_sv_clipx * 0.5, hy = g_sv_clipy * 0.5;
    *sx = hx + (x * inv_w) * hx;
    *sy = hy - (y * inv_w) * hy;
    return 1;
}
static int esp_project_exact(double px, double py, double pz, int w, int h, double *sx, double *sy) {
    if (w < 64 || h < 64) return 0;
    if (g_sv_ok) return sv_project(px, py, pz, sx, sy);
    if (g_cam_ok && (!g_cb_ok || g_cb_w != w || g_cb_h != h)) cam_basis(w, h);
    double dx = px - g_cam_loc[0], dy = py - g_cam_loc[1], dz = pz - g_cam_loc[2];
    double depth = g_cam_ok ? (dx*g_cb_f[0] + dy*g_cb_f[1] + dz*g_cb_f[2]) : 100.0;
    if (g_esp_cv && g_cfn_project && fn_matches(g_cfn_project, g_esp_cv)) {
        if (g_cam_ok && depth < -50.0) return 0;
        uint8_t p[0x30] __attribute__((aligned(16)));
        memset(p, 0, sizeof p);
        double *v = (double *)p;
        v[0] = px; v[1] = py; v[2] = pz;
        call_pe2(g_esp_cv, g_cfn_project, p);
        double ox = *(double *)(p + 0x18), oy = *(double *)(p + 0x20), oz = *(double *)(p + 0x28);
        if (!(oz > 0.0) || !(ox == ox && oy == oy)) return 0;
        *sx = ox; *sy = oy;
        return 1;
    }
    if (!g_cam_ok || depth < 50.0) return 0;
    *sx = w * 0.5 + (dx*g_cb_r[0] + dy*g_cb_r[1] + dz*g_cb_r[2]) / depth * g_cb_k;
    *sy = h * 0.5 - (dx*g_cb_u[0] + dy*g_cb_u[1] + dz*g_cb_u[2]) / depth * g_cb_k;
    return 1;
}
static int esp_project(double px, double py, double pz, int w, int h, double *sx, double *sy) {
    if (w < 64 || h < 64) return 0;
    if (g_sv_ok) return sv_project(px, py, pz, sx, sy);
    if (g_cam_ok && (!g_cb_ok || g_cb_w != w || g_cb_h != h)) cam_basis(w, h);
    double dx = px - g_cam_loc[0], dy = py - g_cam_loc[1], dz = pz - g_cam_loc[2];
    double depth = g_cam_ok ? (dx*g_cb_f[0] + dy*g_cb_f[1] + dz*g_cb_f[2]) : 100.0;
    if (g_cam_ok && g_cb_ok && g_fast_proj_ok) {
        if (depth < 50.0) return 0;
        *sx = g_proj_cx + (dx*g_cb_r[0] + dy*g_cb_r[1] + dz*g_cb_r[2]) / depth * g_proj_kx;
        *sy = g_proj_cy - (dx*g_cb_u[0] + dy*g_cb_u[1] + dz*g_cb_u[2]) / depth * g_proj_ky;
        return 1;
    }
    return esp_project_exact(px, py, pz, w, h, sx, sy);
}
static int cam_cache_read(void) {                                 // cheap: only memory reads, safe per frame
    if (!g_pc || !readable(g_pc + 0x320, 8)) return 0;
    uint64_t pcm = frd64(g_pc + 0x320);
    if (!plausible(pcm) || !readable(pcm + 0x1550, 0x60)) return 0;
    static const int offs[3] = { 0x10, 0x08, 0x00 };              // CameraCacheEntry::POV is +0x10 on CUSA07022
    for (int i = 0; i < 3; i++) {
        int off = offs[i];
        double l[3], r[3]; float f = 0;
        if (try_pov(pcm + 0x1550, off, l, r, &f)) {
            g_cam_loc[0] = l[0]; g_cam_loc[1] = l[1]; g_cam_loc[2] = l[2];
            g_cam_rot[0] = r[0]; g_cam_rot[1] = r[1]; g_cam_rot[2] = r[2];
            if (g_fov_calib_log == 0) g_cam_fov = f;              // calibrated per-frame from K2_Project once live
            g_cam_ok = 1; g_pcm = pcm; g_pov_off = off;
            return 1;
        }
    }
    return 0;
}
static uint64_t g_chest_scan = 0, g_chest_pos = 0;   // chest ESP: last container walk / position refresh
static void hud_forget(void);
static void hud_unpatch_all(void);
static void world_guard(void);
static void esp_flush(const char *why, uint64_t pawn) {
    if (g_esp_world || g_nplr || g_nps_cache || g_ncann || g_nveh || g_nammo || g_ndrop || g_nloot)
        logf_("esp: %s (world %lx, pawn %lx) - lists flushed", why, g_esp_world, pawn);
    g_nplr = 0; g_nps_cache = 0; g_ncann = 0; g_nveh = 0;
    g_nammo = 0; g_ndrop = 0; g_nloot = 0; g_ndoors = 0; g_marker_fly = 0;
    g_scan_active = 0; g_cann_scan = 0; g_plr_logs = 0;
    g_chest_scan = 0;
    g_ncont = 0; g_nvis = 0;                         // container / aura lists are actors of the OLD world
    g_aura_n = 0; g_aura_scan = 0; g_aura_retry = 0; g_aura_log = 0;
    g_fn_isbot = 0; g_isbot_try = 0;                 // re-resolve in the new match
    g_fn_ps_pawn = 0; g_ps_pawn_try = 0;
    g_fn_camloc = g_fn_camrot = g_fn_fov = 0; g_cam_try = 0;
    // Health/skeleton UFunctions and bone FNames are objects of the class/name pool: they survive a match,
    // and re-resolving them costs a full GObjects walk (~1 s). Keep them; fn_matches re-verifies every call.
    // Only the per-match skeleton parameter layout is probed again.
    g_bone_lay = -1; g_probe_tries = 0; g_probe_next_ms = 0; g_dbg_bone = 0; g_dbg_hp = 0; g_dbg_hp2 = 0; g_dbg_ps = 0;
    chams_clear_all();
    g_aim_logged = 0; g_silent_logged = 0; g_silent_bad = 0; g_suc_seen = 0;
    g_silent_ok = 0; g_silent_applied = 0; g_pov_off = -1; g_pcm = 0; g_pad_r2_until = 0;
    g_gpvp_hits = 0; g_hitnotify_hits = 0; g_aim_write_last = 0; g_hp_bar_logged = 0; g_aim_locks = 0;
    g_dmg_tries = 0; g_dmg_hits = 0; g_los_tries = 0; g_los_log = 0;
    g_lw_active = 0; g_lw_fail = 0; g_lw_log = 0; g_lw_ncont = 0; g_lw_li = g_lw_i = 0;
    g_lvl_off = 0; g_lvl_off_world = 0;
    g_silent_sw = 0; g_silent_returning = 0; g_aim_was = 0; g_aim_lock_ps = 0; g_skel_logged = 0;
    g_silent_prev[0] = g_silent_prev[1] = g_silent_prev[2] = 0.0;
    g_fov_orig = 0; g_fov_done = 0; g_fov_logged = 0; g_fov_applied = 0; g_fov_force = 0; g_fov_mm_saved = 0;
    g_fov_calib_log = 0;
    umg_detach();
    g_silent_lp = 0; g_lwp_wpn = 0;
    g_silent_proj_spd = 0.0; g_silent_proj_grav = 0.0f;
    g_fps_applied_lvl = -1; g_fps_unlock_applied = -1; g_fps_unlock_cvars = 0;
    g_skin_count = 0; g_skin_swapped = 0; g_skin_orig = 0; g_skin_orig_base = 0;
    g_skin_orig_body = 0; g_skin_pawn = 0;
    memset(g_skin_orig_parts, 0, sizeof g_skin_orig_parts);
    g_fn_pc_fov = 0; g_fov_fn_tries = 0; g_gpvp_tries = 0;
    g_fn_cur_wpn = 0; g_wpn_fn_tries = 0; g_wpn_logged = 0;
    g_fn_mesh_vis = 0; g_fn_comp_hide = 0; g_fn_rendered = 0; g_ren_tries = 0; g_hide_tries = 0;
    g_fn_kills = 0; g_kills_tries = 0;
}
// A dead player is put into a spectator pawn; the lobby has no local pawn at all. Both mean "not in a match".
static int pawn_is_spectator(uint64_t pawn) {
    if (!plausible(pawn)) return 0;
    char nm[96];
    uint64_t cls = frd64(pawn + OBJ_CLASS);
    if (!plausible(cls) || !class_name(cls, nm, sizeof nm)) return 0;
    return strstri(nm, "Spectator") || strstri(nm, "Observer");
}
// Restore the engine's own FOV BEFORE any cached camera pointer is dropped. Called on death / lobby return.
static void fov_suspend(void) {
    uint64_t pcm = (g_pc && plausible(g_pc) && fast_ok(g_pc + 0x320, 8)) ? frd64(g_pc + 0x320) : 0;
    if (g_pc && plausible(g_pc) && g_fov_mm_saved && writable(g_pc + 0x2228, 8)) {
        *(volatile float *)(g_pc + 0x2228) = g_fov_min_orig;
        *(volatile float *)(g_pc + 0x222c) = g_fov_max_orig;
    }
    g_fov_mm_saved = 0;
    if (g_fov_applied && g_pc && plausible(g_pc) && plausible(pcm) && actor_alive(pcm) && g_fn_pc_fov && fn_matches(g_fn_pc_fov, g_pc)) {
        call_pe_f32(g_pc, g_fn_pc_fov, 0.0f);
    }
    if (!g_fov_orig || g_fov_done || !g_pc) { g_fov_orig = 0; g_fov_done = 0; g_fov_applied = 0; return; }
    float f = (float)g_fov_orig;
    if (plausible(pcm) && writable(pcm + 0x27c, 4)) {
        float cur = f32_at(pcm + 0x27c);
        if (cur >= 40.0f && cur <= 140.0f) *(volatile float *)(pcm + 0x27c) = f;
    }
    g_fov_orig = 0; g_fov_done = 0; g_fov_applied = 0;
    logf_("fov: restored %d on suspend", (int)f);
}
// Cheap "can features run right now?" probe: valid local pawn, not spectating, and not dead.
// Health is checked in both places the title exposes it: the replicated PlayerState and the local pawn set.
static int local_alive_fast(void) {
    if (!g_pc || !plausible(g_pc)) return 0;
    uint64_t pawn = pawn_fast();
    if (!pawn || !actor_alive(pawn) || pawn_is_spectator(pawn)) return 0;
    uint64_t ps = frd64(g_pc + 0x270);
    if (plausible(ps) && fast_ok(ps + PS_CURHEALTH, 0x10)) {
        float h = f32_at(ps + PS_CURHEALTH), m = f32_at(ps + PS_MAXHEALTH);
        if (m >= 1.0f && m <= 20000.0f && h >= -1.0f && h <= m * 2.0f && h <= 0.0f) return 0;
    }
    uint64_t hs = frd64(pawn + PAWN_HEALTHSET);
    if (plausible(hs) && fast_ok(hs + HS_HEALTH, 0xc8)) {
        float h = f32_at(hs + HS_HEALTH + ATTR_CUR), m = f32_at(hs + HS_MAXHEALTH + ATTR_CUR);
        if (m >= 1.0f && m <= 20000.0f && h >= -1.0f && h <= m * 2.0f && h <= 0.0f) return 0;
    }
    return 1;
}
// Suspend EVERY gameplay feature. The feature toggles are kept so they come back automatically on the next
// life / next match; nothing is drawn, aimed, patched or written while this is in effect.
// Movement, physics, controller, and vehicle multipliers applied safely on the game thread
static void comp_bool2(uint64_t comp, uint64_t fn, uint8_t a, uint8_t b) {
    if (!plausible(comp) || !fn || !fn_matches(fn, comp)) return;
    uint8_t p[16] __attribute__((aligned(16))); memset(p, 0, sizeof p);
    p[0] = a; p[1] = b;
    call_pe2(comp, fn, p);
}
static void apply_pawn_hide(uint64_t pawn, int hide) {
    if (!plausible(pawn)) return;
    uint64_t mesh = fast_ok(pawn + ACTOR_MESH, 8) ? frd64(pawn + ACTOR_MESH) : 0;
    if (plausible(mesh) && (!g_fn_mesh_vis || !g_fn_comp_hide) && g_hide_tries < 4) {
        static uint64_t next_try = 0;
        uint64_t t = now_ms();
        if (t >= next_try) {
            next_try = t + 1000;
            g_hide_tries++;
            const char *mn[2] = { "SetVisibility", "SetHiddenInGame" };
            uint64_t mo[2] = { g_fn_mesh_vis, g_fn_comp_hide };
            find_methods_on(frd64(mesh + OBJ_CLASS), mn, mo, 2);
            g_fn_mesh_vis = mo[0]; g_fn_comp_hide = mo[1];
            logf_("hide: SetVisibility %lx SetHiddenInGame %lx (mesh %lx)", g_fn_mesh_vis, g_fn_comp_hide, mesh);
        }
    }
    if (plausible(mesh)) {
        if (g_fn_mesh_vis) comp_bool2(mesh, g_fn_mesh_vis, hide ? 0 : 1, 1);
        if (g_fn_comp_hide) comp_bool2(mesh, g_fn_comp_hide, hide ? 1 : 0, 1);
    }
    if (g_fn_hide && fn_matches(g_fn_hide, pawn)) call_pe_u8(pawn, g_fn_hide, hide ? 1 : 0);
    else if (readable(0x117b45f8ULL, 8)) call_pe_u8(pawn, 0x117b45f8ULL, hide ? 1 : 0);
}
static void movement_restore_all(uint64_t pawn) {
    if (g_scale_pawn && plausible(g_scale_pawn) && readable(0x117b4898ULL, 8))
        call_pe_vec3(g_scale_pawn, 0x117b4898ULL, 1.0, 1.0, 1.0);
    g_scale_pawn = 0; g_size_applied = 100;
    if (g_hid_pawn && plausible(g_hid_pawn)) apply_pawn_hide(g_hid_pawn, 0);
    g_hid_pawn = 0; g_hid_applied = 0;
    if (g_build_mod && plausible(g_build_pc) && fast_ok(g_build_pc + 0x2888, 0x24)) {
        *(volatile float *)(g_build_pc + 0x2888) = g_tp_int;
        *(volatile float *)(g_build_pc + 0x28a4) = g_tb_int;
    }
    g_build_mod = 0; g_build_pc = 0;
    if (g_turn_mod && plausible(g_turn_pc) && fast_ok(g_turn_pc + 0x4c0, 8)) {
        *(volatile float *)(g_turn_pc + 0x4c0) = g_yaw_saved;
        *(volatile float *)(g_turn_pc + 0x4c4) = g_pitch_saved;
    }
    g_turn_mod = 0; g_turn_pc = 0;
    if (g_fly_applied_pawn && plausible(g_fly_applied_pawn) && actor_alive(g_fly_applied_pawn)) {
        uint64_t cm = frd64(g_fly_applied_pawn + 0x2f0);
        if (plausible(cm)) {
            if (fast_ok(cm + 0x198, 4)) *(volatile float *)(cm + 0x198) = 1.0f;
            if (fast_ok(cm + 0x231, 1)) *(volatile uint8_t *)(cm + 0x231) = 3; // MOVE_Falling
            if (readable(0x1184fc80ULL, 8) && fn_matches(0x1184fc80ULL, cm)) {
                uint8_t fp[4] = { 3, 0, 0, 0 };
                call_pe2(cm, 0x1184fc80ULL, fp);
            }
        }
    }
    g_fly_applied_pawn = 0;
    (void)pawn;
}

static void player_fly_tick(uint64_t pawn) {
    if (g_tauto) return;
    if (!g_player_fly) {
        if (g_fly_applied_pawn) {
            uint64_t op = g_fly_applied_pawn;
            if (plausible(op) && actor_alive(op)) {
                uint64_t cm = frd64(op + 0x2f0);
                if (plausible(cm)) {
                    if (fast_ok(cm + 0x198, 4)) *(volatile float *)(cm + 0x198) = 1.0f;
                    if (fast_ok(cm + 0x231, 1)) *(volatile uint8_t *)(cm + 0x231) = 3;
                    if (readable(0x1184fc80ULL, 8) && fn_matches(0x1184fc80ULL, cm)) {
                        uint8_t fp[4] = { 3, 0, 0, 0 };
                        call_pe2(cm, 0x1184fc80ULL, fp);
                    }
                }
            }
            g_fly_applied_pawn = 0;
            logf_("player_fly: OFF (gravity/falling restored)");
        }
        return;
    }
    if (!plausible(pawn) || !actor_alive(pawn)) return;
    uint64_t cm = frd64(pawn + 0x2f0);
    if (!plausible(cm) || !fast_ok(cm + 0xd0, 24)) return;
    if (g_fly_applied_pawn != pawn) {
        g_fly_applied_pawn = pawn;
        if (readable(0x1184fc80ULL, 8) && fn_matches(0x1184fc80ULL, cm)) {
            uint8_t fp[4] = { 5, 0, 0, 0 }; // MOVE_Flying
            call_pe2(cm, 0x1184fc80ULL, fp);
        }
        logf_("player_fly: ON (pawn %lx cm %lx speed %d)", pawn, cm, g_fly_spd);
    }
    if (fast_ok(cm + 0x198, 4)) *(volatile float *)(cm + 0x198) = 0.0f;       // GravityScale
    if (fast_ok(cm + 0x231, 1)) *(volatile uint8_t *)(cm + 0x231) = 5;        // MOVE_Flying
    if (fast_ok(cm + 0x284, 4)) *(volatile float *)(cm + 0x284) = (float)g_fly_spd; // MaxFlySpeed
    if (fast_ok(cm + 0x2ac, 4)) *(volatile float *)(cm + 0x2ac) = (float)(g_fly_spd * 4);
    double vx = 0.0, vy = 0.0, vz = 0.0;
    if (!g_menu && g_cam_ok) {
        const double R = 0.017453292519943295;
        double yr = g_cam_rot[1] * R, pr = g_cam_rot[0] * R;
        double cp = __builtin_cos(pr);
        double fx = cp * __builtin_cos(yr), fy = cp * __builtin_sin(yr), fz = __builtin_sin(pr);
        double rx = -__builtin_sin(yr), ry = __builtin_cos(yr);
        double sx = (double)g_pad_lx, sy = (double)g_pad_ly;
        if (sx > -0.15 && sx < 0.15) sx = 0.0;
        if (sy > -0.15 && sy < 0.15) sy = 0.0;
        double spd = (double)g_fly_spd;
        vx = (fx * (-sy) + rx * sx) * spd;
        vy = (fy * (-sy) + ry * sx) * spd;
        vz = (fz * (-sy)) * spd;
        if (g_pad_cross) vz += spd;
        if (g_pad_l3)    vz -= spd;
    }
    *(volatile double *)(cm + 0xd0) = vx;
    *(volatile double *)(cm + 0xd8) = vy;
    *(volatile double *)(cm + 0xe0) = vz;
    if (fast_ok(cm + 0x328, 24)) {
        *(volatile double *)(cm + 0x328) = vx * 2.0;
        *(volatile double *)(cm + 0x330) = vy * 2.0;
        *(volatile double *)(cm + 0x338) = vz * 2.0;
    }
}

static void movement_tick(void) {
    uint64_t pawn_now = pawn_fast();
    if (g_player_fly || g_fly_applied_pawn) {
        cam_cache_read();
        player_fly_tick(pawn_now);
    }
    static uint64_t last = 0, last_hide = 0;
    uint64_t t = now_ms();
    if (t - last < 30) return;
    last = t;
    sub("move:pawn");
    uint64_t pawn = pawn_now;
    if (!pawn || !actor_alive(pawn)) {
        g_scale_pawn = 0; g_hid_pawn = 0;
        return;
    }

    // 1. Player scale via AActor::SetActorScale3D
    sub("move:scale");
    if ((g_size_pct != g_size_applied || (g_size_pct != 100 && g_scale_pawn != pawn)) && readable(0x117b4898ULL, 8)) {
        double sc = (double)g_size_pct / 100.0;
        call_pe_vec3(pawn, 0x117b4898ULL, sc, sc, sc);
        g_scale_pawn = (g_size_pct != 100) ? pawn : 0;
        g_size_applied = g_size_pct;
    }

    // 2. Hide local player (Mesh SetVisibility + SetHiddenInGame + SetActorHiddenInGame)
    sub("move:hide");
    if (g_self_hidden != g_hid_applied || (g_self_hidden && (g_hid_pawn != pawn || t - last_hide >= 200))) {
        last_hide = t;
        apply_pawn_hide(pawn, g_self_hidden);
        g_hid_pawn = g_self_hidden ? pawn : 0;
        g_hid_applied = g_self_hidden;
    }

    // 3. Controller mods: Fast Turbo Build + Turn Speed Boost
    sub("move:build");
    if (g_pc && (g_fast_build || g_build_mod) && fast_ok(g_pc + 0x2888, 0x24)) {
        if (g_fast_build) {
            if (!g_build_mod || g_build_pc != g_pc) {
                g_tp_int = *(volatile float *)(g_pc + 0x2888);
                g_tb_int = *(volatile float *)(g_pc + 0x28a4);
                g_build_pc = g_pc; g_build_mod = 1;
            }
            *(volatile uint8_t *)(g_pc + 0x2899) |= 0x01;
            *(volatile float *)(g_pc + 0x2888) = 0.001f;
            *(volatile float *)(g_pc + 0x28a4) = 0.001f;
        } else if (g_build_mod && g_build_pc == g_pc) {
            *(volatile float *)(g_pc + 0x2888) = g_tp_int;
            *(volatile float *)(g_pc + 0x28a4) = g_tb_int;
            g_build_mod = 0; g_build_pc = 0;
        }
    }
    sub("move:turn");
    if (g_pc && (g_turn_pct != 100 || g_turn_mod) && fast_ok(g_pc + 0x4c0, 8)) {
        if (g_turn_pct != 100) {
            if (!g_turn_mod || g_turn_pc != g_pc) {
                g_yaw_saved = *(volatile float *)(g_pc + 0x4c0);
                g_pitch_saved = *(volatile float *)(g_pc + 0x4c4);
                g_turn_pc = g_pc; g_turn_mod = 1;
            }
            float m = (float)g_turn_pct / 100.0f;
            *(volatile float *)(g_pc + 0x4c0) = g_yaw_saved * m;
            *(volatile float *)(g_pc + 0x4c4) = g_pitch_saved * m;
        } else if (g_turn_mod && g_turn_pc == g_pc) {
            *(volatile float *)(g_pc + 0x4c0) = g_yaw_saved;
            *(volatile float *)(g_pc + 0x4c4) = g_pitch_saved;
            g_turn_mod = 0; g_turn_pc = 0;
        }
    }

    // 4. Vehicle Fly & Map Marker Autopilot
    sub("move:vehfly");
    {
        static uint64_t g_vfly_obj = 0, last_vf = 0;
        uint64_t v = get_vehicle(pawn);
        uint64_t dt_ms = (last_vf && t > last_vf && t - last_vf < 200) ? (t - last_vf) : 30;
        last_vf = t;
        if ((g_veh_fly || g_marker_fly) && plausible(v) && actor_alive(v)) {
            g_vfly_obj = v;
            fly_nograv(v, 1);
            fly_noclip(v, 1);
            double cur[3];
            if (actor_pos(v, cur) && in_world(cur[0], cur[1], cur[2])) {
                double dx = 0.0, dy = 0.0, dz = 0.0, dt = (double)dt_ms / 1000.0;
                if (g_marker_fly && g_pc && fast_ok(g_pc + 0x33f8, 8)) {
                    uint64_t mc = frd64(g_pc + 0x33f8);
                    uint64_t wm = plausible(mc) && fast_ok(mc + 0x350, 8) ? frd64(mc + 0x350) : 0;
                    double mp[3] = { 0, 0, 0 };
                    int have_mp = 0;
                    if (plausible(wm) && fast_ok(wm + 0x50, 48)) {
                        double *bp = (double *)(wm + 0x50), *bo = (double *)(wm + 0x68);
                        mp[0] = bp[0] + bo[0]; mp[1] = bp[1] + bo[1]; mp[2] = bp[2] + bo[2] + 350.0;
                        have_mp = in_world(mp[0], mp[1], mp[2]);
                    }
                    if (have_mp) {
                        double vx = mp[0] - cur[0], vy = mp[1] - cur[1], vz = mp[2] - cur[2];
                        double d = __builtin_sqrt(vx*vx + vy*vy + vz*vz);
                        if (d < 250.0) { g_marker_fly = 0; logf_("veh: arrived at map marker"); }
                        else {
                            double step = (double)g_marker_spd * dt;
                            if (step > d) step = d;
                            dx = (vx / d) * step; dy = (vy / d) * step; dz = (vz / d) * step;
                        }
                    } else { g_marker_fly = 0; }
                } else if (g_veh_fly && !g_menu && g_cam_ok) {
                    const double R = 0.017453292519943295;
                    double yr = g_cam_rot[1] * R, pr = g_cam_rot[0] * R, cp = __builtin_cos(pr);
                    double fx = cp * __builtin_cos(yr), fy = cp * __builtin_sin(yr), fz = __builtin_sin(pr);
                    double rx = -__builtin_sin(yr), ry = __builtin_cos(yr);
                    double sx = (double)g_pad_lx, sy = (double)g_pad_ly;
                    if (sx > -0.15 && sx < 0.15) sx = 0.0;
                    if (sy > -0.15 && sy < 0.15) sy = 0.0;
                    double sp = (double)g_fly_spd * dt;
                    dx = (fx * (-sy) + rx * sx) * sp; dy = (fy * (-sy) + ry * sx) * sp; dz = (fz * (-sy)) * sp;
                    if (g_pad_cross) dz += sp;
                    if (g_pad_l3) dz -= sp;
                }
                if (dx != 0.0 || dy != 0.0 || dz != 0.0)
                    teleport_pawn(pawn, cur[0] + dx, cur[1] + dy, cur[2] + dz);
            }
        } else if (g_vfly_obj) {
            if (!g_tauto) tour_stop_gravity(pawn);
            g_vfly_obj = 0;
        }
    }

    // 5. Hold Movement Style (Walk / Fly / Ghost)
    if (g_hold_move && g_move_style > 0) {
        static uint64_t hm_next = 0;
        if (t >= hm_next) {
            hm_next = t + 250;
            uint64_t cm = ensure_cm();
            if (cm) {
                uint64_t fa = (g_move_style == 1) ? 0x11837790ULL : 0x11837b08ULL;
                if (readable(fa, 8)) call_pe(cm, fa);
            }
        }
    }

    // 6. Auto-Open Doors + Auto-Pickup Ground Loot + Instant Revive (~8 Hz)
    {
        static uint64_t act_next = 0;
        if (t >= act_next) {
            act_next = t + 120;
            double me[3];
            int have_me = actor_pos(pawn, me) && in_world(me[0], me[1], me[2]);
            if (g_autodoor && have_me && g_interact) {
                for (int i = 0; i < g_ndoors; i++) {
                    uint64_t d = g_doors[i].obj;
                    if (!plausible(d) || !actor_alive(d)) continue;
                    if (fast_ok(d + 0xcc2, 1) && ((*(volatile uint8_t *)(d + 0xcc2) >> 7) & 1)) continue; // already open
                    double dx = g_doors[i].x - me[0], dy = g_doors[i].y - me[1], dz = g_doors[i].z - me[2];
                    if (dx*dx + dy*dy + dz*dz > 280.0 * 280.0) continue;
                    uint64_t dbc = fast_ok(d + 0xc58, 8) ? frd64(d + 0xc58) : 0;
                    if (plausible(dbc)) {
                        uint8_t ip[64] __attribute__((aligned(16))); memset(ip, 0, sizeof ip);
                        *(uint64_t *)ip = d; *(uint64_t *)(ip + 8) = dbc; ip[16] = 2;
                        call_pe2(g_interact, A_FN_INTERACT, ip);
                    }
                    if (readable(0x12c89728ULL, 8) && fn_matches(0x12c89728ULL, dbc ? dbc : d)) {
                        uint8_t po[16] __attribute__((aligned(16))); memset(po, 0, sizeof po);
                        *(uint64_t *)po = pawn;
                        call_pe2(dbc ? dbc : d, 0x12c89728ULL, po);
                    }
                    break;
                }
            }
            if (g_autopick && have_me && g_interact) {
                double r2 = (double)g_autopick_r * (double)g_autopick_r;
                for (int i = 0; i < g_nloot; i++) {
                    Ent *e = &g_loot[i];
                    if (!plausible(e->obj) || !actor_alive(e->obj)) continue;
                    if (fast_ok(e->obj + 0x284, 1) && ((*(volatile uint8_t *)(e->obj + 0x284) >> 2) & 1)) continue;
                    if ((int)e->rar < g_loot_min_rar) continue;
                    if (e->kind == 1 && !g_loot_wpn) continue;
                    if (e->kind == 2 && !g_loot_heal) continue;
                    double dx = e->x - me[0], dy = e->y - me[1], dz = e->z - me[2];
                    if (dx*dx + dy*dy + dz*dz <= r2) { interact(e->obj); break; }
                }
            }
            if (g_inst_revive) {
                if (fast_ok(pawn + 0x880, 1) && ((*(volatile uint8_t *)(pawn + 0x880) >> 7) & 1)) {
                    uint64_t cm = ensure_cm();
                    if (cm && readable(0x137b1bf8ULL, 8)) call_pe(cm, 0x137b1bf8ULL);
                    if (g_pc && readable(0x137886c0ULL, 8) && fn_matches(0x137886c0ULL, pawn)) {
                        uint8_t rp[16] __attribute__((aligned(16))); memset(rp, 0, sizeof rp);
                        *(uint64_t *)rp = g_pc;
                        call_pe2(pawn, 0x137886c0ULL, rp);
                    }
                }
            }
        }
    }
}

// Weapon & gunplay modifiers applied safely on the game thread
static uint64_t get_active_weapon(uint64_t pawn) {
    if (!g_fn_cur_wpn && readable(0x1373f3f0ULL, 8) && fn_matches(0x1373f3f0ULL, pawn))
        g_fn_cur_wpn = 0x1373f3f0ULL;
    if (!g_cls_ranged && readable(0x13859d08ULL, 8))
        g_cls_ranged = 0x13859d08ULL;
    if (!g_fn_cur_wpn && g_wpn_fn_tries < 4) {
        g_wpn_fn_tries++;
        const char *wn[1] = { "GetCurrentWeapon" };
        find_methods_on(frd64(pawn + OBJ_CLASS), wn, &g_fn_cur_wpn, 1);
        if (!g_cls_ranged) g_cls_ranged = find_object_by_text("FortWeaponRanged", "Class");
        logf_("wpn: GetCurrentWeapon %lx, FortWeaponRanged %lx", g_fn_cur_wpn, g_cls_ranged);
    }
    uint64_t wpn = 0;
    if (g_fn_cur_wpn && fn_matches(g_fn_cur_wpn, pawn)) {
        uint8_t p[16] __attribute__((aligned(16))); memset(p, 0, sizeof p);
        call_pe2(pawn, g_fn_cur_wpn, p);
        wpn = *(uint64_t *)p;
    }
    if (!plausible(wpn) && fast_ok(pawn + 0x9d0, 8)) wpn = frd64(pawn + 0x9d0);
    return wpn;
}
static void weapon_tick(void) {
    static uint64_t last = 0, g_td_wpn = 0, g_td_pawn = 0;
    uint64_t t = now_ms();
    if (t - last < 30) return;
    last = t;
    sub("wpn:pawn");
    uint64_t pawn = pawn_fast();
    if (!pawn || !actor_alive(pawn)) { g_cur_wpn = 0; g_td_wpn = 0; g_td_pawn = 0; return; }

    // ADS while jumping / not on ground (FortPlayerPawnAthena +0x5931 bit 0x01)
    if ((g_ads_air || g_ads_air_applied) && fast_ok(pawn + 0x5931, 1)) {
        if (g_ads_air) { *(volatile uint8_t *)(pawn + 0x5931) |= 0x01; g_ads_air_applied = 1; }
        else           { *(volatile uint8_t *)(pawn + 0x5931) &= (uint8_t)~0x01; g_ads_air_applied = 0; }
    }

    // No Overheat on Mounted Turret
    if (g_no_overheat) {
        uint64_t veh = get_vehicle(pawn);
        if (plausible(veh) && actor_alive(veh) && readable(0x13116e20ULL, 8) && fn_matches(0x13116e20ULL, veh)) {
            uint8_t oh[4] = { 0, 0, 0, 0 };
            call_pe2(veh, 0x13116e20ULL, oh); // FortMountedTurret::SetOverheating(false)
        }
    }

    if (!g_autofire && !g_af_applied && !g_ads_air && !g_no_recoil && !g_no_spread &&
        !g_pk_mod && !g_autopk && g_wpn_rate == 100 && !g_td_wpn) return;

    sub("wpn:cls");
    uint64_t wpn = get_active_weapon(pawn);
    if (!plausible(wpn) || !actor_alive(wpn)) { g_cur_wpn = 0; return; }
    if (g_td_wpn && g_td_wpn != wpn && plausible(g_td_wpn) && fast_ok(g_td_wpn + 0x68, 4)) {
        *(volatile float *)(g_td_wpn + 0x68) = 1.0f;
        g_td_wpn = 0;
    }
    g_cur_wpn = wpn;
    uint64_t wpn_cls = frd64(wpn + OBJ_CLASS);
    uint64_t rcls = g_cls_ranged ? g_cls_ranged : 0x13859d08ULL;
    int is_ranged = plausible(wpn_cls) && readable(rcls, 8) && is_sub_of(wpn_cls, rcls);
    int is_pickaxe = plausible(wpn_cls) && readable(0x129f9ce0ULL, 8) && is_sub_of(wpn_cls, 0x129f9ce0ULL);

    // Pickaxe swing speed & Weapon fire/reload rate via CustomTimeDilation (+0x68)
    {
        float want_td = 1.0f;
        if (is_pickaxe && g_pk_mod) want_td = (float)g_pk_mult / 10.0f;
        else if (!is_pickaxe && g_wpn_rate != 100) want_td = (float)g_wpn_rate / 100.0f;
        if (want_td > 1.01f && fast_ok(wpn + 0x68, 4)) {
            *(volatile float *)(wpn + 0x68) = want_td;
            g_td_wpn = wpn;
            if (is_pickaxe && fast_ok(pawn + 0x68, 4)) { *(volatile float *)(pawn + 0x68) = want_td; g_td_pawn = pawn; }
        } else {
            if (g_td_wpn == wpn && fast_ok(wpn + 0x68, 4)) { *(volatile float *)(wpn + 0x68) = 1.0f; g_td_wpn = 0; }
            if (g_td_pawn == pawn && fast_ok(pawn + 0x68, 4)) { *(volatile float *)(pawn + 0x68) = 1.0f; g_td_pawn = 0; }
        }
    }
    // Auto Pickaxe (Silent): swing automatically when holding pickaxe near an enemy or chest
    if (g_autopk && is_pickaxe && !g_menu) {
        double me[3];
        if (actor_pos(pawn, me) && in_world(me[0], me[1], me[2])) {
            int hit = 0;
            for (int i = 0; i < g_nplr && !hit; i++) {
                Plr *p2 = &g_plr[i];
                if (!p2->have || !p2->alive || p2->local) continue;
                if (g_team_check && same_team(p2)) continue;
                double dx = p2->x - me[0], dy = p2->y - me[1], dz = p2->z - me[2];
                if (dx*dx + dy*dy + dz*dz <= 270.0 * 270.0) hit = 1;
            }
            for (int i = 0; i < g_ncont && !hit; i++) {
                if (g_cont[i].open || was_visited(g_cont[i].obj)) continue;
                double dx = g_cont[i].x - me[0], dy = g_cont[i].y - me[1], dz = g_cont[i].z - me[2];
                if (dx*dx + dy*dy + dz*dz <= 270.0 * 270.0) hit = 1;
            }
            if (hit) pad_inject(ORBIS_PAD_BUTTON_R2, 65);
        }
    }
    if (!g_wpn_logged) {
        g_wpn_logged = 1;
        uint64_t m9d0 = fast_ok(pawn + 0x9d0, 8) ? frd64(pawn + 0x9d0) : 0;
        logf_("wpn: active %lx (mem9d0 %lx) cls %lx ranged %d pickaxe %d", wpn, m9d0, wpn_cls, is_ranged, is_pickaxe);
    }

    // 1. Auto-Fire triggerbot flags (FortWeapon +0xa68 / +0xa69)
    sub("wpn:af");
    if ((g_autofire || g_af_applied) && fast_ok(wpn + 0xa68, 2)) {
        if (g_autofire) {
            *(volatile uint8_t *)(wpn + 0xa68) |= 0x01;
            *(volatile uint8_t *)(wpn + 0xa69) |= 0x01;
            g_af_applied = 1;
        } else {
            *(volatile uint8_t *)(wpn + 0xa68) &= (uint8_t)~0x01;
            *(volatile uint8_t *)(wpn + 0xa69) &= (uint8_t)~0x01;
            g_af_applied = 0;
        }
    }

    // 2. Always Allow Targeting (+0x118c bit 0x10)
    if (g_ads_air && fast_ok(wpn + 0x118c, 1))
        *(volatile uint8_t *)(wpn + 0x118c) |= 0x10;

    // Remaining offsets belong exclusively to FortWeaponRanged (never write into pickaxes/buildtools!)
    if (!is_ranged) return;

    // 3. No Recoil (FortWeaponRanged +0x2930, +0x2a44, +0x2a45, +0x293c)
    sub("wpn:recoil");
    if (g_no_recoil && fast_ok(wpn + 0x2930, 1) && fast_ok(wpn + 0x2a44, 2)) {
        *(volatile uint8_t *)(wpn + 0x2930) &= (uint8_t)~0x80;  // bUseAthenaRecoil = 0
        *(volatile uint8_t *)(wpn + 0x2a44) |= 0x01;            // bExcludeRecoilFromWeaponOffset = 1
        *(volatile uint8_t *)(wpn + 0x2a45) &= (uint8_t)~0x01;  // bEnableRecoilDelay = 0
        if (fast_ok(wpn + 0x293c, 4)) *(volatile int32_t *)(wpn + 0x293c) = 0;
    }

    // 4. No Spread override (+0x21b5, +0x2944)
    sub("wpn:spread");
    if (g_no_spread && fast_ok(wpn + 0x21b5, 1)) {
        *(volatile uint8_t *)(wpn + 0x21b5) |= 0xc0;
        if (fast_ok(wpn + 0x2944, 4)) *(volatile int32_t *)(wpn + 0x2944) = 0;
    }
}

static void suspend_all(const char *why) {
    if (!g_ingame && !g_hud_hooked && !g_umg_w && !g_nplr && !g_nps_cache && !g_ncann && !g_nveh && !g_nammo && !g_ndrop && !g_nloot) return;
    if (g_ingame) logf_("match: %s - all features suspended", why);
    g_ingame = 0;
    g_hold_on = 0; g_silent_ok = 0; g_silent_sw = 0; g_silent_returning = 0;
    g_aim_was = 0; g_aim_lock_ps = 0; g_pad_r2_until = 0;
    g_cur_wpn = 0; g_af_applied = 0; g_ads_air_applied = 0; g_hit_ms = 0;
    movement_restore_all(pawn_fast());
    fov_suspend();                                   // must run while the camera manager is still valid
    cannon_ghost_restore();
    uint64_t pawn = pawn_fast();
    if (g_grav_zeroed || g_nograv_n || g_noclip_n || g_tauto) tour_stop_gravity(pawn);
    g_tauto = 0; g_tphase = 0; g_hover_ok = 0; g_tmode = 0; g_tp_tries = 0;
    esp_flush(why, pawn);
    hud_forget();
    hud_unpatch_all();
    umg_detach();
    g_umg_try_ms = now_ms();
    pad_inject_cancel();
}
// Runs on every ProcessEvent but only does real work every 20 ms. The moment the local player dies or the
// world is torn down, all features go dormant before the next native frame can touch stale pointers.
static void life_gate(void) {
    static uint64_t next = 0;
    uint64_t t = now_ms();
    if (t < next) return;
    next = t + 20;
    if (!g_ingame) return;                           // arming is done by world_guard / match_guard
    if (local_alive_fast()) return;
    suspend_all("local player dead or left");
}
// called every tick while in a match: the moment the pawn is gone (death, disconnect, map travel) the
// complete feature set is suspended BEFORE the game gets a chance to free PlayerStates/pawns
static void match_quick(void) {
    static uint64_t next = 0;
    if (!g_ingame) return;
    uint64_t t = now_ms();
    if (t < next) return;                                  // this runs on every ProcessEvent: 100 ms is plenty
    next = t + 100;
    ph(PH_MATCH);
    if (local_alive_fast()) return;
    suspend_all("out of match");
}
// re-arm once a live, non-spectator pawn exists again (throttled to 250 ms by world_guard)
static void match_guard(uint64_t world, uint64_t pawn) {
    if (g_ingame) return;                                  // match_quick owns the "leave" decision
    if (!world || !pawn || !actor_alive(pawn) || pawn_is_spectator(pawn)) return;
    if (!local_alive_fast()) return;                       // dead / spectating: stay suspended
    g_ingame = 1;
    logf_("match: player in game - features armed");
}
// Joining another match destroys the world and every actor in it. Cached PlayerState/cannon/vehicle pointers
// belong to the OLD match, so they are dropped BEFORE anything calls ProcessEvent on them - this is the crash
// on map travel. A running tour is stopped for the same reason.
static void world_guard(void) {
    static uint64_t last = 0;
    uint64_t t = now_ms();
    if (t - last < 50) return;
    last = t;
    uint64_t prev_pc = g_pc;
    resolve_pc();
    uint64_t world = 0;
    if (plausible(g_pc) && actor_alive(g_pc)) {
        uint64_t lvl = frd64(g_pc + OBJ_OUTER);
        if (plausible(lvl)) world = frd64(lvl + 0xc8);
    }
    if (!plausible(world)) world = 0;                      // transient reads during travel are not a world
    uint64_t pawn = get_pawn();
    if (world != g_esp_world || g_pc != prev_pc) {
        if (g_esp_world && world != g_esp_world) logf_("world: changed %lx -> %lx (new match)", g_esp_world, world);
        g_esp_world = world;
        suspend_all(world ? (g_pc != prev_pc ? "pc changed" : "world changed") : "world gone");
    }
    match_guard(world, pawn);
}
// ---- v84: aimbot + silent aim -----------------------------------------------------------------------------
// The camera POV (g_cam_loc / g_cam_rot) is re-read from the camera manager every aim tick; targets are the
// players the ESP already tracks. FRotator in this build is three doubles (the camera reader proves it), so
// ControlRotation is written as doubles and the RPC rotation as the engine's 16-bit compressed axes.
//
//   AIMBOT   : while L2 (aim/ADS) is held the local controller's ControlRotation is driven onto the target,
//              so the camera locks and the shot follows it. No extra keybind.
//   SILENT   : the shot does not follow the screen. APlayerController::ServerUpdateCamera(CamLoc,
//              int32 CamPitchAndYaw) is the RPC that tells the server where the client is looking; its
//              packed pitch/yaw is rewritten on the way out, and the trace-time rotation is swapped in only
//              for the duration of a ProcessEvent call. The local camera is never moved, so the view stays
//              exactly where the player is aiming while the bullets still land on the target bone.
// aim point of one player: a cached skeleton bone when there is one, otherwise the usual body heights
static int silent_enabled(void) { return g_silent || (g_aim && g_aim_mode == 1); }
static int aim_normal_enabled(void) { return g_aim && g_aim_mode == 0; }
static void aim_pt(const Plr *p, int part, double *o) {
    int k = (part == 0) ? 0 : (part == 1 ? 2 : 3);   // head / spine_03 / pelvis
    if (k >= 0 && k < NBONES && (p->bones_ok & (1u << k))) {
        o[0] = p->bone[k][0] + (p->x - p->bone_anchor[0]);
        o[1] = p->bone[k][1] + (p->y - p->bone_anchor[1]);
        o[2] = p->bone[k][2] + (p->z - p->bone_anchor[2]) + (double)g_aim_bone_off;
        return;
    }
    o[0] = p->x; o[1] = p->y;
    o[2] = p->z + (part == 0 ? 68.0 : (part == 1 ? 26.0 : -6.0)) + (double)g_aim_bone_off;
}
static void cam_forward(double *f) {
    double pr = (double)g_cam_rot[0] * 0.0174532925199433, yr = (double)g_cam_rot[1] * 0.0174532925199433;
    double cp = __builtin_cos(pr), sp = __builtin_sin(pr);
    f[0] = cp * __builtin_cos(yr); f[1] = cp * __builtin_sin(yr); f[2] = sp;
}
// nearest bone for the "NEAREST" part; falls back to the chest when nothing is cached
static int aim_nearest_bone(const Plr *p, const double *f, double *o) {
    double best = -2.0;
    double ox = p->x - p->bone_anchor[0], oy = p->y - p->bone_anchor[1], oz = p->z - p->bone_anchor[2];
    for (int k = 0; k < NBONES; k++) {
        if (!(p->bones_ok & (1u << k))) continue;
        double bx = p->bone[k][0] + ox, by = p->bone[k][1] + oy, bz = p->bone[k][2] + oz;
        double dx = bx - g_cam_loc[0], dy = by - g_cam_loc[1], dz = bz - g_cam_loc[2];
        double len = __builtin_sqrt(dx*dx + dy*dy + dz*dz);
        if (len < 40.0) continue;
        double dot = (dx*f[0] + dy*f[1] + dz*f[2]) / len;
        if (dot > best) { best = dot; o[0] = bx; o[1] = by; o[2] = bz; }
    }
    return best > -2.0;
}
// exact bone for the picked player (only called once per aim tick)
static int aim_bone_of(const Plr *p, int part, double *o) {
    int k = (part == 0) ? 0 : (part == 1 ? 2 : 3);
    if (g_bone_lay < 0 || k < 0 || k >= NBONES || !g_bone_idx[k]) return 0;
    uint64_t mesh = frd64(p->pawn + ACTOR_MESH);
    if (!plausible(mesh)) return 0;
    return pe_bone_lay(mesh, (uint32_t)g_bone_idx[k], g_bone_lay, o);
}
// pick the player whose aim point is closest to the crosshair, but only inside fov_deg
// v126: aimbot visibility. The local controller's own LineOfSightTo trace decides whether an enemy can
// actually be seen; blocked players are ignored instead of being aimed at through walls. The result is
// cached for 200 ms per player. If the UFunction cannot be resolved (unknown build) the aimbot keeps
// working as before instead of refusing every target.
static int aim_key_held(void) {
    uint32_t b = g_pad_buttons;
    switch (g_aim_key) {
    default:
    case 0: return g_pad_l2 != 0;
    case 1: return g_pad_r2 != 0;
    case 2: return (b & ORBIS_PAD_BUTTON_L1) != 0;
    case 3: return (b & ORBIS_PAD_BUTTON_R1) != 0;
    case 4: return (b & ORBIS_PAD_BUTTON_L3) != 0;
    case 5: return (b & ORBIS_PAD_BUTTON_R3) != 0;
    case 6: return 1; // ALWAYS
    }
}
static int player_visible(Plr *p) {
    if (!p || !p->have || !p->alive || p->local) return 0;
    uint64_t t = now_ms();
    if (p->vis_ok && t - p->vis_t < 100) return p->vis;

    // Off-screen targets are never rendered by the GPU, so only trust WasRecentlyRendered when inside the view cone.
    int in_view = 0;
    if (g_cam_ok && g_cb_ok) {
        double dx = p->x - g_cam_loc[0], dy = p->y - g_cam_loc[1], dz = p->z - g_cam_loc[2];
        double len = __builtin_sqrt(dx*dx + dy*dy + dz*dz);
        if (len > 1.0 && (dx*g_cb_f[0] + dy*g_cb_f[1] + dz*g_cb_f[2]) / len > 0.35) in_view = 1;
    }

    // 1. Hardware occlusion visibility: USceneComponent::WasRecentlyRendered (only valid while on-screen)
    uint64_t mesh = plausible(p->pawn) && fast_ok(p->pawn + ACTOR_MESH, 8) ? frd64(p->pawn + ACTOR_MESH) : 0;
    if (plausible(mesh) && !g_fn_rendered && g_ren_tries < 4) {
        g_ren_tries++;
        const char *rn[1] = { "WasRecentlyRendered" };
        find_methods_on(frd64(mesh + OBJ_CLASS), rn, &g_fn_rendered, 1);
        logf_("aim: WasRecentlyRendered %lx", g_fn_rendered);
    }
    if (in_view && plausible(mesh) && g_fn_rendered && fn_matches(g_fn_rendered, mesh)) {
        uint8_t rp[16] __attribute__((aligned(16))); memset(rp, 0, sizeof rp);
        float tol = 0.08f;
        memcpy(rp, &tol, 4);
        ((pe_t)g_stub)((void *)mesh, (void *)g_fn_rendered, rp);
        if (rp[4]) {
            p->vis_t = t; p->vis_ok = 1; p->vis = 1;
            return 1;
        }
    }

    // 2. Line-of-sight trace works in all 360 degrees (even when not looking at them)
    if (!g_fn_los) return 1;
    if (!plausible(g_pc) || !fast_ok(g_pc + CTRL_ROT, 0x18)) return 1;
    if (!fn_matches(g_fn_los, g_pc)) { g_fn_los = 0; return 1; }
    uint8_t b[0x28] __attribute__((aligned(16)));
    memset(b, 0, sizeof b);
    *(uint64_t *)b = p->pawn;
    if (g_cam_ok) memcpy(b + 8, g_cam_loc, 24);
    ((pe_t)g_stub)((void *)g_pc, (void *)g_fn_los, b);
    p->vis_t = t; p->vis_ok = 1;
    p->vis = b[0x21] ? 1 : 0;
    if (g_los_log < 8) {
        g_los_log++;
        logf_("aim: LOS '%s' = %s", p->name[0] ? p->name : "player", p->vis ? "visible" : "blocked");
    }
    return p->vis;
}
// v125: the aim point of the player we are already locked onto. NEAREST re-picks the closest bone of that
// SAME player (never another player), so tracking a running target stays smooth.
static void aim_locked_pt(Plr *lp, int part, double *tp) {
    if (part == 3) {
        double f[3]; cam_forward(f);
        if (!aim_nearest_bone(lp, f, tp)) aim_pt(lp, 1, tp);
        else tp[2] += (double)g_aim_bone_off;
        return;
    }
    aim_pt(lp, part, tp);
    if (!g_esp_skel) { double b[3]; if (aim_bone_of(lp, part, b)) { tp[0]=b[0]; tp[1]=b[1]; tp[2]=b[2] + (double)g_aim_bone_off; } }
}
static int aim_pick(int part, int fov_deg, double *out, Plr **who) {
    if (!g_ingame || !g_cam_ok || !g_pc) return 0;
    double f[3]; cam_forward(f);
    double lim = (fov_deg >= 180) ? -1.1 : __builtin_cos((double)fov_deg * 0.0174532925199433);
    double best = (fov_deg >= 180) ? -2.0 : lim, best_d2 = 1e30, bp[3] = { 0, 0, 0 };
    Plr *bp_plr = 0;
    for (int i = 0; i < g_nplr; i++) {
        Plr *p = &g_plr[i];
        if (!p->have || !p->alive || p->local) continue;
        if (g_team_check && same_team(p)) continue;
        if (g_aim_skip_bot && p->bot_known && p->bot) continue;
        if (g_aim_skip_dbno && p->dbno) continue;
        double mx = p->x - g_esp_me[0], my = p->y - g_esp_me[1], mz = p->z - g_esp_me[2];
        if (g_esp_me_ok && (mx*mx + my*my + mz*mz) > 50000.0 * 50000.0) continue;
        double cand[9][3]; int nc = 0;
        if (part == 3) {
            double nb[3];
            if (aim_nearest_bone(p, f, nb)) { cand[nc][0] = nb[0]; cand[nc][1] = nb[1]; cand[nc][2] = nb[2] + (double)g_aim_bone_off; nc++; }
        }
        if (!nc) { aim_pt(p, part == 3 ? 1 : part, cand[0]); nc = 1; }
        for (int c = 0; c < nc; c++) {
            double dx = cand[c][0] - g_cam_loc[0], dy = cand[c][1] - g_cam_loc[1], dz = cand[c][2] - g_cam_loc[2];
            double len2 = dx*dx + dy*dy + dz*dz;
            double len = __builtin_sqrt(len2);
            if (len < 5.0 || len > 50000.0) continue;
            double dot = (dx*f[0] + dy*f[1] + dz*f[2]) / len;
            if (dot < lim) continue;
            if (g_aim_prio == 1) { if (len2 >= best_d2) continue; }
            else { if (dot <= best) continue; }
            if (g_aim_vis && !player_visible(p)) continue;    // optional visibility filter
            best = dot; best_d2 = len2; bp[0] = cand[c][0]; bp[1] = cand[c][1]; bp[2] = cand[c][2]; bp_plr = p;
        }
    }
    if (!bp_plr) return 0;
    // the cached bones are only refreshed while the skeleton ESP runs; when it is off, ask the mesh once
    if (part != 3 && !g_esp_skel) {
        double b[3];
        if (aim_bone_of(bp_plr, part, b)) {
            b[2] += (double)g_aim_bone_off;
            double dx = b[0]-g_cam_loc[0], dy = b[1]-g_cam_loc[1], dz = b[2]-g_cam_loc[2];
            double len = __builtin_sqrt(dx*dx + dy*dy + dz*dz);
            if (len > 5.0 && ((dx*f[0] + dy*f[1] + dz*f[2]) / len) >= lim) { bp[0]=b[0]; bp[1]=b[1]; bp[2]=b[2]; }
        }
    }
    out[0] = bp[0]; out[1] = bp[1]; out[2] = bp[2];
    if (who) *who = bp_plr;
    return 1;
}
static int aim_rot(const double *tp, double *pitch, double *yaw) {
    double dx = tp[0] - g_cam_loc[0], dy = tp[1] - g_cam_loc[1], dz = tp[2] - g_cam_loc[2];
    double hl = __builtin_sqrt(dx*dx + dy*dy);
    if (hl < 0.5 && __builtin_fabs(dz) < 0.5) return 0;
    *yaw = __builtin_atan2(dy, dx) * 57.29577951308232;
    *pitch = __builtin_atan2(dz, hl) * 57.29577951308232;
    return 1;
}
static void aim_probe_layout(void) {            // skeleton layout is shared with the ESP probe
    uint64_t t = now_ms();
    if (g_bone_lay >= 0 || t < g_probe_next_ms) return;
    if (!g_esp_me_ok) return;
    uint64_t pawn = pawn_fast();
    if (!plausible(pawn)) return;
    uint64_t mesh = frd64(pawn + ACTOR_MESH);
    if (!plausible(mesh)) return;
    g_probe_tries++;
    if (g_probe_tries >= 4) g_probe_next_ms = t + 1500;
    double pos[3] = { g_esp_me[0], g_esp_me[1], g_esp_me[2] };
    probe_bone_layout(pawn, mesh, pos);
}
// smooth approach: move a fraction of the remaining angle per tick (0 = snap)
// move current rotation toward (pitch,yaw) by at most max_step degrees (shortest way round)
static void rot_step(double *cr, double pitch, double yaw, double max_step) {
    double dp = pitch - cr[0], dy = yaw - cr[1];
    while (dy > 180.0) dy -= 360.0; while (dy < -180.0) dy += 360.0;
    double len = __builtin_sqrt(dp * dp + dy * dy);
    if (len < 0.0001 || (max_step > 0 && len <= max_step)) {
        cr[0] = pitch; cr[1] = yaw;
    } else if (max_step > 0) {
        double k = max_step / len;
        cr[0] += dp * k; cr[1] += dy * k;
    }
    if (cr[1] > 180.0) cr[1] -= 360.0; if (cr[1] < -180.0) cr[1] += 360.0;
    if (cr[0] > 89.0) cr[0] = 89.0; if (cr[0] < -89.0) cr[0] = -89.0;
    cr[2] = 0.0;
}
static double aim_dt(void) {
    uint64_t now = now_ms();
    double dt = (double)(now - g_aim_write_last) / 1000.0;
    g_aim_write_last = now;
    if (dt < 0.001) dt = 0.001; if (dt > 0.05) dt = 0.05;
    return dt;
}
// The rendered camera AND the shot trace both read the camera manager's cached POV. ControlRotation alone
// only reaches them after the camera's interpolation, which is exactly the "aimbot is delayed" behaviour.
// Writing the cached POV makes the aim take effect on the very next trace, and lets silent aim hit the bone.
static void cam_pov_set(double pitch, double yaw) {
    if (!g_pcm || g_pov_off < 0) return;
    uint64_t base = g_pcm + 0x1550 + (uint64_t)g_pov_off;
    if (fast_ok(base + 0x18, 0x18)) {
        double *r = (double *)(base + 0x18);
        r[0] = pitch; r[1] = yaw; r[2] = 0.0;
    }
}
static void aim_write(double pitch, double yaw) {
    double *cr = (double *)(g_pc + CTRL_ROT);
    if (g_aim_smooth <= 0) {
        cr[0] = pitch; cr[1] = yaw; cr[2] = 0.0;
    } else {
        double dt = aim_dt();
        double dy = yaw - cr[1];
        while (dy > 180.0) dy -= 360.0; while (dy < -180.0) dy += 360.0;
        double err = __builtin_sqrt((pitch - cr[0]) * (pitch - cr[0]) + dy * dy);
        double step = (err > 40.0) ? 1.0e9                       // big correction: snap, no visible delay
                                   : (160.0 + 110.0 * (double)g_aim_smooth) * dt;
        rot_step(cr, pitch, yaw, step);
    }
    g_hold_rot[0] = cr[0]; g_hold_rot[1] = cr[1]; g_hold_on = 1;
    cam_pov_set(cr[0], cr[1]);
}
// Called on every ProcessEvent (not just every 10 ms): the shot trace runs natively between our ticks, so
// the aim rotation has to be the last thing written to the controller/camera as often as possible.
static void aim_fast_hold(void) {
    if (!g_hold_on || !g_pc) return;
    if (!(aim_normal_enabled() && aim_key_held())) { g_hold_on = 0; return; }
    double *cr = (double *)(g_pc + CTRL_ROT);
    cr[0] = g_hold_rot[0]; cr[1] = g_hold_rot[1]; cr[2] = 0.0;
}
// silent aim: the target rotation is applied only for the duration of a game-thread ProcessEvent call,
// so the shot/ability trace sees it while the rendered camera (native tick) never does.
// It is refreshed by aim_tick and only used while R2 (fire) is held.
static void aim_silent_enter(double *scr, double *spov, int *hc, int *hp) {
    *hc = *hp = 0;
    if (!silent_enabled() || !g_silent_ok || g_menu || !g_ingame || !g_pc) return;
    if (!silent_trigger_ok()) return;
    if (!fast_ok(g_pc + CTRL_ROT, 0x18)) return;
    double *cr = (double *)(g_pc + CTRL_ROT);
    scr[0] = cr[0]; scr[1] = cr[1]; scr[2] = cr[2];
    cr[0] = g_silent_rot[0]; cr[1] = g_silent_rot[1]; cr[2] = 0.0;
    *hc = 1;
    if (!g_silent_applied) {
        g_silent_applied = 1;
        logf_("silent: rotation applied inside ProcessEvent (pitch %.1f yaw %.1f, fov %d)",
              g_silent_rot[0], g_silent_rot[1], g_silent_fov);
    }
    if (g_pcm && g_pov_off >= 0) {
        uint64_t ra = g_pcm + 0x1550 + (uint64_t)g_pov_off + 0x18;
        if (fast_ok(ra, 0x18)) {
            double *pr = (double *)ra;
            spov[0] = pr[0]; spov[1] = pr[1]; spov[2] = pr[2];
            pr[0] = g_silent_rot[0]; pr[1] = g_silent_rot[1]; pr[2] = 0.0;
            *hp = 1;
        }
    }
}
// hook the function the shot/trace path asks for its view. Rendering reads the camera manager, so the
// camera stays put. This is the documented UE silent-aim method (GetPlayerViewPoint).
static void viewpt_hook(void *self, double *loc, double *rot) {
    if (!g_viewpt_orig) return;
    g_viewpt_orig(self, loc, rot);
    g_viewpt_calls++;
    if (g_viewpt_calls == 1) logf_("silent: GetPlayerViewPoint detour active (self %lx pc %lx)", (uint64_t)self, g_pc);
    if (!silent_enabled() || !g_silent_ok || g_menu || !g_ingame) return;
    if (!silent_trigger_ok()) return;
    if (g_pc && (uint64_t)self != g_pc) return;
    if (!rot || !fast_ok((uint64_t)rot, 0x18)) return;
    rot[0] = g_silent_rot[0]; rot[1] = g_silent_rot[1];
    if (g_viewpt_hits++ == 0)
        logf_("silent: view point redirected (pitch %.1f yaw %.1f, part %s)", rot[0], rot[1], AIM_PART_NAME[g_silent_part]);
}
// native AFortPlayerController::GetPlayerViewPoint detour: the shot/ability trace reads its rotation from
// here. Only the returned rotation is replaced, and only while R2 is held with a target inside the silent
// FOV. Nothing on the camera side (ControlRotation, CameraCachePrivate, view targets) is touched, so the
// rendered view never moves.
// Sanity gate for the detoured virtual: the two out-parameters must look like a real view - a finite world
// location and a rotation inside rotator range. If the vtable slot is ever something else on another build,
// this check refuses to write, so the detour can only cost a missed shot, never corrupted engine state.
static int view_sane(const double *loc, const double *rot) {
    if (!loc || !rot || (const void *)loc == (const void *)rot) return 0;
    for (int i = 0; i < 3; i++) {
        double v = loc[i]; if (!(v == v)) return 0;
        if (v < -2000000.0 || v > 2000000.0) return 0;
    }
    for (int i = 0; i < 3; i++) { double v = rot[i]; if (!(v == v)) return 0; }
    if (rot[0] < -95.0 || rot[0] > 95.0) return 0;                 // pitch
    if (rot[1] < -400.0 || rot[1] > 400.0) return 0;                // yaw
    if (rot[2] < -400.0 || rot[2] > 400.0) return 0;                // roll
    return 1;
}
static int is_firing_now(void) {
    uint64_t t = now_ms();
    return g_pad_r2 || t < g_pad_r2_until || ((g_pad_inj_btn & ORBIS_PAD_BUTTON_R2) && t < g_pad_inj_until);
}
static int silent_trigger_ok(void) {
    if (g_silent_mode == 1) return 1;
    if (g_aim && g_aim_mode == 1 && aim_key_held()) return 1;
    return is_firing_now();
}
static void silent_live_pt(double *pt) {
    if (g_silent_lp && g_silent_lp->have && g_silent_lp->alive &&
        plausible(g_silent_lp->pawn) && actor_alive(g_silent_lp->pawn)) {
        double rp[3];
        if (actor_pos_mem(g_silent_lp->pawn, rp) && in_world(rp[0], rp[1], rp[2])) {
            g_silent_lp->x = rp[0]; g_silent_lp->y = rp[1]; g_silent_lp->z = rp[2];
        }
        double live_b[3];
        if (g_silent_part != 3 && aim_bone_of(g_silent_lp, g_silent_part, live_b) && in_world(live_b[0], live_b[1], live_b[2])) {
            pt[0] = live_b[0]; pt[1] = live_b[1]; pt[2] = live_b[2];
        } else {
            aim_locked_pt(g_silent_lp, g_silent_part, pt);
        }
        if (in_world(pt[0], pt[1], pt[2])) {
            g_silent_pt[0] = pt[0]; g_silent_pt[1] = pt[1]; g_silent_pt[2] = pt[2];
            return;
        }
    }
    pt[0] = g_silent_pt[0]; pt[1] = g_silent_pt[1]; pt[2] = g_silent_pt[2];
}
static void silent_ballistics_lead(const double *origin, double *pt, float speed, float grav) {
    if (!g_silent_lp || speed < 2000.0f || speed > 500000.0f) return;
    double dx = pt[0] - origin[0], dy = pt[1] - origin[1], dz = pt[2] - origin[2];
    double dist = __builtin_sqrt(dx*dx + dy*dy + dz*dz);
    double tf = dist / (double)speed;
    if (tf > 1.5) tf = 1.5;
    pt[0] += g_silent_lp->vx * tf;
    pt[1] += g_silent_lp->vy * tf;
    pt[2] += g_silent_lp->vz * tf;
    if (grav > 0.001f && grav < 5.0f) {
        pt[2] += 0.5 * 980.0 * (double)grav * tf * tf;
    }
}
static int silent_muzzle_origin(double *origin) {
    uint64_t mpw = pawn_fast();
    if (plausible(mpw)) {
        uint64_t wpn = get_active_weapon(mpw);
        if (plausible(wpn) && actor_alive(wpn) && readable(0x13828460ULL, 8) && fn_matches(0x13828460ULL, wpn)) {
            uint8_t mp[0x28] __attribute__((aligned(16))); memset(mp, 0, sizeof mp);
            call_pe2(wpn, 0x13828460ULL, mp);            // FortWeapon::GetMuzzleLocation(PatternIndex@0 -> ReturnValue@8)
            const double *v = (const double *)(mp + 8);
            if (in_world(v[0], v[1], v[2])) {
                origin[0] = v[0]; origin[1] = v[1]; origin[2] = v[2];
                return 1;
            }
        }
        double p[3];
        if (actor_pos_mem(mpw, p) && in_world(p[0], p[1], p[2])) {
            origin[0] = p[0]; origin[1] = p[1]; origin[2] = p[2] + 55.0;
            return 1;
        }
    }
    return 0;
}
static uint64_t g_nonshot_rets[64];
static int g_n_nonshot_rets = 0;
static int gvp_ret_is_nonshot(uint64_t ret) {
    if (ret < 0x3280000ULL) return 1; // Core Engine camera/pawn callers (UpdateViewTargetInternal 0x27b8624, GetViewRotation 0x28db9e2)
    for (int i = 0; i < g_n_nonshot_rets; i++) if (g_nonshot_rets[i] == ret) return 1;
    return 0;
}
static void gvp_nat_hook(void *self, double *loc, double *rot) {
    uint64_t ret = (uint64_t)__builtin_return_address(0);
    if (!g_gvp_nat_orig) return;
    g_gvp_nat_orig(self, loc, rot);
    g_gvp_nat_calls++;
    if (g_gvp_nat_calls == 1)
        logf_("silent: native GetPlayerViewPoint hooked (fn %lx, self %lx, pc %lx)", g_gvp_nat_fn, (uint64_t)self, g_pc);
    if (!silent_enabled() || g_menu || !g_ingame || !g_pc) return;
    if ((uint64_t)self != g_pc) return;
    if (ret < 0x400000ULL || ret >= 0x8000000000ULL) return;
    // Any caller executing while trigger/fire is NOT held is a passive camera/HUD/minimap reader - never spoof it!
    if (!is_firing_now() && ret >= 0x3280000ULL && g_n_nonshot_rets < 64) {
        int seen = 0;
        for (int i = 0; i < g_n_nonshot_rets; i++) if (g_nonshot_rets[i] == ret) { seen = 1; break; }
        if (!seen) g_nonshot_rets[g_n_nonshot_rets++] = ret;
    }
    if (!g_silent_ok || !silent_trigger_ok()) return;
    if (gvp_ret_is_nonshot(ret)) return;
    if (!fast_ok((uint64_t)loc, 0x18)) return;
    if (!writable((uint64_t)rot, 0x18)) {
        if (g_view_ro++ < 3) logf_("silent: view point rotation is read-only - not spoofed");
        return;
    }
    if (!g_view_ok) {
        if (!view_sane(loc, rot)) {
            if (g_view_bad++ < 3) logf_("silent: view point signature mismatch - slot not spoofed");
            return;
        }
        g_view_ok = 1;
        logf_("silent: view point verified (loc %.0f %.0f %.0f, rot %.1f %.1f %.1f, part %s)",
              loc[0], loc[1], loc[2], rot[0], rot[1], rot[2], AIM_PART_NAME[g_silent_part]);
    }
    double pt[3]; silent_live_pt(pt);
    if (g_silent_proj_spd > 2000.0)
        silent_ballistics_lead(loc, pt, (float)g_silent_proj_spd, g_silent_proj_grav);
    double dx = pt[0] - loc[0], dy = pt[1] - loc[1], dz = pt[2] - loc[2];
    double hl = __builtin_sqrt(dx * dx + dy * dy);
    if (hl > 1.0 || __builtin_fabs(dz) > 1.0) {
        rot[1] = __builtin_atan2(dy, dx) * 57.29577951308232;
        rot[0] = __builtin_atan2(dz, hl) * 57.29577951308232;
        rot[2] = 0.0;
    } else {
        rot[0] = g_silent_rot[0]; rot[1] = g_silent_rot[1]; rot[2] = 0.0;
    }
    if (g_gpvp_hits++ < 10)
        logf_("silent: shot rotation redirected natively (ret %lx, pitch %.1f yaw %.1f, part %s)",
              ret, rot[0], rot[1], AIM_PART_NAME[g_silent_part]);
}
// Redirect one vtable slot with a single aligned 8-byte store. Readers see either the old or the new
// pointer, never a half-written one, and not one byte of game code is modified - no trampoline is needed
// because the original function is still there and is simply called through the saved pointer. v99 patched
// the function prologue while the game and the render thread were executing it, which can crash the title.
static int vtable_set(uint64_t slot, uint64_t value, uint64_t *out_old) {
    if (!readable(slot, 8)) return 0;
    uint64_t page = slot & ~0xfffULL;
    void *st = 0, *en = 0; int prot = 0;
    if (sceKernelQueryMemoryProtection((void *)page, &st, &en, &prot) != 0) return 0;
    uint64_t prev = *(volatile uint64_t *)slot;
    if (out_old) *out_old = prev;
    if (prev == value) return 1;
    if (sceKernelMprotect((void *)page, 0x1000, 0x7) != 0) return 0;
    *(volatile uint64_t *)slot = value;                    // one aligned store: atomic on x86-64
    sceKernelMprotect((void *)page, 0x1000, prot);
    return 1;
}
// the controller class changes between lobby and match, so the slot is re-checked on every in-game tick
static void install_gvp_native(void) {
    if (cfg_nogvp || !g_ingame || !plausible(g_pc)) return;
    uint64_t vt = frd64(g_pc);
    if (!plausible(vt)) return;
    uint64_t slot = vt + 0x7e8;
    if (!fast_ok(slot, 8)) return;
    uint64_t cur = frd64(slot);
    if (cur == (uint64_t)&gvp_nat_hook) return;             // this class is already redirected
    if (!plausible(cur) || !readable(cur, 16)) return;
    if (g_gvp_nat_orig && cur != (uint64_t)g_gvp_nat_orig) { // a second implementation: leave it alone
        static uint64_t seen = 0;
        if (seen != cur) { seen = cur; logf_("silent: view point impl %lx differs from %lx - left alone", cur, (uint64_t)g_gvp_nat_orig); }
        return;
    }
    if (!g_gvp_nat_orig) { g_gvp_nat_orig = (gvp_nat_t)cur; g_view_ok = 0; g_view_bad = 0; g_view_ro = 0; }
    g_gvp_nat_fn = cur;
    if (!vtable_set(slot, (uint64_t)&gvp_nat_hook, 0)) {
        logf_("silent: vtable 7e8 swap failed (vt %lx)", vt);
        return;
    }
    logf_("silent: GetPlayerViewPoint vtable 7e8 %lx swapped in (no code patch)", cur);
}
// camera FOV changer: APlayerController::FOV(float) + DefaultFOV + FortPlayerController::FOVMinimum/Maximum
// (never poisons CameraCachePrivate directly so ESP projection always matches the GPU-rendered frame!)
static void fov_tick(void) {
    static uint64_t last = 0;
    uint64_t t = now_ms();
    if (!g_fov_force && t - last < 10) return;
    g_fov_force = 0;
    last = t;
    if (!g_ingame || !g_pc) return;
    if (!local_alive_fast()) return;
    if (!g_fn_pc_fov && readable(0x11ab3250ULL, 8) && fn_matches(0x11ab3250ULL, g_pc))
        g_fn_pc_fov = 0x11ab3250ULL;
    if (!g_fn_pc_fov && g_fov_fn_tries < 3) {
        g_fov_fn_tries++;
        const char *fnm[1] = { "FOV" };
        find_methods_on(frd64(g_pc + OBJ_CLASS), fnm, &g_fn_pc_fov, 1);
        logf_("fov: PlayerController::FOV %lx", g_fn_pc_fov);
    }
    uint64_t pcm = fast_ok(g_pc + 0x320, 8) ? frd64(g_pc + 0x320) : 0;
    if (!g_fov_chg) {
        if (g_fov_mm_saved && writable(g_pc + 0x2228, 8)) {
            *(volatile float *)(g_pc + 0x2228) = g_fov_min_orig;
            *(volatile float *)(g_pc + 0x222c) = g_fov_max_orig;
            g_fov_mm_saved = 0;
        }
        if (g_fov_applied && plausible(pcm) && actor_alive(pcm) && g_fn_pc_fov && fn_matches(g_fn_pc_fov, g_pc)) {
            call_pe_f32(g_pc, g_fn_pc_fov, 0.0f);
        }
        g_fov_applied = 0;
        if (plausible(pcm) && g_fov_orig && !g_fov_done && writable(pcm + 0x27c, 4)) {
            float cur = f32_at(pcm + 0x27c);
            if (cur >= 40.0f && cur <= 140.0f) *(volatile float *)(pcm + 0x27c) = (float)g_fov_orig;
            g_fov_done = 1;
        }
        return;
    }
    float f = (float)g_fov_chg;
    if (!g_fov_mm_saved && fast_ok(g_pc + 0x2228, 8)) {
        float mn = f32_at(g_pc + 0x2228), mx = f32_at(g_pc + 0x222c);
        if (mn >= 0.0f && mn <= 160.0f && mx >= 10.0f && mx <= 180.0f) {
            g_fov_min_orig = mn; g_fov_max_orig = mx; g_fov_mm_saved = 1;
        }
    }
    if (g_fov_mm_saved && writable(g_pc + 0x2228, 8)) {
        *(volatile float *)(g_pc + 0x2228) = g_pad_l2 ? g_fov_min_orig : f;
        *(volatile float *)(g_pc + 0x222c) = g_pad_l2 ? g_fov_max_orig : f;
    }
    if (g_pov_off < 0) cam_cache_read();
    if (!g_pad_l2 && g_fov_applied != g_fov_chg) {
        if (plausible(pcm) && actor_alive(pcm) && g_fn_pc_fov && fn_matches(g_fn_pc_fov, g_pc))
            call_pe_f32(g_pc, g_fn_pc_fov, f);
        g_fov_applied = g_fov_chg;
    }
    if (!plausible(pcm)) return;
    if (!g_fov_orig && fast_ok(pcm + 0x27c, 4)) {
        float cur = f32_at(pcm + 0x27c);
        if (cur >= 40.0f && cur <= 130.0f) g_fov_orig = (int)(cur + 0.5f);
        g_fov_done = 0;
    }
    int n = 0;
    if (writable(pcm + 0x27c, 4)) {
        float cur = f32_at(pcm + 0x27c);
        if (cur >= 40.0f && cur <= 140.0f) { *(volatile float *)(pcm + 0x27c) = f; n++; }
    }
    // ViewTarget.POV (+0x300 + 0x10) feeds UpdateCamera cleanly when hipfiring; yield during ADS (L2)
    // so weapon targeting zoom blends without stutter while K2_Project keeps ESP pixel-locked.
    if (!g_pad_l2 && writable(pcm + 0x310 + 0x30, 8)) {
        float cur = f32_at(pcm + 0x310 + 0x30);
        if (cur >= 30.0f && cur <= 150.0f) {
            *(volatile float *)(pcm + 0x310 + 0x30) = f; n++;
            float cd = f32_at(pcm + 0x310 + 0x34);
            if (cd >= 30.0f && cd <= 150.0f) { *(volatile float *)(pcm + 0x310 + 0x34) = f; n++; }
        }
    }
    if (!g_fov_logged) {
        g_fov_logged = 1;
        logf_("fov: pc_fov=%lx pcm=%lx locked min/max=%.0f wrote %d fields (cache fov %.0f)",
              g_fn_pc_fov, pcm, f, n, g_cam_fov);
    }
}
static void aim_silent_leave(const double *scr, const double *spov, int hc, int hp) {
    if (hc && fast_ok(g_pc + CTRL_ROT, 0x18)) {
        double *cr = (double *)(g_pc + CTRL_ROT);
        cr[0] = scr[0]; cr[1] = scr[1]; cr[2] = scr[2];
    }
    if (hp) {
        uint64_t ra = g_pcm + 0x1550 + (uint64_t)g_pov_off + 0x18;
        if (fast_ok(ra, 0x18)) { double *pr = (double *)ra; pr[0] = spov[0]; pr[1] = spov[1]; pr[2] = spov[2]; }
    }
}
static void aim_projectile_tp_pe(uint64_t obj) {
    if (!silent_enabled() || !g_bullet_tp || !g_silent_ok || !g_ingame) return;
    if (!plausible(obj) || !g_silent_lp || !plausible(g_silent_lp->pawn) || !actor_alive(g_silent_lp->pawn)) return;
    if (!fast_ok(obj + OBJ_CLASS, 8)) return;
    uint64_t cls = frd64(obj + OBJ_CLASS);
    if (!plausible(cls)) return;
    static uint64_t s_pcls_k[64];
    static uint8_t  s_pcls_v[64];
    uint32_t slot = (uint32_t)((cls ^ (cls >> 8)) & 63u);
    if (s_pcls_k[slot] != cls) {
        find_super_off();
        s_pcls_v[slot] = (readable(g_cls_proj, 8) && is_sub_of(cls, g_cls_proj)) ? 1 : 0;
        s_pcls_k[slot] = cls;
    }
    if (!s_pcls_v[slot]) return;
    if (!readable(g_fn_setloc, 8) || !fn_matches(g_fn_setloc, obj)) return;
    uint64_t mpw = pawn_fast();
    uint64_t own = fast_ok(obj + 0x158, 8) ? frd64(obj + 0x158) : 0;
    uint64_t inst = fast_ok(obj + 0x198, 8) ? frd64(obj + 0x198) : 0;
    int mine = ((mpw && inst == mpw) || (own && (own == mpw || own == g_pc)));
    if (!mine && own && plausible(own) && fast_ok(own + 0x158, 8) && mpw && frd64(own + 0x158) == mpw) mine = 1;
    if (!mine) return;
    static uint64_t s_btp_obj = 0, s_btp_ms = 0;
    uint64_t now = now_ms();
    if (obj == s_btp_obj && (now - s_btp_ms) < 8) return;
    s_btp_obj = obj; s_btp_ms = now;
    double tp[3];
    silent_live_pt(tp);
    if (!in_world(tp[0], tp[1], tp[2])) return;
    uint8_t prm[0x140] __attribute__((aligned(16)));
    memset(prm, 0, sizeof prm);
    double *loc = (double *)prm;
    loc[0] = tp[0]; loc[1] = tp[1]; loc[2] = tp[2];
    prm[0x118] = 1;
    call_pe2(obj, g_fn_setloc, prm);
    if (g_btp_hits++ < 8)
        logf_("silent: bullet TP -> %.0f %.0f %.0f (proj %lx)", tp[0], tp[1], tp[2], obj);
}

// aimbot + silent aim tick: drive ControlRotation on L2, and precompute silent shot rotation without touching the camera
static void aim_tick(void) {
    static uint64_t last = 0;
    uint64_t t = now_ms();
    int refresh = (t - last >= 10);
    if (refresh) last = t;
    if (!combat_any() || !g_ingame || g_menu || !g_pc) { g_hold_on = 0; g_silent_ok = 0; return; }
    if (!local_alive_fast()) { g_hold_on = 0; g_silent_ok = 0; return; }
    if (!refresh) { if (aim_normal_enabled() && fast_ok(g_pc + CTRL_ROT, 0x18)) aim_fast_hold(); return; }
    cam_cache_read();
    aim_probe_layout();
    if (!g_fn_gpvp && readable(A_GETPLAYERVIEWPOINT, 8) && fn_matches(A_GETPLAYERVIEWPOINT, g_pc))
        g_fn_gpvp = A_GETPLAYERVIEWPOINT;
    if (!g_fn_gpvp && g_gpvp_tries < 3) {
        g_gpvp_tries++;
        const char *nm[1] = { "GetPlayerViewPoint" };
        find_methods_on(frd64(g_pc + OBJ_CLASS), nm, &g_fn_gpvp, 1);
    }
    if (!g_fn_dmg && g_dmg_tries < 3) {                       // retry on the game thread, once the objects exist
        g_dmg_tries++;
        const char *dn[1] = { "ClientAddDamageNumber" };
        find_methods_on(frd64(g_pc + OBJ_CLASS), dn, &g_fn_dmg, 1);
        logf_("esp: damage-number RPC %lx (%s)", g_fn_dmg, g_fn_dmg ? "resolved" : "retrying");
    }
    if (!g_fn_los && g_los_tries < 3) {                       // visibility for aimbot / silent aim
        g_los_tries++;
        const char *ln[1] = { "LineOfSightTo" };
        find_methods_on(frd64(g_pc + OBJ_CLASS), ln, &g_fn_los, 1);
        logf_("aim: LineOfSightTo %lx (%s)", g_fn_los, g_fn_los ? "visible-only aim on" : "retrying");
    }

    if (silent_enabled()) {
        int use_part = g_silent ? g_silent_part : g_aim_part;
        int use_fov  = g_silent ? g_silent_fov  : g_aim_fov;
        install_gvp_native();
        aim_resolve_fire();
        if (!g_fn_suc && g_suc_tries < 3) {
            g_suc_tries++;
            const char *sn[1] = { "ServerUpdateCamera" };
            find_methods_on(frd64(g_pc + OBJ_CLASS), sn, &g_fn_suc, 1);
            if (!g_fn_suc && readable(0x11ab97f0ULL, 8)) g_fn_suc = 0x11ab97f0ULL;
            logf_("silent: ServerUpdateCamera %lx", g_fn_suc);
        }
        double sp[3], pitch, yaw; Plr *sw_who = 0;
        if (aim_pick(use_part, use_fov, sp, &sw_who) && aim_rot(sp, &pitch, &yaw)) {
            g_silent_lp = sw_who;
            g_silent_pt[0] = sp[0]; g_silent_pt[1] = sp[1]; g_silent_pt[2] = sp[2];
            g_silent_rot[0] = pitch; g_silent_rot[1] = yaw;
            g_silent_ok = 1;
        } else {
            g_silent_lp = 0;
            g_silent_ok = 0;
        }
        uint64_t mpw = pawn_fast();
        uint64_t wpn = plausible(mpw) ? get_active_weapon(mpw) : 0;
        static uint64_t s_last_sil_wpn = 0;
        if (wpn != s_last_sil_wpn) {
            s_last_sil_wpn = wpn;
            g_silent_proj_spd = 0.0;
            g_silent_proj_grav = 0.0f;
            if (plausible(wpn) && actor_alive(wpn) &&
                readable(0x1382f7c0ULL, 8) && fn_matches(0x1382f7c0ULL, wpn)) {
                uint8_t ip[8] __attribute__((aligned(16))); memset(ip, 0, sizeof ip);
                call_pe2(wpn, 0x1382f7c0ULL, ip);       // FortWeapon::IsProjectileWeapon
                if (ip[0] && readable(0x13829618ULL, 8) && fn_matches(0x13829618ULL, wpn)) {
                    uint8_t sp_p[0x10] __attribute__((aligned(16))); memset(sp_p, 0, sizeof sp_p);
                    *(float *)(sp_p + 0x00) = 1.0f;
                    call_pe2(wpn, 0x13829618ULL, sp_p); // FortWeapon::GetProjectileSpeed
                    float spd = *(float *)(sp_p + 0x04);
                    if (spd > 2000.0f && spd < 500000.0f) g_silent_proj_spd = (double)spd;
                }
            }
        }
        if (plausible(wpn) && actor_alive(wpn) && readable(0x13859d08ULL, 8) &&
            is_sub_of(frd64(wpn + OBJ_CLASS), 0x13859d08ULL)) {
            if (g_silent_ok && silent_trigger_ok() && g_silent_lp && plausible(g_silent_lp->pawn) &&
                actor_alive(g_silent_lp->pawn)) {
                if (readable(0x13852228ULL, 8) && fn_matches(0x13852228ULL, wpn)) {
                    uint8_t tp[0x10] __attribute__((aligned(16))); memset(tp, 0, sizeof tp);
                    *(uint64_t *)tp = g_silent_lp->pawn;
                    call_pe2(wpn, 0x13852228ULL, tp);   // FortWeaponRanged::SetLWPDirectionAdjustmentTarget
                    g_lwp_wpn = wpn;
                }
                if (readable(0x13851f88ULL, 8) && fn_matches(0x13851f88ULL, wpn)) {
                    uint8_t hp[0x10] __attribute__((aligned(16))); memset(hp, 0, sizeof hp);
                    *(uint64_t *)hp = g_silent_lp->pawn;
                    call_pe2(wpn, 0x13851f88ULL, hp);   // FortWeaponRanged::SetHomingTarget
                }
            } else if (g_lwp_wpn == wpn) {
                if (readable(0x13848d08ULL, 8) && fn_matches(0x13848d08ULL, wpn))
                    call_pe(wpn, 0x13848d08ULL);        // ClearLWPDirectionAdjustmentTarget
                if (readable(0x13848c28ULL, 8) && fn_matches(0x13848c28ULL, wpn))
                    call_pe(wpn, 0x13848c28ULL);        // ClearHomingTarget
                g_lwp_wpn = 0;
            }
        }
    } else {
        if (plausible(g_lwp_wpn) && actor_alive(g_lwp_wpn)) {
            if (readable(0x13848d08ULL, 8) && fn_matches(0x13848d08ULL, g_lwp_wpn))
                call_pe(g_lwp_wpn, 0x13848d08ULL);
            if (readable(0x13848c28ULL, 8) && fn_matches(0x13848c28ULL, g_lwp_wpn))
                call_pe(g_lwp_wpn, 0x13848c28ULL);
        }
        g_lwp_wpn = 0;
        g_silent_lp = 0;
        g_silent_ok = 0;
    }

    g_hold_on = 0;
    if (aim_normal_enabled() && aim_key_held() && fast_ok(g_pc + CTRL_ROT, 0x18)) {
        // Sticky target with bias: keep current target unless a different target is noticeably tighter
        double tp[3]; Plr *lp = 0; double locked_dot = -2.0;
        double f[3]; cam_forward(f);
        if (g_aim_was && g_aim_lock_ps) {
            for (int i = 0; i < g_nplr; i++) {
                Plr *q = &g_plr[i];
                if (q->ps != g_aim_lock_ps || !q->have || !q->alive || q->local) continue;
                if (g_team_check && same_team(q)) continue;
                if (g_aim_skip_bot && q->bot_known && q->bot) continue;
                if (g_aim_skip_dbno && q->dbno) continue;
                double c[3];
                aim_locked_pt(q, g_aim_part, c);
                double dx = c[0] - g_cam_loc[0], dy = c[1] - g_cam_loc[1], dz = c[2] - g_cam_loc[2];
                double len = __builtin_sqrt(dx*dx + dy*dy + dz*dz);
                double lim = __builtin_cos((double)(g_aim_fov * 2) * 0.0174532925199433);
                double dot = len > 60.0 ? (dx*f[0] + dy*f[1] + dz*f[2]) / len : -2.0;
                if (len > 60.0 && len < 50000.0 && dot >= lim && (!g_aim_vis || player_visible(q))) { lp = q; locked_dot = dot; }
                break;
            }
        }
        double pick[3]; Plr *who = 0;
        int has_best = aim_pick(g_aim_part, g_aim_fov, pick, &who);
        if (!lp) {
            if (!has_best) { g_aim_was = 0; g_aim_lock_ps = 0; }
            else lp = who;
        } else if (has_best && who && who != lp) {
            double dx = pick[0] - g_cam_loc[0], dy = pick[1] - g_cam_loc[1], dz = pick[2] - g_cam_loc[2];
            double len = __builtin_sqrt(dx*dx + dy*dy + dz*dz);
            double bdot = len > 60.0 ? (dx*f[0] + dy*f[1] + dz*f[2]) / len : -2.0;
            // Switch only if new target's angle from crosshair is >30% tighter than locked target
            if (bdot > 0.0 && locked_dot > -1.0 && (1.0 - bdot) * 1.4 < (1.0 - locked_dot)) lp = who;
        }
        if (lp) {
            if (lp->ps != g_aim_lock_ps) {
                g_aim_lock_ps = lp->ps;
                if (g_aim_locks++ < 8)
                    logf_("aim: locked on '%s' (part %s)", lp->name[0] ? lp->name : "player", AIM_PART_NAME[g_aim_part]);
            }
            g_aim_was = 1;
            aim_locked_pt(lp, g_aim_part, tp);
            double pitch, yaw;
            if (aim_rot(tp, &pitch, &yaw)) {
                aim_write(pitch, yaw);
                if (!g_aim_logged) {
                    g_aim_logged = 1;
                    double dx = tp[0]-g_cam_loc[0], dy = tp[1]-g_cam_loc[1], dz = tp[2]-g_cam_loc[2];
                    logf_("aim: locked on %s (part %s, fov %d, pitch %.1f yaw %.1f, %.0f m)",
                          lp->name[0] ? lp->name : "player", AIM_PART_NAME[g_aim_part], g_aim_fov, pitch, yaw,
                          __builtin_sqrt(dx*dx+dy*dy+dz*dz) / 100.0);
                }
            }
        }
    } else {
        g_aim_was = 0; g_aim_lock_ps = 0; g_aim_lock_until = 0;
    }

    // Triggerbot: fires R2 via controller input when a visible enemy is inside tight 1.8 deg reticle cone
    if (g_triggerbot && (g_trig_mode == 1 || aim_key_held())) {
        double tp2[3]; Plr *tw = 0;
        if (aim_pick(g_aim_part, 2, tp2, &tw) && tw && player_visible(tw)) {
            pad_inject(ORBIS_PAD_BUTTON_R2, 65);
        }
    }

    // Spinbot: smooth continuous yaw spin when idle (pauses automatically for aiming or firing)
    if (g_spinbot && !g_hold_on && !aim_key_held() && !g_pad_r2 && !(silent_enabled() && silent_trigger_ok()) && fast_ok(g_pc + CTRL_ROT, 0x18)) {
        static double spin_yaw = 0.0;
        static uint64_t spin_last = 0;
        uint64_t st = now_ms();
        double dt = (spin_last && st > spin_last && st - spin_last < 200) ? (double)(st - spin_last) / 1000.0 : 0.016;
        spin_last = st;
        spin_yaw += (double)g_spinbot_spd * dt;
        while (spin_yaw >= 360.0) spin_yaw -= 360.0;
        double *cr = (double *)(g_pc + CTRL_ROT);
        cr[1] = spin_yaw;
    }
}
static void aim_gpvp_post(uint64_t fn, uint8_t *params) {
    (void)fn; (void)params;
}
// ---- silent aim at the shot path -----------------------------------------------------------------------
// Only true shot/projectile functions are spoofed here (never camera/targeting transform getters so the
// third-person camera stays unlocked while walking and shooting):
//   FortGameplayAbility::GetFireRotation                        FRotator ReturnValue      @0x08
//   FortGameplayAbility::GetProjectileInitialValues             FVector  outSpawnDirection @0x08
//   FortGameplayAbility::GetProjectileInitialValuesAndTargetLocation
//                                                               FVector  outTargetLocation @0x08
//                                                               FVector  outSpawnDirection @0x28
//   FortWeaponRanged::ServerLWProjectile_SetDamageStartAndDirection (pre-call)
//                                                               FVector  InDamageStart     @0x00
//                                                               FVector  InDamageDirection @0x18
static void fire_dir(double *v) {                        // pitch/yaw -> unit direction (FRotator::Vector)
    const double D = 3.14159265358979323846 / 180.0;
    double p = g_silent_rot[0] * D, y = g_silent_rot[1] * D;
    double cp = __builtin_cos(p);
    v[0] = cp * __builtin_cos(y); v[1] = cp * __builtin_sin(y); v[2] = __builtin_sin(p);
}
static void aim_resolve_fire(void) {
    if (!g_fn_lw_dmg && readable(0x13850190ULL, 8)) g_fn_lw_dmg = 0x13850190ULL;
    if (g_fire_stage >= 3) return;
    uint64_t t = now_ms();
    if (t < g_fire_try) return;
    g_fire_try = t + 600;                                // one GObjects walk per tick, never a long hitch
    if (g_fire_stage == 0) {
        if (readable(0x127ccbc8ULL, 8)) g_fn_firerot = 0x127ccbc8ULL;
        if (readable(0x127cd5b0ULL, 8)) g_fn_projvals = 0x127cd5b0ULL;
        if (readable(0x127cdad8ULL, 8)) g_fn_projvals_tgt = 0x127cdad8ULL;
        if (!g_fn_firerot || !g_fn_projvals || !g_fn_projvals_tgt) {
            uint64_t c = find_object_by_text("FortGameplayAbility", "Class");
            const char *nm[3] = { "GetFireRotation", "GetProjectileInitialValues", "GetProjectileInitialValuesAndTargetLocation" };
            uint64_t o[3] = { g_fn_firerot, g_fn_projvals, g_fn_projvals_tgt };
            if (c) find_methods_on(c, nm, o, 3);
            g_fn_firerot = o[0]; g_fn_projvals = o[1]; g_fn_projvals_tgt = o[2];
        }
        if (!g_fn_lw_dmg) g_fn_lw_dmg = find_object_by_text("ServerLWProjectile_SetDamageStartAndDirection", "Function");
        g_fire_stage = 3;
        int n = (g_fn_firerot != 0) + (g_fn_projvals != 0) + (g_fn_projvals_tgt != 0) + (g_fn_lw_dmg != 0);
        logf_("silent: shot fns %d/4 (firerot %lx proj %lx projt %lx lw %lx)", n,
              g_fn_firerot, g_fn_projvals, g_fn_projvals_tgt, g_fn_lw_dmg);
    }
}
static void aim_lw_pre(uint8_t *p) {
    if (!p || !silent_enabled() || !g_silent_ok || g_menu || !g_ingame) return;
    if (!silent_trigger_ok()) return;
    if (!writable((uint64_t)p, 0x30)) return;
    double pt[3]; silent_live_pt(pt);
    const double *st = (const double *)p;
    double *dir = (double *)(p + 0x18);
    if (g_silent_proj_spd > 2000.0 && in_world(st[0], st[1], st[2]))
        silent_ballistics_lead(st, pt, (float)g_silent_proj_spd, g_silent_proj_grav);
    double dx = pt[0] - st[0], dy = pt[1] - st[1], dz = pt[2] - st[2];
    double L = __builtin_sqrt(dx*dx + dy*dy + dz*dz);
    if (L > 1.0 && in_world(st[0], st[1], st[2])) {
        dir[0] = dx / L; dir[1] = dy / L; dir[2] = dz / L;
    } else {
        fire_dir(dir);
    }
    if (g_shot_hits[3]++ == 0)
        logf_("silent: lw projectile redirected (pitch %.1f yaw %.1f)", g_silent_rot[0], g_silent_rot[1]);
}
static void aim_shot_post(uint64_t fn, uint8_t *p, uint64_t self) {
    (void)self;
    if (!p || !fn || !silent_enabled() || !g_silent_ok || g_menu || !g_ingame) return;
    int k = -1;
    if (fn == g_fn_firerot) k = 0;
    else if (fn == g_fn_projvals) k = 1;
    else if (fn == g_fn_projvals_tgt) k = 2;
    if (k < 0) return;
    if (!silent_trigger_ok()) return;
    double pt[3]; silent_live_pt(pt);
    double orig[3];
    int have_orig = silent_muzzle_origin(orig);
    if (!have_orig) { orig[0] = g_cam_loc[0]; orig[1] = g_cam_loc[1]; orig[2] = g_cam_loc[2]; }

    float spd = 0.0f, grav = 0.0f;
    if (k == 1 && readable((uint64_t)p, 0x38)) {
        spd = *(float *)(p + 0x00); grav = *(float *)(p + 0x20);
    } else if (k == 2 && readable((uint64_t)p, 0x58)) {
        spd = *(float *)(p + 0x20); grav = *(float *)(p + 0x40);
    }
    if (spd > 2000.0f && spd < 500000.0f) {
        g_silent_proj_spd = (double)spd;
        g_silent_proj_grav = grav;
        silent_ballistics_lead(orig, pt, spd, grav);
    }
    double dx = pt[0] - orig[0], dy = pt[1] - orig[1], dz = pt[2] - orig[2];
    double hl = __builtin_sqrt(dx*dx + dy*dy), L = __builtin_sqrt(dx*dx + dy*dy + dz*dz);
    double sp = g_silent_rot[0], sy = g_silent_rot[1];
    if (L > 1.0) {
        sy = __builtin_atan2(dy, dx) * 57.29577951308232;
        sp = __builtin_atan2(dz, hl) * 57.29577951308232;
    }
    switch (k) {
    case 0:                                             // FRotator& ReturnValue @0x08
        if (!writable((uint64_t)p + 8, 0x18)) return;
        { double *r = (double *)(p + 8); r[0] = sp; r[1] = sy; r[2] = 0.0; }
        break;
    case 1:                                             // outSpawnDirection @0x08 + HomingTarget @0x28
        if (!writable((uint64_t)p + 8, 0x28)) return;
        {
            double *d = (double *)(p + 8);
            if (L > 1.0) { d[0] = dx / L; d[1] = dy / L; d[2] = dz / L; }
            else fire_dir(d);
            if (g_silent_lp && plausible(g_silent_lp->pawn))
                *(uint64_t *)(p + 0x28) = g_silent_lp->pawn;
        }
        break;
    case 2:                                             // outTargetLocation @0x08 + outSpawnDirection @0x28 + HomingTarget @0x48
        if (!writable((uint64_t)p + 8, 0x48)) return;
        {
            double *l = (double *)(p + 8); l[0] = pt[0]; l[1] = pt[1]; l[2] = pt[2];
            double *d = (double *)(p + 0x28);
            if (L > 1.0) { d[0] = dx / L; d[1] = dy / L; d[2] = dz / L; }
            else fire_dir(d);
            if (g_silent_lp && plausible(g_silent_lp->pawn))
                *(uint64_t *)(p + 0x48) = g_silent_lp->pawn;
        }
        break;
    }
    if (g_shot_hits[k]++ == 0) {
        static const char *const KN[3] = { "GetFireRotation", "ProjectileInitialValues", "ProjectileInitialValuesAndTargetLocation" };
        logf_("silent: shot redirected via %s (pitch %.1f yaw %.1f, spd %.0f)", KN[k], sp, sy, spd);
    }
}
// silent aim: rewrite the packed camera rotation of the outgoing ServerUpdateCamera RPC when trigger active
static void aim_spoof_camera(uint8_t *params) {
    if (!silent_enabled() || !g_silent_ok || g_menu || !g_ingame || !params) return;
    if (!silent_trigger_ok()) return;
    const double *cl = (const double *)params;
    if (++g_suc_seen == 1) logf_("silent: ServerUpdateCamera is being called - hooking its rotation");
    if (!(cl[0] == cl[0] && cl[1] == cl[1] && cl[2] == cl[2])) return;
    double ddx = cl[0] - g_cam_loc[0], ddy = cl[1] - g_cam_loc[1], ddz = cl[2] - g_cam_loc[2];
    if (ddx*ddx + ddy*ddy + ddz*ddz > 2000.0 * 2000.0) {
        if (g_silent_bad < 3) {
            g_silent_bad++;
            logf_("silent: camera param does not match (%.0f %.0f %.0f vs %.0f %.0f %.0f) - layout check",
                  cl[0], cl[1], cl[2], g_cam_loc[0], g_cam_loc[1], g_cam_loc[2]);
        }
        return;
    }
    uint32_t ps = (uint32_t)(int32_t)(g_silent_rot[0] * 182.0444444444);   // FRotator::CompressAxisToShort
    uint32_t ys = (uint32_t)(int32_t)(g_silent_rot[1] * 182.0444444444);
    *(int32_t *)(params + 0x18) = (int32_t)(((ps & 0xFFFF) << 16) | (ys & 0xFFFF));
    if (!g_silent_logged) {
        g_silent_logged = 1;
        logf_("silent: ServerUpdateCamera spoofed (part %s, fov %d, pitch %.1f yaw %.1f)",
              AIM_PART_NAME[g_silent_part], g_silent_fov, g_silent_rot[0], g_silent_rot[1]);
    }
}

static void esp_tick(void) {
    uint64_t t = now_ms();
    static uint64_t slice_at = 0;
    if ((g_lw_active || g_scan_active) && !walk_wanted()) { g_lw_active = 0; g_scan_active = 0; }
    if ((g_lw_active || g_scan_active) && t - slice_at >= 12) {
        slice_at = t;
        uint64_t c = rcyc();
        if (g_lw_active) {
            if (level_walk_step()) level_walk_finish();
        } else {
            scan_world(0);
        }
        c = rcyc() - c; g_cy_scan += c; if (c > g_cy_scan_max) g_cy_scan_max = c; g_n_scan++;
    }
    if ((g_esp || g_esp_veh || g_esp_drop || g_esp_loot) && t - g_esp_pos >= 30) {
        g_esp_pos = t;
        refresh_esp();
    }
    if (t - g_esp_upd >= 250) {                                      // ~4 Hz background: lists, pawn, slow fallbacks
        g_esp_upd = t;
        uint64_t pawn = get_pawn();
        if (!pawn && (g_nplr || g_nps_cache || g_ncann || g_nveh || g_nammo || g_ndrop || g_nloot)) esp_flush("no pawn (map travel)", pawn);
        if (pawn) {
            actor_pos(pawn, g_esp_me);                                 // memory read: no ProcessEvent on a travelling pawn
            g_esp_me_ok = in_world(g_esp_me[0], g_esp_me[1], g_esp_me[2]);
            g_esp_cur = teleport_target(pawn);
            if ((g_esp_plr || g_esp_skel || combat_any()) && (!g_pfn[PFN_HP] || (!g_fn_bone && !g_fn_socket))) resolve_esp_fns(pawn);
            int want_fps = (g_fps_boost) | (g_fps_shadows << 3) | (g_fps_foliage << 4);
            if (want_fps && g_fn_exec && g_fps_applied_lvl != want_fps) fps_boost_apply();
            if (g_fps_unlock > 0) {
                if (g_fps_unlock_applied != g_fps_unlock || (g_fn_exec && g_fps_unlock_cvars != g_fps_unlock))
                    fps_unlock_apply();
                else if (g_eng && writable(g_eng + 0xb94, 1)) {
                    uint8_t b = *(volatile uint8_t *)(g_eng + 0xb94);
                    if (b & (0x20 | 0x40)) *(volatile uint8_t *)(g_eng + 0xb94) = (uint8_t)(b & ~(0x20 | 0x40));
                }
            }
        } else { g_esp_me_ok = 0; g_esp_cur = 0; }
        if (walk_wanted()) scan_world(0);                  // v130: never for player-only ESP
        if (!cam_cache_read()) camera_update(pawn);                   // ProcessEvent fallbacks only if the cache read failed
        if (!g_esp_logged && (g_ncann || g_nveh || g_nplr || g_nammo || g_ndrop || g_nloot)) {
            g_esp_logged = 1;
            logf_("esp: %d cannons, %d veh, %d ammo, %d drops, %d loot, %d players, cam %s fov %.0f",
                  g_ncann, g_nveh, g_nammo, g_ndrop, g_nloot, g_nplr, g_cam_ok ? "ok" : "none", g_cam_fov);
        }
    }
    if (g_esp_chest) {
        if (!g_lw_active && !g_scan_active && t - g_chest_scan >= (g_ncont ? 60000ULL : 30000ULL)) {
            g_chest_scan = t;
            if (!level_walk_start(1)) {
                g_chest_pos = t;
                scan_world(0);                                         // sliced fallback, never stall 1 frame on 300k objects
            }
        }
        if (!g_lw_active && t - g_chest_pos >= 4000) {
            g_chest_pos = t; fill_positions();
        }
    }
    if (g_esp_chest && g_ncont) {                                     // opened/closed state, 4 chests per 250 ms
        static int cur = 0;
        for (int k = 0; k < 4 && k < g_ncont; k++) {
            int i = cur++ % g_ncont;
            Cont *c = &g_cont[i];
            if (t < c->open_next) continue;
            c->open = (uint8_t)(chest_open(c->obj) ? 1 : 0);
            c->open_next = t + 5000;
        }
    }
    if (g_esp_plr || g_enemy_hud || combat_any()) { players_refresh(); players_positions(); }
    if (combat_any()) aim_tick();
}
static void draw_fov_ring(int sw, int sh, double S, double fov_deg, LC c) {
    if (fov_deg <= 0.5) return;
    double k;
    if (g_cb_ok && g_cb_w == sw && g_cb_h == sh && g_cb_k > 10.0) {
        k = g_cb_k;
    } else {
        double cf = (g_cam_fov > 30.0f && g_cam_fov < 140.0f) ? (double)g_cam_fov : (g_fov_chg > 30 ? (double)g_fov_chg : 80.0);
        double t = __builtin_tan(cf * 0.5 * 0.017453292519943295);
        if (t < 0.2) t = 0.2;
        k = (sw * 0.5) / t;
    }
    double r = (fov_deg >= 179.0) ? (sh * 0.44) : (__builtin_tan(fov_deg * 0.0174532925199433) * k);
    if (r < 6.0) r = 6.0;
    if (r > sh * 0.85) r = sh * 0.85;
    double cx = sw * 0.5, cy = sh * 0.5;
    const int segs = 36;
    const double step = 6.283185307179586 / segs;
    double px = cx + r, py = cy;
    double ft = (double)(g_fov_thick >= 1 && g_fov_thick <= 5 ? g_fov_thick : 2);
    for (int i = 1; i <= segs; i++) {
        double a = i * step;
        double nx = cx + r * __builtin_cos(a);
        double ny = cy + r * __builtin_sin(a);
        c_line(px, py, nx, ny, ft * S, c);
        px = nx; py = ny;
    }
}
static LC rainbow_lc(void) {
    uint64_t ms = now_ms();
    double h = (double)((ms % 4000ULL)) / 4000.0;
    double x = h * 6.0;
    int s = (int)x;
    double f = x - s;
    float r = 0, g = 0, b = 0;
    switch (s % 6) {
    case 0: r = 1.0f; g = (float)f; b = 0.0f; break;
    case 1: r = (float)(1.0 - f); g = 1.0f; b = 0.0f; break;
    case 2: r = 0.0f; g = 1.0f; b = (float)f; break;
    case 3: r = 0.0f; g = (float)(1.0 - f); b = 1.0f; break;
    case 4: r = (float)f; g = 0.0f; b = 1.0f; break;
    case 5: r = 1.0f; g = 0.0f; b = (float)(1.0 - f); break;
    }
    return (LC){ r, g, b, 1.0f };
}
static int hud_draw_wanted_any(void) {
    return esp_any() || (g_fov_circle && (g_aim || g_silent)) || g_crosshair || g_enemy_hud ||
           ((g_hitmarker || g_dmg_nums) && g_hit_ms && now_ms() - g_hit_ms < 1000);
}
static void esp_draw_reticles(int sw, int sh, double S, const ThemePal *pal, LC rb, LC wtx, LC shd) {
    char label[64];
    int show_fov = (g_fov_circle == 1) || (g_fov_circle == 2 && g_pad_l2);
    if (!g_menu && show_fov && (g_aim || g_silent)) {
        LC fc = reticle_color(g_fov_col, pal, rb);
        int sil_on = g_silent || (g_aim && g_aim_mode == 1);
        int norm_on = g_aim && g_aim_mode == 0;
        if (sil_on)
            draw_fov_ring(sw, sh, S, (double)(g_silent ? g_silent_fov : g_aim_fov), fc);
        if (norm_on && (!sil_on || g_aim_fov != g_silent_fov))
            draw_fov_ring(sw, sh, S, (double)g_aim_fov, fc);
    }
    if (!g_menu && g_crosshair) {
        double cx = sw * 0.5, cy = sh * 0.5;
        double cs = (double)g_ch_sz * S, cg = (double)g_ch_gap * S, ct = (double)g_ch_thk * S;
        LC cc = reticle_color(g_ch_col, pal, rb);
        if (g_crosshair != 2) {
            c_line(cx - cg - cs - 1.0, cy, cx - cg + 1.0, cy, ct + 1.4 * S, shd);
            c_line(cx + cg - 1.0, cy, cx + cg + cs + 1.0, cy, ct + 1.4 * S, shd);
            c_line(cx, cy - cg - cs - 1.0, cx, cy - cg + 1.0, ct + 1.4 * S, shd);
            c_line(cx, cy + cg - 1.0, cx, cy + cg + cs + 1.0, ct + 1.4 * S, shd);
            c_line(cx - cg - cs, cy, cx - cg, cy, ct, cc);
            c_line(cx + cg, cy, cx + cg + cs, cy, ct, cc);
            c_line(cx, cy - cg - cs, cx, cy - cg, ct, cc);
            c_line(cx, cy + cg, cx, cy + cg + cs, ct, cc);
        }
        if (g_crosshair >= 2) {
            double ds = ct + 1.8 * S;
            c_fill_round(cx - ds - 1.0 * S, cy - ds - 1.0 * S, (ds + 1.0 * S) * 2.0, (ds + 1.0 * S) * 2.0, ds + 1.0 * S, shd);
            c_fill_round(cx - ds, cy - ds, ds * 2.0, ds * 2.0, ds, cc);
        }
    }
    if (!g_menu && (g_hitmarker || g_dmg_nums) && g_hit_ms) {
        uint64_t age = now_ms() - g_hit_ms;
        if (age < 1000) {
            double cx = sw * 0.5, cy = sh * 0.5;
            LC hc = g_hit_crit ? (LC){ 1.0f, 0.85f, 0.15f, 1.0f }
                               : (g_hit_shield ? (LC){ 0.30f, 0.75f, 1.0f, 1.0f } : wtx);
            if (g_hitmarker && age < 380) {
                double g = 5.0 * S, d = 13.0 * S;
                c_line(cx - d, cy - d, cx - g, cy - g, 2.0 * S, hc);
                c_line(cx + g, cy + g, cx + d, cy + d, 2.0 * S, hc);
                c_line(cx - d, cy + d, cx - g, cy + g, 2.0 * S, hc);
                c_line(cx + g, cy - g, cx + d, cy - d, 2.0 * S, hc);
            }
            if (g_dmg_nums && g_hit_dmg > 0.5f) {
                snprintf(label, sizeof label, "-%d%s", (int)(g_hit_dmg + 0.5f), g_hit_crit ? " CRIT!" : "");
                c_text_ex(label, cx, cy + 26.0 * S, 1.00 * S, hc, shd, 1, 1);
            }
        }
    }
}
static void esp_draw_enemy_hud(int sw, int sh, double S, LC rc1, LC wtx, LC shd) {
    if (g_menu || !g_enemy_hud || !g_cam_ok) return;
    double pmax = g_esp_plr_dist ? (double)g_esp_plr_dist * 100.0 : 2500000.0;
    if (g_esp_plr_dist && pmax < 5000.0) pmax = 5000.0;
    int near_cnt = 0, vis_cnt = 0; float best_d2 = 1e30f;
    double pmax2 = pmax * pmax;
    for (int i = 0; i < g_nplr; i++) {
        Plr *p2 = &g_plr[i];
        if (!p2->have || !p2->alive || p2->local) continue;
        if (g_team_check && same_team(p2)) continue;
        if (p2->d2 > 0.0f && (double)p2->d2 <= pmax2) {
            near_cnt++;
            if (p2->vis_ok && p2->vis) vis_cnt++;
            if (p2->d2 < best_d2) best_d2 = p2->d2;
        }
    }
    if (near_cnt > 0) {
        char label[64];
        int cd = (int)((__builtin_sqrt((double)best_d2) + 50.0) / 100.0);
        double bw = 410.0 * S, bh = 34.0 * S;
        double bx = ((double)sw - bw) * ((double)g_eh_x / 100.0);
        double by = ((double)sh - bh) * ((double)g_eh_y / 100.0);
        if (g_ingame && g_eh_y < 10 && by < (double)sh * 0.085) by = (double)sh * 0.085;
        if (bx < 8.0 * S) bx = 8.0 * S; if (bx + bw > sw - 8.0 * S) bx = sw - bw - 8.0 * S;
        if (by < 8.0 * S) by = 8.0 * S; if (by + bh > sh - 8.0 * S) by = sh - bh - 8.0 * S;
        LC ebg = { 0.04f, 0.05f, 0.09f, 0.90f };
        c_fill_round(bx, by, bw, bh, 7.0 * S, ebg);
        c_box_round(bx, by, bw, bh, 7.0 * S, 1.4 * S, cd < 25 ? (LC){ 1.0f, 0.25f, 0.25f, 1.0f } : rc1);
        snprintf(label, sizeof label, "NEAR: %d  |  VIS: %d  |  CLOSEST: %dm", near_cnt, vis_cnt, cd);
        c_text_ex(label, bx + bw * 0.5, by + bh * 0.5, 0.94 * S, wtx, shd, 1, 1);
    }
}
static void esp_prepare_cam(uint64_t cv, int sw, int sh) {
    g_fast_gen++;
    if (!g_cfn_project && readable(0x11b29a00ULL, 8) && fn_matches(0x11b29a00ULL, cv))
        g_cfn_project = 0x11b29a00ULL;
    g_esp_cv = cv;
    cam_cache_read();
    g_cb_ok = 0;
    g_fast_proj_ok = 0;
    g_sv_ok = 0;
    if (!g_cam_ok) return;
    cam_basis(sw, sh);
    g_proj_cx = sw * 0.5; g_proj_cy = sh * 0.5;
    g_proj_kx = g_cb_k;   g_proj_ky = g_cb_k;
    uint64_t view = frd64(cv + 0x2e8);
    if (plausible(view) && fast_ok(view + 0x5d0, 128) && fast_ok(cv + 0x30, 8)) {
        float cx_f = *(volatile float *)(cv + 0x30), cy_f = *(volatile float *)(cv + 0x34);
        if (cx_f >= 320.0f && cx_f <= 7680.0f && cy_f >= 240.0f && cy_f <= 4320.0f) {
            const volatile double *m = (const volatile double *)(view + 0x5d0);
            for (int k = 0; k < 16; k++) g_sv_mat[k] = m[k];
            g_sv_clipx = (double)cx_f;
            g_sv_clipy = (double)cy_f;
            if (g_cfn_project && fn_matches(g_cfn_project, cv)) {
                uint8_t pr0[0x30] __attribute__((aligned(16))); memset(pr0, 0, sizeof pr0);
                double *pv0 = (double *)pr0;
                pv0[0] = g_cam_loc[0] + g_cb_f[0] * 1000.0;
                pv0[1] = g_cam_loc[1] + g_cb_f[1] * 1000.0;
                pv0[2] = g_cam_loc[2] + g_cb_f[2] * 1000.0;
                call_pe2(cv, g_cfn_project, pr0);
                double cx0 = *(double *)(pr0 + 0x18), cy0 = *(double *)(pr0 + 0x20), cz0 = *(double *)(pr0 + 0x28);
                double tx, ty;
                g_sv_ok = 1;
                if (cz0 > 0.0 && sv_project(pv0[0], pv0[1], pv0[2], &tx, &ty) &&
                    __builtin_fabs(tx - cx0) < 0.75 && __builtin_fabs(ty - cy0) < 0.75) {
                    uint8_t pr[0x30] __attribute__((aligned(16))); memset(pr, 0, sizeof pr);
                    double *pv = (double *)pr;
                    pv[0] = pv0[0] + g_cb_r[0] * 500.0; pv[1] = pv0[1] + g_cb_r[1] * 500.0; pv[2] = pv0[2] + g_cb_r[2] * 500.0;
                    double rx, ry;
                    if (sv_project(pv[0], pv[1], pv[2], &rx, &ry)) {
                        double tkx = __builtin_fabs(rx - tx) / 0.5;
                        double tfov = tkx > 100.0 ? 2.0 * __builtin_atan((sw * 0.5) / tkx) * 57.29577951308232 : 0.0;
                        if (tfov > 15.0 && tfov < 165.0) {
                            g_cb_k = tkx; g_cam_fov = (float)tfov;
                            if (!g_fov_calib_log) {
                                g_fov_calib_log = 1;
                                logf_("esp: GPU SceneView matrix locked (gpu_fov %.1f, k=%.1f, clip=%.0fx%.0f)", tfov, tkx, g_sv_clipx, g_sv_clipy);
                            }
                        }
                    }
                } else {
                    g_sv_ok = 0;
                }
            }
        }
    }
    if (!g_sv_ok && g_cfn_project && fn_matches(g_cfn_project, cv)) {
        uint8_t pr0[0x30] __attribute__((aligned(16))); memset(pr0, 0, sizeof pr0);
        double *pv0 = (double *)pr0;
        pv0[0] = g_cam_loc[0] + g_cb_f[0] * 1000.0;
        pv0[1] = g_cam_loc[1] + g_cb_f[1] * 1000.0;
        pv0[2] = g_cam_loc[2] + g_cb_f[2] * 1000.0;
        call_pe2(cv, g_cfn_project, pr0);
        double cx0 = *(double *)(pr0 + 0x18), cy0 = *(double *)(pr0 + 0x20), cz0 = *(double *)(pr0 + 0x28);
        uint8_t pr[0x30] __attribute__((aligned(16))); memset(pr, 0, sizeof pr);
        double *pv = (double *)pr;
        pv[0] = g_cam_loc[0] + g_cb_f[0] * 1000.0 + g_cb_r[0] * 500.0;
        pv[1] = g_cam_loc[1] + g_cb_f[1] * 1000.0 + g_cb_r[1] * 500.0;
        pv[2] = g_cam_loc[2] + g_cb_f[2] * 1000.0 + g_cb_r[2] * 500.0;
        call_pe2(cv, g_cfn_project, pr);
        double rx = *(double *)(pr + 0x18), rz = *(double *)(pr + 0x28);
        if (cz0 > 0.0 && rz > 0.0 && cx0 == cx0 && cy0 == cy0 && rx == rx) {
            double tkx = (rx - cx0) / 0.5;
            if (tkx > 120.0 && tkx < (double)sw * 6.0) {
                g_cb_k = tkx;
                g_proj_cx = cx0; g_proj_cy = cy0;
                g_proj_kx = tkx; g_proj_ky = tkx;
                double tfov = 2.0 * __builtin_atan((sw * 0.5) / tkx) * 57.29577951308232;
                if (tfov > 15.0 && tfov < 165.0) {
                    g_cam_fov = (float)tfov;
                    if (__builtin_fabs(cx0 - sw * 0.5) < 0.35 && __builtin_fabs(cy0 - sh * 0.5) < 0.35)
                        g_fast_proj_ok = 1;
                }
            }
        }
    }
}
static void esp_draw(uint64_t cv) {
    if (!g_ingame || !hud_draw_wanted_any()) return;   // never project dangles from a dead match
    sub("draw:hdr");
    int sw, sh; get_cv_size(cv, &sw, &sh);
    esp_prepare_cam(cv, sw, sh);
    double S = sw / 1920.0; if (S < 0.5) S = 0.5; if (S > 2.0) S = 2.0;
    ThemePal pal; menu_theme_pal(&pal);
    LC rb = rainbow_lc();
    LC rc1 = g_rainbow ? rb : pal.p1;
    LC rc2 = g_rainbow ? (LC){ rb.b, rb.r, rb.g, 1.0f } : pal.p2;
    double thk = (double)(g_esp_thick >= 1 && g_esp_thick <= 5 ? g_esp_thick : 2);
    LC wtx = { 1, 1, 1, 1 }, shd = { 0, 0, 0, 1 };
    char label[96];
    int drawn = 0, labels = 0, plabels = 0;

    esp_draw_reticles(sw, sh, S, &pal, rb, wtx, shd);
    if (!g_cam_ok) { g_esp_cv = 0; return; }
    double pmax     = g_esp_plr_dist ? (double)g_esp_plr_dist * 100.0 : 2500000.0;
    double skmax    = g_skel_dist    ? (double)g_skel_dist * 100.0    : pmax;
    double nmax     = g_name_dist    ? (double)g_name_dist * 100.0    : pmax;
    double wpnmax   = g_wpn_dist     ? (double)g_wpn_dist * 100.0     : pmax;
    double arrmax   = g_arrow_dist   ? (double)g_arrow_dist * 100.0   : pmax;
    double simpmax  = g_simp_dist    ? (double)g_simp_dist * 100.0    : 1e12;
    double wmax     = (double)g_esp_world_dist * 100.0;
    if (g_esp_plr_dist && pmax < 5000.0) pmax = 5000.0;
    if (wmax < 5000.0) wmax = 5000.0;
    esp_draw_enemy_hud(sw, sh, S, rc1, wtx, shd);

    if (g_esp && (g_esp_filter == 0)) {                               // cannons: box + distance
        LC near_c = { 1.00f, 0.90f, 0.10f, 1.0f }, far_c = { 1.00f, 0.55f, 0.10f, 1.0f };
        LC cur_c = { 0.30f, 1.00f, 0.40f, 1.0f };
        int cl = 0;
        for (int i = 0; i < g_ncann && cl < 24; i++) {
            if (g_esp_cur && g_cann[i].obj == g_esp_cur) continue;      // never draw the cannon we are riding
            double dx = g_cann[i].x - g_cam_loc[0], dy = g_cann[i].y - g_cam_loc[1], dz = g_cann[i].z - g_cam_loc[2];
            double d = __builtin_sqrt(dx*dx + dy*dy + dz*dz);
            if (d > wmax) continue;
            double sx, sy;
            if (!esp_project(g_cann[i].x, g_cann[i].y, g_cann[i].z + 80.0, sw, sh, &sx, &sy)) continue;
            if (!(sx > -400.0 && sx < sw + 400.0 && sy > -400.0 && sy < sh + 400.0)) continue;
            double h = 60000.0 / (d > 200.0 ? d : 200.0);
            if (h < 16.0) h = 16.0; if (h > 110.0) h = 110.0;
            h *= S;
            double w = h * 0.62;
            double x = sx - w / 2, y = sy - h / 2;
            int riding = (g_cann[i].obj == g_esp_cur);
            c_box(x, y, w, h, 2.0 * S, riding ? cur_c : (d < 4000.0 ? near_c : far_c));
            if (cl < 16) {
                snprintf(label, sizeof label, "Cannon %dm%s", (int)((d + 50.0) / 100.0), riding ? " IN" : "");
                c_text(label, x - 6 * S, y - 16 * S, 0.92 * S, wtx, shd);
            }
            cl++; drawn++;
        }
    }

    if (g_esp_veh && (g_esp_filter == 0 || g_esp_filter == 4)) {     // vehicles: box + beacon + distance
        LC vc = { 0.35f, 0.75f, 1.00f, 1.0f };
        int vl = 0;
        for (int i = 0; i < g_nveh && vl < 30; i++) {
            if (g_esp_cur && g_veh[i].obj == g_esp_cur) continue;       // never draw the vehicle we are riding
            double dx = g_veh[i].x - g_cam_loc[0], dy = g_veh[i].y - g_cam_loc[1], dz = g_veh[i].z - g_cam_loc[2];
            double d = __builtin_sqrt(dx*dx + dy*dy + dz*dz);
            if (d > wmax) continue;
            double sx, sy;
            if (!esp_project(g_veh[i].x, g_veh[i].y, g_veh[i].z + 60.0, sw, sh, &sx, &sy)) continue;
            if (!(sx > -400.0 && sx < sw + 400.0 && sy > -400.0 && sy < sh + 400.0)) continue;
            double tx, ty; int tower = esp_project(g_veh[i].x, g_veh[i].y, g_veh[i].z + 1500.0, sw, sh, &tx, &ty);
            double h = 40000.0 / (d > 250.0 ? d : 250.0);
            if (h < 14.0) h = 14.0; if (h > 90.0) h = 90.0;
            h *= S;
            double w = h * 0.75;
            double x = sx - w / 2, y = sy - h / 2;
            if (tower && ty > -200.0 && ty < sh + 200.0)
                c_line(sx, sy - h / 2, tx, ty, 2.0 * S, vc);
            c_box(x, y, w, h, 2.0 * S, vc);
            if (vl < 20) {
                snprintf(label, sizeof label, "%s %dm", g_veh[i].nm[0] ? g_veh[i].nm : "Vehicle",
                         (int)((d + 50.0) / 100.0));
                c_text(label, x - 6 * S, y - 16 * S, 0.92 * S, wtx, shd);
            }
            vl++; drawn++;
        }
    }

    if (g_esp_plr) {                                                 // players: head-to-feet box + 16-bone skeleton + HP + arrows
        LC hpb = { 0.05f, 0.05f, 0.05f, 0.85f }, hpy = { 1.00f, 0.85f, 0.20f, 1.0f };
        static uint64_t fn_comp_loc = 0;
        int skels = 0, hpbar = 0, mesh_live = 0;
        double pmax2 = pmax * pmax;
        int order[64], nord = 0;
        for (int i = 0; i < g_nplr; i++) {
            Plr *p2 = &g_plr[i];
            if (!p2->have || !p2->alive || p2->local) continue;
            if (g_team_check && same_team(p2)) continue;
            if (p2->d2 > 0.0f && (double)p2->d2 > pmax2) continue;
            int j = nord;
            while (j > 0 && g_plr[order[j-1]].d2 > p2->d2) { if (j < 64) order[j] = order[j-1]; j--; }
            if (j < 64) { order[j] = i; if (nord < 64) nord++; }
        }
        for (int oi = 0; oi < nord; oi++) {
            sub("draw:plr");
            Plr *pl = &g_plr[order[oi]];
            int pw_live = plausible(pl->pawn) && actor_alive(pl->pawn);
            double lp[3] = { pl->x, pl->y, pl->z };
            if (pw_live) {
                double rp[3];
                if (actor_pos_mem(pl->pawn, rp) && in_world(rp[0], rp[1], rp[2])) {
                    lp[0] = rp[0]; lp[1] = rp[1]; lp[2] = rp[2];
                }
            }
            double hh_cap = 88.0;
            uint64_t cap = (pw_live && fast_ok(pl->pawn + 0x2f8, 8)) ? frd64(pl->pawn + 0x2f8) : 0;
            if (plausible(cap) && fast_ok(cap + 0x57c, 4)) {
                float ch = *(volatile float *)(cap + 0x57c);
                if (ch >= 35.0f && ch <= 130.0f) hh_cap = (double)ch;
            }
            uint64_t mesh = (pw_live && fast_ok(pl->pawn + ACTOR_MESH, 8)) ? frd64(pl->pawn + ACTOR_MESH) : 0;
            int mesh_ok = plausible(mesh) && actor_alive(mesh);
            double mc[3] = { 0.0, 0.0, 0.0 };
            int have_mc = 0;
            if (mesh_ok && mesh_live < 24) {
                if (!fn_comp_loc && readable(0x1189f468ULL, 8) && fn_matches(0x1189f468ULL, mesh))
                    fn_comp_loc = 0x1189f468ULL;
                if (fn_comp_loc && fn_matches(fn_comp_loc, mesh)) {
                    uint8_t mr[0x20] __attribute__((aligned(16))); memset(mr, 0, sizeof mr);
                    call_pe2(mesh, fn_comp_loc, mr);
                    double *mv = (double *)mr;
                    if (mv[0] == mv[0] && mv[1] == mv[1] && mv[2] == mv[2] &&
                        in_world(mv[0], mv[1], mv[2]) && (mv[0] != 0.0 || mv[1] != 0.0 || mv[2] != 0.0)) {
                        double mdx = mv[0] - lp[0], mdy = mv[1] - lp[1], mdz = (mv[2] + hh_cap) - lp[2];
                        if (mdx*mdx + mdy*mdy + mdz*mdz < 160000.0) {
                            mc[0] = mv[0]; mc[1] = mv[1]; mc[2] = mv[2];
                            lp[0] = mc[0]; lp[1] = mc[1]; lp[2] = mc[2] + hh_cap;
                            have_mc = 1;
                        }
                    }
                }
            }
            double dx = lp[0] - g_cam_loc[0], dy = lp[1] - g_cam_loc[1], dz = lp[2] - g_cam_loc[2];
            double d = __builtin_sqrt(dx*dx + dy*dy + dz*dz);
            // Directional off-screen threat arrows around crosshair
            if (!g_menu && g_arrow_esp && d <= arrmax && g_cb_ok) {
                double rx_c = dx * g_cb_r[0] + dy * g_cb_r[1] + dz * g_cb_r[2];
                double ux_c = dx * g_cb_u[0] + dy * g_cb_u[1] + dz * g_cb_u[2];
                double fx_c = dx * g_cb_f[0] + dy * g_cb_f[1] + dz * g_cb_f[2];
                double asx = 0, asy = 0;
                int on_scr = (fx_c > 15.0) && esp_project_exact(lp[0], lp[1], lp[2], sw, sh, &asx, &asy) &&
                             asx > 40.0 && asx < sw - 40.0 && asy > 40.0 && asy < sh - 40.0;
                if (!on_scr) {
                    double sy_v = -ux_c;
                    double alen = __builtin_sqrt(rx_c * rx_c + sy_v * sy_v);
                    if (alen > 1e-4) {
                        double uxn = rx_c / alen, uyn = sy_v / alen;
                        double ring = 128.0 * S;
                        double px_a = sw * 0.5 + uxn * ring, py_a = sh * 0.5 + uyn * ring;
                        double nx_p = -uyn, ny_p = uxn;
                        double tipx = px_a + uxn * 13.0 * S, tipy = py_a + uyn * 13.0 * S;
                        double lwx = px_a - uxn * 7.0 * S + nx_p * 8.0 * S, lwy = py_a - uyn * 7.0 * S + ny_p * 8.0 * S;
                        double rwx = px_a - uxn * 7.0 * S - nx_p * 8.0 * S, rwy = py_a - uyn * 7.0 * S - ny_p * 8.0 * S;
                        int vis_a = (!pl->vis_ok || pl->vis);
                        LC ac_arr = g_rainbow ? rc1 : palette_color(vis_a ? g_vis_col : g_nvis_col, &pal, rc1);
                        c_line(lwx, lwy, tipx, tipy, 2.4 * S, ac_arr);
                        c_line(rwx, rwy, tipx, tipy, 2.4 * S, ac_arr);
                        c_line(lwx, lwy, rwx, rwy, 1.8 * S, ac_arr);
                    }
                }
            }
            if (d > pmax) continue;
            if (!g_sv_ok && g_cb_ok && (dx*g_cb_f[0] + dy*g_cb_f[1] + dz*g_cb_f[2]) < 15.0) continue;

            // Fetch live current-frame bones on nearby meshes directly in PostRender so skeletons never lag behind camera or movement
            double bmax = pmax < skmax ? pmax : skmax;
            if (bmax > 22000.0) bmax = 22000.0;
            double live_head[3] = { 0.0, 0.0, 0.0 }, live_pelv[3] = { 0.0, 0.0, 0.0 };
            int have_live_head = 0, have_live_pelv = 0;
            double b2d[NBONES][2]; unsigned bn_mask = 0;
            int need_all = (g_esp_skel && skels < 10 && d <= bmax);
            int got_live_skel = 0;
            if (g_bone_lay >= 0 && mesh_ok && d <= bmax && mesh_live < 16) {
                mesh_live++;
                if (g_bone_idx[3] && pe_bone_lay(mesh, (uint32_t)g_bone_idx[3], g_bone_lay, live_pelv) &&
                    near_point(live_pelv, lp, 280.0))
                    have_live_pelv = 1;
                if (g_bone_idx[0] && pe_bone_lay(mesh, (uint32_t)g_bone_idx[0], g_bone_lay, live_head) &&
                    near_point(live_head, lp, 280.0))
                    have_live_head = 1;
                if (need_all && (have_live_pelv || have_live_head)) {
                    const double *refb = have_live_pelv ? live_pelv : live_head;
                    for (int k = 0; k < NBONES; k++) {
                        double wb[3];
                        if (k == 0 && have_live_head) { wb[0] = live_head[0]; wb[1] = live_head[1]; wb[2] = live_head[2]; }
                        else if (k == 3 && have_live_pelv) { wb[0] = live_pelv[0]; wb[1] = live_pelv[1]; wb[2] = live_pelv[2]; }
                        else if (g_bone_idx[k] && pe_bone_lay(mesh, (uint32_t)g_bone_idx[k], g_bone_lay, wb) &&
                                 near_point(wb, refb, 260.0)) {}
                        else continue;
                        if (esp_project_exact(wb[0], wb[1], wb[2], sw, sh, &b2d[k][0], &b2d[k][1])) {
                            bn_mask |= (1u << k);
                            got_live_skel = 1;
                        }
                    }
                }
            }

            // Fallback anchored projection for players beyond live skeleton slots
            double bx_off = 0.0, by_off = 0.0, bz_off = 0.0;
            int have_boff = 0;
            if (!got_live_skel && pl->bones_ok && d <= bmax) {
                if (have_live_pelv && (pl->bones_ok & (1u << 3))) {
                    bx_off = live_pelv[0] - pl->bone[3][0];
                    by_off = live_pelv[1] - pl->bone[3][1];
                    bz_off = live_pelv[2] - pl->bone[3][2];
                } else {
                    bx_off = lp[0] - pl->bone_anchor[0];
                    by_off = lp[1] - pl->bone_anchor[1];
                    bz_off = lp[2] - pl->bone_anchor[2];
                }
                have_boff = 1;
                static const unsigned box_bones = (1u<<0)|(1u<<1)|(1u<<3)|(1u<<4)|(1u<<7)|(1u<<12)|(1u<<15);
                unsigned ok = pl->bones_ok;
                for (int k = 0; k < NBONES; k++) {
                    if (!(ok & (1u << k))) continue;
                    if (!need_all && !(box_bones & (1u << k))) continue;
                    double wx = (k == 0 && have_live_head) ? live_head[0] : ((k == 3 && have_live_pelv) ? live_pelv[0] : (pl->bone[k][0] + bx_off));
                    double wy = (k == 0 && have_live_head) ? live_head[1] : ((k == 3 && have_live_pelv) ? live_pelv[1] : (pl->bone[k][1] + by_off));
                    double wz = (k == 0 && have_live_head) ? live_head[2] : ((k == 3 && have_live_pelv) ? live_pelv[2] : (pl->bone[k][2] + bz_off));
                    if (esp_project_exact(wx, wy, wz, sw, sh, &b2d[k][0], &b2d[k][1]))
                        bn_mask |= (1u << k);
                }
            }

            // Fit spine-centered, pixel-exact bounding box via UCanvas::K2_Project on live mesh/bone anchors
            sub("draw:plr_cap");
            double top_wx = lp[0], top_wy = lp[1], top_wz = lp[2] + hh_cap + 2.0;
            if (have_live_head) {
                top_wx = live_head[0]; top_wy = live_head[1]; top_wz = live_head[2] + 15.0;
            } else if (have_boff && (pl->bones_ok & 1u)) {
                top_wx = pl->bone[0][0] + bx_off; top_wy = pl->bone[0][1] + by_off; top_wz = pl->bone[0][2] + bz_off + 15.0;
            } else if (have_mc) {
                top_wx = mc[0]; top_wy = mc[1]; top_wz = mc[2] + (hh_cap < 70.0 ? hh_cap * 2.15 : 176.0);
            }

            double bot_wx = lp[0], bot_wy = lp[1], bot_wz = lp[2] - hh_cap + 2.0;
            if (have_mc) {
                bot_wx = mc[0]; bot_wy = mc[1]; bot_wz = mc[2] - 2.0;
            } else if (have_boff && (pl->bones_ok & ((1u << 12) | (1u << 15)))) {
                double fz = 1e9;
                if (pl->bones_ok & (1u << 12)) fz = pl->bone[12][2] + bz_off;
                if ((pl->bones_ok & (1u << 15)) && pl->bone[15][2] + bz_off < fz) fz = pl->bone[15][2] + bz_off;
                bot_wx = have_live_pelv ? live_pelv[0] : lp[0];
                bot_wy = have_live_pelv ? live_pelv[1] : lp[1];
                bot_wz = fz - 6.0;
            } else if (have_live_pelv) {
                bot_wx = live_pelv[0]; bot_wy = live_pelv[1]; bot_wz = live_pelv[2] - (hh_cap > 70.0 ? 90.0 : hh_cap);
            }

            double mid_wx = have_live_pelv ? live_pelv[0] : (have_mc ? mc[0] : lp[0]);
            double mid_wy = have_live_pelv ? live_pelv[1] : (have_mc ? mc[1] : lp[1]);
            double mid_wz = (top_wz + bot_wz) * 0.5;
            double hx, hy, fx, fy, cx_m, cy_m, sx, sy;
            double h, w, x, y;
            if (esp_project_exact(top_wx, top_wy, top_wz, sw, sh, &hx, &hy) &&
                esp_project_exact(bot_wx, bot_wy, bot_wz, sw, sh, &fx, &fy) &&
                esp_project_exact(mid_wx, mid_wy, mid_wz, sw, sh, &cx_m, &cy_m) &&
                fy > hy + 2.0 && hy > -300.0 && fy < sh + 300.0) {
                double top_y = hy, bot_y = fy;
                if (bn_mask & (1u << 12)) { if (b2d[12][1] + 5.0 * S > bot_y && b2d[12][1] < sh + 300.0) bot_y = b2d[12][1] + 5.0 * S; }
                if (bn_mask & (1u << 15)) { if (b2d[15][1] + 5.0 * S > bot_y && b2d[15][1] < sh + 300.0) bot_y = b2d[15][1] + 5.0 * S; }
                h = bot_y - top_y;
                if (h < 4.0 * S) h = 4.0 * S;
                if (h > sh * 0.85) h = sh * 0.85;
                w = h * 0.48;
                if ((bn_mask & ((1u << 4) | (1u << 7))) == ((1u << 4) | (1u << 7))) {
                    double swid = __builtin_fabs(b2d[4][0] - b2d[7][0]) * 1.75;
                    if (swid > w) w = swid;
                }
                if (w < h * 0.42) w = h * 0.42;
                if (w > h * 0.90) w = h * 0.90;
                if (w < 4.0 * S) w = 4.0 * S;
                sx = ((bn_mask & ((1u << 1) | (1u << 3))) == ((1u << 1) | (1u << 3)))
                     ? (b2d[1][0] + b2d[3][0]) * 0.5
                     : ((bn_mask & (1u << 3)) ? b2d[3][0] : cx_m);
                sy = (top_y + bot_y) * 0.5;
                x = sx - w * 0.5;
                y = top_y;
            } else {
                if (!esp_project_exact(mid_wx, mid_wy, mid_wz, sw, sh, &sx, &sy)) continue;
                if (!(sx > -300.0 && sx < sw + 300.0 && sy > -300.0 && sy < sh + 300.0)) continue;
                h = 104000.0 / (d > 250.0 ? d : 250.0);
                if (h < 12.0) h = 12.0; if (h > 180.0) h = 180.0;
                h *= S; w = h * 0.46;
                if (w < 10.0 * S) w = 10.0 * S;
                x = sx - w * 0.5; y = sy - h * 0.5;
            }
            if (x > sw + 200.0 || x + w < -200.0) continue;

            int vis = (!pl->vis_ok || pl->vis);
            LC c = g_rainbow ? rc1 : (pl->dbno ? hpy : palette_color(vis ? g_vis_col : g_nvis_col, &pal, rc1));
            LC s_col = c;
            int simp = (g_simp_dist > 0 && d > simpmax);
            if (!simp && g_esp_skel && bn_mask && d <= skmax && skels < 12) {
                skels++;
                if (!g_skel_logged) {
                    g_skel_logged = 1; int nb = 0; for (int k = 0; k < NBONES; k++) if (bn_mask & (1u << k)) nb++;
                    logf_("esp: drawing 16-bone skeleton for %s (%d/%d bones, layout %d, %.0f m)", pl->name, nb, NBONES, g_bone_lay, d / 100.0);
                }
                if (g_esp_head && (bn_mask & 1u))
                    c_box_round(b2d[0][0] - 4.0 * S, b2d[0][1] - 4.0 * S, 8 * S, 8 * S, 4 * S, thk * S, s_col);
                static const int pairs[15][2] = {
                    {0,1}, {1,2}, {2,3},
                    {1,4}, {4,5}, {5,6},
                    {1,7}, {7,8}, {8,9},
                    {3,10}, {10,11}, {11,12},
                    {3,13}, {13,14}, {14,15},
                };
                for (int q = 0; q < 15; q++) {
                    int a = pairs[q][0], b = pairs[q][1];
                    if ((bn_mask & (1u << a)) && (bn_mask & (1u << b)))
                        c_line(b2d[a][0], b2d[a][1], b2d[b][0], b2d[b][1], (thk * 0.85) * S, s_col);
                }
            }
            if (g_esp_snap) {
                double oy = (g_esp_snap == 1) ? sh : ((g_esp_snap == 2) ? sh * 0.5 : 0.0);
                c_line(sw * 0.5, oy, sx, (g_esp_snap == 3) ? y : (y + h), (double)g_snap_thk * S, c);
            }
            if (g_esp_box && g_esp_fill && !simp) {
                LC fcol = { c.r * 0.14f, c.g * 0.14f, c.b * 0.14f, 0.30f };
                c_fill(x, y, w, h, fcol);
            }
            if (g_esp_box == 1) {
                c_corner_box(x, y, w, h, (thk + 1.2) * S, shd);
                c_corner_box(x, y, w, h, thk * S, c);
            } else if (g_esp_box == 2) {
                c_box(x, y, w, h, (thk + 1.2) * S, shd);
                c_box(x, y, w, h, thk * S, c);
            }
            if (!simp && g_esp_hp && pl->hpk && d <= nmax && hpbar < 32) {
                hpbar++;
                if (!g_hp_bar_logged) {
                    g_hp_bar_logged = 1;
                    logf_("esp: health bars on (first %.0f/%.0f sh %.0f/%.0f for %s)", pl->hp, pl->hpmax, pl->sh, pl->shmax, pl->name);
                }
                double hp = pl->hpmax > 0.5f ? pl->hp / pl->hpmax : 0.0;
                if (hp < 0.0) hp = 0.0; if (hp > 1.0) hp = 1.0;
                double sp = pl->shmax > 0.5f ? pl->sh / pl->shmax : 0.0;
                if (sp < 0.0) sp = 0.0; if (sp > 1.0) sp = 1.0;
                double bh = h;
                if (bh < 18.0 * S) bh = 18.0 * S;
                double by = y + (h - bh) * 0.5;
                double bw_bg = 5.0 * S, bw_in = 3.0 * S, pad_in = 1.0 * S;
                double bx_hp = x - 8.0 * S;
                double bx_sh = bx_hp - 6.5 * S;
                LC col_hp = { 0.14f, 0.94f, 0.32f, 1.0f }; // Always GREEN (ignores rainbow & estimate)
                LC col_sh = { 0.16f, 0.58f, 1.00f, 1.0f }; // Always BLUE  (ignores rainbow)
                // Health bar (inner-left)
                c_fill(bx_hp, by - 1.0 * S, bw_bg, bh + 2.0 * S, hpb);
                if (hp > 0.0) c_fill(bx_hp + pad_in, by + bh * (1.0 - hp), bw_in, bh * hp, col_hp);
                // Shield bar (outer-left, exact same size as health bar)
                c_fill(bx_sh, by - 1.0 * S, bw_bg, bh + 2.0 * S, hpb);
                if (sp > 0.0) c_fill(bx_sh + pad_in, by + bh * (1.0 - sp), bw_in, bh * sp, col_sh);
            }
            if (plabels < 64) {
                plabels++;
                int dist = (int)((d + 50.0) / 100.0);
                if (g_esp_name && !simp && d <= nmax) {
                    const char *tag = pl->dbno ? "DOWN" : (!pl->bot_known ? "?" : (pl->bot ? "BOT" : ""));
                    const char *nm = (!g_streamer && pl->named && pl->name[0]) ? pl->name : (pl->bot ? "Bot" : "Player");
                    int pos = tag[0] ? snprintf(label, sizeof label, "%s [%s]", nm, tag) : snprintf(label, sizeof label, "%s", nm);
                    if (g_esp_kills && !g_streamer && pl->kills_ok && pos > 0 && pos < (int)sizeof label - 10)
                        pos += snprintf(label + pos, sizeof label - (size_t)pos, " %dK", pl->kills);
                    c_text_ex(label, sx, y - (g_clean_lbl ? 14.0 : 10.0) * S, 0.92 * S, c, shd, 1, 1);
                }
                double bot_off = 12.0 * S;
                if (g_esp_wpn && !simp && d <= wpnmax && pl->wpn_nm[0]) {
                    c_text_ex(pl->wpn_nm, sx, y + h + bot_off, 0.86 * S, rc2, shd, 1, 1);
                    if (g_clean_lbl) bot_off += 14.0 * S;
                }
                if (g_esp_dist_lbl) {
                    char dbuf[16];
                    snprintf(dbuf, sizeof dbuf, "%dm", dist);
                    if (g_clean_lbl)
                        c_text_ex(dbuf, sx, y + h + bot_off, 0.84 * S, wtx, shd, 1, 1);
                    else
                        c_text_ex(dbuf, x + w + 6.0 * S, y + h - 6.0 * S, 0.84 * S, wtx, shd, 0, 1);
                }
            }
            drawn++;
        }
    }

    if (g_esp_chest && (g_esp_filter == 0 || g_esp_filter == 1)) {      // chests: sorted nearest-first up to World Max Dist
        LC un = { 1.00f, 0.85f, 0.20f, 1.0f }, op = { 0.55f, 0.55f, 0.55f, 0.85f };
        int corder[48]; double cd2[48]; int cn = 0;
        double wmax2 = wmax * wmax;
        for (int i = 0; i < g_ncont; i++) {
            double dx = g_cont[i].x - g_cam_loc[0], dy = g_cont[i].y - g_cam_loc[1], dz = g_cont[i].z - g_cam_loc[2];
            double d2 = dx*dx + dy*dy + dz*dz;
            if (d2 > wmax2) continue;
            int j = cn;
            while (j > 0 && cd2[j - 1] > d2) {
                if (j < 48) { corder[j] = corder[j - 1]; cd2[j] = cd2[j - 1]; }
                j--;
            }
            if (j < 48) { corder[j] = i; cd2[j] = d2; if (cn < 48) cn++; }
        }
        int cl = 0;
        for (int oi = 0; oi < cn; oi++) {
            Cont *ct = &g_cont[corder[oi]];
            int opened = ct->open || was_visited(ct->obj);
            if (!opened && fast_ok(ct->obj + 0xd1a, 1) && ((*(volatile uint8_t *)(ct->obj + 0xd1a) >> 4) & 1)) {
                opened = 1; ct->open = 1;
            }
            if (opened && !g_show_opened) continue;
            double d = __builtin_sqrt(cd2[oi]);
            double sx, sy;
            if (!esp_project(ct->x, ct->y, ct->z + 40.0, sw, sh, &sx, &sy)) continue;
            if (!(sx > -200.0 && sx < sw + 200.0 && sy > -200.0 && sy < sh + 200.0)) continue;
            double hh = 4500.0 / (d > 150.0 ? d : 150.0);
            if (hh < 10.0) hh = 10.0; if (hh > 56.0) hh = 56.0;
            hh *= S;
            double ww = hh * 1.1;
            c_box(sx - ww / 2, sy - hh / 2, ww, hh, 1.6 * S, opened ? op : un);
            if (!opened && cl < 32) {
                cl++;
                snprintf(label, sizeof label, "Chest %dm", (int)((d + 50.0) / 100.0));
                c_text_ex(label, sx, sy - hh / 2 - 10.0 * S, 0.84 * S, un, shd, 1, 1);
            }
            drawn++;
        }
    }

    if (g_esp_ammo && (g_esp_filter == 0 || g_esp_filter == 2)) {
        LC ac = { 0.30f, 0.98f, 0.52f, 1.0f };
        int al = 0;
        for (int i = 0; i < g_nammo && al < 28; i++) {
            double dx = g_ammo[i].x - g_cam_loc[0], dy = g_ammo[i].y - g_cam_loc[1], dz = g_ammo[i].z - g_cam_loc[2];
            double d = __builtin_sqrt(dx*dx + dy*dy + dz*dz);
            if (d > wmax) continue;
            double sx, sy;
            if (!esp_project(g_ammo[i].x, g_ammo[i].y, g_ammo[i].z + 25.0, sw, sh, &sx, &sy)) continue;
            if (!(sx > -120.0 && sx < sw + 120.0 && sy > -120.0 && sy < sh + 120.0)) continue;
            c_box(sx - 6.0 * S, sy - 6.0 * S, 12.0 * S, 12.0 * S, 1.5 * S, ac);
            if (al < 20) {
                snprintf(label, sizeof label, "Ammo %dm", (int)((d + 50.0) / 100.0));
                c_text_ex(label, sx, sy - 14.0 * S, 0.80 * S, ac, shd, 1, 1);
            }
            al++; drawn++;
        }
    }

    if (g_esp_drop && (g_esp_filter == 0 || g_esp_filter == 3)) {
        LC dc = { 0.95f, 0.28f, 1.00f, 1.0f };
        double dmax = wmax > 150000.0 ? wmax : 150000.0;
        for (int i = 0; i < g_ndrop && i < 24; i++) {
            double dx = g_drops[i].x - g_cam_loc[0], dy = g_drops[i].y - g_cam_loc[1], dz = g_drops[i].z - g_cam_loc[2];
            double d = __builtin_sqrt(dx*dx + dy*dy + dz*dz);
            if (d > dmax) continue;
            double sx, sy;
            if (!esp_project(g_drops[i].x, g_drops[i].y, g_drops[i].z + 80.0, sw, sh, &sx, &sy)) continue;
            if (!(sx > -200.0 && sx < sw + 200.0 && sy > -200.0 && sy < sh + 200.0)) continue;
            double tx, ty;
            if (esp_project(g_drops[i].x, g_drops[i].y, g_drops[i].z + 1800.0, sw, sh, &tx, &ty) && ty > -200.0 && ty < sh + 200.0)
                c_line(sx, sy - 12 * S, tx, ty, 2.0 * S, dc);
            c_corner_box(sx - 16 * S, sy - 16 * S, 32 * S, 32 * S, 2.2 * S, dc);
            snprintf(label, sizeof label, "%s %dm", g_drops[i].nm, (int)((d + 50.0) / 100.0));
            c_text_ex(label, sx, sy - 24.0 * S, 0.90 * S, dc, shd, 1, 1);
            drawn++;
        }
    }

    if (g_esp_loot && g_esp_filter == 0) {
        static const LC RAR_C[7] = {
            { 0.72f, 0.74f, 0.78f, 1.0f }, // 0 Common
            { 0.25f, 0.92f, 0.36f, 1.0f }, // 1 Uncommon
            { 0.22f, 0.62f, 1.00f, 1.0f }, // 2 Rare
            { 0.74f, 0.32f, 1.00f, 1.0f }, // 3 Epic
            { 1.00f, 0.74f, 0.16f, 1.0f }, // 4 Legendary
            { 1.00f, 0.92f, 0.40f, 1.0f }, // 5 Mythic
            { 0.30f, 1.00f, 0.92f, 1.0f }, // 6 Exotic/Transcendent
        };
        double lmax = (double)g_loot_dist * 100.0;
        if (lmax < 2000.0) lmax = 2000.0;
        int ll = 0;
        for (int i = 0; i < g_nloot && ll < 32; i++) {
            Ent *le = &g_loot[i];
            if ((int)le->rar < g_loot_min_rar) continue;
            if (le->kind == 1 && !g_loot_wpn) continue;
            if (le->kind == 2 && !g_loot_heal) continue;
            if (fast_ok(le->obj + 0x284, 1) && ((*(volatile uint8_t *)(le->obj + 0x284) >> 2) & 1)) continue;
            double dx = le->x - g_cam_loc[0], dy = le->y - g_cam_loc[1], dz = le->z - g_cam_loc[2];
            double d = __builtin_sqrt(dx*dx + dy*dy + dz*dz);
            if (d > lmax) continue;
            double sx, sy;
            if (!esp_project(le->x, le->y, le->z + 18.0, sw, sh, &sx, &sy)) continue;
            if (!(sx > -120.0 && sx < sw + 120.0 && sy > -120.0 && sy < sh + 120.0)) continue;
            LC lc = RAR_C[le->rar < 7 ? le->rar : 0];
            c_fill_round(sx - 3.5 * S, sy - 3.5 * S, 7.0 * S, 7.0 * S, 2.5 * S, lc);
            snprintf(label, sizeof label, "%s %dm", le->nm, (int)((d + 50.0) / 100.0));
            c_text_ex(label, sx, sy - 12.0 * S, 0.78 * S, lc, shd, 1, 1);
            ll++; drawn++;
        }
    }
    (void)labels;
    g_esp_cv = 0;
}

static void do_goto_cannon(void) {
    find_super_off();
    uint64_t pawn = get_pawn(); if (!pawn) { logf_("gotocannon: no pawn"); return; }
    double me[3]; get_vec(pawn, A_FN_GETLOC, me);
    scan_world(1);
    if (!g_ncann) { logf_("gotocannon: no cannon actor found");  return; }
    uint64_t myveh = get_vehicle(pawn);
    int b = -1; double bs = 1e300, bd = 0;
    // Nearest cannon ON THE SAME LEVEL. Straight 3D distance used to pick a prop 3000 uu below the island as
    // "nearest"; a vertical difference now counts 4x, the cannon we are riding is never a destination, and
    // anything under the floor is ignored. Every candidate is logged so a wrong pick can be diagnosed.
    logf_("gotocannon: %d cannons, riding %lx", g_ncann, myveh);
    for (int i = 0; i < g_ncann; i++) {
        if (!plausible(g_cann[i].obj) || (rd64(g_cann[i].obj + 8) & 0x18000)) continue;
        if (g_cann[i].z < -2500.0) continue;                         // under the island floor
        double dx = g_cann[i].x - me[0], dy = g_cann[i].y - me[1], dz = g_cann[i].z - me[2];
        double d = __builtin_sqrt(dx*dx + dy*dy + dz*dz);
        double score = dx*dx + dy*dy + dz*dz * 4.0;
        if (g_cann[i].obj == myveh) score += 1e15;                   // current ride is not a destination
        char cn[96] = "?"; class_name(rd64(g_cann[i].obj + OBJ_CLASS), cn, sizeof cn);
        logf_("  #%d %lx %s %.0f uu (dz %.0f)", i, g_cann[i].obj, cn, d, dz);
        if (score < bs) { bs = score; b = i; bd = d; }
    }
    if (b < 0) { logf_("gotocannon: no usable cannon");  return; }
    fly_gravity(0, 0); fly_nograv_all(1); fly_noclip_all();
    g_tn = 1; g_ti = 0; g_tphase = 0; g_topen = 0; g_tskip = 0; g_tret = 0; g_tmode = 1;
    g_tour[0][0] = g_cann[b].x; g_tour[0][1] = g_cann[b].y; g_tour[0][2] = g_cann[b].z;
    g_tobj[0] = 0; g_tcls[0] = 0;
    g_tauto = 1; g_tnext = now_ms(); g_flypos_ok = 0; g_flyn = 0; g_have_good = 0; g_tpawn = pawn; g_hover_ok = 0;
    rotation_forget(); g_reseat_n = 0; g_reseat_next = 0;
    logf_("gotocannon: flying to %lx at %.0f %.0f %.0f (%.0f uu)", g_cann[b].obj,
          g_cann[b].x, g_cann[b].y, g_cann[b].z, bd);
}

static int ui_resolve(void) {
    if (g_ps_state) return g_ps_state > 0;
    g_ps_state = -1;
    g_ps_name = find_fname_index("PrintString");
    if (!g_ps_name) { logf_("ui: no PrintString name"); return 0; }
    g_ps_fn = find_object_with_name(g_ps_name, "Function");
    if (!g_ps_fn) { logf_("ui: PrintString UFunction not found (name %u)", g_ps_name); return 0; }
    g_ps_key = g_pc ? (uint32_t)frd64(g_pc + OBJ_NAME) : 0;
    if (!g_ps_key) g_ps_key = g_ps_name;
    g_ps_state = 1;
    logf_("ui: PrintString %lx key %u", g_ps_fn, g_ps_key);
    ui_unlock_messages();
    return 1;
}

static void ui_msg(const char *s, int number, float dur, float r, float g, float b) {
    int n = 0;
    while (s[n] && n < 760) { g_ui_wbuf[n] = (uint16_t)(uint8_t)s[n]; n++; }
    g_ui_wbuf[n] = 0;
    if (!g_ps_key) g_ps_key = g_ps_name;
    uint8_t p[0x40] __attribute__((aligned(16))); memset(p, 0, sizeof p);
    *(uint64_t *)(p + 0x00) = g_pc;                                   // WorldContextObject
    *(uint64_t *)(p + 0x08) = (uint64_t)g_ui_wbuf;                    // InString (FString data)
    *(int32_t *)(p + 0x10) = n + 1;                                   // Num
    *(int32_t *)(p + 0x14) = 800;                                     // Max
    p[0x18] = 1;                                                      // bPrintToScreen
    p[0x19] = 0;                                                      // bPrintToLog
    *(float *)(p + 0x1c) = r; *(float *)(p + 0x20) = g; *(float *)(p + 0x24) = b; *(float *)(p + 0x28) = 1.0f;
    *(float *)(p + 0x2c) = dur;                                       // Duration
    *(int32_t *)(p + 0x30) = (int32_t)g_ps_key;                       // Key (FName index)
    *(int32_t *)(p + 0x34) = number;                                  // Key (FName number)
    call_pe2(g_pc, g_ps_fn, p);
    g_ps_calls++;
    g_ps_ok = 1;
}

static void ui_refresh(void) {
    if (!ui_resolve()) return;
    if (!g_pc && !resolve_pc()) { if (g_ps_calls == 0) logf_("ui: no PlayerController for PrintString"); return; }
    if (g_mtab < 0 || g_mtab >= MENU_TABS) g_mtab = 0;
    int count = MENU_TAB_COUNTS[g_mtab];
    const MenuItem *items = MENU_TAB_LISTS[g_mtab];
    char txt[900]; int n = 0;
    n += snprintf(txt + n, sizeof txt - n, "#Get Smackd [%s]  %d/%d\n", MENU_TAB_NAMES[g_mtab], g_msel + 1, count);
    for (int i = 0; i < count && n < (int)sizeof txt - 90; i++) {
        char bdg[28]; int st = 0;
        menu_format_badge(&items[i], bdg, sizeof bdg, &st);
        n += snprintf(txt + n, sizeof txt - n, "%c %s: %s\n", i == g_msel ? '>' : ' ', items[i].label, bdg);
    }
    n += snprintf(txt + n, sizeof txt - n, "L1/R1 tab  UP/DN move  L/R adj  X toggle  O close");
    ui_msg(txt, 0, 0.9f, 1.0f, 1.0f, 1.0f);
    if (g_cannon_paused && g_need_cannon) ui_msg("PAUSED - get in a cannon", 1, 1.2f, 1.0f, 0.35f, 0.35f);
}

static uint64_t find_hud(void) {
    if (!g_pc && !resolve_pc()) return g_hud_obj;
    const uint64_t offs[3] = { 0x318, 0x328, 0x308 };
    for (int i = 0; i < 3; i++) {
        uint64_t h = frd64(g_pc + offs[i]);            // frd64: a stale controller must never fault here
        if (!plausible(h)) continue;
        uint64_t cls = frd64(h + OBJ_CLASS);
        if (g_hud_cls && is_sub_of(cls, g_hud_cls)) {
            if (h != g_hud_obj) {                       // lobby HUD is replaced when the match starts
                char nm[64] = "?";
                class_name(cls, nm, sizeof nm);
                logf_("ui: hud %lx (%s) at pc+%lx canvas %lx", h, nm, offs[i], frd64(h + g_canvas_off));
                g_hud_obj = h;
            }
            return h;
        }
    }
    return g_hud_obj;
}

static void ui_stats_log(void);
static int install_hud_hook(void);
static int g_hud_hooked;
static uint64_t g_hud_vt;
static void ui_tick(void) {
    static uint64_t last = 0;
    uint64_t t = now_ms();
    static int first = 0;
    if (!first) { first = 1; logf_("ui: first tick (pc %lx eng %lx)", g_pc, g_eng); }
    if (t - last < 5000) return;              // diagnostics + resource resolution on the game thread
    last = t;
    int have_pc = resolve_pc();               // the controller is replaced when a match loads
    if (have_pc) find_hud();                  // keep g_hud_obj in sync with pc->MyHUD
    if (!g_font) g_font = find_font();
    if (have_pc && (!g_hud_hooked || (g_hud_obj && frd64(g_hud_obj) != g_hud_vt)) && (ui_wanted() || ui_mark()))
        install_hud_hook();
    if (have_pc) {
        resolve_extras();                     // IsAlreadySearched + ExecuteConsoleCommand (name lookup, once)
        if (g_perf_pc != g_pc) {
            fly_forget();                     // the old world's pawn/cannon no longer exist
            g_perf_pc = g_pc;
        }
    }
    ui_stats_log();
}

static int ui_canvas_self(uint64_t self) {
    if (!self) return 0;
    if (!g_canvas_cls) {
        uint32_t idx = find_fname_index("canvas");
        if (idx) g_canvas_cls = find_object_with_name(idx, "Class");
        if (!g_canvas_cls) { g_canvas_cls = 1; return 0; }
    }
    if (g_canvas_cls == 1) return 0;
    return frd64(self + OBJ_CLASS) == g_canvas_cls;
}

// ---- v30: draw from AHUD::PostRender, the only live canvas in this title ---------------------------------
// Established from the live RAM dump (ps4-unreal-dumper, CUSA07022):
//   * GameEngine->GameViewport + 0x28 is the FViewportClient sub-object. Its vtable slot 5 (offset 0x28) is
//     an adjustor thunk (`add rdi, -0x28; call`) into UGameViewportClient::Draw(Viewport, FCanvas*), so the
//     Draw hook forwards (self, viewport, canvas) and `canvas` really is the frame's FCanvas*.
//   * Inside Draw the engine stores the frame UCanvas* into AHUD::Canvas (hud+0x2b8) and immediately calls
//     HUD vtable slot 0x788 = AHUD::PostRender; that function itself tests `[hud+0x2b8] != 0`.
//   * The engine binds the FCanvas* to the UCanvas at UCanvas+0x2e0 (`mov [ucanvas+0x2e0], rdx` at
//     0x2600010 and 0x2601fdc).
// PostRender is therefore the one place per frame where a live, engine-bound UCanvas exists. The shipped
// HUD is UMG (ReceiveDrawHUD is never dispatched: v27) and on-screen messages are compiled out (v28), so
// this is the render slot to use. We hook the live HUD's vtable entry, call the original (which queues the
// HUD's own canvas items), then draw into AHUD::Canvas; the engine flushes that canvas after Draw.
// The GVC::Draw hook stays installed as a diagnostic and as a fallback renderer if PostRender is missed.
#define GVC_DRAW_SLOT   0x28              // FViewportClient vtable slot 5 = Draw
#define HUD_RENDER_SLOT 0x788             // AHUD vtable slot = PostRender
#define UCANVAS_FCANVAS 0x2e0             // UCanvas::Canvas (FCanvas*)
static uint64_t g_gvc = 0, g_gvc_vt = 0, g_draw_slot = 0, g_draw_orig = 0;
static int g_draw_hooked = 0;
static uint64_t g_draw_frames = 0, g_draw_canvas = 0, g_draw_nodraw = 0, g_draw_t0 = 0;
static uint64_t g_hud_slot = 0, g_hud_orig = 0, g_hud_cv = 0, g_hud_frames = 0, g_post_ok = 0;
typedef struct { uint64_t vt, slot, orig; } HudPatch;
static HudPatch g_hpat[8]; static int g_nhpat = 0;
static uint64_t hud_orig_of(uint64_t vt) {
    for (int i = 0; i < g_nhpat && i < 8; i++) if (g_hpat[i].vt == vt) return g_hpat[i].orig;
    return 0;
}
static int patch_bytes(uint64_t at, const void *src, uint64_t n) {
    uint64_t first = at & ~0xfffULL, last = (at + n - 1) & ~0xfffULL;
    void *st = 0, *en = 0; int p1 = 0, p2 = 0;
    if (!n) return 1;
    if (sceKernelQueryMemoryProtection((void *)first, &st, &en, &p1) != 0) return 0;
    if (last != first && sceKernelQueryMemoryProtection((void *)last, &st, &en, &p2) != 0) return 0;
    if (sceKernelMprotect((void *)first, (size_t)(last - first + 0x1000), 0x7) != 0) return 0;
    memcpy((void *)at, src, (size_t)n);
    sceKernelMprotect((void *)first, 0x1000, p1);                    // exact original flags per page
    if (last != first) sceKernelMprotect((void *)last, 0x1000, p2);
    return 1;
}
static int patch_qword(uint64_t slot, uint64_t value, uint64_t *out_old) {
    uint64_t old = *(volatile uint64_t *)slot;
    if (!patch_bytes(slot, &value, 8)) return 0;
    if (out_old) *out_old = old;
    return 1;
}
static int g_hud_fail = 0;
static volatile int g_rendering = 0;

typedef void (*gvc_draw_t)(void *self, void *viewport, void *canvas);   // Draw(FViewport*, FCanvas*)
typedef void (*hud_render_t)(void *self);                               // AHUD::PostRender()

static int ui_wanted(void) { return g_menu || (g_ingame && hud_draw_wanted_any()) || (g_cannon_paused && g_need_cannon) || (!g_streamer && (g_wm_on || g_feat_list)); }
static int ui_mark(void) { return !g_streamer && g_wm_on; }

static void draw_watermark(uint64_t cv) {
    int sw, sh; get_cv_size(cv, &sw, &sh);
    double S = sw / 1920.0; if (S < 0.5) S = 0.5; if (S > 2.0) S = 2.0;
    ThemePal pal; menu_theme_pal(&pal);
    LC ac = g_rainbow ? rainbow_lc() : pal.p1;
    LC bg = { 0.036f, 0.044f, 0.074f, 0.92f };
    LC wtx = { 1, 1, 1, 1 }, shd = { 0, 0, 0, 0.95f };
    char txt[64];
    if (g_fps_show) snprintf(txt, sizeof txt, "#Get Smackd  |  %s  |  %d FPS", BUILD_VER, g_live_fps);
    else snprintf(txt, sizeof txt, "#Get Smackd  |  %s", BUILD_VER);
    double bw = (g_fps_show ? 336.0 : 240.0) * S, bh = 30.0 * S, r = 7.0 * S;
    double bx = ((double)sw - bw) * ((double)g_wm_x / 100.0);
    double by = ((double)sh - bh) * ((double)g_wm_y / 100.0);
    if (bx < 8.0 * S) bx = 8.0 * S; if (bx + bw > sw - 8.0 * S) bx = sw - bw - 8.0 * S;
    if (by < 8.0 * S) by = 8.0 * S; if (by + bh > sh - 8.0 * S) by = sh - bh - 8.0 * S;
    c_fill_round(bx, by, bw, bh, r, bg);
    c_fill_round(bx + 6.0 * S, by, bw - 12.0 * S, 3.0 * S, 1.5 * S, ac);
    c_box_round(bx, by, bw, bh, r, 1.2 * S, pal.border);
    c_text_ex(txt, bx + bw * 0.5, by + bh * 0.5 + 1.0 * S, 0.90 * S, wtx, shd, 1, 1);
}

static void draw_feature_list(uint64_t cv) {
    if (!g_feat_list || g_streamer) return;
    int sw, sh; get_cv_size(cv, &sw, &sh);
    double S = sw / 1920.0; if (S < 0.5) S = 0.5; if (S > 2.0) S = 2.0;

    static char fbuf[32][36];
    int nf = 0;
    #define ADD_F(fmt, ...) do { if (nf < 32) { snprintf(fbuf[nf], 36, fmt, ##__VA_ARGS__); nf++; } } while (0)
    if (g_aim)         ADD_F("%sAimbot (%s)", g_aim_mode ? "Silent " : "", AIM_KEY_NAMES[g_aim_key % AIM_KEYS]);
    if (g_silent && !(g_aim && g_aim_mode == 1)) ADD_F("Silent Aim (%d deg)", g_silent_fov);
    if (g_pk_mod)      ADD_F("Pickaxe %.1fx", g_pk_mult / 10.0);
    if (g_autopk)      ADD_F("Auto Pickaxe");
    if (g_wpn_rate != 100) ADD_F("Wpn Rate %d%%", g_wpn_rate);
    if (g_veh_fly)     ADD_F("Vehicle Fly");
    if (g_autodoor)    ADD_F("Auto Doors");
    if (g_autopick)    ADD_F("Auto Pickup");
    if (g_inst_revive) ADD_F("Auto Revive");
    if (g_triggerbot)  ADD_F("Triggerbot");
    if (g_spinbot)     ADD_F("Spinbot (%d)", g_spinbot_spd);
    if (g_no_recoil)   ADD_F("No Recoil");
    if (g_no_spread)   ADD_F("No Spread");
    if (g_autofire)    ADD_F("Auto-Fire");
    if (g_ads_air)     ADD_F("ADS Mid-Air");
    if (g_esp_plr)     ADD_F("Player ESP");
    if (g_esp_box)     ADD_F("Box ESP");
    if (g_esp_fill)    ADD_F("Filled Box");
    if (g_rainbow)     ADD_F("Rainbow ESP");
    if (g_esp_skel)    ADD_F("Skeleton");
    if (g_esp_chams)   ADD_F("Chams (%s)", g_esp_chams == 1 ? "Outline" : (g_esp_chams == 2 ? "Glow" : "Wire"));
    if (g_esp_hp)      ADD_F("Health Bars");
    if (g_esp_wpn)     ADD_F("Weapon ESP");
    if (g_esp_kills)   ADD_F("Kill Count");
    if (g_fov_chg)     ADD_F("Cam FOV (%d)", g_fov_chg);
    if (g_fps_unlock)  ADD_F("FPS %s", g_fps_unlock == 1 ? "120" : "Unlimited");
    if (g_fps_boost)   ADD_F("FPS %s", g_fps_boost == 2 ? "Ultra" : "Boost");
    if (g_fps_shadows) ADD_F("No Shadows");
    if (g_fps_foliage) ADD_F("No Grass");
    if (g_esp_chest)   ADD_F("Chest ESP");
    if (g_esp_ammo)    ADD_F("Ammo ESP");
    if (g_esp_drop)    ADD_F("Drop ESP");
    if (g_esp_loot)    ADD_F("Loot ESP");
    if (g_esp_veh)     ADD_F("Vehicle ESP");
    if (g_esp)         ADD_F("Cannon ESP");
    if (g_player_fly)  ADD_F("Player Fly (%d)", g_fly_spd);
    if (g_size_pct != 100) ADD_F("Scale (%d%%)", g_size_pct);
    if (g_self_hidden) ADD_F("Hide Pawn");
    if (g_fast_build)  ADD_F("Fast Build");
    if (g_turn_pct != 100) ADD_F("Turn %d%%", g_turn_pct);
    if (g_skin_swapped)ADD_F("Skin Swap");
    if (g_aura)        ADD_F("Chest Aura");
    #undef ADD_F
    if (!nf) return;

    // Sort longest string to shortest for clean cascading arraylist silhouette
    for (int i = 0; i < nf - 1; i++) {
        for (int j = i + 1; j < nf; j++) {
            if (strlen(fbuf[j]) > strlen(fbuf[i])) {
                char tmp[36]; memcpy(tmp, fbuf[i], 36); memcpy(fbuf[i], fbuf[j], 36); memcpy(fbuf[j], tmp, 36);
            }
        }
    }
    int max_show = 8;
    if (nf > max_show) {
        int extra = nf - (max_show - 1);
        snprintf(fbuf[max_show - 1], 36, "+%d more active", extra);
        nf = max_show;
    }
    ThemePal pal; menu_theme_pal(&pal);
    LC ac = g_rainbow ? rainbow_lc() : pal.p1;
    LC ac2 = pal.p2;
    LC bg = { 0.032f, 0.040f, 0.068f, 0.88f }, wtx = { 0.96f, 0.98f, 1.0f, 1.0f }, shd = { 0, 0, 0, 0.95f };
    double row_h = 25.0 * S, r = 5.0 * S;
    int right_align = (g_fl_x >= 50);
    double ax = ((double)sw - 24.0 * S) * ((double)g_fl_x / 100.0) + 12.0 * S;
    double ay = ((double)sh - nf * row_h - 16.0 * S) * ((double)g_fl_y / 100.0) + 8.0 * S;
    if (g_ingame && g_fl_x >= 60 && g_fl_y < 42 && ay < (double)sh * 0.42) ay = (double)sh * 0.42;
    if (!g_ingame && g_fl_y < 14 && ay < (double)sh * 0.13) ay = (double)sh * 0.13;
    if (ay < 8.0 * S) ay = 8.0 * S;
    if (ay + nf * row_h > sh - 8.0 * S) ay = sh - nf * row_h - 8.0 * S;
    for (int i = 0; i < nf; i++) {
        int ln = (int)strlen(fbuf[i]);
        double pw = (24.0 + ln * 8.6) * S;
        double rx = right_align ? (ax - pw) : ax;
        if (rx < 10.0 * S) rx = 10.0 * S;
        if (rx + pw > sw - 12.0 * S) rx = sw - pw - 12.0 * S;
        double ry = ay + i * row_h;
        c_fill_round(rx, ry, pw, row_h - 2.0 * S, r, bg);
        c_fill_round(right_align ? (rx + pw - 3.5 * S) : rx, ry + 2.0 * S, 3.5 * S, row_h - 6.0 * S, 1.5 * S, (i & 1) ? ac2 : ac);
        c_text_ex(fbuf[i], rx + (right_align ? 10.0 : 12.0) * S, ry + (row_h - 2.0 * S) * 0.5, 0.84 * S, wtx, shd, 0, 1);
    }
}

static void fps_sample_tick(int from_umg) {
    static uint64_t fps_t0 = 0; static int fps_cnt = 0;
    uint64_t ft = now_ms();
    if (!from_umg && g_umg_paint_ms && (ft - g_umg_paint_ms) < 250) return;
    fps_cnt++;
    if (!fps_t0) fps_t0 = ft;
    else if (ft - fps_t0 >= 500) {
        g_live_fps = (int)((fps_cnt * 1000ULL) / (ft - fps_t0));
        fps_cnt = 0; fps_t0 = ft;
    }
}
static void umg_detach(void) {
    if (g_umg_w && plausible(g_umg_w) && actor_alive(g_umg_w)) {
        if (writable(g_umg_w + 0x2b0, 1))
            *(volatile uint8_t *)(g_umg_w + 0x2b0) &= ~0x03;
        int pc_ok = (g_umg_pc && plausible(g_umg_pc) && actor_alive(g_umg_pc) &&
                     plausible(frd64(g_umg_pc + OBJ_OUTER)) && (!g_endplay_ms || now_ms() - g_endplay_ms > 1500));
        if (pc_ok && readable(0x11beb3b0ULL, 8) && fn_matches(0x11beb3b0ULL, g_umg_w))
            call_pe(g_umg_w, 0x11beb3b0ULL);            // Widget::RemoveFromParent
        if (pc_ok && readable(0x11c10360ULL, 8) && fn_matches(0x11c10360ULL, g_umg_w))
            call_pe(g_umg_w, 0x11c10360ULL);            // UserWidget::RemoveFromViewport
    }
    g_umg_w = 0; g_umg_pc = 0; g_umg_paint_ms = 0;
}
static void umg_ensure(void) {
    if (g_umg_w) umg_detach();
}

// ---- v161 Dear ImGui <-> C Bridge Implementation ---------------------------------------------------------
static void pad_install_tapout(void);
static void request(const Fn *f);
static void share_options_poll_gt(void) {
    static int s_was_down = 0;
    if (!g_pc || !plausible(g_pc) || !actor_alive(g_pc)) { s_was_down = 0; return; }
    if (!g_fn_sp_l) g_fn_sp_l = find_fname_index("Gamepad_Special_Left");
    if (!g_fn_sp_r) g_fn_sp_r = find_fname_index("Gamepad_Special_Right");
    if (!g_fn_sp_l || !g_fn_sp_r || !readable(g_fn_iskeydown, 8) || !fn_matches(g_fn_iskeydown, g_pc)) return;
    uint8_t pr1[0x20] __attribute__((aligned(16))); memset(pr1, 0, sizeof pr1);
    *(uint32_t *)pr1 = g_fn_sp_l;
    call_pe2(g_pc, g_fn_iskeydown, pr1);
    uint8_t pr2[0x20] __attribute__((aligned(16))); memset(pr2, 0, sizeof pr2);
    *(uint32_t *)pr2 = g_fn_sp_r;
    call_pe2(g_pc, g_fn_iskeydown, pr2);
    int down = (pr1[0x18] && pr2[0x18]) ? 1 : 0;
    if (down && !s_was_down && g_open_bind == 0) {
        g_menu = !g_menu; g_msel = 0; g_mscroll = 0; g_menu_since = now_ms();
        if (g_menu) pad_install_tapout();
        else { g_tapout_until = now_ms() + 350; logf_("tapout: %u neutralised reads", g_pad_neutralised); }
        logf_("menu: %s (Share+Options)", g_menu ? "open" : "close");
    }
    s_was_down = down;
}

int fn_check_share_options(void) {
    uint32_t b = g_pad_buttons;
    return ((b & ORBIS_PAD_BUTTON_OPTIONS) && (b & (ORBIS_PAD_BUTTON_TOUCH_PAD | 0x80000000u))) ? 1 : 0;
}

void fn_call_pe2(uint64_t obj, uint64_t fn, void *params) { call_pe2(obj, fn, params); }
int  fn_readable(uint64_t addr, uint64_t sz) { return readable(addr, sz); }
int  fn_obj_matches(uint64_t fn, uint64_t obj) { find_super_off(); return fn_matches(fn, obj); }
uint64_t fn_find_object(const char *name, const char *cls) { return find_object_by_text(name, cls); }
uint64_t fn_get_pc(void) { return g_pc; }
uint64_t fn_get_eng(void) { return g_eng; }
uint64_t fn_get_font(void) { return g_font; }
uint64_t fn_get_cfn_text(void) { return g_cfn_text; }
void fn_get_cv_size(uint64_t cv, int *sw, int *sh) { get_cv_size(cv, sw, sh); }
void fn_log(const char *msg) { logf_("%s", msg ? msg : ""); }
void fn_set_pad_ui(uint32_t buttons, float lx, float ly) { (void)buttons; (void)lx; (void)ly; }

void fn_enemy_hud_stats(int *near_cnt, int *vis_cnt, int *closest_m) {
    double pmax = g_esp_plr_dist ? (double)g_esp_plr_dist * 100.0 : 2500000.0;
    if (g_esp_plr_dist && pmax < 5000.0) pmax = 5000.0;
    double pmax2 = pmax * pmax;
    int nc = 0, vc = 0; float bd2 = 1e30f;
    for (int i = 0; i < g_nplr; i++) {
        Plr *p2 = &g_plr[i];
        if (!p2->have || !p2->alive || p2->local) continue;
        if (g_team_check && same_team(p2)) continue;
        if (p2->d2 > 0.0f && (double)p2->d2 <= pmax2) {
            nc++;
            if (p2->vis_ok && p2->vis) vc++;
            if (p2->d2 < bd2) bd2 = p2->d2;
        }
    }
    if (near_cnt) *near_cnt = nc;
    if (vis_cnt) *vis_cnt = vc;
    if (closest_m) *closest_m = nc > 0 ? (int)((__builtin_sqrt((double)bd2) + 50.0) / 100.0) : 0;
}

int fn_collect_esp_players(uint64_t cv, int sw, int sh, FnEspPlr *out, int max_n) {
    (void)cv;
    if (!g_esp_plr || !g_cam_ok || !out || max_n <= 0) return 0;
    double pmax = g_esp_plr_dist ? (double)g_esp_plr_dist * 100.0 : 2500000.0;
    if (g_esp_plr_dist && pmax < 5000.0) pmax = 5000.0;
    double skmax = g_skel_dist ? (double)g_skel_dist * 100.0 : pmax;
    double arrmax = g_arrow_dist ? (double)g_arrow_dist * 100.0 : pmax;
    double simpmax = g_simp_dist ? (double)g_simp_dist * 100.0 : 1e12;
    double pmax2 = pmax * pmax;
    double S = sw / 1920.0; if (S < 0.5) S = 0.5; if (S > 2.0) S = 2.0;

    int order[64], nord = 0;
    for (int i = 0; i < g_nplr; i++) {
        Plr *p2 = &g_plr[i];
        if (!p2->have || !p2->alive || p2->local) continue;
        if (g_team_check && same_team(p2)) continue;
        if (p2->d2 > 0.0f && (double)p2->d2 > pmax2) continue;
        int j = nord;
        while (j > 0 && g_plr[order[j - 1]].d2 > p2->d2) { if (j < 64) order[j] = order[j - 1]; j--; }
        if (j < 64) { order[j] = i; if (nord < 64) nord++; }
    }

    static uint64_t fn_comp_loc = 0;
    int count = 0, skels = 0, mesh_live = 0;
    for (int oi = 0; oi < nord && count < max_n; oi++) {
        Plr *pl = &g_plr[order[oi]];
        int pw_live = plausible(pl->pawn) && actor_alive(pl->pawn);
        double lp[3] = { pl->x, pl->y, pl->z };
        if (pw_live) {
            double rp[3];
            if (actor_pos_mem(pl->pawn, rp) && in_world(rp[0], rp[1], rp[2])) {
                lp[0] = rp[0]; lp[1] = rp[1]; lp[2] = rp[2];
            }
        }
        double hh_cap = 88.0;
        uint64_t cap = (pw_live && fast_ok(pl->pawn + 0x2f8, 8)) ? frd64(pl->pawn + 0x2f8) : 0;
        if (plausible(cap) && fast_ok(cap + 0x57c, 4)) {
            float ch = *(volatile float *)(cap + 0x57c);
            if (ch >= 35.0f && ch <= 130.0f) hh_cap = (double)ch;
        }
        uint64_t mesh = (pw_live && fast_ok(pl->pawn + ACTOR_MESH, 8)) ? frd64(pl->pawn + ACTOR_MESH) : 0;
        int mesh_ok = plausible(mesh) && actor_alive(mesh);
        double mc[3] = { 0, 0, 0 }; int have_mc = 0;
        if (mesh_ok && mesh_live < 24) {
            if (!fn_comp_loc && readable(0x1189f468ULL, 8) && fn_matches(0x1189f468ULL, mesh)) fn_comp_loc = 0x1189f468ULL;
            if (fn_comp_loc && fn_matches(fn_comp_loc, mesh)) {
                uint8_t mr[0x20] __attribute__((aligned(16))); memset(mr, 0, sizeof mr);
                call_pe2(mesh, fn_comp_loc, mr);
                double *mv = (double *)mr;
                if (mv[0] == mv[0] && mv[1] == mv[1] && mv[2] == mv[2] && in_world(mv[0], mv[1], mv[2]) &&
                    (mv[0] != 0.0 || mv[1] != 0.0 || mv[2] != 0.0)) {
                    double mdx = mv[0] - lp[0], mdy = mv[1] - lp[1], mdz = (mv[2] + hh_cap) - lp[2];
                    if (mdx * mdx + mdy * mdy + mdz * mdz < 160000.0) {
                        mc[0] = mv[0]; mc[1] = mv[1]; mc[2] = mv[2];
                        lp[0] = mc[0]; lp[1] = mc[1]; lp[2] = mc[2] + hh_cap;
                        have_mc = 1;
                    }
                }
            }
        }
        double dx = lp[0] - g_cam_loc[0], dy = lp[1] - g_cam_loc[1], dz = lp[2] - g_cam_loc[2];
        double d = __builtin_sqrt(dx * dx + dy * dy + dz * dz);

        FnEspPlr ep;
        memset(&ep, 0, sizeof ep);
        ep.valid = 1;
        ep.bot = pl->bot; ep.bot_known = pl->bot_known; ep.dbno = pl->dbno;
        ep.vis = (!pl->vis_ok || pl->vis) ? 1 : 0; ep.vis_ok = pl->vis_ok;
        ep.kills = pl->kills; ep.kills_ok = pl->kills_ok;
        ep.hpk = pl->hpk; ep.hp = pl->hp; ep.hpmax = pl->hpmax; ep.sh = pl->sh; ep.shmax = pl->shmax;
        ep.dist_m = (float)(d / 100.0);
        ep.simp = (g_simp_dist > 0 && d > simpmax) ? 1 : 0;
        snprintf(ep.name, sizeof ep.name, "%s", (!g_streamer && pl->named && pl->name[0]) ? pl->name : (pl->bot ? "Bot" : "Player"));
        snprintf(ep.wpn_nm, sizeof ep.wpn_nm, "%s", pl->wpn_nm);

        if (g_arrow_esp && d <= arrmax && g_cb_ok) {
            double rx_c = dx * g_cb_r[0] + dy * g_cb_r[1] + dz * g_cb_r[2];
            double ux_c = dx * g_cb_u[0] + dy * g_cb_u[1] + dz * g_cb_u[2];
            double fx_c = dx * g_cb_f[0] + dy * g_cb_f[1] + dz * g_cb_f[2];
            double asx = 0, asy = 0;
            int in_f = (fx_c > 15.0) && esp_project_exact(lp[0], lp[1], lp[2], sw, sh, &asx, &asy) &&
                       asx > 40.0 && asx < sw - 40.0 && asy > 40.0 && asy < sh - 40.0;
            if (!in_f) {
                double sy_v = -ux_c;
                double alen = __builtin_sqrt(rx_c * rx_c + sy_v * sy_v);
                if (alen > 1e-4) { ep.off_ux = rx_c / alen; ep.off_uy = sy_v / alen; }
            }
        }
        if (d > pmax) { if (ep.off_ux != 0.0 || ep.off_uy != 0.0) { out[count++] = ep; } continue; }
        if (!g_sv_ok && g_cb_ok && (dx * g_cb_f[0] + dy * g_cb_f[1] + dz * g_cb_f[2]) < 15.0) {
            if (ep.off_ux != 0.0 || ep.off_uy != 0.0) { out[count++] = ep; }
            continue;
        }

        // Follow-Rig: live per-frame bone fetch directly in PostRender so skeletons follow player motion cleanly
        double bmax = pmax < skmax ? pmax : skmax;
        if (bmax > 25000.0) bmax = 25000.0;
        double live_head[3] = { 0, 0, 0 }, live_pelv[3] = { 0, 0, 0 };
        int have_lh = 0, have_lp = 0, got_live = 0;
        int need_all = (!ep.simp && g_esp_skel && skels < 14 && d <= bmax);
        if (g_bone_lay >= 0 && mesh_ok && d <= bmax && mesh_live < 18) {
            mesh_live++;
            if (g_bone_idx[3] && pe_bone_lay(mesh, (uint32_t)g_bone_idx[3], g_bone_lay, live_pelv) && near_point(live_pelv, lp, 280.0)) have_lp = 1;
            if (g_bone_idx[0] && pe_bone_lay(mesh, (uint32_t)g_bone_idx[0], g_bone_lay, live_head) && near_point(live_head, lp, 280.0)) have_lh = 1;
            if (need_all && (have_lp || have_lh)) {
                const double *refb = have_lp ? live_pelv : live_head;
                for (int k = 0; k < NBONES; k++) {
                    double wb[3];
                    if (k == 0 && have_lh) { wb[0] = live_head[0]; wb[1] = live_head[1]; wb[2] = live_head[2]; }
                    else if (k == 3 && have_lp) { wb[0] = live_pelv[0]; wb[1] = live_pelv[1]; wb[2] = live_pelv[2]; }
                    else if (g_bone_idx[k] && pe_bone_lay(mesh, (uint32_t)g_bone_idx[k], g_bone_lay, wb) && near_point(wb, refb, 260.0)) {}
                    else continue;
                    if (esp_project_exact(wb[0], wb[1], wb[2], sw, sh, &ep.b2d[k][0], &ep.b2d[k][1])) {
                        ep.bn_mask |= (1u << k);
                        got_live = 1;
                    }
                }
            }
        }
        double bx_off = 0, by_off = 0, bz_off = 0; int have_boff = 0;
        if (!got_live && pl->bones_ok && d <= bmax) {
            bx_off = (have_lp && (pl->bones_ok & 8u)) ? (live_pelv[0] - pl->bone[3][0]) : (lp[0] - pl->bone_anchor[0]);
            by_off = (have_lp && (pl->bones_ok & 8u)) ? (live_pelv[1] - pl->bone[3][1]) : (lp[1] - pl->bone_anchor[1]);
            bz_off = (have_lp && (pl->bones_ok & 8u)) ? (live_pelv[2] - pl->bone[3][2]) : (lp[2] - pl->bone_anchor[2]);
            have_boff = 1;
            static const unsigned box_bones = (1u<<0)|(1u<<1)|(1u<<3)|(1u<<4)|(1u<<7)|(1u<<12)|(1u<<15);
            for (int k = 0; k < NBONES; k++) {
                if (!(pl->bones_ok & (1u << k))) continue;
                if (!need_all && !(box_bones & (1u << k))) continue;
                double wx = (k == 0 && have_lh) ? live_head[0] : ((k == 3 && have_lp) ? live_pelv[0] : (pl->bone[k][0] + bx_off));
                double wy = (k == 0 && have_lh) ? live_head[1] : ((k == 3 && have_lp) ? live_pelv[1] : (pl->bone[k][1] + by_off));
                double wz = (k == 0 && have_lh) ? live_head[2] : ((k == 3 && have_lp) ? live_pelv[2] : (pl->bone[k][2] + bz_off));
                if (esp_project_exact(wx, wy, wz, sw, sh, &ep.b2d[k][0], &ep.b2d[k][1]))
                    ep.bn_mask |= (1u << k);
            }
        }
        if (ep.bn_mask && need_all) skels++;

        double top_wx = have_lh ? live_head[0] : ((have_boff && (pl->bones_ok & 1u)) ? (pl->bone[0][0] + bx_off) : (have_mc ? mc[0] : lp[0]));
        double top_wy = have_lh ? live_head[1] : ((have_boff && (pl->bones_ok & 1u)) ? (pl->bone[0][1] + by_off) : (have_mc ? mc[1] : lp[1]));
        double top_wz = have_lh ? (live_head[2] + 15.0) : ((have_boff && (pl->bones_ok & 1u)) ? (pl->bone[0][2] + bz_off + 15.0) : (have_mc ? (mc[2] + (hh_cap < 70.0 ? hh_cap * 2.15 : 176.0)) : (lp[2] + hh_cap + 2.0)));
        double bot_wx = have_mc ? mc[0] : (have_lp ? live_pelv[0] : lp[0]);
        double bot_wy = have_mc ? mc[1] : (have_lp ? live_pelv[1] : lp[1]);
        double bot_wz = have_mc ? (mc[2] - 2.0) : (lp[2] - hh_cap + 2.0);
        if (!have_mc && have_boff && (pl->bones_ok & ((1u << 12) | (1u << 15)))) {
            double fz = 1e9;
            if (pl->bones_ok & (1u << 12)) fz = pl->bone[12][2] + bz_off;
            if ((pl->bones_ok & (1u << 15)) && pl->bone[15][2] + bz_off < fz) fz = pl->bone[15][2] + bz_off;
            bot_wz = fz - 6.0;
        } else if (!have_mc && have_lp) {
            bot_wz = live_pelv[2] - (hh_cap > 70.0 ? 90.0 : hh_cap);
        }
        double mid_wx = have_lp ? live_pelv[0] : (have_mc ? mc[0] : lp[0]);
        double mid_wy = have_lp ? live_pelv[1] : (have_mc ? mc[1] : lp[1]);
        double mid_wz = (top_wz + bot_wz) * 0.5;
        double hx, hy, fx, fy, cx_m, cy_m;
        if (esp_project_exact(top_wx, top_wy, top_wz, sw, sh, &hx, &hy) &&
            esp_project_exact(bot_wx, bot_wy, bot_wz, sw, sh, &fx, &fy) &&
            esp_project_exact(mid_wx, mid_wy, mid_wz, sw, sh, &cx_m, &cy_m) &&
            fy > hy + 2.0 && hy > -300.0 && fy < sh + 300.0) {
            double top_y = hy, bot_y = fy;
            if ((ep.bn_mask & (1u << 12)) && ep.b2d[12][1] + 5.0 * S > bot_y && ep.b2d[12][1] < sh + 300.0) bot_y = ep.b2d[12][1] + 5.0 * S;
            if ((ep.bn_mask & (1u << 15)) && ep.b2d[15][1] + 5.0 * S > bot_y && ep.b2d[15][1] < sh + 300.0) bot_y = ep.b2d[15][1] + 5.0 * S;
            ep.h = bot_y - top_y;
            if (ep.h < 4.0 * S) ep.h = 4.0 * S; if (ep.h > sh * 0.85) ep.h = sh * 0.85;
            ep.w = ep.h * 0.48;
            if ((ep.bn_mask & ((1u << 4) | (1u << 7))) == ((1u << 4) | (1u << 7))) {
                double swid = __builtin_fabs(ep.b2d[4][0] - ep.b2d[7][0]) * 1.75;
                if (swid > ep.w) ep.w = swid;
            }
            if (ep.w < ep.h * 0.42) ep.w = ep.h * 0.42;
            if (ep.w > ep.h * 0.90) ep.w = ep.h * 0.90;
            if (ep.w < 4.0 * S) ep.w = 4.0 * S;
            ep.sx = ((ep.bn_mask & ((1u << 1) | (1u << 3))) == ((1u << 1) | (1u << 3)))
                    ? (ep.b2d[1][0] + ep.b2d[3][0]) * 0.5
                    : ((ep.bn_mask & (1u << 3)) ? ep.b2d[3][0] : cx_m);
            ep.sy = (top_y + bot_y) * 0.5;
            ep.x = ep.sx - ep.w * 0.5;
            ep.y = top_y;
        } else {
            if (!esp_project_exact(mid_wx, mid_wy, mid_wz, sw, sh, &ep.sx, &ep.sy)) continue;
            if (!(ep.sx > -300.0 && ep.sx < sw + 300.0 && ep.sy > -300.0 && ep.sy < sh + 300.0)) continue;
            ep.h = 104000.0 / (d > 250.0 ? d : 250.0);
            if (ep.h < 12.0) ep.h = 12.0; if (ep.h > 180.0) ep.h = 180.0;
            ep.h *= S; ep.w = ep.h * 0.46; if (ep.w < 10.0 * S) ep.w = 10.0 * S;
            ep.x = ep.sx - ep.w * 0.5; ep.y = ep.sy - ep.h * 0.5;
        }
        if (ep.x > sw + 200.0 || ep.x + ep.w < -200.0) continue;
        ep.on_screen = 1;
        out[count++] = ep;
    }
    return count;
}

int fn_collect_esp_world(uint64_t cv, int sw, int sh, FnEspWorld *out, int max_n) {
    (void)cv;
    if (!g_cam_ok || !out || max_n <= 0) return 0;
    double wmax = (double)g_esp_world_dist * 100.0; if (wmax < 5000.0) wmax = 5000.0;
    double lmax = (double)g_loot_dist * 100.0; if (lmax < 2000.0) lmax = 2000.0;
    int count = 0;

    if (g_esp_chest && (g_esp_filter == 0 || g_esp_filter == 1)) {
        for (int i = 0; i < g_ncont && count < max_n; i++) {
            Cont *ct = &g_cont[i];
            int opened = ct->open || was_visited(ct->obj);
            if (!opened && fast_ok(ct->obj + 0xd1a, 1) && ((*(volatile uint8_t *)(ct->obj + 0xd1a) >> 4) & 1)) { opened = 1; ct->open = 1; }
            if (opened && !g_show_opened) continue;
            double dx = ct->x - g_cam_loc[0], dy = ct->y - g_cam_loc[1], dz = ct->z - g_cam_loc[2];
            double d = __builtin_sqrt(dx * dx + dy * dy + dz * dz);
            if (d > wmax) continue;
            double sx, sy;
            if (!esp_project(ct->x, ct->y, ct->z + 40.0, sw, sh, &sx, &sy)) continue;
            if (sx < -150.0 || sx > sw + 150.0 || sy < -150.0 || sy > sh + 150.0) continue;
            FnEspWorld ew; memset(&ew, 0, sizeof ew);
            ew.kind = 0; ew.opened = opened; ew.x = sx; ew.y = sy; ew.dist_m = (int)((d + 50.0) / 100.0);
            snprintf(ew.nm, sizeof ew.nm, "Chest");
            out[count++] = ew;
        }
    }
    if (g_esp_ammo && (g_esp_filter == 0 || g_esp_filter == 2)) {
        for (int i = 0; i < g_nammo && count < max_n; i++) {
            double dx = g_ammo[i].x - g_cam_loc[0], dy = g_ammo[i].y - g_cam_loc[1], dz = g_ammo[i].z - g_cam_loc[2];
            double d = __builtin_sqrt(dx * dx + dy * dy + dz * dz);
            if (d > wmax) continue;
            double sx, sy;
            if (!esp_project(g_ammo[i].x, g_ammo[i].y, g_ammo[i].z + 25.0, sw, sh, &sx, &sy)) continue;
            if (sx < -120.0 || sx > sw + 120.0 || sy < -120.0 || sy > sh + 120.0) continue;
            FnEspWorld ew; memset(&ew, 0, sizeof ew);
            ew.kind = 1; ew.x = sx; ew.y = sy; ew.dist_m = (int)((d + 50.0) / 100.0);
            snprintf(ew.nm, sizeof ew.nm, "Ammo");
            out[count++] = ew;
        }
    }
    if (g_esp_drop && (g_esp_filter == 0 || g_esp_filter == 3)) {
        double dmax = wmax > 150000.0 ? wmax : 150000.0;
        for (int i = 0; i < g_ndrop && count < max_n; i++) {
            double dx = g_drops[i].x - g_cam_loc[0], dy = g_drops[i].y - g_cam_loc[1], dz = g_drops[i].z - g_cam_loc[2];
            double d = __builtin_sqrt(dx * dx + dy * dy + dz * dz);
            if (d > dmax) continue;
            double sx, sy, tx = 0, ty = 0;
            if (!esp_project(g_drops[i].x, g_drops[i].y, g_drops[i].z + 80.0, sw, sh, &sx, &sy)) continue;
            if (sx < -180.0 || sx > sw + 180.0 || sy < -180.0 || sy > sh + 180.0) continue;
            FnEspWorld ew; memset(&ew, 0, sizeof ew);
            ew.kind = 2; ew.x = sx; ew.y = sy; ew.dist_m = (int)((d + 50.0) / 100.0);
            ew.has_top = esp_project(g_drops[i].x, g_drops[i].y, g_drops[i].z + 1800.0, sw, sh, &tx, &ty) && ty > -200.0 && ty < sh + 200.0;
            ew.top_x = tx; ew.top_y = ty;
            snprintf(ew.nm, sizeof ew.nm, "%s", g_drops[i].nm[0] ? g_drops[i].nm : "Drop");
            out[count++] = ew;
        }
    }
    if (g_esp_loot && g_esp_filter == 0) {
        for (int i = 0; i < g_nloot && count < max_n; i++) {
            Ent *le = &g_loot[i];
            if ((int)le->rar < g_loot_min_rar) continue;
            if (le->kind == 1 && !g_loot_wpn) continue;
            if (le->kind == 2 && !g_loot_heal) continue;
            if (fast_ok(le->obj + 0x284, 1) && ((*(volatile uint8_t *)(le->obj + 0x284) >> 2) & 1)) continue;
            double dx = le->x - g_cam_loc[0], dy = le->y - g_cam_loc[1], dz = le->z - g_cam_loc[2];
            double d = __builtin_sqrt(dx * dx + dy * dy + dz * dz);
            if (d > lmax) continue;
            double sx, sy;
            if (!esp_project(le->x, le->y, le->z + 18.0, sw, sh, &sx, &sy)) continue;
            if (sx < -120.0 || sx > sw + 120.0 || sy < -120.0 || sy > sh + 120.0) continue;
            FnEspWorld ew; memset(&ew, 0, sizeof ew);
            ew.kind = 3; ew.rar = le->rar; ew.x = sx; ew.y = sy; ew.dist_m = (int)((d + 50.0) / 100.0);
            snprintf(ew.nm, sizeof ew.nm, "%s", le->nm);
            out[count++] = ew;
        }
    }
    if (g_esp_veh && (g_esp_filter == 0 || g_esp_filter == 4)) {
        for (int i = 0; i < g_nveh && count < max_n; i++) {
            if (g_esp_cur && g_veh[i].obj == g_esp_cur) continue;
            double dx = g_veh[i].x - g_cam_loc[0], dy = g_veh[i].y - g_cam_loc[1], dz = g_veh[i].z - g_cam_loc[2];
            double d = __builtin_sqrt(dx * dx + dy * dy + dz * dz);
            if (d > wmax) continue;
            double sx, sy, tx = 0, ty = 0;
            if (!esp_project(g_veh[i].x, g_veh[i].y, g_veh[i].z + 60.0, sw, sh, &sx, &sy)) continue;
            if (sx < -180.0 || sx > sw + 180.0 || sy < -180.0 || sy > sh + 180.0) continue;
            FnEspWorld ew; memset(&ew, 0, sizeof ew);
            ew.kind = 4; ew.x = sx; ew.y = sy; ew.dist_m = (int)((d + 50.0) / 100.0);
            ew.has_top = esp_project(g_veh[i].x, g_veh[i].y, g_veh[i].z + 1500.0, sw, sh, &tx, &ty) && ty > -200.0 && ty < sh + 200.0;
            ew.top_x = tx; ew.top_y = ty;
            snprintf(ew.nm, sizeof ew.nm, "%s", g_veh[i].nm[0] ? g_veh[i].nm : "Vehicle");
            out[count++] = ew;
        }
    }
    if (g_esp && g_esp_filter == 0) {
        for (int i = 0; i < g_ncann && count < max_n; i++) {
            if (g_esp_cur && g_cann[i].obj == g_esp_cur) continue;
            double dx = g_cann[i].x - g_cam_loc[0], dy = g_cann[i].y - g_cam_loc[1], dz = g_cann[i].z - g_cam_loc[2];
            double d = __builtin_sqrt(dx * dx + dy * dy + dz * dz);
            if (d > wmax) continue;
            double sx, sy;
            if (!esp_project(g_cann[i].x, g_cann[i].y, g_cann[i].z + 80.0, sw, sh, &sx, &sy)) continue;
            if (sx < -180.0 || sx > sw + 180.0 || sy < -180.0 || sy > sh + 180.0) continue;
            FnEspWorld ew; memset(&ew, 0, sizeof ew);
            ew.kind = 5; ew.x = sx; ew.y = sy; ew.dist_m = (int)((d + 50.0) / 100.0);
            snprintf(ew.nm, sizeof ew.nm, "Cannon");
            out[count++] = ew;
        }
    }
    return count;
}

void fn_bridge_pull(FnUiState *s) {
    if (!s) return;
    s->build_ver = BUILD_VER;
    s->ingame = g_ingame; s->cam_ok = g_cam_ok; s->live_fps = g_live_fps;
    s->cam_fov = (double)g_cam_fov; s->cb_k = g_cb_k;
    s->hitmarker_active = (g_hit_ms && (now_ms() - g_hit_ms) < 260ULL) ? 1 : 0;
    s->hit_crit = g_hit_crit; s->hit_shield = g_hit_shield; s->hit_dmg = g_hit_dmg;
    s->hit_age_ms = s->hitmarker_active ? (now_ms() - g_hit_ms) : 0ULL;

    s->menu_open = g_menu; s->pad_buttons = (int)g_pad_buttons;
    s->open_bind = g_open_bind; s->theme = g_theme;
    s->menu_scale = g_menu_scale; s->text_scale = g_text_scale; s->menu_bg_op = g_menu_bg_op;
    s->wm_on = g_wm_on; s->fps_show = g_fps_show; s->feat_list = g_feat_list;
    s->enemy_hud = g_enemy_hud; s->esp_preview = g_esp_preview; s->streamer = g_streamer;
    s->cfg_autoload = g_cfg_autoload; s->cfg_slot = g_cfg_slot;
    snprintf(s->cfg_status, sizeof s->cfg_status, "%s", g_cfg_status);

    s->aim = g_aim; s->aim_mode = g_aim_mode; s->bullet_tp = g_bullet_tp; s->aim_key = g_aim_key;
    s->aim_part = g_aim_part; s->aim_bone_off = g_aim_bone_off; s->aim_fov = g_aim_fov; s->silent_fov = g_silent_fov;
    s->aim_smooth = g_aim_smooth; s->aim_prio = g_aim_prio; s->aim_vis = g_aim_vis;
    s->team_check = g_team_check; s->skip_bot = g_aim_skip_bot; s->skip_dbno = g_aim_skip_dbno;
    s->triggerbot = g_triggerbot; s->trig_mode = g_trig_mode; s->spinbot = g_spinbot; s->spinbot_spd = g_spinbot_spd;
    s->no_recoil = g_no_recoil; s->no_spread = g_no_spread; s->wpn_rate = g_wpn_rate;
    s->no_overheat = g_no_overheat; s->autofire = g_autofire; s->ads_air = g_ads_air;

    s->esp_plr = g_esp_plr; s->esp_box = g_esp_box; s->esp_fill = g_esp_fill; s->esp_skel = g_esp_skel;
    s->esp_head = g_esp_head; s->esp_name = g_esp_name; s->esp_dist_lbl = g_esp_dist_lbl;
    s->esp_hp = g_esp_hp; s->esp_wpn = g_esp_wpn; s->esp_kills = g_esp_kills; s->arrow_esp = g_arrow_esp;
    s->esp_snap = g_esp_snap; s->clean_lbl = g_clean_lbl; s->rainbow = g_rainbow; s->esp_thick = g_esp_thick;
    s->snap_thk = g_snap_thk; s->vis_col = g_vis_col; s->nvis_col = g_nvis_col; s->esp_chams = g_esp_chams;
    s->rgb_chams = g_rgb_chams; s->stencil_id = g_stencil_id; s->esp_plr_dist = g_esp_plr_dist;
    s->skel_dist = g_skel_dist; s->name_dist = g_name_dist; s->wpn_dist = g_wpn_dist;
    s->arrow_dist = g_arrow_dist; s->simp_dist = g_simp_dist;
    s->fov_circle = g_fov_circle; s->fov_thick = g_fov_thick; s->fov_col = g_fov_col;
    s->crosshair = g_crosshair; s->ch_sz = g_ch_sz; s->ch_gap = g_ch_gap; s->ch_thk = g_ch_thk; s->ch_col = g_ch_col;
    s->hitmarker = g_hitmarker; s->dmg_nums = g_dmg_nums;

    s->esp_chest = g_esp_chest; s->show_opened = g_show_opened; s->esp_ammo = g_esp_ammo;
    s->esp_drop = g_esp_drop; s->esp_loot = g_esp_loot; s->esp_veh = g_esp_veh; s->esp_cannon = g_esp;
    s->esp_filter = g_esp_filter; s->esp_world_dist = g_esp_world_dist; s->loot_dist = g_loot_dist;
    s->loot_heal = g_loot_heal; s->loot_wpn = g_loot_wpn; s->loot_min_rar = g_loot_min_rar;
    s->autopick = g_autopick; s->autopick_r = g_autopick_r; s->autodoor = g_autodoor;
    s->aura = g_aura; s->aura_r = (int)g_aura_r;
    s->tour_running = (g_tauto && g_tmode != 2) ? 1 : 0; s->instant_tour = g_instant;
    s->tstep_ms = (int)g_tstep; s->visited_cnt = g_nvis;

    s->player_fly = g_player_fly; s->fly_spd = g_fly_spd; s->veh_fly = g_veh_fly; s->marker_fly = g_marker_fly;
    s->marker_spd = g_marker_spd; s->size_pct = g_size_pct; s->self_hidden = g_self_hidden;
    s->fast_build = g_fast_build; s->turn_pct = g_turn_pct; s->fov_chg = g_fov_chg; s->inst_revive = g_inst_revive;
    s->pk_mod = g_pk_mod; s->pk_mult = g_pk_mult; s->autopk = g_autopk;
    s->need_cannon = g_need_cannon; s->kickguard = g_kickguard; s->waterguard = g_waterguard;
    s->seatlock = g_seatlock; s->freecam = g_cm_freecam; s->move_style = g_move_style; s->hold_move = g_hold_move;
    s->tower_running = (g_tauto && g_tmode == 2) ? 1 : 0; s->tower_h = g_tower_h;

    s->skin_count = g_skin_count; s->skin_sel = g_skin_sel; s->skin_swapped = g_skin_swapped;
    snprintf(s->skin_name, sizeof s->skin_name, "%s",
             (g_skin_count > 0 && g_skin_sel >= 0 && g_skin_sel < g_skin_count) ? g_skins[g_skin_sel].name : "");
    s->fps_unlock = g_fps_unlock; s->fps_boost = g_fps_boost; s->fps_shadows = g_fps_shadows;
    s->fps_foliage = g_fps_foliage; s->gfx_res = g_gfx_res; s->gfx_view = g_gfx_view;
}

void fn_bridge_push(const FnUiState *s) {
    if (!s) return;
    if (g_menu != s->menu_open) {
        g_menu = s->menu_open ? 1 : 0;
        if (!g_menu) { g_tapout_until = now_ms() + 350; logf_("menu: closed via UI"); }
    }
    g_open_bind = s->open_bind; g_theme = s->theme;
    g_menu_scale = s->menu_scale; g_text_scale = s->text_scale; g_menu_bg_op = s->menu_bg_op;
    g_wm_on = s->wm_on; g_fps_show = s->fps_show; g_feat_list = s->feat_list;
    g_enemy_hud = s->enemy_hud; g_esp_preview = s->esp_preview; g_streamer = s->streamer;
    g_cfg_autoload = s->cfg_autoload; g_cfg_slot = s->cfg_slot;

    g_aim = s->aim; g_aim_mode = s->aim_mode; g_silent = (g_aim && g_aim_mode) ? 1 : 0;
    g_bullet_tp = s->bullet_tp; g_aim_key = s->aim_key; g_aim_part = s->aim_part; g_silent_part = s->aim_part;
    g_aim_bone_off = s->aim_bone_off; g_aim_fov = s->aim_fov; g_silent_fov = s->silent_fov;
    g_aim_smooth = s->aim_smooth; g_aim_prio = s->aim_prio; g_aim_vis = s->aim_vis;
    g_team_check = s->team_check; g_aim_skip_bot = s->skip_bot; g_aim_skip_dbno = s->skip_dbno;
    g_triggerbot = s->triggerbot; g_trig_mode = s->trig_mode; g_spinbot = s->spinbot; g_spinbot_spd = s->spinbot_spd;
    g_no_recoil = s->no_recoil; g_no_spread = s->no_spread; g_wpn_rate = s->wpn_rate;
    g_no_overheat = s->no_overheat; g_autofire = s->ads_air ? 1 : s->autofire; g_ads_air = s->ads_air;

    if (!g_esp_plr && s->esp_plr && !g_nps_cache) g_cann_scan = 0;
    g_esp_plr = s->esp_plr; g_esp_box = s->esp_box; g_esp_fill = s->esp_fill; g_esp_skel = s->esp_skel;
    g_esp_head = s->esp_head; g_esp_name = s->esp_name; g_esp_dist_lbl = s->esp_dist_lbl;
    g_esp_hp = s->esp_hp; g_esp_wpn = s->esp_wpn; g_esp_kills = s->esp_kills; g_arrow_esp = s->arrow_esp;
    g_esp_snap = s->esp_snap; g_clean_lbl = s->clean_lbl; g_rainbow = s->rainbow; g_esp_thick = s->esp_thick;
    g_snap_thk = s->snap_thk; g_vis_col = s->vis_col; g_nvis_col = s->nvis_col;
    if (g_esp_chams && !s->esp_chams) chams_clear_all();
    g_esp_chams = s->esp_chams; g_rgb_chams = s->rgb_chams; g_stencil_id = s->stencil_id;
    g_esp_plr_dist = s->esp_plr_dist; g_skel_dist = s->skel_dist; g_name_dist = s->name_dist;
    g_wpn_dist = s->wpn_dist; g_arrow_dist = s->arrow_dist; g_simp_dist = s->simp_dist;
    g_fov_circle = s->fov_circle; g_fov_thick = s->fov_thick; g_fov_col = s->fov_col;
    g_crosshair = s->crosshair; g_ch_sz = s->ch_sz; g_ch_gap = s->ch_gap; g_ch_thk = s->ch_thk; g_ch_col = s->ch_col;
    g_hitmarker = s->hitmarker; g_dmg_nums = s->dmg_nums;

    if ((!g_esp_chest && s->esp_chest) || (!g_esp_ammo && s->esp_ammo) || (!g_esp_drop && s->esp_drop) ||
        (!g_esp_loot && s->esp_loot) || (!g_esp_veh && s->esp_veh) || (!g_esp && s->esp_cannon) || (!g_autopick && s->autopick))
        g_cann_scan = 0;
    g_esp_chest = s->esp_chest; g_show_opened = s->show_opened; g_esp_ammo = s->esp_ammo;
    g_esp_drop = s->esp_drop; g_esp_loot = s->esp_loot; g_esp_veh = s->esp_veh; g_esp = s->esp_cannon;
    g_esp_filter = s->esp_filter; g_esp_world_dist = s->esp_world_dist; g_loot_dist = s->loot_dist;
    g_loot_heal = s->loot_heal; g_loot_wpn = s->loot_wpn; g_loot_min_rar = s->loot_min_rar;
    g_autopick = s->autopick; g_autopick_r = s->autopick_r; g_autodoor = s->autodoor;
    g_aura = s->aura; if (s->aura_r >= 100) g_aura_r = (double)s->aura_r;
    g_instant = s->instant_tour;

    if (s->tour_running != ((g_tauto && g_tmode != 2) ? 1 : 0)) request(find_fn("tour"));
    if (s->tower_running != ((g_tauto && g_tmode == 2) ? 1 : 0)) request(find_fn("tower"));
    if (s->freecam != g_cm_freecam) request(find_fn("freecam"));
    if (s->move_style != g_move_style) {
        g_move_style = s->move_style;
        request(find_fn(g_move_style == 0 ? "walk" : (g_move_style == 1 ? "fly" : "ghostmove")));
    }

    g_player_fly = s->player_fly; g_fly_spd = s->fly_spd; g_veh_fly = s->veh_fly; g_marker_fly = s->marker_fly;
    g_marker_spd = s->marker_spd; g_size_pct = s->size_pct; g_self_hidden = s->self_hidden;
    g_fast_build = s->fast_build; g_turn_pct = s->turn_pct;
    if (g_fov_chg != s->fov_chg) { g_fov_chg = s->fov_chg; g_fov_force = 1; }
    g_inst_revive = s->inst_revive; g_pk_mod = s->pk_mod; g_pk_mult = s->pk_mult; g_autopk = s->autopk;
    g_need_cannon = s->need_cannon; g_kickguard = s->kickguard; g_waterguard = s->waterguard;
    g_seatlock = s->seatlock; g_hold_move = s->hold_move; g_tower_h = s->tower_h;

    if (s->fps_unlock != g_fps_unlock) { g_fps_unlock = s->fps_unlock; request(find_fn("fpsunlock")); }
    if (s->fps_boost != g_fps_boost || s->fps_shadows != g_fps_shadows || s->fps_foliage != g_fps_foliage) {
        g_fps_boost = s->fps_boost; g_fps_shadows = s->fps_shadows; g_fps_foliage = s->fps_foliage;
        request(find_fn("fpsboost"));
    }
    g_gfx_res = s->gfx_res; g_gfx_view = s->gfx_view;
}

void fn_action(const char *name) {
    if (!name) return;
    if (!strcmp(name, "stop")) {
        g_size_pct = 100; g_player_fly = 0; g_veh_fly = 0; g_marker_fly = 0; g_self_hidden = 0;
        g_fast_build = 0; g_turn_pct = 100; g_no_recoil = 0; g_no_spread = 0; g_autofire = 0;
        g_ads_air = 0; g_triggerbot = 0; g_spinbot = 0; g_fov_chg = 0; g_fov_applied = 0;
        g_pk_mod = 0; g_autopk = 0; g_wpn_rate = 100; g_autodoor = 0; g_autopick = 0; g_inst_revive = 0;
        g_hold_move = 0; g_esp_chams = 0; chams_clear_all();
        if (g_fps_unlock) { g_fps_unlock = 0; request(find_fn("fpsunlock")); }
    }
    const Fn *f = find_fn(name);
    if (f) request(f);
}

int fn_cfg_save_slot(int slot) {
    g_cfg_slot = slot;
    int ok = settings_save_slot(slot);
    Notify(TEX_ICON_SYSTEM, ok ? "#GetSmackd: Config Saved!" : "#GetSmackd: Save Failed");
    return ok;
}
int fn_cfg_load_slot(int slot) {
    g_cfg_slot = slot;
    settings_load_slot(0, slot);
    Notify(TEX_ICON_SYSTEM, "#GetSmackd: Config Loaded!");
    return 1;
}
void fn_cfg_reset(void) {
    settings_reset_defaults();
    Notify(TEX_ICON_SYSTEM, "#GetSmackd: Defaults Restored");
}
void fn_sync_mods(void) {}

// Draw the menu/banner/watermark/feature list on a live UCanvas (its FCanvas* must already be bound).
static int ui_draw_on(uint64_t cv, uint64_t hud) {
    (void)hud;
    if (!g_font) g_font = find_font();
    if (!g_cfn_text || !g_cfn_line) resolve_canvas_fns(cv);   // ESP can be the first thing that draws
    if (!g_cfn_text || !g_cfn_line || !g_font) {
        g_draw_nodraw++;
        if (g_draw_nodraw < 6) logf_("ui: canvas %lx not ready text %lx line %lx font %lx", cv, g_cfn_text, g_cfn_line, g_font);
        return 0;
    }
    fps_sample_tick(0);
    ph(PH_DRAW);
    g_draw_canvas = cv;
    g_canvas = cv;                                     // K2_Draw* always need THIS frame's canvas
    if (g_ingame) {
        int sw, sh; get_cv_size(cv, &sw, &sh);
        esp_prepare_cam(cv, sw, sh);
    }
    g_rendering = 1;                                   // our K2_Draw* calls must not run game logic in pe_hook
    if (!im_ue_render(cv)) {
        if (g_menu) menu_render(cv);
        if (g_ingame && hud_draw_wanted_any()) esp_draw(cv);
        if (g_cannon_paused && g_need_cannon) banner_render(cv);
        draw_feature_list(cv);
        if (ui_mark()) { g_canvas = cv; draw_watermark(cv); }
    }
    g_rendering = 0;
    g_draw_ok++;
    return 1;
}

// primary renderer: AHUD::PostRender, called every frame from Draw right after AHUD::Canvas is assigned
static void hud_render_hook(void *self) {
    if (!plausible((uint64_t)self)) return;             // never touch a half-freed HUD object
    ph(PH_HUD);
    // Dispatch the ORIGINAL of the class this object actually belongs to. Several HUD classes
    // (lobby `FortUIBaseClass`, `FortUIPvP`, ...) all get patched over a session and each has its own
    // PostRender implementation; calling another class's one on this object crashes the title.
    uint64_t vt = frd64((uint64_t)self);
    uint64_t orig = vt ? hud_orig_of(vt) : 0;
    if (orig && !readable(orig, 8)) orig = 0;           // a stale/never-mapped original is never called
    if (orig) ((hud_render_t)orig)(self);
    if ((uint64_t)self != g_hud_obj) { ph(PH_IDLE); return; }  // class vtable is shared: only draw our HUD
    if (!ui_wanted() && !ui_mark()) {
        // Nothing has been drawn for ~10 s: take the hook back out so the engine's own transitions (map
        // load, lobby return) run completely untouched vtable entries. auto_tick re-arms it on demand.
        if (g_nhpat && ++g_hud_idle_frames > 120) { g_hud_idle_frames = 0; hud_unpatch_all(); }
        ph(PH_IDLE);
        return;
    }
    g_hud_idle_frames = 0;
    uint64_t f = ++g_hud_frames;
    uint64_t cv = frd64((uint64_t)self + g_canvas_off);
    if (!cv || !plausible(cv) || !readable(cv, 0x390)) {
        g_draw_nodraw++;
        if (f < 8) logf_("ui: postrender %lu: hud %lx canvas %lx", (unsigned long)f, (uint64_t)self, cv);
        ph(PH_IDLE);
        return;
    }
    if (g_canvas_cls > 1 && frd64(cv + OBJ_CLASS) != g_canvas_cls) {
        if (f < 4) logf_("ui: postrender canvas %lx class %lx (expected %lx) - skipped", cv, frd64(cv + OBJ_CLASS), g_canvas_cls);
        ph(PH_IDLE);
        return;                                            // a half-freed canvas is not worth a crash
    }
    g_hud_cv = cv;
    if (ui_draw_on(cv, (uint64_t)self)) {
        g_post_ok++;
        if (f == 1 || f == 120 || f == 600)
            logf_("ui: postrender drawing on canvas %lx (hud %lx, fcanvas %lx, frame %lu)", cv, (uint64_t)self, frd64(cv + UCANVAS_FCANVAS), (unsigned long)f);
    }
    ph(PH_IDLE);
}

// Drop every pointer that belongs to the current world's HUD/canvas. The class vtables stay patched
// (that is what keeps the hook alive) but nothing is drawn on until the new match's HUD is found again.
static void hud_forget(void) {
    g_hud_obj = 0; g_hud_hooked = 0; g_hud_vt = 0; g_hud_slot = 0; g_hud_orig = 0;
    g_hud_cv = 0; g_canvas = 0; g_draw_canvas = 0;
}

// Remove every vtable patch we own. Called when no feature has needed the HUD for a while: a pristine
// vtable is the safest possible state while the engine tears a level down and builds the next one.
static void hud_unpatch_all(void) {
    int n = 0;
    for (int i = 0; i < g_nhpat && i < 8; i++) {
        uint64_t slot = g_hpat[i].slot;
        if (!slot || !readable(slot, 8)) continue;
        if (frd64(slot) != (uint64_t)&hud_render_hook) continue;   // not ours any more - leave it alone
        if (patch_qword(slot, g_hpat[i].orig, 0)) n++;
    }
    if (g_nhpat) logf_("ui: %d hud hook(s) removed (idle/teardown)", n);
    g_nhpat = 0; g_hud_hooked = 0; g_hud_vt = 0; g_hud_slot = 0; g_hud_orig = 0;
    g_hud_idle_frames = 0;
}

static int install_hud_hook(void) {
    if (cfg_off || cfg_nohud) return 0;
    if (!g_hud_obj && !find_hud()) return 0;
    if (!plausible(g_hud_obj)) { g_hud_obj = 0; return 0; }
    if (g_hud_hooked && frd64(g_hud_obj) == g_hud_vt) return 1;  // same class table, hook still valid
    g_hud_hooked = 0;
    uint64_t vt = frd64(g_hud_obj);
    if (!plausible(vt) || !readable(vt + HUD_RENDER_SLOT, 8)) { if (!g_hud_fail++) logf_("ui: hud %lx vtable %lx unreadable", g_hud_obj, vt); return 0; }
    // never patch a class that is not an AHUD: slot 0x788 would be past the end of a smaller vtable and the
    // write would corrupt unrelated memory
    uint64_t hcls = frd64(g_hud_obj + OBJ_CLASS);
    if (!plausible(hcls) || !class_in_chain_named(hcls, "HUD")) {
        if (!g_hud_fail++) logf_("ui: hud %lx class %lx is not an AHUD - not hooking", g_hud_obj, hcls);
        return 0;
    }
    uint64_t e = frd64(vt + HUD_RENDER_SLOT);
    if (e == (uint64_t)&hud_render_hook) { g_hud_vt = vt; g_hud_hooked = 1; return 1; }   // already patched
    if (!plausible(e) || !readable(e, 8)) { if (!g_hud_fail++) logf_("ui: hud vtable %lx slot+%lx = %lx (not code)", vt, (uint64_t)HUD_RENDER_SLOT, e); return 0; }
    uint64_t slot = vt + HUD_RENDER_SLOT;
    uint64_t old = 0;
    if (!patch_qword(slot, (uint64_t)&hud_render_hook, &old)) {
        if (!g_hud_fail++) logf_("ui: hud hook cannot patch slot %lx", slot);
        return 0;
    }
    g_hud_orig = e;
    if (!hud_orig_of(vt)) {                                   // remember each class's own PostRender once
        if (g_nhpat < 8) { g_hpat[g_nhpat].vt = vt; g_hpat[g_nhpat].slot = slot; g_hpat[g_nhpat].orig = old; g_nhpat++; }
        else { static int full; if (!full) logf_("ui: hud patch table full (8 classes) - no orig recorded"); }
    }
    g_hud_vt = vt; g_hud_slot = slot; g_hud_hooked = 1;
    logf_("ui: postrender hooked: hud %lx vt %lx slot %lx orig %lx", g_hud_obj, vt, slot, e);
    return 1;
}

// fallback renderer: after UGameViewportClient::Draw the engine has bound AHUD::Canvas to this frame's FCanvas
static void draw_hook(void *self, void *viewport, void *canvas) {
    if (g_draw_orig) ((gvc_draw_t)g_draw_orig)(self, viewport, canvas);
    uint64_t n = ++g_draw_frames;
    if (n <= 3) logf_("ui: draw hook %lu: gvc %lx viewport %lx fcanvas %lx hud %lx hudcanvas %lx",
                      (unsigned long)n, (uint64_t)self, (uint64_t)viewport, (uint64_t)canvas,
                      g_hud_obj, g_hud_obj ? rd64(g_hud_obj + g_canvas_off) : 0);
    if (g_hud_hooked && g_post_ok) return;             // PostRender already draws
    if (!ui_wanted() && !ui_mark()) return;
    if (!g_hud_obj) return;
    uint64_t cv = rd64(g_hud_obj + g_canvas_off);
    if (!cv) { g_draw_nodraw++; if (n < 8) logf_("ui: draw %lu: hud %lx has no canvas", (unsigned long)n, g_hud_obj); return; }
    ui_draw_on(cv, g_hud_obj);
    if (n == 1 || n == 50) logf_("ui: draw fallback on canvas %lx (frame %lu)", cv, (unsigned long)n);
}

static int install_draw_hook(void) {
    if (g_draw_hooked) return 1;
    if (!resolve_engine()) return 0;
    uint64_t gvc = rd64(g_eng + 0xb70);
    if (!plausible(gvc) || !readable(gvc, 0x100)) { logf_("draw: GameViewport %lx not readable", gvc); return 0; }
    char cn[64] = "?";
    class_name(rd64(gvc + OBJ_CLASS), cn, sizeof cn);
    if (!strstr(cn, "ViewportClient")) logf_("draw: warning, GEngine+0xb70 is a %s", cn);
    uint64_t vt = 0, slot = 0;
    for (uint64_t off = 0x08; off < 0x100; off += 8) {          // FViewportClient sub-object vtable
        uint64_t q = rd64(gvc + off);
        if (!plausible(q) || q < 0xef00000ULL || (q & 7)) continue;
        uint64_t e = rd64(q + GVC_DRAW_SLOT);
        if (!plausible(e) || !readable(e, 16)) continue;
        const uint8_t *b = (const uint8_t *)e;
        // adjustor thunk: push rbp; mov rbp,rsp; add rdi, -off; call rel32  (tell-tale for a sub-object vtable)
        if (b[0] == 0x55 && b[1] == 0x48 && b[2] == 0x89 && b[3] == 0xe5 && b[4] == 0x48 && b[5] == 0x83 && b[6] == 0xc7 &&
            ((b[7] + off) & 0xff) == 0 && b[8] == 0xe8) {
            vt = q; slot = q + GVC_DRAW_SLOT; logf_("draw: sub-object vtable at gvc+%lx (adjust -0x%lx)", off, off);
            break;
        }
    }
    if (!slot) { logf_("draw: no Draw slot found on %s gvc %lx", cn, gvc); return 0; }
    uint64_t old_draw = 0;
    if (!patch_qword(slot, (uint64_t)&draw_hook, &old_draw)) { logf_("draw: cannot patch slot %lx", slot); return 0; }
    g_draw_orig = old_draw;
    g_gvc = gvc; g_gvc_vt = vt; g_draw_slot = slot; g_draw_hooked = 1; g_draw_t0 = now_ms();
    logf_("draw: hooked %s gvc %lx vt %lx slot %lx orig %lx", cn, gvc, vt, slot, g_draw_orig);
    return 1;
}

static void ui_stats_log(void) {
    logf_("ui: drawhook %d frames %lu | postrender %d/%lu frames %lu slot %lx | drawn %d nodraw %lu canvas %lx hud %lx font %lx",
          g_draw_hooked, (unsigned long)g_draw_frames, g_hud_hooked, (unsigned long)g_post_ok, (unsigned long)g_hud_frames,
          g_hud_slot, g_draw_ok, (unsigned long)g_draw_nodraw, g_hud_cv ? g_hud_cv : g_draw_canvas, g_hud_obj, g_font);
    // v80: what our own drawing costs per frame. done/ms gives the HUD frame rate, the rest is our share of it.
    uint64_t t = now_ms(), c = rcyc();
    uint64_t dm = t - g_stat_ms0, dc = c - g_stat_cyc0;
    if (g_stat_ms0 && dm) {
        uint64_t mhz = dc / (dm * 1000ULL);                 // cycles per microsecond
        uint64_t fr = g_draw_ok - g_stat_draw0;
        uint64_t us = mhz ? 1 : 0;
        #define CY2US(x) (mhz ? (uint64_t)((x) / mhz) : 0)
        logf_("perf: %lu draw/s | menu %lu us avg %lu max (%u) | esp %lu us avg %lu max (%u) | scan %lu us avg %lu max (%u) | cpu %lu MHz",
              (unsigned long)(fr * 1000 / dm),
              (unsigned long)CY2US(g_n_menu ? g_cy_menu / g_n_menu : 0), (unsigned long)CY2US(g_cy_menu_max), g_n_menu,
              (unsigned long)CY2US(g_n_esp ? g_cy_esp / g_n_esp : 0), (unsigned long)CY2US(g_cy_esp_max), g_n_esp,
              (unsigned long)CY2US(g_n_scan ? g_cy_scan / g_n_scan : 0), (unsigned long)CY2US(g_cy_scan_max), g_n_scan,
              (unsigned long)mhz);
        #undef CY2US
        (void)us;
    }
    g_stat_ms0 = t; g_stat_cyc0 = c; g_stat_draw0 = g_draw_ok;
    g_cy_menu = g_cy_menu_max = g_cy_esp = g_cy_esp_max = g_cy_scan = g_cy_scan_max = 0;
    g_n_menu = g_n_esp = g_n_scan = 0;
    (void)g_stat_frame0;
}


static void pad_install_tapout(void);
static void run_special(int sp) {
    if (sp == 1) { if (g_tauto) logf_("tpchest: tour running"); else do_tour_start(1, 1); }
    else if (sp == 2) do_chests_start(0);
    else if (sp == 7) do_chests_start(1);
    else if (sp == 8) do_near();
    else if (sp == 9) do_servercheat();
    else if (sp == 11) { double r = 0; for (const char *q = g_sc_text; *q >= '0' && *q <= '9'; q++) r = r * 10 + (*q - '0'); if (r >= 50 && r <= 100000) g_aura_r = r; logf_("aura radius = %.0f", g_aura_r);  }
    else if (sp == 10) { g_aura = !g_aura; g_aura_next = 0; g_aura_n = 0; g_aura_scan = 0; g_aura_retry = 0; g_aura_log = 0; logf_("aura %s", g_aura ? "ON" : "OFF"); }
    else if (sp == 3) do_probe();
    else if (sp == 14) {
        g_menu = !g_menu; g_msel = 0; g_mscroll = 0; g_menu_since = now_ms();
        if (g_menu) pad_install_tapout();           // patch libScePad from the game thread, on first open
        else { g_tapout_until = now_ms() + 350; logf_("tapout: %u neutralised reads", g_pad_neutralised); }
        logf_("menu: %s", g_menu ? "open" : "close");
    }
    else if (sp == 12) { if (g_tauto) { g_tauto = 0; g_hover_ok = 0; tour_stop_gravity(0); logf_("tour: stopped");  } else do_tour_start(0, 1); }   // 1 = fly back to the start when the tour is done
    else if (sp == 13) {                                    // "speed 2.5" = 2.5 s / chest, "speed 2500" = ms
        double r = 0, div = 1; int frac = 0, digits = 0;
        for (const char *q = g_sc_text; *q; q++) {
            if (*q >= '0' && *q <= '9') {
                digits++;
                if (frac) { div *= 10; r += (*q - '0') / div; } else r = r * 10 + (*q - '0');
            } else if (*q == '.' && !frac) frac = 1;
            else if (digits) break;
        }
        if (digits) {
            if (r < 10.0) g_tstep = (uint64_t)(r * 1000.0 + 0.5);
            else if (r <= 20000.0) g_tstep = (uint64_t)r;
        }
        if (g_tstep > 20000) g_tstep = 20000;
        logf_("stop time = %.1f s (%lu ms, applies to the chest tour and the player tower)", g_tstep / 1000.0, (unsigned long)g_tstep);
    }
    else if (sp == 4) { g_tauto = 0; g_hover_ok = 0; tour_stop_gravity(0); movement_restore_all(pawn_fast()); logf_("stopped: all mods, flight & gravity restored"); }
    else if (sp == 5) { g_nvis = 0; logf_("visited list cleared"); }
    else if (sp == 6) { g_trace = !g_trace; g_trace_n = 0; memset(g_tc, 0, sizeof g_tc); logf_("trace %s - open one chest by hand now", g_trace ? "ON" : "OFF");  }
    else if (sp == 15) { g_need_cannon = !g_need_cannon; logf_("cannon check %s", g_need_cannon ? "ON" : "OFF");  }
    else if (sp == 16) { logf_("perf preset disabled (v136)"); }
    else if (sp == 17) {
        g_esp = !g_esp; g_esp_logged = 0; g_cam_logged = 0;
        if (g_esp) g_cann_scan = 0;                 // full scan on the next game tick, not in the input path
        logf_("esp cannons: %s (%d cached)", g_esp ? "ON" : "OFF", g_ncann);
    }
    else if (sp == 19) {
        g_esp_plr = !g_esp_plr;
        if (g_esp_plr && !g_nps_cache) g_cann_scan = 0;               // a walk fills the player-state cache
        logf_("esp players: %s (%d tracked, %d cached)", g_esp_plr ? "ON" : "OFF", g_nplr, g_nps_cache);
    }
    else if (sp == 20) {
        g_esp_veh = !g_esp_veh; g_esp_logged = 0;
        if (g_esp_veh) g_cann_scan = 0;
        logf_("esp vehicles: %s (%d cached)", g_esp_veh ? "ON" : "OFF", g_nveh);
    }
    else if (sp == 21) {
        g_instant = !g_instant;
        logf_("tour mode: %s", g_instant ? "INSTANT (teleport straight onto each chest)" : "FLY (constant speed)");
    }
    else if (sp == 22) { g_esp_hp = !g_esp_hp; logf_("esp health bars: %s", g_esp_hp ? "ON" : "OFF"); }
    else if (sp == 23) {
        g_esp_skel = !g_esp_skel;
        if (g_esp_skel) { uint64_t p = get_pawn(); if (p) resolve_esp_fns(p); }
        logf_("esp skeleton: %s (socket %lx, bones %lu %lu %lu %lu %lu %lu %lu %lu)", g_esp_skel ? "ON" : "OFF", g_fn_socket,
              (unsigned long)g_bone_idx[0], (unsigned long)g_bone_idx[1], (unsigned long)g_bone_idx[2], (unsigned long)g_bone_idx[3],
              (unsigned long)g_bone_idx[4], (unsigned long)g_bone_idx[5], (unsigned long)g_bone_idx[6], (unsigned long)g_bone_idx[7]);
    }
    else if (sp == 24) {
        g_esp_chest = !g_esp_chest; g_chest_scan = 0;
        logf_("esp chests: %s (%d cached)", g_esp_chest ? "ON" : "OFF", g_ncont);
    }
    else if (sp == 25) { g_esp_snap = !g_esp_snap; logf_("esp snaplines: %s", g_esp_snap ? "ON" : "OFF"); }
    else if (sp == 26) {
        g_aim = !g_aim;
        logf_("aimbot: %s (hold L2, part %s, fov %d deg, smooth %d)", g_aim ? "ON" : "OFF",
              AIM_PART_NAME[g_aim_part], g_aim_fov, g_aim_smooth);
    }
    else if (sp == 27) {
        int dir = g_menu_dir; g_menu_dir = 1;
        g_aim_part = (g_aim_part + AIM_PARTS + (dir < 0 ? -1 : 1)) % AIM_PARTS;
        logf_("aimbot part: %s", AIM_PART_NAME[g_aim_part]);
    }
    else if (sp == 28) {
        static const int fv[] = { 3, 6, 12, 20, 35, 50 };
        int dir = g_menu_dir; g_menu_dir = 1;
        int k = 0; for (int i = 0; i < 6; i++) if (g_aim_fov == fv[i]) { k = (i + 6 + (dir < 0 ? -1 : 1)) % 6; break; }
        g_aim_fov = fv[k]; logf_("aimbot fov: %d deg", g_aim_fov);
    }
    else if (sp == 32) {
        int dir = g_menu_dir; g_menu_dir = 1;
        g_aim_smooth = (g_aim_smooth + 11 + (dir < 0 ? -1 : 1)) % 11;
        logf_("aimbot smooth: %d (0 = instant)", g_aim_smooth);
    }
    else if (sp == 33) {
        static const int fv[] = { 0, 80, 90, 100, 110, 120 };
        int dir = g_menu_dir; g_menu_dir = 1;
        int k = 0;
        for (int i = 0; i < 6; i++) if (g_fov_chg == fv[i]) { k = (i + 6 + (dir < 0 ? -1 : 1)) % 6; break; }
        if (!g_fov_chg && fv[k]) g_fov_orig = 0;          // capture the engine's own value on first use
        g_fov_chg = fv[k]; g_fov_applied = 0; g_fov_force = 1;
        logf_("camera fov: %s", g_fov_chg ? "set" : "OFF");
        fov_tick();
    }
    else if (sp == 36) {
        g_seatlock = !g_seatlock;
        g_sl_blocks = 0;
        if (!g_seatlock) { g_sl_veh_act = g_sl_pawn_act = g_sl_pc_act = 0; g_sl_stage = 0; }
        logf_("seat lock: %s", g_seatlock ? "ON" : "OFF");
    }
    else if (sp == 35) {
        g_waterguard = !g_waterguard;
        if (!g_waterguard) { g_wg_veh = 0; g_wg_lift = 0; }
        logf_("water guard: %s", g_waterguard ? "ON" : "OFF");
    }
    else if (sp == 34) {
        g_kickguard = !g_kickguard;
        if (!g_kickguard) kick_guard_forget();
        logf_("anti cannon kick: %s", g_kickguard ? "ON" : "OFF");
    }
    else if (sp == 37) {
        if (g_tauto && g_tmode == 2) do_tower_stop();
        else if (g_tauto) logf_("tower: a chest tour is running - stop it first");
        else do_tower_start();
    }
    else if (sp == 38) {
        int r = 0, digits = 0;
        for (const char *q = g_sc_text; *q; q++) {
            if (*q >= '0' && *q <= '9') { r = r * 10 + (*q - '0'); digits++; if (r > 100000) break; }
            else if (digits) break;
        }
        if (digits && r >= 200 && r <= 5000) g_tower_h = r;
        logf_("tower height = %d uu above the player", g_tower_h);
    }
    else if (sp == 39) {
        g_ghost_on = !g_ghost_on;
        if (!g_ghost_on) cannon_ghost_restore();
        logf_("cannon ghost: %s", g_ghost_on ? "ON (cannon hidden while riding)" : "OFF (cannon visible)");
    }
    else if (sp == 40) {
        g_silent = !g_silent; g_silent_ok = 0; g_silent_logged = 0; g_gpvp_hits = 0;
        memset((void *)g_shot_hits, 0, sizeof g_shot_hits);
        logf_("silent aim: %s (mode %s, part %s, fov %d deg)", g_silent ? "ON" : "OFF",
              g_silent_mode ? "ALWAYS" : "ON FIRE", AIM_PART_NAME[g_silent_part], g_silent_fov);
    }
    else if (sp == 41) {
        int dir = g_menu_dir; g_menu_dir = 1;
        g_silent_part = (g_silent_part + AIM_PARTS + (dir < 0 ? -1 : 1)) % AIM_PARTS;
        logf_("silent aim part: %s", AIM_PART_NAME[g_silent_part]);
    }
    else if (sp == 42) {
        static const int fv[] = { 10, 20, 45, 90, 135, 180 };
        int dir = g_menu_dir; g_menu_dir = 1;
        int k = 2; for (int i = 0; i < 6; i++) if (g_silent_fov == fv[i]) { k = (i + 6 + (dir < 0 ? -1 : 1)) % 6; break; }
        g_silent_fov = fv[k];
        logf_("silent aim fov: %d deg", g_silent_fov);
    }
    else if (sp == 43) {
        g_silent_mode = !g_silent_mode;
        logf_("silent aim trigger: %s", g_silent_mode ? "ALWAYS" : "ON FIRE (R2)");
    }
    else if (sp == 44) {
        uint64_t cm = ensure_cm();
        if (cm && readable(0x137b58d0ULL, 8)) {
            call_pe_i32(cm, 0x137b58d0ULL, 999);
            logf_("cheat: GiveResources(999) called");
        }
        send_server_cheat("giveresources 999");
    }
    else if (sp == 45) {
        g_esp_ammo = !g_esp_ammo;
        if (g_esp_ammo) g_cann_scan = 0;
        logf_("esp ammo: %s (%d cached)", g_esp_ammo ? "ON" : "OFF", g_nammo);
    }
    else if (sp == 46) {
        g_esp_drop = !g_esp_drop;
        if (g_esp_drop) g_cann_scan = 0;
        logf_("esp drops/llamas: %s (%d cached)", g_esp_drop ? "ON" : "OFF", g_ndrop);
    }
    else if (sp == 47) {
        g_esp_loot = !g_esp_loot;
        if (g_esp_loot) g_cann_scan = 0;
        logf_("esp loot: %s (%d cached)", g_esp_loot ? "ON" : "OFF", g_nloot);
    }
    else if (sp == 48) {
        fps_boost_apply();
    }
    else if (sp == 49) {
        skin_collect();
        if (g_skin_count) skin_apply(g_skin_sel);
    }
    else if (sp == 50) {
        skin_reset();
    }
    else if (sp == 51) {
        fps_unlock_apply();
    }
    else if (sp == 52) {
        if (g_pc && readable(0x13642db0ULL, 8) && fn_matches(0x13642db0ULL, g_pc)) {
            call_pe(g_pc, 0x13642db0ULL);
            logf_("server: ServerThankBusDriver called");
        }
    }
    else if (sp == 53) {
        uint64_t pawn = get_pawn();
        uint64_t cm = ensure_cm();
        if (g_pc && readable(0x136429c8ULL, 8) && fn_matches(0x136429c8ULL, g_pc))
            call_pe(g_pc, 0x136429c8ULL);
        if (cm && readable(0x137d5e80ULL, 8))
            call_pe(cm, 0x137d5e80ULL);
        if (pawn && g_pc && fast_ok(g_pc + 0x33f8, 8)) {
            uint64_t mc = frd64(g_pc + 0x33f8);
            uint64_t wm = plausible(mc) && fast_ok(mc + 0x350, 8) ? frd64(mc + 0x350) : 0;
            if (plausible(wm) && fast_ok(wm + 0x50, 48)) {
                double *bp = (double *)(wm + 0x50), *bo = (double *)(wm + 0x68);
                double mx = bp[0] + bo[0], my = bp[1] + bo[1], mz = bp[2] + bo[2] + 350.0;
                if (in_world(mx, my, mz)) {
                    fly_gravity(pawn, 1); fly_noclip(pawn, 1);
                    teleport_pawn(pawn, mx, my, mz);
                    logf_("marker: teleported to %.0f %.0f %.0f", mx, my, mz);
                }
            }
        }
    }
    else if (sp == 54) {
        uint64_t ksl = find_object_by_text("KismetSystemLibrary", "Class");
        if (plausible(ksl) && readable(0x11a1bd40ULL, 8)) {
            uint8_t ap[16] __attribute__((aligned(16))); memset(ap, 0, sizeof ap);
            *(uint64_t *)ap = g_pc;
            call_pe2(ksl, 0x11a1bd40ULL, ap); // ShowPlatformSpecificAchievementsScreen
            logf_("server: achievements screen triggered");
        }
    }
    else if (sp == 55 || sp == 56) {
        cam_cache_read();
        double f[3]; cam_forward(f);
        uint64_t best_obj = 0; double best_dot = 0.85;
        Ent *sets[4] = { g_veh, g_cann, g_drops, g_loot };
        int cnts[4] = { g_nveh, g_ncann, g_ndrop, g_nloot };
        for (int s = 0; s < 4; s++) {
            for (int i = 0; i < cnts[s]; i++) {
                double dx = sets[s][i].x - g_cam_loc[0], dy = sets[s][i].y - g_cam_loc[1], dz = sets[s][i].z - g_cam_loc[2];
                double d = __builtin_sqrt(dx*dx + dy*dy + dz*dz);
                if (d < 50.0 || d > 25000.0) continue;
                double dot = (dx*f[0] + dy*f[1] + dz*f[2]) / d;
                if (dot > best_dot) { best_dot = dot; best_obj = sets[s][i].obj; }
            }
        }
        for (int i = 0; i < g_ncont; i++) {
            double dx = g_cont[i].x - g_cam_loc[0], dy = g_cont[i].y - g_cam_loc[1], dz = g_cont[i].z - g_cam_loc[2];
            double d = __builtin_sqrt(dx*dx + dy*dy + dz*dz);
            if (d < 50.0 || d > 25000.0) continue;
            double dot = (dx*f[0] + dy*f[1] + dz*f[2]) / d;
            if (dot > best_dot) { best_dot = dot; best_obj = g_cont[i].obj; }
        }
        if (plausible(best_obj) && actor_alive(best_obj)) {
            if (sp == 55 && readable(0x117af008ULL, 8) && fn_matches(0x117af008ULL, best_obj)) {
                call_pe(best_obj, 0x117af008ULL); // K2_DestroyActor
                logf_("world: destroyed aimed actor %lx", best_obj);
            } else if (sp == 56 && g_fn_hide && fn_matches(g_fn_hide, best_obj)) {
                call_pe_u8(best_obj, g_fn_hide, 1);
                logf_("world: hid aimed actor %lx", best_obj);
            }
        } else {
            logf_("world: no target under crosshair");
        }
    }
    else if (sp == 57) {
        if (g_fn_exec && g_pc && !cfg_nocvars) {
            const char *cmd = CONSOLE_CMDS[g_console_sel % N_CONSOLE_CMDS];
            exec_cmd(g_pc, cmd);
            logf_("console: executed '%s'", cmd);
        }
    }
    else if (sp == 58) {
        if (g_fn_exec && g_pc && !cfg_nocvars) {
            char b1[48], b2[48];
            snprintf(b1, sizeof b1, "r.ScreenPercentage %d", g_gfx_res);
            snprintf(b2, sizeof b2, "r.ViewDistanceScale %.2f", (double)g_gfx_view / 100.0);
            exec_cmd(g_pc, b1); exec_cmd(g_pc, b2);
            logf_("gfx: applied %s | %s", b1, b2);
        }
    }
    else if (sp == 59) {
        if (g_tauto) logf_("tour: already running");
        else do_chests_start(5);
    }
    else if (sp == 60) {
        level_walk_now(1, 80);
    }
    else if (sp == 18) do_goto_cannon();
}

static void run_cmd(const Fn *f) {
    if (!g_stub) { logf_("%s: no ProcessEvent stub", f->name); return; }
    if (!resolve_pc()) { logf_("%s: controller chain not resolved", f->name); return; }
    if (f->sp) { run_special(f->sp); return; }
    uint64_t cm = f->on_controller ? 0 : ensure_cm();
    uint64_t self = f->on_controller ? g_pc : cm;
    if (self && readable(f->addr, 8)) {
        call_pe(self, f->addr);
        logf_("%s: called on %lx", f->name, self);
    } else {
        logf_("%s: no CheatManager, sending ServerCheat", f->name);
    }
    if (!f->on_controller) send_server_cheat(f->name);
    if (!strcmp(f->name, "freecam")) g_cm_freecam = !g_cm_freecam;
}

// queue (socket/pad thread -> game thread)
static const Fn *g_queue[QUEUE_SIZE];
static volatile int g_head = 0, g_tail = 0;
static int push_cmd(const Fn *f) {
    int t = ld(&g_tail);
    if (((t + 1) % QUEUE_SIZE) == ld(&g_head)) return 0;
    g_queue[t] = f;
    st(&g_tail, (t + 1) % QUEUE_SIZE);
    return 1;
}
static void request(const Fn *f) {
    if (ld(&g_hooked)) push_cmd(f);
    else run_cmd(f);                     // no hook: runs on the calling thread (can crash)
}

// hook: runs on whatever thread calls ProcessEvent; one drain at a time, everything else passes through

// ---- game-thread detection: the thread that makes the most ProcessEvent calls --------------------------
static uint64_t g_tid[8]; static uint32_t g_tcnt[8]; static uint32_t g_tcalls = 0;
static inline void thread_vote(uint64_t me) {
    int i = 0;
    for (; i < 8 && g_tid[i]; i++) if (g_tid[i] == me) break;
    if (i < 8) { g_tid[i] = me; g_tcnt[i]++; }
    if (++g_tcalls >= 20000) {
        int b = 0; for (int k = 1; k < 8; k++) if (g_tcnt[k] > g_tcnt[b]) b = k;
        if (g_tid[b] != g_gt) { g_gt = g_tid[b]; logf_("game thread = %lx (%u of 20000 calls)", g_gt, g_tcnt[b]); }
        memset(g_tid, 0, sizeof g_tid); memset(g_tcnt, 0, sizeof g_tcnt); g_tcalls = 0;
    }
}
static void pe_hook(void *self, void *fn, void *params) {
    if (g_rendering) { ph(PH_STUB); ((pe_t)g_stub)(self, fn, params); ph(PH_PE); return; }   // our own Draw-thread drawing
    ph(PH_PE);
    {
        uint32_t ri = g_pe_ri;
        g_pe_ring[ri & (PE_RING - 1)].fn = (uint64_t)fn;
        g_pe_ring[ri & (PE_RING - 1)].self = (uint64_t)self;
        g_pe_ri = ri + 1; g_pe_ctr = ri + 1;
    }
    // boot breadcrumb: tells us exactly how far the game got if the next report is a loading-screen crash
    static volatile int g_pe_n = 0;
    int pn = __atomic_add_fetch(&g_pe_n, 1, __ATOMIC_RELAXED);
    if (pn == 1 || pn == 5000 || pn == 10000 || pn == 15000 || pn == 19999)
        logf_("pe: %d calls (self %lx fn %lx gt %lx)", pn, (uint64_t)self, (uint64_t)fn, g_gt);
    uint64_t me = (uint64_t)scePthreadSelf(); thread_vote(me);
    if ((uint64_t)fn == 0x1183e070ULL && !g_ingame) {
        static uint64_t ep_t0 = 0; static int ep_n = 0;
        uint64_t nt = now_ms();
        if (nt - ep_t0 > 250) { ep_t0 = nt; ep_n = 1; } else ep_n++;
        if (ep_n >= 2) {
            g_endplay_ms = nt;
            if (g_umg_w) { g_umg_w = 0; g_umg_pc = 0; g_umg_paint_ms = 0; }
        }
    }
    if (!g_in_draw && ui_wanted() && plausible((uint64_t)self) && ui_canvas_self((uint64_t)self)) {
        uint64_t t = now_ms();
        if (t - g_canvas_last >= 8) {                      // any UCanvas draw in this title is a free render slot
            g_canvas_last = t;
            g_in_draw = 1;
            draw_ui_on_canvas((uint64_t)self);
            g_in_draw = 0;
            if (g_canvas_events++ < 4) logf_("ui: canvas %lx draws %d", (uint64_t)self, g_draw_ok);
        }
    }
    if (!g_in_draw && g_hud_obj && (uint64_t)self == g_hud_obj && ui_wanted()) {
        uint64_t c = frd64(g_hud_obj + g_canvas_off);      // HUD events fired while PostRender has the canvas set
        if (obj_is_class(c, "canvas")) {
            g_in_draw = 1;
            draw_ui_on_canvas(c);
            g_in_draw = 0;
        }
    }
    if (g_draw_idx && !g_in_draw && (uint32_t)frd64((uint64_t)fn + OBJ_NAME) == g_draw_idx) {
        ((pe_t)g_stub)(self, fn, params);          // let the HUD draw its own stuff first
        g_in_draw = 1;
        hud_draw((uint64_t)self);
        g_in_draw = 0;
        return;
    }
    if (!g_gt || me != g_gt) { ((pe_t)g_stub)(self, fn, params); return; }      // only the game thread may touch objects
    if (g_trace && !g_busy) trace_call((uint64_t)self, (uint64_t)fn, (uint8_t *)params);
    if ((uint64_t)fn == A_FN_INTERACT && !g_busy) learn_interact((uint64_t)self, (uint8_t *)params);
    if (__atomic_exchange_n(&g_busy, 1, __ATOMIC_ACQ_REL) == 0) {
        while (ld(&g_head) != ld(&g_tail)) {
            int h = ld(&g_head);
            const Fn *f = g_queue[h];
            st(&g_head, (h + 1) % QUEUE_SIZE);
            run_cmd(f);
        }
        auto_tick();
        ui_tick();
        __atomic_store_n(&g_busy, 0, __ATOMIC_RELEASE);
    }
    ph(PH_STUB);
    {
        if (g_waterguard && g_fn_waterdeep && (uint64_t)fn == g_fn_waterdeep && (uint64_t)self == g_wg_veh) {
            // the cannon we ride is already being held above the surface: its "water too deep" ejection is a no-op
            if (g_wg_logx++ < 8) logf_("water: swallowed OnWaterTooDeep for %lx", (uint64_t)self);
        }
        else if (seatlock_block((uint64_t)self, (uint64_t)fn)) { }   // seat lock: the ejection never reaches the game
        else {
            if (silent_enabled() && g_fn_suc && (uint64_t)fn == g_fn_suc && (uint64_t)self == g_pc && params)
                aim_spoof_camera((uint8_t *)params);
            if (silent_enabled() && g_fn_lw_dmg && (uint64_t)fn == g_fn_lw_dmg && params)
                aim_lw_pre((uint8_t *)params);
            ((pe_t)g_stub)(self, fn, params);         // the engine produces the real value first
            aim_shot_post((uint64_t)fn, (uint8_t *)params, (uint64_t)self);
            aim_projectile_tp_pe((uint64_t)self);
        }
        if (g_fn_hitnotify && (uint64_t)fn == g_fn_hitnotify && params) esp_on_hit((uint64_t)self, (uint8_t *)params);
        if (g_fn_dmg && (uint64_t)fn == g_fn_dmg && params) esp_on_damage((uint8_t *)params);
    }
    ph(PH_PE);
}

static int install_hook(void) {
    logf_("hook: installing (target %lx)", A_PROCESSEVENT);
    Detour_Construct(&g_det, DetourMode_x64);
    g_stub = Detour_DetourFunction(&g_det, A_PROCESSEVENT, (void *)&pe_hook);
    if (!g_stub) return -1;
    logf_("hook: detour ok (stub %p)", g_stub);
    if (A_HITNOTIFY && readable(A_HITNOTIFY, 16)) {
        Detour_Construct(&g_det_hn, DetourMode_x64);
        g_hn_orig = (hn_t)Detour_DetourFunction(&g_det_hn, A_HITNOTIFY, (void *)&hn_hook);
    }
    logf_("esp: OnDisplayHitNotify %lx -> %p (%s)", A_HITNOTIFY, (void *)g_hn_orig, g_hn_orig ? "hooked" : "not hooked");
    g_fn_gpvp = find_object_by_text("GetPlayerViewPoint", "Function");
    g_fn_hitnotify = find_object_by_text("OnDisplayHitNotify", "Function");
    g_fn_dmg = find_object_by_text("ClientAddDamageNumber", "Function");
    logf_("esp: GetPlayerViewPoint fn %lx, OnDisplayHitNotify fn %lx, ClientAddDamageNumber fn %lx",
          g_fn_gpvp, g_fn_hitnotify, g_fn_dmg);
    resolve_engine();
    g_draw_idx = find_fname_index("ReceiveDrawHUD");
    if (!g_draw_idx) g_draw_idx = scan_function_fname("ReceiveDrawHUD");
    logf_("menu: ReceiveDrawHUD name index %u, engine %lx (name pool %lx)", g_draw_idx, g_eng, A_NAMEPOOL);
    // v28 UI resources resolved here (worker thread) so opening the menu never stalls the game thread
    g_ps_name = find_fname_index("PrintString");
    if (g_ps_name) g_ps_fn = find_object_with_name(g_ps_name, "Function");
    if (!g_ps_fn) g_ps_fn = find_object_by_text("PrintString", "Function");
    if (!g_ps_key) g_ps_key = g_ps_name;
    g_ps_state = g_ps_fn ? 1 : -1;
    { uint32_t ci = find_fname_index("canvas");
      g_canvas_cls = ci ? find_object_with_name(ci, "Class") : 0;
      if (!g_canvas_cls) g_canvas_cls = find_object_by_text("canvas", "Class");
      if (!g_canvas_cls) g_canvas_cls = 1; }
    { uint32_t hi = find_fname_index("HUD");
      g_hud_cls = hi ? find_object_with_name(hi, "Class") : 0;
      if (!g_hud_cls) g_hud_cls = find_object_by_text("HUD", "Class"); }
    ui_unlock_messages();
    logf_("ui: PrintString %lx (name %u) canvas class %lx HUD class %lx", g_ps_fn, g_ps_name, g_canvas_cls, g_hud_cls);
    // v29: everything the Draw hook needs is resolved here, on the worker thread
    if (!g_cfn_text) g_cfn_text = find_object_by_text("K2_DrawText", "Function");
    if (!g_cfn_box) g_cfn_box = find_object_by_text("K2_DrawBox", "Function");
    if (!g_cfn_line) g_cfn_line = find_object_by_text("K2_DrawLine", "Function");
    g_font = find_font();
    int dh = install_draw_hook();
    logf_("ui: canvas fns text %lx box %lx line %lx font %lx; draw hook %s",
          g_cfn_text, g_cfn_box, g_cfn_line, g_font, dh ? "armato" : "FALLITO");
    return 0;
}

// ---- pad (libScePad from the game's own modules, as in the BO2 plugin) ----------------------------------
typedef int32_t (*pad_gethandle_t)(int32_t, uint32_t, uint32_t);
typedef int32_t (*pad_readstate_t)(int32_t, OrbisPadData *);
typedef int32_t (*pad_read_t)(int32_t, OrbisPadData *, int32_t);
static pad_gethandle_t p_gethandle; static pad_readstate_t p_readstate;
static int g_pad = -1;

// ---- tapout: while the menu is open the game gets a neutral pad -------------------------------------------
// libScePad exports scePadReadState/scePadRead as 16-byte wrapper stubs, not pointer thunks:
//     8004c60a0: 31 d2              xor edx, edx            ; hidden arg (0 = ReadState, 1 = ReadStateExt)
//     8004c60a2: e9 49 ec ff ff     jmp 8004c4cf0           ; shared implementation(handle, data, ext)
//     8004c60b0: 31 c9              xor ecx, ecx            ; hidden arg for scePadRead
//     8004c60b2: e9 e9 ed ff ff     jmp 8004c4ea0           ; shared implementation(handle, data, count, ext)
// Copying such a stub elsewhere (what Detour does) breaks the relative jump, which is why v31 crashed.
// v33 overwrites the whole 16-byte stub with `jmp [rip+0]` + our hook and calls the shared implementation
// itself, reproducing the hidden argument. Installed from the game thread when the menu first opens (that
// is the thread polling the pad), and our own poll calls the implementation directly, so the menu keeps
// working while the game sees a neutral controller.
static int32_t (*volatile p_rs_impl)(int32_t, OrbisPadData *, int32_t);
static int32_t (*volatile p_rd_impl)(int32_t, OrbisPadData *, int32_t, int32_t);
static pad_read_t p_read_export;               // scePadRead export (set in pad_init)
static void *p_readstate_ext, *p_read_ext;     // scePadReadStateExt / scePadReadExt (optional)
static int g_pad_hooked = 0;

static void pad_neutral(OrbisPadData *d) {
    d->buttons = 0;
    d->leftStick.x = 128; d->leftStick.y = 128;
    d->rightStick.x = 128; d->rightStick.y = 128;
    d->analogButtons.l2 = 0; d->analogButtons.r2 = 0;
    d->touch.fingers = 0;
}
static int tapout_active(void) { return g_menu || (g_tapout_until && now_ms() < g_tapout_until); }

// virtual button injection: OR a button into the state the game reads for a few frames. Used to press Square
// so the GAME ITSELF re-enters the cannon after an ejection - no UFunction replay, no stale pointers.
static void pad_inject(uint32_t btn, int ms) {
    g_pad_inj_btn = btn;
    g_pad_inj_until = now_ms() + (uint64_t)ms;
}
static void pad_inject_cancel(void) {                 // match ended: stop synthesising Square at once
    g_pad_inj_btn = 0;
    g_pad_inj_until = 0;
}
static void pad_inject_apply(OrbisPadData *d) {
    if (g_pad_inj_until && now_ms() < g_pad_inj_until) {
        d->buttons |= g_pad_inj_btn;
        if (g_pad_inj_btn & ORBIS_PAD_BUTTON_R2) d->analogButtons.r2 = 0xff;
    }
}

// kind 0 = ReadState(handle, data, ext), kind 1 = Read(handle, data, count, ext)
static int32_t pad_rs_common(int32_t h, OrbisPadData *d, int32_t ext) {
    int32_t r = p_rs_impl ? p_rs_impl(h, d, ext) : -1;
    if (r == 0 && d) {
        if (tapout_active()) { pad_neutral(d); g_pad_neutralised++; }
        else {
            pad_inject_apply(d);
            if ((d->buttons & ORBIS_PAD_BUTTON_R2) || d->analogButtons.r2 > 0x30) {
                g_pad_r2 = 1; g_pad_r2_until = now_ms() + 200;
            }
        }
    }
    return r;
}
static int32_t pad_rd_common(int32_t h, OrbisPadData *d, int32_t n, int32_t ext) {
    int32_t r = p_rd_impl ? p_rd_impl(h, d, n, ext) : -1;
    if (r >= 0 && d) {
        int32_t k = (n > 0 && n <= ORBIS_PAD_MAX_DATA_NUM) ? n : 1;
        for (int32_t i = 0; i < k; i++) {
            if (tapout_active()) pad_neutral(d + i);
            else {
                pad_inject_apply(d + i);
                if ((d[i].buttons & ORBIS_PAD_BUTTON_R2) || d[i].analogButtons.r2 > 0x30) {
                    g_pad_r2 = 1; g_pad_r2_until = now_ms() + 200;
                }
            }
        }
        if (tapout_active()) g_pad_neutralised++;
    }
    return r;
}
static int32_t pad_rs_hook(int32_t h, OrbisPadData *d) { return pad_rs_common(h, d, 0); }
static int32_t pad_rsx_hook(int32_t h, OrbisPadData *d) { return pad_rs_common(h, d, 1); }
static int32_t pad_rd_hook(int32_t h, OrbisPadData *d, int32_t n) { return pad_rd_common(h, d, n, 0); }
static int32_t pad_rdx_hook(int32_t h, OrbisPadData *d, int32_t n) { return pad_rd_common(h, d, n, 1); }

// Parse a libScePad 16-byte wrapper stub:
//   31 d2              xor edx, edx      ; kind 0 (ReadState), ext 0
//   31 c9              xor ecx, ecx      ; kind 1 (Read),      ext 0
//   ba 01 00 00 00     mov edx, 1        ; kind 0, ext 1 (ReadStateExt)
//   b9 01 00 00 00     mov ecx, 1        ; kind 1, ext 1 (ReadExt)
//   e9 rel32           jmp <shared implementation>
typedef struct { uint64_t impl; int kind, ext; } pad_stub_t;
static int pad_parse_stub(uint64_t addr, pad_stub_t *out) {
    if (!addr || !readable(addr, 16)) return 0;
    const uint8_t *p = (const uint8_t *)addr;
    int kind, ext; uint64_t at;
    if (p[0] == 0x31 && p[1] == 0xd2) { kind = 0; ext = 0; at = addr + 2; }
    else if (p[0] == 0x31 && p[1] == 0xc9) { kind = 1; ext = 0; at = addr + 2; }
    else if (p[0] == 0xba && p[1] == 1 && p[2] == 0 && p[3] == 0 && p[4] == 0) { kind = 0; ext = 1; at = addr + 5; }
    else if (p[0] == 0xb9 && p[1] == 1 && p[2] == 0 && p[3] == 0 && p[4] == 0) { kind = 1; ext = 1; at = addr + 5; }
    else return 0;
    if (!readable(at, 5) || *(const uint8_t *)at != 0xe9) return 0;
    int32_t rel; memcpy(&rel, (const void *)(at + 1), 4);
    uint64_t impl = at + 5 + (int64_t)rel;
    if (!readable(impl, 16)) return 0;
    out->impl = impl; out->kind = kind; out->ext = ext;
    return 1;
}

// Replace a 16-byte stub with `jmp qword ptr [rip+N]` + the hook address.
// When the stub's own jmp ends before offset 8 (the `31 xx` form), the swap is a single aligned
// 64-bit store, so a thread can never execute a half-written instruction.
static int pad_write_stub(uint64_t addr, void *hook) {
    if (addr & 7) { logf_("tapout: stub %lx not 8-byte aligned", addr); return 0; }
    const uint8_t *p = (const uint8_t *)addr;
    int jmp_end = (p[0] == 0x31) ? 7 : 10;             // end offset of the original jmp
    if (jmp_end <= 8) {
        if (!patch_qword(addr + 8, (uint64_t)hook, 0)) { logf_("tapout: patch payload %lx failed", addr + 8); return 0; }
        if (!patch_qword(addr, 0x90900000000225ffULL, 0)) { logf_("tapout: patch jmp %lx failed", addr); return 0; }
    } else {                                             // 5-byte prefix stub: old jmp covers offset 8
        uint8_t patch[16];
        memset(patch, 0x90, sizeof patch);
        patch[0] = 0xff; patch[1] = 0x25;                // jmp qword ptr [rip+0]
        memcpy(patch + 6, &hook, 8);
        if (!patch_bytes(addr, patch, sizeof patch)) { logf_("tapout: patch stub %lx failed", addr); return 0; }
    }
    return 1;
}

static void pad_install_tapout(void) {
    if (cfg_off || cfg_nopad) return;
    if (g_pad_hooked || !p_readstate) return;
    g_pad_hooked = 1;

    // candidates: the resolved exports and the stubs in their slots (Ext variants sit next to them)
    uint64_t cand[12]; int nc = 0;
    uint64_t rs0 = (uint64_t)p_readstate, rd0 = (uint64_t)p_read_export;
    for (int i = 0; i < 4; i++) cand[nc++] = rs0 + i * 0x10;
    if (rd0) for (int i = 0; i < 4; i++) cand[nc++] = rd0 + i * 0x10;
    if (p_readstate_ext) cand[nc++] = (uint64_t)p_readstate_ext;
    if (p_read_ext) cand[nc++] = (uint64_t)p_read_ext;

    // pass 1: find the two shared implementations
    uint64_t impl_state = 0, impl_count = 0;
    pad_stub_t s;
    if (pad_parse_stub(rs0, &s)) { if (s.kind == 0) impl_state = s.impl; else impl_count = s.impl; }
    if (rd0 && pad_parse_stub(rd0, &s)) { if (s.kind == 0) impl_state = s.impl; else impl_count = s.impl; }
    if (!impl_state && !impl_count) {
        logf_("tapout: no wrapper stub at readstate %p / read %p - tapout unavailable", p_readstate, p_read_export);
        return;
    }

    // pass 2: patch every stub that jumps into one of those implementations
    int n = 0;
    for (int i = 0; i < nc; i++) {
        int dup = 0;
        for (int j = 0; j < i; j++) if (cand[j] == cand[i]) dup = 1;
        if (dup || !pad_parse_stub(cand[i], &s)) continue;
        if (s.impl != (s.kind == 0 ? impl_state : impl_count)) continue;
        // publish the implementation before the stub starts calling into the hook
        if (s.kind == 0) p_rs_impl = (int32_t (*)(int32_t, OrbisPadData *, int32_t))s.impl;
        else             p_rd_impl = (int32_t (*)(int32_t, OrbisPadData *, int32_t, int32_t))s.impl;
        void *hook = (s.kind == 0) ? (s.ext ? (void *)&pad_rsx_hook : (void *)&pad_rs_hook)
                                   : (s.ext ? (void *)&pad_rdx_hook : (void *)&pad_rd_hook);
        if (pad_write_stub(cand[i], hook)) {
            n++;
            logf_("tapout: %s%s stub %lx -> %p (impl %lx)", s.kind ? "read" : "readstate", s.ext ? "ext" : "", cand[i], hook, s.impl);
        }
    }
    logf_("tapout: %d stubs patched; rs impl %lx rd impl %lx", n, (uint64_t)p_rs_impl, (uint64_t)p_rd_impl);
    if (!n) logf_("tapout: patch failed - the menu will not freeze the game");
}
static int32_t pad_read_own(int32_t h, OrbisPadData *d) {     // menu poll: always the untouched state
    if (p_rs_impl) return p_rs_impl(h, d, 0);
    return p_readstate ? p_readstate(h, d) : -1;
}
static int pad_init(void) {
    static int tried = 0, loaded = 0;
    if (g_pad >= 0) return 1;
    if (!p_readstate) {
        OrbisKernelModule mods[256]; size_t n = 0;
        int r = sceKernelGetModuleList(mods, 256, &n);
        if (r != 0) { if (!tried) logf_("pad: sceKernelGetModuleList failed %x", r); tried = 1; return 0; }
        for (size_t i = 0; i < n && !p_readstate; i++) {              // any module that exports the pad API
            void *rs = 0, *gh = 0, *rd = 0, *rse = 0, *rde = 0;
            sceKernelDlsym(mods[i], "scePadReadState", &rs); sceKernelDlsym(mods[i], "scePadGetHandle", &gh);
            sceKernelDlsym(mods[i], "scePadRead", &rd);
            sceKernelDlsym(mods[i], "scePadReadStateExt", &rse); sceKernelDlsym(mods[i], "scePadReadExt", &rde);
            if (rs && gh) {
                OrbisKernelModuleInfo mi; memset(&mi, 0, sizeof mi); mi.size = sizeof mi; sceKernelGetModuleInfo(mods[i], &mi);
                p_readstate = (pad_readstate_t)rs; p_gethandle = (pad_gethandle_t)gh;
                p_read_export = (pad_read_t)rd;
                p_readstate_ext = rse; p_read_ext = rde;
                logf_("pad module %s: gethandle %p readstate %p read %p (ext %p/%p)", mi.name, gh, rs, rd, rse, rde);
            }
        }
        if (!p_readstate && !loaded) {                                // not loaded by the game: load it ourselves
            loaded = 1;
            uint32_t h = sceKernelLoadStartModule("libScePad.sprx", 0, 0, 0, 0, 0);
            void *rs = 0, *gh = 0, *rd = 0, *rse = 0, *rde = 0;
            if ((int32_t)h > 0) {
                sceKernelDlsym(h, "scePadReadState", &rs); sceKernelDlsym(h, "scePadGetHandle", &gh);
                sceKernelDlsym(h, "scePadRead", &rd);
                sceKernelDlsym(h, "scePadReadStateExt", &rse); sceKernelDlsym(h, "scePadReadExt", &rde);
            }
            logf_("pad: %zu modules, none exports the pad API; LoadStartModule(libScePad) = %x rs %p gh %p rd %p", n, h, rs, gh, rd);
            if (rs && gh) {
                p_readstate = (pad_readstate_t)rs; p_gethandle = (pad_gethandle_t)gh;
                p_read_export = (pad_read_t)rd; p_readstate_ext = rse; p_read_ext = rde;
            }
        }
        if (!p_readstate || !p_gethandle) return 0;
    }
    int32_t user = -1;
    int ur = sceUserServiceGetInitialUser(&user);
    if (ur != 0 || user < 0) { if (!tried) logf_("pad: GetInitialUser failed %x user %d", ur, user); tried = 1; return 0; }
    int h = p_gethandle(user, 0, 0);
    if (h < 0) { if (!tried) logf_("pad: scePadGetHandle failed %x", h); tried = 1; return 0; }
    g_pad = h;
    logf_("pad handle %d (user %x)", h, user);
    return 1;
}

// ---- menu input: R1+Square opens/closes, L1/R1 switch tabs, UP/DOWN scroll (with hold repeat),
//                  LEFT/RIGHT adjust values or toggle, CROSS toggles/runs, CIRCLE closes ----
static void menu_activate(const MenuItem *it, int dir) {
    switch (it->act) {
    // 1. AIM
    case ACT_AIM:
        if (g_aim_mode == 1) request(find_fn("silent"));
        request(find_fn("aim"));
        break;
    case ACT_AIM_MODE:
        g_aim_mode = !g_aim_mode;
        if (g_aim) { g_silent = g_aim_mode ? 1 : 0; }
        break;
    case ACT_AIM_KEY:     g_aim_key = (g_aim_key + AIM_KEYS + (dir < 0 ? -1 : 1)) % AIM_KEYS; break;
    case ACT_AIM_PART:    g_menu_dir = dir; request(find_fn("aimpart")); request(find_fn("silentpart")); break;
    case ACT_AIM_SMOOTH:  g_menu_dir = dir; request(find_fn("aimsmooth")); break;
    case ACT_AIM_BONE_OFF:
        g_aim_bone_off += (dir < 0 ? -2 : 2);
        if (g_aim_bone_off < -20) g_aim_bone_off = 20;
        if (g_aim_bone_off > 20) g_aim_bone_off = -20;
        break;
    case ACT_AIM_VIS:     g_aim_vis = !g_aim_vis; break;
    case ACT_AIM_PRIO:    g_aim_prio = !g_aim_prio; break;
    case ACT_TEAM_CHK:    g_team_check = !g_team_check; break;
    case ACT_SKIP_BOT:    g_aim_skip_bot = !g_aim_skip_bot; break;
    case ACT_SKIP_DBNO:   g_aim_skip_dbno = !g_aim_skip_dbno; break;
    case ACT_TRIG:        g_triggerbot = !g_triggerbot; break;
    case ACT_TRIG_MODE:   g_trig_mode = !g_trig_mode; break;

    // 2. AIM FOV
    case ACT_AIM_FOV:     g_menu_dir = dir; request(find_fn("aimfov")); break;
    case ACT_SILENT_FOV:  g_menu_dir = dir; request(find_fn("silentfov")); break;
    case ACT_FOV_CIRCLE:  g_fov_circle = (g_fov_circle + 3 + (dir < 0 ? -1 : 1)) % 3; break;
    case ACT_FOV_THICK:   g_fov_thick = 1 + ((g_fov_thick - 1 + 5 + (dir < 0 ? -1 : 1)) % 5); break;
    case ACT_FOV_COL:     g_fov_col = (g_fov_col + 7 + (dir < 0 ? -1 : 1)) % 7; break;
    case ACT_SPINBOT:     g_spinbot = !g_spinbot; break;
    case ACT_SPIN_SPD: {
        static const int ss[] = { 360, 720, 1080, 1800, 3600 };
        int k = 1; for (int i = 0; i < 5; i++) if (g_spinbot_spd == ss[i]) { k = (i + 5 + (dir < 0 ? -1 : 1)) % 5; break; }
        g_spinbot_spd = ss[k];
    } break;

    // 3. PLAYER ESP
    case ACT_ESP_PLR:     request(find_fn("pesp")); break;
    case ACT_ESP_BOX:     g_esp_box = (g_esp_box + 3 + (dir < 0 ? -1 : 1)) % 3; break;
    case ACT_ESP_SKEL:    request(find_fn("skel")); break;
    case ACT_ESP_HEAD:    g_esp_head = !g_esp_head; break;
    case ACT_ESP_NAME:    g_esp_name = !g_esp_name; break;
    case ACT_ESP_DIST_LBL:g_esp_dist_lbl = !g_esp_dist_lbl; break;
    case ACT_ESP_HP:      request(find_fn("hpbar")); break;
    case ACT_ESP_WPN:     g_esp_wpn = !g_esp_wpn; break;
    case ACT_ESP_KILLS:   g_esp_kills = !g_esp_kills; break;
    case ACT_ARROW_ESP:   g_arrow_esp = !g_arrow_esp; break;
    case ACT_ESP_SNAP:    g_esp_snap = (g_esp_snap + 4 + (dir < 0 ? -1 : 1)) % 4; break;
    case ACT_CLEAN_LBL:   g_clean_lbl = !g_clean_lbl; break;

    // 4. ESP STYLE
    case ACT_VIS_COL:     g_vis_col = (g_vis_col + 8 + (dir < 0 ? -1 : 1)) % 8; break;
    case ACT_NVIS_COL:    g_nvis_col = (g_nvis_col + 8 + (dir < 0 ? -1 : 1)) % 8; break;
    case ACT_RAINBOW:     g_rainbow = !g_rainbow; break;
    case ACT_ESP_THICK:   g_esp_thick = 1 + ((g_esp_thick - 1 + 5 + (dir < 0 ? -1 : 1)) % 5); break;
    case ACT_SNAP_THK:    g_snap_thk = 1 + ((g_snap_thk - 1 + 4 + (dir < 0 ? -1 : 1)) % 4); break;
    case ACT_ESP_CHAMS:   g_esp_chams = (g_esp_chams + 4 + (dir < 0 ? -1 : 1)) % 4; if (!g_esp_chams) chams_clear_all(); break;
    case ACT_RGB_CHAMS:   g_rgb_chams = !g_rgb_chams; break;
    case ACT_ESP_FILL:    g_esp_fill = !g_esp_fill; break;

    // 5. ESP RANGE
    case ACT_ESP_DIST: {
        static const int ds[] = { 0, 50, 100, 150, 200, 300, 500, 1000, 2000 };
        int k = 5; for (int i = 0; i < 9; i++) if (g_esp_plr_dist == ds[i]) { k = (i + 9 + (dir < 0 ? -1 : 1)) % 9; break; }
        g_esp_plr_dist = ds[k];
    } break;
    case ACT_SKEL_DIST: {
        static const int sd[] = { 0, 30, 60, 100, 160, 250, 400, 750, 1000 };
        int k = 4; for (int i = 0; i < 9; i++) if (g_skel_dist == sd[i]) { k = (i + 9 + (dir < 0 ? -1 : 1)) % 9; break; }
        g_skel_dist = sd[k];
    } break;
    case ACT_NAME_DIST: {
        static const int nd[] = { 0, 50, 100, 200, 300, 500, 1000, 1500 };
        int k = 4; for (int i = 0; i < 8; i++) if (g_name_dist == nd[i]) { k = (i + 8 + (dir < 0 ? -1 : 1)) % 8; break; }
        g_name_dist = nd[k];
    } break;
    case ACT_WPN_DIST: {
        static const int wd[] = { 0, 30, 60, 120, 200, 350, 600, 1000 };
        int k = 4; for (int i = 0; i < 8; i++) if (g_wpn_dist == wd[i]) { k = (i + 8 + (dir < 0 ? -1 : 1)) % 8; break; }
        g_wpn_dist = wd[k];
    } break;
    case ACT_ARROW_DIST: {
        static const int ad[] = { 0, 50, 100, 200, 300, 500, 1000 };
        int k = 4; for (int i = 0; i < 7; i++) if (g_arrow_dist == ad[i]) { k = (i + 7 + (dir < 0 ? -1 : 1)) % 7; break; }
        g_arrow_dist = ad[k];
    } break;
    case ACT_SIMP_DIST: {
        static const int sm[] = { 0, 50, 100, 150, 250, 400, 600, 800 };
        int k = 0; for (int i = 0; i < 8; i++) if (g_simp_dist == sm[i]) { k = (i + 8 + (dir < 0 ? -1 : 1)) % 8; break; }
        g_simp_dist = sm[k];
    } break;

    // 6. LOOT
    case ACT_ESP_LOOT:    request(find_fn("lootesp")); break;
    case ACT_LOOT_DIST: {
        static const int ld_[] = { 30, 60, 100, 150, 250, 350, 500 };
        int k = 3; for (int i = 0; i < 7; i++) if (g_loot_dist == ld_[i]) { k = (i + 7 + (dir < 0 ? -1 : 1)) % 7; break; }
        g_loot_dist = ld_[k];
    } break;
    case ACT_ESP_AMMO:    request(find_fn("ammosp")); break;
    case ACT_LOOT_HEAL:   g_loot_heal = !g_loot_heal; break;
    case ACT_LOOT_WPN:    g_loot_wpn = !g_loot_wpn; break;
    case ACT_LOOT_RAR:    g_loot_min_rar = (g_loot_min_rar + 5 + (dir < 0 ? -1 : 1)) % 5; break;
    case ACT_AUTOPICK:    g_autopick = !g_autopick; if (g_autopick) g_cann_scan = 0; break;
    case ACT_AUTOPICK_R:
        g_autopick_r += (dir < 0 ? -40 : 40);
        if (g_autopick_r < 160) g_autopick_r = 500;
        if (g_autopick_r > 500) g_autopick_r = 160;
        break;
    case ACT_ESP_CHEST:   request(find_fn("chestesp")); break;
    case ACT_ESP_DROP:    request(find_fn("dropesp")); break;
    case ACT_AURA:        request(find_fn("aura")); break;

    // 7. PICKAXE
    case ACT_PK_MOD:      g_pk_mod = !g_pk_mod; break;
    case ACT_PK_MULT:
        g_pk_mult += (dir < 0 ? -5 : 5);
        if (g_pk_mult < 10) g_pk_mult = 50;
        if (g_pk_mult > 50) g_pk_mult = 10;
        break;
    case ACT_AUTOPK:      g_autopk = !g_autopk; break;

    // 8. CROSSHAIR
    case ACT_CROSSHAIR:   g_crosshair = (g_crosshair + 4 + (dir < 0 ? -1 : 1)) % 4; break;
    case ACT_CH_SZ:       g_ch_sz += (dir < 0 ? -2 : 2); if (g_ch_sz < 4) g_ch_sz = 24; if (g_ch_sz > 24) g_ch_sz = 4; break;
    case ACT_CH_GAP:      g_ch_gap += (dir < 0 ? -1 : 1); if (g_ch_gap < 0) g_ch_gap = 12; if (g_ch_gap > 12) g_ch_gap = 0; break;
    case ACT_CH_THK:      g_ch_thk = 1 + ((g_ch_thk - 1 + 4 + (dir < 0 ? -1 : 1)) % 4); break;
    case ACT_CH_COL:      g_ch_col = (g_ch_col + 7 + (dir < 0 ? -1 : 1)) % 7; break;
    case ACT_HITMARKER:   g_hitmarker = !g_hitmarker; break;
    case ACT_DMG_NUMS:    g_dmg_nums = !g_dmg_nums; break;

    // 9. PLAYER
    case ACT_INST_REVIVE: g_inst_revive = !g_inst_revive; break;
    case ACT_CAM_FOV:     g_menu_dir = dir; request(find_fn("fov")); break;
    case ACT_AUTODOOR:    g_autodoor = !g_autodoor; if (g_autodoor) g_cann_scan = 0; break;
    case ACT_PLAYER_FLY:  g_player_fly = !g_player_fly; break;
    case ACT_FLY_SPD: {
        static const int fs[] = { 1000, 1500, 2500, 4000, 6000 };
        int k = 2; for (int i = 0; i < 5; i++) if (g_fly_spd == fs[i]) { k = (i + 5 + (dir < 0 ? -1 : 1)) % 5; break; }
        g_fly_spd = fs[k];
    } break;
    case ACT_SIZE_MULT: {
        static const int sz[] = { 35, 50, 75, 100, 150, 200, 300 };
        int k = 3; for (int i = 0; i < 7; i++) if (g_size_pct == sz[i]) { k = (i + 7 + (dir < 0 ? -1 : 1)) % 7; break; }
        g_size_pct = sz[k];
    } break;
    case ACT_SELF_HIDE:   g_self_hidden = !g_self_hidden; break;
    case ACT_FAST_BUILD:  g_fast_build = !g_fast_build; break;
    case ACT_TURN_SPD: {
        static const int tp[] = { 100, 125, 150, 200, 250, 300 };
        int k = 0; for (int i = 0; i < 6; i++) if (g_turn_pct == tp[i]) { k = (i + 6 + (dir < 0 ? -1 : 1)) % 6; break; }
        g_turn_pct = tp[k];
    } break;

    // 10. INTERFACE
    case ACT_MENU_SCALE:  g_menu_scale += (dir < 0 ? -5 : 5); if (g_menu_scale < 70) g_menu_scale = 130; if (g_menu_scale > 130) g_menu_scale = 70; break;
    case ACT_TEXT_SCALE:  g_text_scale += (dir < 0 ? -5 : 5); if (g_text_scale < 80) g_text_scale = 140; if (g_text_scale > 140) g_text_scale = 80; break;
    case ACT_MENU_POS:    g_menu_pos = (g_menu_pos + 4 + (dir < 0 ? -1 : 1)) % 4; break;
    case ACT_MENU_BG_OP:  g_menu_bg_op += (dir < 0 ? -5 : 5); if (g_menu_bg_op < 55) g_menu_bg_op = 100; if (g_menu_bg_op > 100) g_menu_bg_op = 55; break;
    case ACT_FPS_SHOW:    g_fps_show = !g_fps_show; break;
    case ACT_MENU_THEME:  g_theme = (g_theme + MENU_THEMES + (dir < 0 ? -1 : 1)) % MENU_THEMES; break;
    case ACT_WM_ON:       g_wm_on = !g_wm_on; break;
    case ACT_WM_X:        g_wm_x = (g_wm_x + 105 + (dir < 0 ? -5 : 5)) % 105; if (g_wm_x > 100) g_wm_x = 100; break;
    case ACT_WM_Y:        g_wm_y = (g_wm_y + 105 + (dir < 0 ? -5 : 5)) % 105; if (g_wm_y > 100) g_wm_y = 100; break;
    case ACT_FL_ON:       g_feat_list = !g_feat_list; break;
    case ACT_FL_X:        g_fl_x = (g_fl_x + 105 + (dir < 0 ? -5 : 5)) % 105; if (g_fl_x > 100) g_fl_x = 100; break;
    case ACT_FL_Y:        g_fl_y = (g_fl_y + 105 + (dir < 0 ? -5 : 5)) % 105; if (g_fl_y > 100) g_fl_y = 100; break;
    case ACT_ENEMY_HUD:   g_enemy_hud = !g_enemy_hud; break;
    case ACT_EH_X:        g_eh_x = (g_eh_x + 105 + (dir < 0 ? -5 : 5)) % 105; if (g_eh_x > 100) g_eh_x = 100; break;
    case ACT_EH_Y:        g_eh_y = (g_eh_y + 105 + (dir < 0 ? -5 : 5)) % 105; if (g_eh_y > 100) g_eh_y = 100; break;
    case ACT_MENU_X:      g_menu_pos = 0; g_menu_x = (g_menu_x + 105 + (dir < 0 ? -5 : 5)) % 105; if (g_menu_x > 100) g_menu_x = 100; break;
    case ACT_MENU_Y:      g_menu_pos = 0; g_menu_y = (g_menu_y + 105 + (dir < 0 ? -5 : 5)) % 105; if (g_menu_y > 100) g_menu_y = 100; break;
    case ACT_STREAMER:    g_streamer = !g_streamer; break;

    // 11. ADVANCED ENTRY + 10 TOOLS
    case ACT_OPEN_ADV:    g_adv_mode = 1; g_adv_tab = 0; g_msel = 0; g_mscroll = 0; g_menu_lvl = 0; break;
    case ACT_WPN_RATE:    g_wpn_rate += (dir < 0 ? -25 : 25); if (g_wpn_rate < 100) g_wpn_rate = 300; if (g_wpn_rate > 300) g_wpn_rate = 100; break;
    case ACT_NO_RECOIL:   g_no_recoil = !g_no_recoil; break;
    case ACT_NO_OVERHEAT: g_no_overheat = !g_no_overheat; break;
    case ACT_NO_SPREAD:   g_no_spread = !g_no_spread; break;
    case ACT_AUTOFIRE:    g_autofire = !g_autofire; break;
    case ACT_ADS_AIR:     g_ads_air = !g_ads_air; break;

    case ACT_VEH_FLY:         g_veh_fly = !g_veh_fly; break;
    case ACT_FLY_VEH_MARKER:  g_marker_fly = !g_marker_fly; break;
    case ACT_MARKER_SPD:      g_marker_spd += (dir < 0 ? -500 : 500); if (g_marker_spd < 1500) g_marker_spd = 8000; if (g_marker_spd > 8000) g_marker_spd = 1500; break;
    case ACT_WARP_VEH_MARKER:
    case ACT_TP_FOOT_MARKER:  request(find_fn("tpmarker")); break;
    case ACT_GOTO_CANNON:     request(find_fn("gotocannon")); break;
    case ACT_CANNON_REQ:      request(find_fn("cannon")); break;
    case ACT_KICK_GUARD:      request(find_fn("kickguard")); break;
    case ACT_WATER_GUARD:     request(find_fn("waterguard")); break;
    case ACT_SEAT_LOCK:       request(find_fn("seatlock")); break;

    case ACT_MOVE_STYLE:
        g_move_style = (g_move_style + 3 + (dir < 0 ? -1 : 1)) % 3;
        request(find_fn(g_move_style == 0 ? "walk" : (g_move_style == 1 ? "fly" : "ghostmove")));
        break;
    case ACT_HOLD_MOVE:   g_hold_move = !g_hold_move; break;
    case ACT_DESTROY_TGT: request(find_fn("destroytgt")); break;
    case ACT_HIDE_TGT:    request(find_fn("hidetgt")); break;
    case ACT_TOUR:        request(find_fn("tour")); break;
    case ACT_TOUR_MODE:   request(find_fn("instant")); break;
    case ACT_CHEST_SPD: {
        static const uint64_t spd[] = { 100, 200, 500, 1000, 1500, 2000, 2500 };
        int k = 1; for (int i = 0; i < 7; i++) if (g_tstep == spd[i]) { k = (i + 7 + (dir < 0 ? -1 : 1)) % 7; break; }
        g_tstep = spd[k];
    } break;
    case ACT_TP_CHEST:    request(find_fn("tpchest")); break;
    case ACT_AURA_R: {
        static const double rs[] = { 150.0, 250.0, 320.0, 500.0, 750.0, 1000.0, 1500.0 };
        int k = 2; for (int i = 0; i < 7; i++) if (g_aura_r == rs[i]) { k = (i + 7 + (dir < 0 ? -1 : 1)) % 7; break; }
        g_aura_r = rs[k];
    } break;

    case ACT_FPS_BOOST:   g_fps_boost = (g_fps_boost + 3 + (dir < 0 ? -1 : 1)) % 3; request(find_fn("fpsboost")); break;
    case ACT_GFX_RES:     g_gfx_res += (dir < 0 ? -5 : 5); if (g_gfx_res < 50) g_gfx_res = 100; if (g_gfx_res > 100) g_gfx_res = 50; break;
    case ACT_GFX_VIEW:    g_gfx_view += (dir < 0 ? -10 : 10); if (g_gfx_view < 50) g_gfx_view = 150; if (g_gfx_view > 150) g_gfx_view = 50; break;
    case ACT_GFX_APPLY:   request(find_fn("gfxcustom")); break;
    case ACT_FPS_UNLOCK:  g_fps_unlock = (g_fps_unlock + 3 + (dir < 0 ? -1 : 1)) % 3; request(find_fn("fpsunlock")); break;
    case ACT_FPS_SHAD:    g_fps_shadows = !g_fps_shadows; request(find_fn("fpsboost")); break;
    case ACT_FPS_FOL:     g_fps_foliage = !g_fps_foliage; request(find_fn("fpsboost")); break;

    case ACT_ESP_FILTER:  g_esp_filter = (g_esp_filter + 5 + (dir < 0 ? -1 : 1)) % 5; break;
    case ACT_STENCIL_ID:  g_stencil_id = 1 + ((g_stencil_id - 1 + 7 + (dir < 0 ? -1 : 1)) % 7); break;
    case ACT_SHOW_OPENED: g_show_opened = !g_show_opened; break;
    case ACT_WORLD_DIST: {
        static const int ws[] = { 50, 100, 150, 200, 300, 500, 800 };
        int k = 4; for (int i = 0; i < 7; i++) if (g_esp_world_dist == ws[i]) { k = (i + 7 + (dir < 0 ? -1 : 1)) % 7; break; }
        g_esp_world_dist = ws[k];
    } break;
    case ACT_ESP_VEH:     request(find_fn("vesp")); break;
    case ACT_ESP_CANNON:  request(find_fn("esp")); break;

    case ACT_CON_SEL:     g_console_sel = (g_console_sel + N_CONSOLE_CMDS + (dir < 0 ? -1 : 1)) % N_CONSOLE_CMDS; break;
    case ACT_CON_RUN:     request(find_fn("conexec")); break;

    case ACT_TROPHIES:    request(find_fn("trophies")); break;
    case ACT_THANK_BUS:   request(find_fn("thankbus")); break;
    case ACT_GIVE_MATS:   request(find_fn("givemats")); break;
    case ACT_FULL_KIT:    request(find_fn("fullkit")); break;
    case ACT_GOOD_WPNS:   request(find_fn("goodweapons")); break;
    case ACT_TP_ZONE:     request(find_fn("tpzone")); break;
    case ACT_FORCE_REVIVE:request(find_fn("revive")); break;
    case ACT_GOD_MODE:    request(find_fn("god")); break;
    case ACT_INF_AMMO:    request(find_fn("ammo")); break;
    case ACT_INF_MATS:    request(find_fn("buildmats")); break;

    case ACT_FREECAM:     request(find_fn("freecam")); break;
    case ACT_RESPAWN:     request(find_fn("respawn")); break;
    case ACT_CLEAR_FOG:   request(find_fn("clearfog")); break;
    case ACT_CFG_SAVE:
        if (settings_save()) Notify(TEX_ICON_SYSTEM, "#Get Smackd: Config Saved!");
        else Notify(TEX_ICON_SYSTEM, "#Get Smackd: Config Save Failed");
        break;
    case ACT_CFG_LOAD:
        settings_load(0);
        Notify(TEX_ICON_SYSTEM, "#Get Smackd: Config Loaded!");
        break;
    case ACT_CFG_AUTOLOAD: g_cfg_autoload = !g_cfg_autoload; break;
    case ACT_CFG_RESET:
        settings_reset_defaults();
        Notify(TEX_ICON_SYSTEM, "#Get Smackd: Defaults Restored");
        break;
    case ACT_STOP_ALL:
        g_size_pct = 100; g_player_fly = 0; g_veh_fly = 0; g_marker_fly = 0; g_self_hidden = 0;
        g_fast_build = 0; g_turn_pct = 100; g_no_recoil = 0; g_no_spread = 0; g_autofire = 0;
        g_ads_air = 0; g_triggerbot = 0; g_spinbot = 0; g_fov_chg = 0; g_fov_applied = 0;
        g_pk_mod = 0; g_autopk = 0; g_wpn_rate = 100; g_autodoor = 0; g_autopick = 0; g_inst_revive = 0;
        g_hold_move = 0; g_esp_chams = 0; chams_clear_all();
        if (g_fps_unlock) { g_fps_unlock = 0; request(find_fn("fpsunlock")); }
        request(find_fn("stop"));
        break;

    case ACT_SKIN_SEL:
        if (g_skin_count > 0) g_skin_sel = (g_skin_sel + g_skin_count + (dir < 0 ? -1 : 1)) % g_skin_count;
        else request(find_fn("skinapply"));
        break;
    case ACT_SKIN_APPLY:  request(find_fn("skinapply")); break;
    case ACT_SKIN_RESET:  request(find_fn("skinreset")); break;
    case ACT_BIG_HEAD:    request(find_fn("bighead")); break;

    case ACT_TOWER:       request(find_fn("tower")); break;
    case ACT_TOWER_H:
        g_tower_h += (dir < 0 ? -150 : 150);
        if (g_tower_h < 300) g_tower_h = 3000;
        if (g_tower_h > 3000) g_tower_h = 300;
        break;
    case ACT_RESET_VIS:   request(find_fn("reset")); break;
    case ACT_SCAN_NOW:    request(find_fn("scannow")); break;
    case ACT_TOUR5:       request(find_fn("tour5")); break;
    }
}

static void menu_key(uint32_t nav_pulse, uint32_t buttons) {
    int tab_cnt = g_adv_mode ? ADV_TABS : MENU_TABS;
    int *cur_tab = g_adv_mode ? &g_adv_tab : &g_mtab;
    if (*cur_tab < 0 || *cur_tab >= tab_cnt) *cur_tab = 0;
    const MenuItem *items = g_adv_mode ? ADV_TAB_LISTS[*cur_tab] : MENU_TAB_LISTS[*cur_tab];
    int count = g_adv_mode ? ADV_TAB_COUNTS[*cur_tab] : MENU_TAB_COUNTS[*cur_tab];
    if (g_msel < 0 || g_msel >= count) g_msel = 0;

    // L1/R1 always quick-cycle tabs in the current rail
    if (!(buttons & ORBIS_PAD_BUTTON_SQUARE)) {
        if (nav_pulse & ORBIS_PAD_BUTTON_L1) {
            *cur_tab = (*cur_tab + tab_cnt - 1) % tab_cnt;
            g_mscroll = 0; g_msel = 0;
            return;
        }
        if (nav_pulse & ORBIS_PAD_BUTTON_R1) {
            *cur_tab = (*cur_tab + 1) % tab_cnt;
            g_mscroll = 0; g_msel = 0;
            return;
        }
    }

    if (g_menu_lvl == 0) { // Rail focused (Tabs 1/11 or Tools 1/10)
        if (nav_pulse & ORBIS_PAD_BUTTON_UP) {
            *cur_tab = (*cur_tab + tab_cnt - 1) % tab_cnt;
            g_mscroll = 0; g_msel = 0;
        } else if (nav_pulse & ORBIS_PAD_BUTTON_DOWN) {
            *cur_tab = (*cur_tab + 1) % tab_cnt;
            g_mscroll = 0; g_msel = 0;
        } else if (nav_pulse & (ORBIS_PAD_BUTTON_CROSS | ORBIS_PAD_BUTTON_RIGHT)) {
            if (!g_adv_mode && *cur_tab == 10) {
                g_adv_mode = 1; g_adv_tab = 0; g_mscroll = 0; g_msel = 0;
            } else {
                g_menu_lvl = 1; g_mscroll = 0; g_msel = 0;
            }
        } else if (nav_pulse & ORBIS_PAD_BUTTON_CIRCLE) {
            if (g_adv_mode) {
                g_adv_mode = 0; g_mtab = 10; g_mscroll = 0; g_msel = 0;
            } else {
                g_menu = 0; g_tapout_until = now_ms() + 350;
                logf_("menu: closed (%u neutralised reads)", g_pad_neutralised);
            }
        }
        return;
    }

    // Settings focused
    if (nav_pulse & ORBIS_PAD_BUTTON_UP) {
        g_msel = (g_msel + count - 1) % count;
    } else if (nav_pulse & ORBIS_PAD_BUTTON_DOWN) {
        g_msel = (g_msel + 1) % count;
    } else if (nav_pulse & ORBIS_PAD_BUTTON_CIRCLE) {
        g_menu_lvl = 0;
    } else if (nav_pulse & ORBIS_PAD_BUTTON_LEFT) {
        menu_activate(&items[g_msel], -1);
    } else if (nav_pulse & ORBIS_PAD_BUTTON_RIGHT) {
        menu_activate(&items[g_msel], 1);
    } else if (nav_pulse & ORBIS_PAD_BUTTON_CROSS) {
        menu_activate(&items[g_msel], 1);
    }
}
static void pad_tick(void) {
    static uint32_t prev;
    if (!pad_init()) return;
    OrbisPadData d; memset(&d, 0, sizeof d);
    if (pad_read_own(g_pad, &d) != 0) { g_pad = -1; return; }
    g_pad_buttons = d.buttons;
    g_pad_l2 = ((d.buttons & ORBIS_PAD_BUTTON_L2) || d.analogButtons.l2 > 0x30) ? 1 : 0;
    g_pad_r2 = ((d.buttons & ORBIS_PAD_BUTTON_R2) || d.analogButtons.r2 > 0x30) ? 1 : 0;
    g_pad_lx = ((float)d.leftStick.x - 128.0f) / 128.0f;
    g_pad_ly = ((float)d.leftStick.y - 128.0f) / 128.0f;
    g_pad_cross = (d.buttons & ORBIS_PAD_BUTTON_CROSS) ? 1 : 0;
    g_pad_l3 = (d.buttons & ORBIS_PAD_BUTTON_L3) ? 1 : 0;
    if (g_pad_r2) g_pad_r2_until = now_ms() + 200;
    static int pn = 0;
    if ((pn % 75 == 0 && g_ingame) || (pn % 300 == 0 && !g_ingame && g_hud_hooked))
        crash_snapshot(g_ingame ? "live" : "lobby", 0);
    if (++pn % 150 == 0) {
        int phe = g_phase;
        if (phe < 0 || phe > PH_STUB) phe = 0;
        const char *sp = (const char *)g_subphase; if (!sp) sp = "?";
        logf_("pad: alive %d ticks (handle %d, buttons %x, phase %s, sub %s)", pn, g_pad, d.buttons, PH_NAMES[phe], sp);
        // watchdog: the pad reader survives a game-thread stall, so it is the right place to report one.
        // When the game thread stops calling ProcessEvent for ~7.5 s, dump the last calls it made.
        static uint32_t last_ctr = 1; static int quiet = 0;
        uint32_t c = g_pe_ctr;
        if (c == last_ctr) { if (quiet < 99) quiet++; } else { quiet = 0; last_ctr = c; }
        if (quiet == 3) {
            crash_snapshot("stall", 1);
            logf_("stall: no ProcessEvent for ~7.5 s (phase %s, sub %s, counter %u)", PH_NAMES[phe], sp, c);
            for (int k = 0; k < PE_RING; k++) {
                uint32_t idx = (g_pe_ri - PE_RING + (uint32_t)k) & (PE_RING - 1);
                uint64_t f_ = g_pe_ring[idx].fn, s_ = g_pe_ring[idx].self;
                char fnn[64] = "?", cl[64] = "?";
                if (plausible(f_)) obj_name(f_, fnn, sizeof fnn);
                if (plausible(s_)) class_name(frd64(s_ + OBJ_CLASS), cl, sizeof cl);
                logf_("  last pe[%d] %s (%lx) on %s (%lx)", k, fnn, f_, cl, s_);
            }
        }
    }
    static uint32_t pfull;
    static uint32_t rep_btn = 0;
    static uint64_t rep_next = 0;
    uint32_t edge = d.buttons & ~pfull; pfull = d.buttons;
    if (edge & ORBIS_PAD_BUTTON_SQUARE) g_pad_sq_ms = now_ms();

    uint32_t mask = 0; for (size_t i = 0; i < NFNS; i++) if (FNS[i].sp != 14) mask |= FNS[i].pad_combo;
    uint32_t b = d.buttons & mask;                         // exact match: L1+R1+R3 must not also fire L1+R1
    int menu_toggled = 0;
    for (size_t i = 0; i < NFNS; i++) {
        if (FNS[i].sp == 14) continue;
        uint32_t c = FNS[i].pad_combo;
        if (c && b == c && prev != c && !g_menu) {
            request(&FNS[i]);
        }
    }
    prev = b;
    {
        static int prev_open = 0;
        int open_hit = 0;
        if (g_open_bind == 0)      open_hit = ((d.buttons & ORBIS_PAD_BUTTON_OPTIONS) && (d.buttons & (ORBIS_PAD_BUTTON_TOUCH_PAD | 0x80000000u))) ? 1 : 0;
        else if (g_open_bind == 1) open_hit = (d.buttons & ORBIS_PAD_BUTTON_TOUCH_PAD) ? 1 : 0;
        else if (g_open_bind == 2) open_hit = ((d.buttons & (ORBIS_PAD_BUTTON_R1 | ORBIS_PAD_BUTTON_SQUARE)) == (ORBIS_PAD_BUTTON_R1 | ORBIS_PAD_BUTTON_SQUARE)) ? 1 : 0;
        else if (g_open_bind == 3) open_hit = ((d.buttons & (ORBIS_PAD_BUTTON_L1 | ORBIS_PAD_BUTTON_OPTIONS)) == (ORBIS_PAD_BUTTON_L1 | ORBIS_PAD_BUTTON_OPTIONS)) ? 1 : 0;
        if (open_hit && !prev_open) { request(find_fn("menu")); menu_toggled = 1; }
        prev_open = open_hit;
    }

    if (g_menu && !menu_toggled) {
        const uint32_t rep_mask = ORBIS_PAD_BUTTON_UP | ORBIS_PAD_BUTTON_DOWN |
                                  ORBIS_PAD_BUTTON_LEFT | ORBIS_PAD_BUTTON_RIGHT;
        uint32_t held_nav = d.buttons & rep_mask;
        uint32_t pulse = edge;
        uint64_t now = now_ms();
        if (edge & rep_mask) {
            rep_btn = edge & rep_mask;
            rep_next = now + 260;
        } else if (held_nav && (held_nav & rep_btn)) {
            if (now >= rep_next) {
                pulse |= rep_btn;
                rep_next = now + 75;
            }
        } else {
            rep_btn = 0;
        }
        if (pulse) {
            static int en = 0;
            if (en < 30) { logf_("menu: key pulse %x (buttons %x)", pulse, d.buttons); en++; }
            if (im_ue_ready()) im_ue_menu_key(pulse, d.buttons);
            else menu_key(pulse, d.buttons);
        }
    } else {
        rep_btn = 0;
    }
}

static void *worker_thread(void *arg) {
    (void)arg;
    uint64_t next = now_ms() + START_DELAY_US / 1000;
    int hooked_try = 0, checks = 0;
    for (;;) {
        sceKernelUsleep(PAD_POLL_MS * 1000);
        if (!hooked_try && now_ms() >= next) {
            // v128: the layout gate belongs here, when GObjects and the code are definitely mapped. Retry a
            // few times because a slow boot may still be initialising; refuse only if it never appears.
            uint64_t chunks = rd64(A_GOBJECTS);
            uint64_t c0 = plausible(chunks) ? rd64(chunks) : 0;
            int layout = plausible(c0) && readable(c0, 65536ULL * 24);
            int code = readable(A_PROCESSEVENT, 16);
            if ((!layout || !code) && !g_supported_title) {
                checks++;
                if (checks < 8) {
                    next = now_ms() + 5000;
                    logf_("build check %d: object table %s, code %s - waiting for the game to initialise",
                          checks, layout ? "ok" : "missing", code ? "ok" : "missing");
                    continue;
                }
                hooked_try = 1;
                logf_("build check failed: object table %s, code %s - not installing (this sprx is for the "
                      "CUSA07022/07669 v05.31 layout)", layout ? "ok" : "missing", code ? "ok" : "missing");
                continue;
            }
            hooked_try = 1;
            if (!layout || !code)
                logf_("build check: object table %s, code %s - known Fortnite title, installing anyway",
                      layout ? "ok" : "missing", code ? "ok" : "missing");
            else
                logf_("build check: object table ok, ProcessEvent target ok");
            int r = install_hook();
            if (r == 0) { st(&g_hooked, 1); logf_("ProcessEvent hooked at %lx (stub %p)", A_PROCESSEVENT, g_stub); }
            else logf_("hook failed, pad/socket commands would run on their own thread (can crash): disabled");
        }
        if (ld(&g_hooked)) pad_tick();
    }
    return 0;
}

// ---- command server -------------------------------------------------------------------------------------
static const Fn *find_fn(const char *n) {
    for (size_t i = 0; i < NFNS; i++) if (strcmp(FNS[i].name, n) == 0) return &FNS[i];
    return 0;
}
static void reply(int c, const char *fmt, ...) {
    char out[256]; va_list ap; va_start(ap, fmt); int n = vsnprintf(out, sizeof out, fmt, ap); va_end(ap);
    if (n > 0) sceNetSend(c, out, n, 0);
}
static void handle_line(int c, char *line) {
    char *e = line + strlen(line);
    while (e > line && (e[-1] == '\r' || e[-1] == '\n' || e[-1] == ' ')) *--e = 0;
    if (!strcmp(line, "status")) {
        int ok = resolve_pc();
        reply(c, "hook=%d pc=%lx cm=%lx chain=%d\n", ld(&g_hooked), g_pc, g_pc ? find_cm() : 0, ok);
        return;
    }
    if (!strcmp(line, "list")) {
        for (size_t i = 0; i < NFNS; i++) reply(c, "%s\n", FNS[i].name);
        return;
    }
    if (!strncmp(line, "radius ", 7)) {
        if (!ld(&g_hooked)) { reply(c, "hook not installed yet\n"); return; }
        strncpy(g_sc_text, line + 7, sizeof g_sc_text - 1); g_sc_text[sizeof g_sc_text - 1] = 0;
        line = (char *)"radius";
    }
    if (!strncmp(line, "speed ", 6)) {
        if (!ld(&g_hooked)) { reply(c, "hook not installed yet\n"); return; }
        strncpy(g_sc_text, line + 6, sizeof g_sc_text - 1); g_sc_text[sizeof g_sc_text - 1] = 0;
        line = (char *)"speed";
    }
    if (!strncmp(line, "sc ", 3)) {
        if (!ld(&g_hooked)) { reply(c, "hook not installed yet\n"); return; }
        strncpy(g_sc_text, line + 3, sizeof g_sc_text - 1); g_sc_text[sizeof g_sc_text - 1] = 0;
        line = (char *)"sc";
    }
    const Fn *f = find_fn(line);
    if (!f) { reply(c, "unknown: %s (try: list)\n", line); return; }
    if (!ld(&g_hooked)) { reply(c, "hook not installed yet (wait %us after game start)\n", START_DELAY_US / 1000000u); return; }
    reply(c, push_cmd(f) ? "queued\n" : "queue full\n");
}
static void *server_thread(void *arg) {
    (void)arg;
    int s = sceNetSocket("fn_chests", ORBIS_NET_AF_INET, ORBIS_NET_SOCK_STREAM, 0);
    if (s < 0) { logf_("sceNetSocket failed %x", s); return 0; }
    int one = 1; sceNetSetsockopt(s, 0xffff /* SOL_SOCKET */, 4 /* SO_REUSEADDR */, &one, sizeof one);
    OrbisNetSockaddr a; memset(&a, 0, sizeof a);
    a.len = 16; a.sa_family = ORBIS_NET_AF_INET;
    uint16_t port = sceNetHtons(CMD_PORT); memcpy(a.sa_data, &port, 2);   // sin_port; sin_addr = INADDR_ANY (zero)
    if (sceNetBind(s, &a, sizeof a) < 0 || sceNetListen(s, 2) < 0) { logf_("bind/listen %d failed", CMD_PORT); sceNetSocketClose(s); return 0; }
    logf_("command server on %d", CMD_PORT);
    for (;;) {
        int c = sceNetAccept(s, 0, 0);
        if (c < 0) { sceKernelUsleep(100000); continue; }
        char buf[128];
        int n = sceNetRecv(c, buf, sizeof buf - 1, 0);
        if (n > 0) { buf[n] = 0; handle_line(c, buf); }
        sceNetSocketClose(c);
    }
    return 0;
}

// ---- Orbis-safe crash flight recorder ------------------------------------------------------------------

static int c_app(char *dst, int pos, int cap, const char *s) {
    if (!s) s = "(null)";
    while (*s && pos < cap - 1) dst[pos++] = *s++;
    return pos;
}
static int c_hex(char *dst, int pos, int cap, uint64_t v) {
    static const char H[] = "0123456789abcdef";
    pos = c_app(dst, pos, cap, "0x");
    int started = 0;
    for (int sh = 60; sh >= 0; sh -= 4) {
        int d = (int)((v >> sh) & 0xf);
        if (d || started || sh == 0) {
            started = 1;
            if (pos < cap - 1) dst[pos++] = H[d];
        }
    }
    return pos;
}
static int c_dec(char *dst, int pos, int cap, int64_t v) {
    char tmp[24]; int tn = 0;
    if (v < 0) { if (pos < cap - 1) dst[pos++] = '-'; v = -v; }
    if (v == 0) tmp[tn++] = '0';
    while (v > 0 && tn < (int)sizeof tmp) { tmp[tn++] = (char)('0' + (v % 10)); v /= 10; }
    while (tn > 0 && pos < cap - 1) dst[pos++] = tmp[--tn];
    return pos;
}
static void crash_snapshot(const char *tag, int also_log) {
    static char buf[1024];
    int p = 0, cap = (int)sizeof buf;
    p = c_app(buf, p, cap, "==== FLIGHT ");
    p = c_app(buf, p, cap, BUILD_TAG);
    p = c_app(buf, p, cap, " ====\ntag=");
    p = c_app(buf, p, cap, tag ? tag : "tick");
    int phv = g_phase; if (phv < 0 || phv > PH_STUB) phv = 0;
    const char *sp = (const char *)g_subphase; if (!sp) sp = "?";
    p = c_app(buf, p, cap, " phase="); p = c_app(buf, p, cap, PH_NAMES[phv]);
    p = c_app(buf, p, cap, " sub="); p = c_app(buf, p, cap, sp);
    p = c_app(buf, p, cap, " ms="); p = c_dec(buf, p, cap, (int64_t)now_ms());
    p = c_app(buf, p, cap, "\ningame="); p = c_dec(buf, p, cap, g_ingame);
    p = c_app(buf, p, cap, " hud="); p = c_dec(buf, p, cap, g_hud_hooked);
    p = c_app(buf, p, cap, " esp="); p = c_dec(buf, p, cap, g_esp_plr);
    p = c_app(buf, p, cap, "/"); p = c_dec(buf, p, cap, g_esp_skel);
    p = c_app(buf, p, cap, "/"); p = c_dec(buf, p, cap, g_esp_chest);
    p = c_app(buf, p, cap, " aim="); p = c_dec(buf, p, cap, g_aim);
    p = c_app(buf, p, cap, "/"); p = c_dec(buf, p, cap, g_silent);
    p = c_app(buf, p, cap, " size="); p = c_dec(buf, p, cap, g_size_pct);
    p = c_app(buf, p, cap, " hide="); p = c_dec(buf, p, cap, g_self_hidden);
    p = c_app(buf, p, cap, " wpn="); p = c_hex(buf, p, cap, g_cur_wpn);
    p = c_app(buf, p, cap, "\npe_ring:");
    uint32_t ri = g_pe_ri;
    for (int k = 0; k < PE_RING; k++) {
        uint32_t slot = (ri - PE_RING + (uint32_t)k) & (PE_RING - 1);
        p = c_app(buf, p, cap, "\n  ["); p = c_dec(buf, p, cap, k);
        p = c_app(buf, p, cap, "] fn="); p = c_hex(buf, p, cap, g_pe_ring[slot].fn);
        p = c_app(buf, p, cap, " self="); p = c_hex(buf, p, cap, g_pe_ring[slot].self);
    }
    if (p < cap - 1) buf[p++] = '\n';
    int fd = sceKernelOpen(g_crash_path, 0x0001 | 0x0200 | 0x0400, 0666);   // TRUNC -> always holds latest live state
    if (fd < 0) fd = sceKernelOpen("/data/GoldHEN/fn_chests_crash.txt", 0x0001 | 0x0200 | 0x0400, 0666);
    if (fd >= 0) { sceKernelWrite(fd, buf, p); sceKernelClose(fd); }
    if (also_log) {
        int lfd = sceKernelOpen(g_log_path, 0x0001 | 0x0200 | 0x0008, 0666);
        if (lfd >= 0) { sceKernelWrite(lfd, buf, p); sceKernelClose(lfd); }
    }
}
static int check_dup_fn_chests(void) {
    OrbisKernelModule mods[256]; size_t n = 0;
    if (sceKernelGetModuleList(mods, 256, &n) != 0) return 0;
    int hits = 0;
    for (size_t i = 0; i < n; i++) {
        OrbisKernelModuleInfo mi; memset(&mi, 0, sizeof mi); mi.size = sizeof mi;
        if (sceKernelGetModuleInfo(mods[i], &mi) != 0) continue;
        if (strncmp(mi.name, "fn_chests", 9) == 0) hits++;
    }
    return hits > 1;
}

// ---- plugin entry ---------------------------------------------------------------------------------------
int32_t attr_public plugin_load(int32_t argc, const char *argv[]) {
    (void)argc; (void)argv;
    // Check the PREVIOUS start BEFORE writing this start's own marker: with 'A' written first, the check
    // always sees an unfinished file and keeps the plugin inert forever (that is exactly what v117-v122 did).
    {
        char last = 0;
        int same = boot_same_build();
        if (same && boot_last_stage(&last) && last != 'F') {
            if (last == 'X') {
                // a previous launch was already inert once: re-arm instead of locking the console out
                // for good (a manually copied sprx never gets the installer's marker cleanup).
                boot_reset();
            } else {
                boot_mark('X');
                return 0;                       // one inert launch after a crash: the game still boots
            }
        }
        if (!same) boot_reset();                // old build's marker (or none): start a fresh trace
    }
    boot_mark('A');
    // GoldHEN passes its own arguments to plugin_load, but they are NOT safe to read here: v123 died inside
    // the byte-checked argv read (boot trace A a b) before it could even open the log. Nothing on the load
    // path touches argv any more; the candidate folders below cover every known GoldHEN location.
    bootstrap_fs();
    boot_mark('B');
    struct proc_info pi;
    if (sys_sdk_proc_info(&pi) != 0) { logf_("fs: process info unavailable, off"); return 0; }
    boot_mark('C');
    logf_("==== #Get Smackd %s: %s v%s", BUILD_TAG, pi.titleid, pi.version);
    if (check_dup_fn_chests()) {
        logf_("dup: multiple fn_chests plugins loaded in memory - aborting duplicate instance!");
        Notify(TEX_ICON_SYSTEM, "#Get Smackd: Duplicate fn_chests in plugins.ini!");
        boot_mark('F');
        return 0;
    }
    crash_snapshot("boot", 0);
    logf_("flight: recorder active -> %s", g_crash_path);
    // v128: do NOT gate here. plugin_load runs before the game has created its object table, so a check at
    // this point reports "missing" even on a supported console (that is what disabled v127 everywhere).
    // The real check runs on the worker thread at hook time; here it is only a breadcrumb.
    g_supported_title = !strcmp(pi.titleid, "CUSA07022") || !strcmp(pi.titleid, "CUSA07669");
    {
        uint64_t chunks = rd64(A_GOBJECTS);
        uint64_t c0 = plausible(chunks) ? rd64(chunks) : 0;
        int layout = plausible(c0) && readable(c0, 65536ULL * 24);
        int code = readable(A_PROCESSEVENT, 16);
        logf_("build check at load: object table %s, code %s (%s v%s, %s title) - hook-time gate decides",
              layout ? "ok" : "not ready", code ? "ok" : "missing", pi.titleid, pi.version,
              g_supported_title ? "known" : "unknown");
    }
    logf_("hook in %u s", START_DELAY_US / 1000000u);
    boot_mark('D');
    cfg_load();
    if (cfg_off) { logf_("cfg: inert build, nothing will be installed"); boot_mark('E'); return 0; }
    Notify(TEX_ICON_SYSTEM, "#Get Smackd: R1+Square = menu");
    boot_mark('E');
    OrbisPthread t1, t2;
    scePthreadCreate(&t1, NULL, worker_thread, NULL, "fn_chests_w");
    scePthreadCreate(&t2, NULL, server_thread, NULL, "fn_chests_s");
    boot_mark('F');
    return 0;
}
int32_t attr_public plugin_unload(int32_t argc, const char *argv[]) { (void)argc; (void)argv; return 0; }
s32 attr_module_hidden module_start(s64 argc, const void *args) { (void)argc; (void)args; return 0; }
s32 attr_module_hidden module_stop(s64 argc, const void *args) { (void)argc; (void)args; return 0; }





