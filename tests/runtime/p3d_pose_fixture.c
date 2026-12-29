// SPDX-License-Identifier: GPL-2.0-only
// The poses of Persona 4's dancers (games/p3d/p3d_pose.c) on two skeletons with round numbers, one of each kind.
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include "p3d_pose.c"

static uint8_t file[1 << 16], before[sizeof file];
static size_t size;

static void put(uint32_t value, int bytes) {
    for (int i = bytes; i--;) file[size++] = (uint8_t)(value >> 8 * i);
}
static void put_float(float value) { put_real(file + size, value), size += 4; }
static void thing(uint32_t kind, const char *name, uint32_t tracks) {
    put(kind, 2), put(0, 4), put((uint32_t)strlen(name), 2);
    memcpy(file + size, name, strlen(name)), size += strlen(name);
    put(0, 4), put(tracks, 4);
}
static void bone(const char *name, Place at, Turn turn) { // two keys, in half floats
    thing(BONE, name, 1);
    put(26, 4), put(2, 4), put_float(0), put_float(2);
    for (int k = 0; k < 2; k++, size += 14)
        write_key(file, &(Track){.kind = 26, .count = 2, .keys = size - (size_t)k * 14}, (uint32_t)k, turn, &at, (Place){200, 200, 200});
    for (int i = 0; i < 6; i++) put_float(i < 3 ? 200 : 1);
}

static const Turn kNone = {0, 0, 0, 1};
// Where each bone is from the one before, for a dancer who faces z with the arms out.
static Place offset(int b, int other) {
    const float side = (b >= L_COLLAR && b < R_UPLEG) || (b >= L_UPLEG && b < NEEDED) || b >= NEEDED + JOINTS ? 1 : -1;
    if (b >= NEEDED) {
        const int joint = (b - NEEDED) % 3, finger = (b - NEEDED) % JOINTS / 3;
        return joint || !finger ? (Place){side * 3, 0, finger ? 0 : 1.5f} : (Place){side * 8, 0, 4 - 2 * (float)finger};
    }
    switch (b) {
    case ROOT: return (Place){0, 95, 0};
    case HIP: return (Place){0, 0, 0};
    case WAIST: case SPINE_0: return (Place){0, other ? 5 : 10, 0};
    case SPINE_1: return (Place){0, 12, 0};
    case NECK: return (Place){0, 20, 0};
    case SKULL: return (Place){0, 8, 0};
    case R_COLLAR: case L_COLLAR: return (Place){side * 3, 16, 0};
    case R_ARM: case L_ARM: return (Place){side * 12, 0, 0};
    case R_UPLEG: case L_UPLEG: return (Place){side * 9, -3, 0};
    case R_KNEE: case L_KNEE: case R_FOOT: case L_FOOT: return (Place){0, -41, 0};
    case R_TOE: case L_TOE: return (Place){0, -8, 12};
    default: return (Place){side * 24, 0, 0}; // elbows and hands
    }
}

// The axes of the second skeleton: x along the limbs, and the left hand's side for the right arm.
static Turn axis(int b) {
    if ((b >= R_COLLAR && b < L_COLLAR) || (b >= NEEDED && b < NEEDED + JOINTS && b - NEEDED >= INDEX)) return about('y', 180);
    if (b == R_TOE || b == L_TOE) return about('y', -90);
    if (b == R_FOOT || b == L_FOOT) return both(about('y', -90), about('z', -asinf(8 / sqrtf(208)) * 180 / (float)M_PI));
    return b >= R_UPLEG && b < NEEDED ? (Turn){-.5f, .5f, -.5f, .5f} : kNone;
}

