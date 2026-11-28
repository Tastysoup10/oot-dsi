// SPDX-License-Identifier: CC0-1.0
// Child Link's player controls for the DSi prototype.
//
// An independent reimplementation of the behaviour of OOT's player actor as
// documented by the ZeldaRET decompilation (z_player.c, z_player_lib.c):
// running, rolling, Z-targeting, automatic jumps off ledges, ledge climbing,
// ladders and vines, the Kokiri Sword and the Deku Shield, the jump attack,
// taking damage and dying, swimming, and the Deku Stick and Deku Nuts.
// No game code is included.
#ifndef OOT_DSI_PLAYER_H
#define OOT_DSI_PLAYER_H

#include <nds.h>
#include "link_model.h"
#include "skeleton.h"

typedef enum {
    PS_GROUND,      // standing, walking, running (also Z-targeting)
    PS_ROLL,
    PS_AIR,         // jumping or falling
    PS_LAND,        // landing animation
    PS_LEDGE,       // pulling up onto a ledge (or crouching for the jump-grab)
    PS_HANG,        // hanging from a ledge after the jump-grab (Player_Action_8084BBE4)
    PS_CLIMB,       // on a ladder or vines
    PS_ATTACK,      // Kokiri Sword slash
    PS_SHIELD,      // standing behind the Deku Shield (Player_Action_80843188)
    PS_SHIELD_END,  // lowering it (PLAYER_ANIMGROUP_defense_end)
    PS_SHIELD_HIT,  // an attack bounced off the shield (Player_Action_808435C4)
    PS_HIT,         // flinching from a hit (Player_Action_8084370C)
    PS_KNOCKDOWN,   // knocked down, lying, getting up (Player_Action_8084377C / 80843954 / 80843A38)
    PS_DEAD,        // out of health (Player_Action_80843CEC / 8084E368)
    PS_JUMP_SLASH,  // the jump attack, in the air (Player_Action_80844AF4)
    PS_SWIM,        // in deep water (see SwimMode)
    PS_THROW,       // throwing a Deku Nut (Player_Action_8084E604)
} PlayerState;

typedef enum {
    SW_IDLE,        // treading water (Player_Action_8084D610)
    SW_MOVE,        // swimming (Player_Action_8084D84C)
    SW_DIVE,        // diving and coming back up (Player_Action_8084DC48)
    SW_SURFACE,     // breaking the surface after a dive (Player_Action_8084E1EC)
    SW_HIT,         // hit while swimming (Player_Action_8084E30C)
} SwimMode;

// Items on the X button (the game's C buttons).
typedef enum { ITEM_DEKU_STICK, ITEM_DEKU_NUT, ITEM_COUNT } PlayerItem;

// An attack reaching Link: player_hit.
typedef struct {
    int damage;         // health units (16 = one heart)
    float x, z;         // where it comes from (the attacker's position)
    int knockback;      // 0 none, 1 small, 2 large (PLAYER_KNOCKBACK_*)
    float knockback_speed, knockback_vel_y;
    int blockable;      // bounces off the shield if it hits it
} PlayerHit;

enum { PLAYER_HIT_IGNORED, PLAYER_HIT_BLOCKED, PLAYER_HIT_DAMAGED };

typedef enum {
    POSE_WAIT, POSE_MOVE, POSE_PARALLEL, POSE_CLIP,
    POSE_SIDE_WALK,     // Z-targeting side walk (its own frame counter)
    POSE_SIDE_RUN,      // Z-targeting side run: left/right pair blended
    POSE_BACK,          // running backwards: back walk blended with back run
} PoseKind;

// Z-targeting movement actions (the friendly lock-on / Parallel ones).
typedef enum {
    ZM_IDLE,            // Player_Action_808407CC
    ZM_SIDE_WALK,       // Player_Action_80840DE4
    ZM_SIDE_RUN,        // Player_Action_8084193C
    ZM_RUN,             // Player_Action_8084227C: running forward while Z-targeting
    ZM_BACK_WALK,       // Player_Action_808414F8: running backwards (Parallel)
    ZM_BACK_BRAKE,      // Player_Action_8084170C
    ZM_BACK_BRAKE_END,  // Player_Action_808417FC
} ZMove;

