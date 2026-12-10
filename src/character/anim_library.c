/* anim_library.c - hand-authored test clips.
 *
 * Rotations are in degrees, relative to the bind pose (arms hanging slightly out to the sides).
 * Axis cheat sheet (character faces +Z, its left is +X):
 *   X rotation: negative swings a hanging limb forward, positive backward.
 *   Z rotation: on the RIGHT side, negative raises the arm out sideways; LEFT side is mirrored.
 *   Y rotation: twist about the vertical; positive turns toward the character's left.
 * key_mirror() authors the right side and mirrors it onto the left (Y and Z flip sign).
 */
#include "character/animation.h"

#include <stdbool.h>

static void key_mirror(AnimClip *c, int boneR, int boneL, float t, float x, float y, float z)
{
    clip_key_rot(c, boneR, t, x, y, z);
    clip_key_rot(c, boneL, t, x, -y, -z);
}

const AnimClip *anim_idle(void)
{
    static AnimClip clip;
    static bool built = false;
    if (built) return &clip;
    built = true;

    clip_init(&clip, "Idle", 4.0f, true);

    /* Breathing: 2 s cycle. Chest lifts slightly, shoulders rise a touch. */
    for (int k = 0; k < 4; k++) {
        float t = (float)k;
        bool in = (k % 2) == 1;
        clip_key_rot(&clip, BONE_CHEST, t, in ? 1.6f : 0.0f, 0.0f, 0.0f);
        key_mirror(&clip, BONE_SHOULDER_R, BONE_SHOULDER_L, t, 0.0f, 0.0f, in ? -1.8f : 0.0f);
    }

    /* Weight shift: 4 s cycle. Pelvis sways, spine and thighs counter so the head and feet stay put. */
    static const float sway[4] = { 0.0f, 1.0f, 0.0f, -1.0f };
    for (int k = 0; k < 4; k++) {
        float t = (float)k, s = sway[k];
        clip_key_rot(&clip, BONE_PELVIS,  t, 0.0f,  s * 1.6f,  s * 1.4f);
        clip_key_rot(&clip, BONE_SPINE,   t, 0.0f, -s * 1.0f, -s * 1.0f);
        clip_key_rot(&clip, BONE_THIGH_L, t, 0.0f, -s * 1.6f, -s * 1.4f);
        clip_key_rot(&clip, BONE_THIGH_R, t, 0.0f, -s * 1.6f, -s * 1.4f);

        /* relaxed arms with a slight lagging swing */
        key_mirror(&clip, BONE_UPPERARM_R, BONE_UPPERARM_L, t, -2.0f + s * 1.5f, 0.0f, 0.0f);
        key_mirror(&clip, BONE_FOREARM_R,  BONE_FOREARM_L,  t, -9.0f - s * 2.0f, 0.0f, 0.0f);
        key_mirror(&clip, BONE_HAND_R,     BONE_HAND_L,     t, -5.0f, 0.0f, 0.0f);
    }

    /* Head idly looks around */
    clip_key_rot(&clip, BONE_HEAD, 0.0f,  0.0f,  0.0f,  0.0f);
    clip_key_rot(&clip, BONE_HEAD, 1.0f, -1.5f,  6.0f,  0.5f);
    clip_key_rot(&clip, BONE_HEAD, 2.0f,  1.5f,  1.5f,  1.5f);
    clip_key_rot(&clip, BONE_HEAD, 3.0f,  0.0f, -6.0f, -1.0f);

    return &clip;
}