static size_t shapes;
static const char *cloth = "hair";
static void draw(int other) {
    static Work w;
    memset(file, 0, sizeof file), size = 0;
    w.other = other;
    memcpy(file, "GFS0", 4), size = 20;
    put(MOTIONS, 4), size = 36, put(1, 4), size = 44, put_float(2);
    int bones = 0;
    for (int b = 0; b < BONES; b++) bones += *name_of(&w, b) != 0;
    put((uint32_t)bones + 2, 4);
    for (int b = 0; b < BONES; b++) {
        if (!*name_of(&w, b)) continue;
        const Turn above = other && b ? axis(on(&w, b)) : kNone, own = other ? axis(b) : kNone;
        bone(name_of(&w, b), turned(back(above), offset(b, other)), both(back(above), own));
    }
    bone(cloth, (Place){0, 5, 0}, about('x', 40));
    // A long smile, then a blink.
    thing(2, "face_00", 1);
    put(SHAPE, 4), put(7, 4);
    static const float kTimes[] = {0, .5f, 1, 1.2f, 1.3f, 1.4f, 2}, kKeys[] = {0, 1, 0, 0, 1, 0, 0};
    for (int i = 0; i < 7; i++) put_float(kTimes[i]);
    shapes = size;
    for (int i = 0; i < 7; i++) put_float(kKeys[i]);
}

static void look(int other, Stand *to) { // where all bones are at the first key
    static Work w;
    memset(&w, 0, sizeof w);
    w.other = other;
    assert(read_motion(&w.motion, file, size));
    Turn turn[BONES];
    for (int b = 0; b < BONES; b++) {
        const int own = find(&w.motion, name_of(&w, b));
        w.rest[b] = own < 0 ? (Stand){{0, 0, 0}, kNone} : key_of(&w.motion, &w.motion.track[own], 0);
        turn[b] = w.rest[b].turn;
    }
    place(&w, turn, w.rest[ROOT].at, to);
}
static float apart(Stand a, Stand b) { return length(minus(a.at, b.at)); }

