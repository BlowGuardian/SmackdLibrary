#pragma once
#include "menu/base/submenu.h"

#define OPTI_PAGE(cls)                                              \
    class cls : public menu::submenu::submenu {                     \
    public:                                                         \
        void load() override;                                       \
        void feature_update() override;                             \
        static cls* get() { static cls instance; return &instance; } \
    };

OPTI_PAGE(smackd_specials_menu)
OPTI_PAGE(opti_hub_menu)
OPTI_PAGE(opti_self_menu)
OPTI_PAGE(opti_vehicle_menu)
OPTI_PAGE(opti_weapon_menu)
OPTI_PAGE(opti_world_menu)
OPTI_PAGE(opti_hud_menu)
OPTI_PAGE(opti_style_menu)