const AnimClip *anim_wave(void)
{
    static AnimClip clip;
    static bool built = false;
    if (built) return &clip;
    built = true;

    clip_init(&clip, "Wave", 3.0f, false);

    /* Right upper arm: raise out to the side until roughly horizontal, slightly forward. */
    const float up[3] = { 0.0f, 18.0f, -82.0f };
    clip_key_rot(&clip, BONE_UPPERARM_R, 0.00f, -2.0f, 0.0f, 0.0f);
    clip_key_rot(&clip, BONE_UPPERARM_R, 0.45f, up[0], up[1], up[2]);
    clip_key_rot(&clip, BONE_UPPERARM_R, 0.80f, up[0], up[1], up[2]);
    clip_key_rot(&clip, BONE_UPPERARM_R, 2.00f, up[0], up[1], up[2]);
    clip_key_rot(&clip, BONE_UPPERARM_R, 2.30f, up[0], up[1], up[2]);
    clip_key_rot(&clip, BONE_UPPERARM_R, 2.85f, -2.0f, 0.0f, 0.0f);
    clip_key_rot(&clip, BONE_UPPERARM_R, 3.00f, -2.0f, 0.0f, 0.0f);

    /* Forearm: bend up to vertical, then swing side to side. */
    clip_key_rot(&clip, BONE_FOREARM_R, 0.00f, -9.0f, 0.0f,   0.0f);
    clip_key_rot(&clip, BONE_FOREARM_R, 0.45f,  0.0f, 0.0f, -72.0f);
    clip_key_rot(&clip, BONE_FOREARM_R, 0.75f,  0.0f, 0.0f, -98.0f);
    clip_key_rot(&clip, BONE_FOREARM_R, 1.05f,  0.0f, 0.0f, -55.0f);
    clip_key_rot(&clip, BONE_FOREARM_R, 1.35f,  0.0f, 0.0f, -98.0f);
    clip_key_rot(&clip, BONE_FOREARM_R, 1.65f,  0.0f, 0.0f, -55.0f);
    clip_key_rot(&clip, BONE_FOREARM_R, 1.95f,  0.0f, 0.0f, -98.0f);
    clip_key_rot(&clip, BONE_FOREARM_R, 2.30f,  0.0f, 0.0f, -68.0f);
    clip_key_rot(&clip, BONE_FOREARM_R, 2.85f, -9.0f, 0.0f,   0.0f);
    clip_key_rot(&clip, BONE_FOREARM_R, 3.00f, -9.0f, 0.0f,   0.0f);

    /* Hand: twist so the palm faces forward while raised. */
    clip_key_rot(&clip, BONE_HAND_R, 0.00f, -5.0f,   0.0f, 0.0f);
    clip_key_rot(&clip, BONE_HAND_R, 0.45f,  0.0f, -85.0f, 0.0f);
    clip_key_rot(&clip, BONE_HAND_R, 2.30f,  0.0f, -85.0f, 0.0f);
    clip_key_rot(&clip, BONE_HAND_R, 2.85f, -5.0f,   0.0f, 0.0f);
    clip_key_rot(&clip, BONE_HAND_R, 3.00f, -5.0f,   0.0f, 0.0f);

    /* Shoulder (clavicle) lifts a little with the arm. */
    clip_key_rot(&clip, BONE_SHOULDER_R, 0.00f, 0.0f, 0.0f,  0.0f);
    clip_key_rot(&clip, BONE_SHOULDER_R, 0.45f, 0.0f, 0.0f, -8.0f);
    clip_key_rot(&clip, BONE_SHOULDER_R, 2.30f, 0.0f, 0.0f, -8.0f);
    clip_key_rot(&clip, BONE_SHOULDER_R, 2.85f, 0.0f, 0.0f,  0.0f);

    /* Body language: lean away from the arm a touch, tilt head toward it, friendly nod. */
    clip_key_rot(&clip, BONE_CHEST, 0.00f, 0.0f, 0.0f,  0.0f);
    clip_key_rot(&clip, BONE_CHEST, 0.50f, 0.0f, 3.0f, -2.5f);
    clip_key_rot(&clip, BONE_CHEST, 2.30f, 0.0f, 3.0f, -2.5f);
    clip_key_rot(&clip, BONE_CHEST, 2.90f, 0.0f, 0.0f,  0.0f);

    clip_key_rot(&clip, BONE_HEAD, 0.00f,  0.0f, 0.0f,  0.0f);
    clip_key_rot(&clip, BONE_HEAD, 0.50f, -3.0f, 0.0f,  7.0f);
    clip_key_rot(&clip, BONE_HEAD, 1.20f,  4.0f, 0.0f,  6.0f);
    clip_key_rot(&clip, BONE_HEAD, 1.80f, -2.0f, 0.0f,  7.0f);
    clip_key_rot(&clip, BONE_HEAD, 2.40f,  0.0f, 0.0f,  5.0f);
    clip_key_rot(&clip, BONE_HEAD, 2.95f,  0.0f, 0.0f,  0.0f);

    return &clip;
}