int main(void) {
    static Stand at[2][BONES];
    for (unsigned dancer = 1; dancer < P3D_POSED; dancer++)
        for (unsigned choice = 0; choice < P3D_POSES; choice++) {
            for (int other = 0; other < 2; other++) {
                draw(other);
                look(other, at[other]);
                assert(fabsf(at[other][R_TOE].at.y - 2) < .5f && at[other][L_HAND].at.x > 60 && at[other][R_HAND].at.x < -60);
                assert(p3d_pose(file, size, dancer, choice, NULL));
                look(other, at[other]);
                const Stand *s = at[other];
                // Upright, over both feet, which stand on the floor and point to the front.
                assert(s[SKULL].at.y > 120 && fabsf(s[SKULL].at.x) < 20 && fabsf(s[SKULL].at.z) < 20);
                for (int b = R_TOE; b <= L_TOE; b += L_TOE - R_TOE) {
                    assert(fabsf(s[b].at.y - 2) < 1.5f || p3d_poses[dancer][choice].right.up > 0 || p3d_poses[dancer][choice].left.up > 0);
                    assert(s[b].at.z > s[b - 1].at.z);
                }
                // No bone is longer or shorter than it was.
                assert(fabsf(apart(s[R_ELBOW], s[R_HAND]) - 24) < .2f && fabsf(apart(s[L_KNEE], s[L_FOOT]) - 41) < .2f);
                // The eyes still blink; the smile is gone.
                assert(real(file + shapes + 4) == 0 && real(file + shapes + 16) == 1);
            }
            // The same pose on both.
            for (int b = 0; b < NEEDED; b++)
                if (b != WAIST && b != SPINE_0) assert(apart(at[0][b], at[1][b]) < 4);
        }
    // Those who have a pose on the other skeleton already follow it, bone by bone.
    draw(1);
    assert(p3d_pose(file, size, 1, 0, NULL));
    look(1, at[1]);
    memcpy(before, file, sizeof file);
    const size_t own_size = size;
    draw(0);
    assert(p3d_pose(file, size, 5, 2, &(P3dPoseHelp){.own = before, .own_size = own_size}));
    look(0, at[0]);
    const Place moved = minus(at[0][HIP].at, at[1][HIP].at); // it stands in the middle
    assert(fabsf(moved.y) < 1);
    for (int b = SPINE_1; b < NEEDED; b++) assert(length(minus(minus(at[0][b].at, at[1][b].at), moved)) < 2);
    for (int b = NEEDED; b < BONES; b++) assert(length(minus(minus(at[0][b].at, at[1][b].at), moved)) < 3);
    // The hair hangs as the model has it, however it was in the dance. A model is read as far as it goes.
    P3dRest rest[2];
    static uint8_t model[256];
    size = 100, put(4, 2), memcpy(file + size, "hair", 4), size += 4, put(0x1234, 4);
    static const float kBone[] = {1, 2, 3, 0, 0, .6f, .8f, 1, 1, 1};
    memset(file, 0xff, 100);
    for (int i = 0; i < 10; i++) put_float(kBone[i]);
    memcpy(model, file, size);
    assert(!p3d_pose_rest(model, size - 1, rest, 2) && !p3d_pose_rest(model, size, rest, 0));
    assert(p3d_pose_rest(model, sizeof model, rest, 2) == 1 && !strcmp(rest[0].name, "hair") && rest[0].turn[2] == .6f);
    for (int clothes = 0; clothes < 2; clothes++) {
        draw(0);
        const P3dPoseHelp help = {.rest = rest, .rests = 1};
        assert(clothes ? p3d_pose_clothes(file, size, 1, 0, &help) : p3d_pose(file, size, 1, 0, &help));
        Motion m;
        assert(read_motion(&m, file, size));
        const Turn hangs = key_of(&m, &m.track[find(&m, "hair")], 1).turn;
        assert(fabsf(hangs.x) < .001f && fabsf(hangs.z - .6f) < .001f && fabsf(hangs.w - .8f) < .001f);
    }
    // A scarf on a forearm hangs down in every pose, in the dancer's step and in the motion of the outfit.
    cloth = "R_armsc_02";
    const P3dRest scarfs[] = {{"R_shoulder", {0, 0, 0, 1}}, {"R_armsc_02", {0, 0, 0, 1}}};
    assert(p3d_pose_scarves(&(P3dPoseHelp){.rest = scarfs, .rests = 2}) && !p3d_pose_scarves(&(P3dPoseHelp){.rest = rest, .rests = 1}));
    for (int i = 0; i < 2 * P3D_POSED * P3D_POSES; i++) {
        const unsigned dancer = (unsigned)i / 2 / P3D_POSES, choice = (unsigned)i / 2 % P3D_POSES;
        if (!dancer) continue;
        draw(0);
        memcpy(before, file, sizeof file);
        const P3dPoseHelp help = {.rest = scarfs, .rests = 2, .step = before, .step_size = size};
        Turn forearm[2];
        assert(pose(file, size, dancer, choice, &help, forearm));
        if (i & 1) draw(0), assert(p3d_pose_clothes(file, size, dancer, choice, &help));
        Motion m;
        assert(read_motion(&m, file, size));
        const Place down = turned(both(forearm[0], key_of(&m, &m.track[find(&m, cloth)], 0).turn), (Place){0, -1, 0});
        assert(down.y < -.99f);
    }
    cloth = "hair";
    // Other files stay as they are.
    for (int i = 0; i < 6; i++) {
        draw(i & 1);
        size_t length_now = size;
        unsigned dancer = 1;
        if (i == 0) file[0] = 'X';
        if (i == 1) length_now = size - 5;
        if (i == 2) file[23] ^= 1;   // another kind of block
        if (i == 3) dancer = P3D_POSED;
        if (i == 4) dancer = 0;
        if (i == 5) memcpy(memmem(file, size, "LeftFoot", 8), "LeftFuss", 8); // a bone that a pose needs
        memcpy(before, file, sizeof file);
        assert(!p3d_pose(file, length_now, dancer, 0, NULL) && !memcmp(before, file, sizeof file));
    }
    for (size_t cut = 0; cut < size; cut += 7) { // never past the end
        draw(0);
        uint8_t *part = malloc(cut + !cut);
        memcpy(part, file, cut);
        assert(!p3d_pose(part, cut, 1, 0, NULL));
        free(part);
    }
    draw(1);
    assert(p3d_pose_clothes(file, size, 1, 0, NULL) && !p3d_pose_clothes(file, 30, 1, 0, NULL));
    puts("pass");
}