typedef struct {
    // World state (OOT world units; per-frame values are per 20 Hz frame).
    float x, y, z;
    float vel_y;
    float speed;
    s16 yaw;            // movement direction (Player::yaw)
    s16 shape_yaw;      // facing (actor.shape.rot.y)
    PlayerState state;
    int grounded;
    int frame_tick;     // 60 Hz steps; 20 Hz game frames happen every third

    // Ground movement and animation.
    float phase;        // walk/run cycle in walk frames (Player::unk_868)
    float idle_frame;
    int parallel;       // Z-targeting (Parallel or locked on): face parallel_yaw
    s16 parallel_yaw;
    int ztarget;        // set by the caller each frame: 0 none, 1 Parallel, 2 locked on
    float focus[3];     // the locked-on actor's focus point (ztarget == 2)
    int indoors;        // set by the caller: no side hops or backflips (ROOM_TYPE_INDOORS)
    int hop;            // in a side hop (1 left, 3 right) or backflip (2), else 0
    ZMove zmove;        // movement action while Z-targeting on the ground
    float zframe;       // side walk animation frame
    float side_blend, side_blend_target;    // side run: 0 right, 1 left (unk_870 / unk_874)

    // One-shot / looping clips (jumping, climbing, attacks...).
    int clip;
    float clip_frame;
    float clip_speed;   // frames per 20 Hz frame (negative plays backwards)
    int clip_loop;
    int clip_root_motion;   // climbing: root drawn relative to climb_base, delta committed at the end
    int root_committed;     // the finished clip's movement has been added to x/y/z
    int clip_ended;         // a one-shot clip has reached its end (reported once)
    s16 climb_base[3];      // reference root for root-motion clips (model units)
    float y_visual;     // extra vertical draw offset (shape.yOffset), world units
    float roll_frame;

    // Jumping and falling.
    float fall_start_y;
    int jump_hold;      // actionVar2 = 1: the jump animation stays until Link falls
                        // below where he took off or touches a wall
    int grab_jump;      // the jump-grab's jump: catches the ledge when it falls against the wall
    float ledge_yd;     // height of the ledge being jumped for
    int hang_ready;     // actionVar1: the hang has settled and takes input
    int land_stun;      // fallDamageStunTimer: 20 Hz frames held on the cut-short landing
    float safe_x, safe_y, safe_z;   // void-out respawn point (the entrance)
    s16 safe_yaw;

    // Ledges and climbing.
    int ledge_timer;    // 20 Hz frames spent pushing against a climbable ledge
    float wall_nx, wall_nz;
    int climb_vines;    // 0 ladder, 1 vines
    int climb_dir;      // +1 up, -1 down, 2 right, -2 left, 0 idle
    int climb_exit;     // 1 = climbing off the top, -1 = off the bottom

    // Sword.
    int sword_out;
    int putaway_cooldown;   // putAwayCooldownTimer: 20 Hz frames before A puts the sword away
    int combo_queued;

    // Deku Shield.
    int has_shield;     // equipped (currentShield == PLAYER_SHIELD_DEKU)
    int shield_stab;    // stabbing from behind the shield (func_808428D8)
    int zshield;        // upper-body guard while Z-targeting: 0 off, 1 up, 2 lowering
    int zshield_anim;
    float zshield_frame;
    s16 upper_rot[3];   // upper body rotation (Player::upperLimbRot): shield aiming

    // Health (gSaveContext health: 16 per heart).
    int health, health_capacity;
    int invincibility;  // invincibilityTimer: > 0 intangible, < 0 invulnerable (20 Hz frames)
    int flicker;        // damageFlickerAnimCounter
    int hit_phase;      // knockdown: 0 flying, 1 lying, 2 getting up
    int shield_hit_upper;   // the bounce hit the upper-body guard (Z-targeting)
    int dead_done;      // the death animation has finished (game over)

    // Swimming.
    SwimMode swim;
    int swim_phase;     // diving: actionVar1
    float swim_depth;   // depth when the ascent began (actionVar2)
    float depth;        // depthInWater: water surface above the feet (0 when dry)
    int in_water;       // a water box is above the feet
    s16 swim_pitch;     // unk_6C2: body pitch while diving
    int swim_ledge_timer;

    // Items.
    PlayerItem item;    // on the X button
    int ammo[ITEM_COUNT];
    int stick_held;     // a Deku Stick in hand (PLAYER_IA_DEKU_STICK)
    int nut_thrown;     // the throw has released the nut
    int throw_request;  // set when the nut leaves the hand: projectile spawn (consumed by the caller)
    float throw_pos[3];
    int stick_broke;    // set when the stick breaks (consumed by the caller)

    // Pose output.
    PoseKind pose_kind;
    int pose_clip;      // clip shown when pose_kind == POSE_CLIP (for crossfades)
    int morph;
    s16 morph_from[LINK_ANIM_STRIDE];
    s16 pose[LINK_ANIM_STRIDE];
    int child_root_adjust;
    SkeletonPose rig;   // placeholder rig when no model is available

    LinkBlink blink;
    int blink_face;
} Player;

void player_init(Player *p, float x, float y, float z, s16 yaw);

// Deliver an attack. Returns PLAYER_HIT_IGNORED (invincible or dead),
// PLAYER_HIT_BLOCKED (it bounced off the shield) or PLAYER_HIT_DAMAGED.
int player_hit(Player *p, const PlayerHit *hit);

// Red glow strength (0-31) for the damage flicker this frame.
int player_damage_tint(const Player *p);

// One 60 Hz step. cam_yaw: camera facing (for camera-relative input).
// Buttons: A, B, R, Y, L as before; X uses the item, SELECT changes it.
// has_scene: collide with the converted scene; otherwise stay on the flat
// test terrain within +-limit.
void player_update(Player *p, s16 cam_yaw, u16 held, u16 down, int has_scene, float limit);

// Draw-time helpers.
// Direction of the D-pad relative to Link's facing, as
// Player_ProcessControlStick: -1 none, 0 forward, 1 left, 2 back, 3 right.
int player_stick_direction(const Player *p, s16 cam_yaw, u16 held);

u32 player_link_groups(const Player *p);
const char *player_state_name(const Player *p);

#endif