const AnimClip *anim_walk(void)
{
    static AnimClip clip;
    static bool built = false;
    if (built) return &clip;
    built = true;

    /* One full stride (two steps), keyed at quarter points; Catmull-Rom smooths the rest.
     *   k=0 right heel strike   k=1 right in stance, left swinging through
     *   k=2 left heel strike    k=3 left in stance, right swinging through
     * Bone order is thigh, shin, foot, so +1 / +2 step down a leg.
     *
     * The whole body takes part, not just the limbs:
     *   pelvis   twists with the leading leg, drops on the swinging side, sways over the stance
     *            foot, and dips at heel strike / rises while passing
     *   spine    counter-twists and counter-tilts, so the shoulders turn against the hips
     *   chest    finishes the counter-rotation; leans a little into the walk
     *   clavicle swings forward / back with its arm
     *   head     stays level and looking ahead, with a small nod on each step */
    const float dur = 0.9f;
    clip_init(&clip, "Walk", dur, true);
    for (int k = 0; k < 4; k++) {
        float t = dur * 0.25f * (float)k;
        bool contact = (k % 2) == 0;
        if (contact) {
            int lead = k == 0 ? BONE_THIGH_R : BONE_THIGH_L, back = lead == BONE_THIGH_R ? BONE_THIGH_L : BONE_THIGH_R;
            clip_key_rot(&clip, lead,     t, -27.0f, 0.0f, 0.0f);
            clip_key_rot(&clip, lead + 1, t,   6.0f, 0.0f, 0.0f);
            clip_key_rot(&clip, lead + 2, t, -10.0f, 0.0f, 0.0f);   /* toe up */
            clip_key_rot(&clip, back,     t,  21.0f, 0.0f, 0.0f);
            clip_key_rot(&clip, back + 1, t,  16.0f, 0.0f, 0.0f);
            clip_key_rot(&clip, back + 2, t,  18.0f, 0.0f, 0.0f);   /* pushing off */
        } else {
            int stance = k == 1 ? BONE_THIGH_R : BONE_THIGH_L, swing = stance == BONE_THIGH_R ? BONE_THIGH_L : BONE_THIGH_R;
            clip_key_rot(&clip, stance,     t,   2.0f, 0.0f, 0.0f);
            clip_key_rot(&clip, stance + 1, t,   6.0f, 0.0f, 0.0f);
            clip_key_rot(&clip, stance + 2, t,   0.0f, 0.0f, 0.0f);
            clip_key_rot(&clip, swing,      t, -14.0f, 0.0f, 0.0f);
            clip_key_rot(&clip, swing + 1,  t,  58.0f, 0.0f, 0.0f);   /* knee folded while passing */
            clip_key_rot(&clip, swing + 2,  t,  -6.0f, 0.0f, 0.0f);
        }

        /* pelvis: twist (+Y = right hip forward), roll (+Z = left hip up), sway toward the
         * stance foot (+X = character's left), bob */
        float twist = contact ? (k == 0 ? 7.0f : -7.0f) : 0.0f;
        float roll = contact ? 0.0f : (k == 1 ? -4.0f : 4.0f);
        float sway = contact ? 0.0f : (k == 1 ? -0.018f : 0.018f);
        clip_key_pos(&clip, BONE_PELVIS, t, (Vector3){ sway, contact ? -0.024f : 0.014f, 0.0f });
        clip_key_rot(&clip, BONE_PELVIS, t, 0.0f, twist, roll);

        /* spine + chest turn the shoulders against the hips (net chest twist = -0.8 x pelvis)
         * and bring the shoulders back toward level */
        clip_key_rot(&clip, BONE_SPINE, t, contact ? 4.5f : 3.5f, -twist * 0.6f, -roll * 0.6f);
        clip_key_rot(&clip, BONE_CHEST, t, contact ? 2.0f : 1.0f, -twist * 1.2f, -roll * 0.3f);
        /* head undoes what is left, so it looks where the character is going */
        clip_key_rot(&clip, BONE_HEAD, t, contact ? -3.5f : -1.0f, twist * 0.8f, -roll * 0.1f);

        /* arms swing against the legs: right arm back (+X) while the right leg leads */
        float armR = contact ? (k == 0 ? 18.0f : -24.0f) : -3.0f;
        float armL = contact ? (k == 0 ? -24.0f : 18.0f) : -3.0f;
        clip_key_rot(&clip, BONE_UPPERARM_R, t, armR, 0.0f, 3.0f);
        clip_key_rot(&clip, BONE_UPPERARM_L, t, armL, 0.0f, -3.0f);
        clip_key_rot(&clip, BONE_FOREARM_R, t, armR < 0.0f ? -32.0f : -12.0f, 0.0f, 0.0f);
        clip_key_rot(&clip, BONE_FOREARM_L, t, armL < 0.0f ? -32.0f : -12.0f, 0.0f, 0.0f);
        key_mirror(&clip, BONE_HAND_R, BONE_HAND_L, t, -6.0f, 0.0f, 0.0f);
        /* clavicles follow their arm (+Y swings the right one forward, -Y the left) */
        clip_key_rot(&clip, BONE_SHOULDER_R, t, 0.0f, -armR * 0.25f, contact ? 0.0f : -1.5f);
        clip_key_rot(&clip, BONE_SHOULDER_L, t, 0.0f, armL * 0.25f, contact ? 0.0f : 1.5f);
    }
    return &clip;
}

