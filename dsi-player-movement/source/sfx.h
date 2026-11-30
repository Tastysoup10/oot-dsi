// SPDX-License-Identifier: CC0-1.0
// Sound effects for the DSi player prototype.
//
// Each effect is the game's own (sequence 0's channel script for that sound,
// rendered by scripts/convert_sfx.py into nitrofs/sfx/sfx.bin). The list
// below is the converter's list too: it reads the OoT name from each line's
// comment, so add new effects at the end, one per line.
#ifndef OOT_DSI_SFX_H
#define OOT_DSI_SFX_H

#include <nds.h>

enum {
    SFX_SWORD_SWING,        // NA_SE_IT_SWORD_SWING
    SFX_SWORD_STRIKE,       // NA_SE_IT_SWORD_STRIKE
    SFX_SWORD_STRIKE_HARD,  // NA_SE_IT_SWORD_STRIKE_HARD
    SFX_SWORD_PICKOUT,      // NA_SE_IT_SWORD_PICKOUT
    SFX_SWORD_PUTAWAY,      // NA_SE_IT_SWORD_PUTAWAY
    SFX_SHIELD_REFLECT,     // NA_SE_IT_SHIELD_REFLECT_SW
    SFX_SLING_DRAW,         // NA_SE_IT_SLING_DRAW
    SFX_SLING_SHOT,         // NA_SE_IT_SLING_SHOT
    SFX_DEKU_NUT,           // NA_SE_IT_DEKU
    SFX_STICK_BREAK,        // NA_SE_IT_WOODSTICK_BROKEN
    SFX_VO_ATTACK,          // NA_SE_VO_LI_SWORD_N_KID
    SFX_VO_DAMAGE,          // NA_SE_VO_LI_DAMAGE_S_KID
    SFX_VO_JUMP,            // NA_SE_VO_LI_AUTO_JUMP_KID
    SFX_VO_FALL,            // NA_SE_VO_LI_FALL_S_KID
    SFX_STEP,               // NA_SE_PL_WALK_GROUND
    SFX_JUMP,               // NA_SE_PL_JUMP
    SFX_ROLL,               // NA_SE_PL_ROLL
    SFX_DOOR_OPEN,          // NA_SE_EV_SLIDE_DOOR_OPEN
    SFX_DOOR_CLOSE,         // NA_SE_EV_SLIDE_DOOR_CLOSE
    SFX_CHEST_UNLOCK,       // NA_SE_EV_TBOX_UNLOCK
    SFX_CHEST_OPEN,         // NA_SE_EV_TBOX_OPEN
    SFX_FOOT_SWITCH,        // NA_SE_EV_FOOT_SWITCH
    SFX_TORCH,              // NA_SE_EV_FLAME_IGNITION
    SFX_GET_ITEM,           // NA_SE_SY_GET_ITEM
    SFX_HEART,              // NA_SE_SY_HP_RECOVER
    SFX_MESSAGE,            // NA_SE_SY_MESSAGE_PASS
    SFX_MENU_OPEN,          // NA_SE_SY_WIN_OPEN
    SFX_MENU_CLOSE,         // NA_SE_SY_WIN_CLOSE
    SFX_CURSOR,             // NA_SE_SY_CURSOR
    SFX_DECIDE,             // NA_SE_SY_DECIDE
    SFX_LOW_HEALTH,         // NA_SE_SY_HITPOINT_ALARM
    SFX_CORRECT,            // NA_SE_SY_CORRECT_CHIME
    SFX_ERROR,              // NA_SE_SY_ERROR
    SFX_ENEMY_DIE,          // NA_SE_EN_EXTINCT
    SFX_BABA_BITE,          // NA_SE_EN_DEKU_MOUTH
    SFX_BABA_DAMAGE,        // NA_SE_EN_DEKU_DAMAGE
    SFX_SKULL_LAUGH,        // NA_SE_EN_STALTU_LAUGH
    SFX_SKULL_DOWN,         // NA_SE_EN_STALTU_DOWN
    SFX_SKULL_DAMAGE,       // NA_SE_EN_STALTU_DAMAGE
    SFX_SCRUB_UP,           // NA_SE_EN_NUTS_UP
    SFX_SCRUB_THROW,        // NA_SE_EN_NUTS_THROW
    SFX_SCRUB_DAMAGE,       // NA_SE_EN_NUTS_DAMAGE
    SFX_LARVA_CRY,          // NA_SE_EN_GOMA_JR_CRY
    SFX_LARVA_DAMAGE,       // NA_SE_EN_GOMA_JR_DAM1
    SFX_LARVA_DEAD,         // NA_SE_EN_GOMA_JR_DEAD
    SFX_GOHMA_CRY,          // NA_SE_EN_GOMA_CRY1
    SFX_GOHMA_DAMAGE,       // NA_SE_EN_GOMA_DAM1
    SFX_GOHMA_FAINT,        // NA_SE_EN_GOMA_FAINT
    SFX_GOHMA_DEAD,         // NA_SE_EN_GOMA_DEAD
    SFX_GOHMA_WALK,         // NA_SE_EN_GOMA_WALK
    SFX_COUNT
};

// Read nitrofs/sfx/sfx.bin (after nitroFSInit). Without it the game is silent.
int sfx_init(void);
// Play an effect at volume 0-127 and pan 0 (left) - 127 (right).
void sfx_play(int id, int volume, int pan);
// Play an effect made at world position (x, y, z): quieter with distance
// from the listener and panned by its side (sfx_set_listener).
void sfx_play_at(int id, float x, float y, float z);
// Where the camera is and which way it looks (the yaw, binary angle).
void sfx_set_listener(float x, float y, float z, s16 yaw);
// Tests: effects played, failed (no channel), the last one; 0 if the file is missing.
int sfx_stats(int *played, int *failed, int *last);

#endif