/* ------------------------------------------------------------------ idling at a table
 *
 * One-shot actions over whatever someone is doing (seated or standing): each has tracks only for
 * the arms, shoulders, neck and head, so the hips and legs keep their pose. The right hand holds
 * a mug in the drinking and toasting ones (the caller puts one there). */

/* A pull at the mug: up to the mouth, head back, down again. */
const AnimClip *anim_drink(void)
{
    static AnimClip clip;
    static bool built = false;
    if (built) return &clip;
    built = true;
    clip_init(&clip, "Drink", 3.4f, false);
    static const float T[] = { 0.0f, 0.7f, 1.1f, 1.8f, 2.5f, 3.4f };
    static const float UP[][3] = { { -18, 0, 6 }, { -42, 0, 14 }, { -40, 0, 14 }, { -40, 0, 14 }, { -24, 0, 8 }, { -18, 0, 6 } };
    static const float FORE[] = { -60.0f, -128.0f, -136.0f, -134.0f, -80.0f, -60.0f };
    static const float HEAD[] = { 0.0f, -4.0f, -14.0f, -12.0f, 0.0f, 0.0f };
    for (int k = 0; k < 6; k++) {
        clip_key_rot(&clip, BONE_UPPERARM_R, T[k], UP[k][0], UP[k][1], UP[k][2]);
        clip_key_rot(&clip, BONE_FOREARM_R, T[k], FORE[k], 0.0f, 0.0f);
        clip_key_rot(&clip, BONE_HAND_R, T[k], k >= 1 && k <= 3 ? 18.0f : 0.0f, 0.0f, 0.0f);
        clip_key_rot(&clip, BONE_HEAD, T[k], HEAD[k], 0.0f, 0.0f);
        clip_key_rot(&clip, BONE_NECK, T[k], HEAD[k] * 0.4f, 0.0f, 0.0f);
    }
    return &clip;
}

/* Mug up for a toast, a little shake, down. */
const AnimClip *anim_toast(void)
{
    static AnimClip clip;
    static bool built = false;
    if (built) return &clip;
    built = true;
    clip_init(&clip, "Toast", 2.8f, false);
    static const float T[] = { 0.0f, 0.55f, 0.85f, 1.15f, 1.45f, 2.1f, 2.8f };
    static const float UPX[] = { -18.0f, -105.0f, -112.0f, -104.0f, -110.0f, -30.0f, -18.0f };
    static const float FORE[] = { -60.0f, -35.0f, -28.0f, -36.0f, -30.0f, -70.0f, -60.0f };
    for (int k = 0; k < 7; k++) {
        clip_key_rot(&clip, BONE_UPPERARM_R, T[k], UPX[k], 0.0f, 10.0f);
        clip_key_rot(&clip, BONE_FOREARM_R, T[k], FORE[k], 0.0f, 0.0f);
        clip_key_rot(&clip, BONE_SHOULDER_R, T[k], 0.0f, 0.0f, k >= 1 && k <= 4 ? -7.0f : 0.0f);
        clip_key_rot(&clip, BONE_HEAD, T[k], k >= 1 && k <= 4 ? -8.0f : 0.0f, 0.0f, k == 2 ? 4.0f : 0.0f);
    }
    return &clip;
}

/* A laugh: head back, shoulders shaking. */
const AnimClip *anim_laugh(void)
{
    static AnimClip clip;
    static bool built = false;
    if (built) return &clip;
    built = true;
    clip_init(&clip, "Laugh", 2.4f, false);
    for (int k = 0; k <= 12; k++) {
        float t = 2.4f * (float)k / 12.0f;
        float on = k == 0 || k == 12 ? 0.0f : k > 9 ? 0.5f : 1.0f;
        float shake = (k & 1) ? 1.0f : -1.0f;
        clip_key_rot(&clip, BONE_HEAD, t, on * (-16.0f + shake * 4.0f), 0.0f, on * 3.0f);
        clip_key_rot(&clip, BONE_NECK, t, on * -5.0f, 0.0f, 0.0f);
        key_mirror(&clip, BONE_SHOULDER_R, BONE_SHOULDER_L, t, 0.0f, 0.0f, on * (-4.0f + shake * 3.0f));
        clip_key_rot(&clip, BONE_FOREARM_L, t, -20.0f - on * 55.0f, 0.0f, 0.0f);   /* a hand to the belly */
        clip_key_rot(&clip, BONE_UPPERARM_L, t, -on * 18.0f, 0.0f, -on * 12.0f);
    }
    return &clip;
}

/* Talking with the hands: a few beats of the right hand, the left now and then. */
const AnimClip *anim_chat(void)
{
    static AnimClip clip;
    static bool built = false;
    if (built) return &clip;
    built = true;
    clip_init(&clip, "Chat", 3.6f, false);
    static const float T[] = { 0.0f, 0.5f, 0.95f, 1.4f, 1.9f, 2.4f, 2.9f, 3.6f };
    static const float FORE[] = { -40.0f, -88.0f, -70.0f, -95.0f, -72.0f, -90.0f, -60.0f, -40.0f };
    static const float TWIST[] = { 0.0f, -30.0f, 10.0f, -40.0f, 0.0f, -25.0f, 0.0f, 0.0f };
    static const float LFORE[] = { -40.0f, -45.0f, -75.0f, -60.0f, -80.0f, -50.0f, -45.0f, -40.0f };
    static const float HEADY[] = { 0.0f, 6.0f, -4.0f, 8.0f, 0.0f, -6.0f, 3.0f, 0.0f };
    for (int k = 0; k < 8; k++) {
        clip_key_rot(&clip, BONE_UPPERARM_R, T[k], k == 0 || k == 7 ? -10.0f : -26.0f, 0.0f, 8.0f);
        clip_key_rot(&clip, BONE_FOREARM_R, T[k], FORE[k], 0.0f, 0.0f);
        clip_key_rot(&clip, BONE_HAND_R, T[k], 0.0f, TWIST[k], 0.0f);
        clip_key_rot(&clip, BONE_UPPERARM_L, T[k], k == 0 || k == 7 ? -10.0f : -18.0f, 0.0f, -8.0f);
        clip_key_rot(&clip, BONE_FOREARM_L, T[k], LFORE[k], 0.0f, 0.0f);
        clip_key_rot(&clip, BONE_HEAD, T[k], (k & 1) ? 4.0f : 0.0f, HEADY[k], 0.0f);
    }
    return &clip;
}

/* Nodding along. */
const AnimClip *anim_nod(void)
{
    static AnimClip clip;
    static bool built = false;
    if (built) return &clip;
    built = true;
    clip_init(&clip, "Nod", 1.8f, false);
    static const float X[] = { 0.0f, 11.0f, 1.0f, 9.0f, 1.0f, 6.0f, 0.0f };
    for (int k = 0; k < 7; k++) {
        float t = 1.8f * (float)k / 6.0f;
        clip_key_rot(&clip, BONE_HEAD, t, X[k], 0.0f, 0.0f);
        clip_key_rot(&clip, BONE_NECK, t, X[k] * 0.4f, 0.0f, 0.0f);
    }
    return &clip;
}

/* A look round the room, one way then the other. */
const AnimClip *anim_look_round(void)
{
    static AnimClip clip;
    static bool built = false;
    if (built) return &clip;
    built = true;
    clip_init(&clip, "Look round", 3.6f, false);
    static const float Y[] = { 0.0f, 38.0f, 40.0f, -10.0f, -36.0f, -34.0f, 0.0f };
    for (int k = 0; k < 7; k++) {
        float t = 3.6f * (float)k / 6.0f;
        clip_key_rot(&clip, BONE_HEAD, t, k == 2 || k == 5 ? -3.0f : 0.0f, Y[k] * 0.6f, 0.0f);
        clip_key_rot(&clip, BONE_NECK, t, 0.0f, Y[k] * 0.4f, 0.0f);
    }
    return &clip;
}

/* A minstrel playing the lute (looping; the whole body, standing): the left hand on the neck
 * out to the left, the right strumming across the body, a nod and a sway to the beat. */
const AnimClip *anim_strum(void)
{
    static AnimClip clip;
    static bool built = false;
    if (built) return &clip;
    built = true;
    const float D = 2.0f;   /* two bars of four beats... at 120 a minute, near enough */
    clip_init(&clip, "Strum", D, true);
    for (int k = 0; k <= 8; k++) {
        float t = D * (float)k / 8.0f;
        float beat = (k & 1) ? 1.0f : 0.0f, sway = (k % 4 < 2) ? 1.0f : -1.0f;
        if (k == 8) { beat = 0.0f; sway = 1.0f; }   /* the loop closes where it began */
        /* the left hand holds the neck, out front and to the left, fingers walking */
        clip_key_rot(&clip, BONE_UPPERARM_L, t, -38.0f, 0.0f, 20.0f);
        clip_key_rot(&clip, BONE_FOREARM_L, t, -78.0f, -30.0f, 0.0f);
        clip_key_rot(&clip, BONE_HAND_L, t, -10.0f + beat * 6.0f, 0.0f, 20.0f);
        /* the right hand strums across the belly */
        clip_key_rot(&clip, BONE_UPPERARM_R, t, -22.0f, 0.0f, 14.0f);
        clip_key_rot(&clip, BONE_FOREARM_R, t, -70.0f + beat * 10.0f, 30.0f, 0.0f);
        clip_key_rot(&clip, BONE_HAND_R, t, beat * 22.0f - 8.0f, 0.0f, 0.0f);
        /* nod and sway along */
        clip_key_rot(&clip, BONE_HEAD, t, beat * 6.0f, sway * 6.0f, sway * -4.0f);
        clip_key_rot(&clip, BONE_CHEST, t, 2.0f, sway * 3.0f, sway * 2.0f);
        clip_key_rot(&clip, BONE_PELVIS, t, 0.0f, sway * -2.0f, sway * 1.5f);
        clip_key_rot(&clip, BONE_THIGH_L, t, 0.0f, sway * 2.0f, sway * -1.5f);
        clip_key_rot(&clip, BONE_THIGH_R, t, 0.0f, sway * 2.0f, sway * -1.5f);
    }
    return &clip;
}
