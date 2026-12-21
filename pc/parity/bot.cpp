// The route bot (--bot): test code built like the game's, as the parity trace is (PC_NOT_GAME_STATE), never part of
// the game. Each update it decides controller 1's pad from the game's state, as a player would from the screen: where
// the player is and faces, the level's A* path nodes (CPathNodeList) to find a way, its proximity triggers (the places
// the level's scripts react to: entering one, or pressing ACTION inside one) as the places to go, and the AI's
// soldiers to aim at and shoot. The port records the pads it chose as a route (pc/main/parity.cpp), which then plays
// without the bot, in the port and in the original in Dolphin: the bot only reads game state and calls nothing that
// changes it (the vision test it uses is the AI's own, which only reads the world).
//
// Where to go: a plan (--bot-plan), else every proximity trigger with messages that the player hasn't been in, the
// nearest by path first, ACTION pressed in those with messages for it (the player's ACTION sends a trigger's
// deactivate list: player.cpp, TriggerActivateMessages(..., false)). When all have been visited they are
// visited again. A plan's lines, done in order:
//   goto X Y Z [R]     walk to the point (within R, default 1.0)
//   use X Y Z [R]      walk there and press ACTION
//   shoot X Y Z [N]    stand and fire at the point for N updates (default 150): a fuel can, a radio, a clock
//                      (soldiers in sight come first)
//   walk X Y Z [R]     goto in a straight line, never by the path nodes (where they don't reach: chain short walks)
//   trigger I          walk into trigger I (press ACTION if it has messages for it)
//   look DEG           turn to face that compass heading (degrees, counter-clockwise from +x)
//   wait N             stand N updates (fighting what it sees)
//   explore            from here on, the triggers as above
//   escort X Y Z [R [ID [N]]]  keep up with the nearest allied soldier (a buddy the level's scripts lead), a few metres
//                      behind and never ahead, fighting, until he is within R (default 3) of the point
//   await X Y Z [R [ID [N]]]  stand (fighting) until the allied soldier is within R (default 3) of the point
//                      (escort, await: the soldier with that ID, else the nearest, one with an ID first; at most
//                      N updates if N is given)
//   floormap X0 Y0 X1 Y1 ZLO ZHI  (for writing plans) log the floors between heights ZLO and ZHI over that box, a
//                      metre a cell, found with the AI's collision test (a line down each cell, halved to 1/8 m):
//                      a line a row, `fm Y X0 ` then a character a cell (. none, else 0-9a-z for ZLO..ZHI)
//   until N            stand (fighting) until objective N (from 0, the list's order) is done
//   invincible         (not a step) the fallback: enter the game's invincibility cheat as a player does, on the
//                      pause screen, as soon as the level plays. The route then says so in its plan.
// Seeing: the eye is m_tm's position raised by the camera offset (m_cameraTM is relative to the player), the view's
// heading comes from m_cameraForward and its pitch from m_pitch (the forward vector isn't kept up to date on a moving
// object such as the mine cart). Weapons: reload an empty clip; take the next weapon when one is out, or when it has
// little ammunition and another has plenty; never fight with a thrown weapon (a grenade thrown at the range the bot
// shoots from comes back at it). With no ammunition left it hits soldiers in reach (B). Below half health, or low on
// ammunition, it detours to the nearest powerup of the kind not taken yet, then takes up its step again. Stuck, it
// presses ACTION (a door) and steps aside, and every third time jumps forwards.
// The pad (the default GameCube layout, keymap.cpp's g_config_keymap): main stick moves and steps, C stick turns and
// looks, R fires, L aims, Z reloads, A is ACTION, B melee, X crouches, Y jumps, D-pad down/up next/previous weapon.
// The sticks stay where the device manager's byte doesn't overflow (devicemgr.cpp, CGCDevice::Update): it makes each
// axis k * v * (1 + 0.8 * small / big), k 1.76 for the main stick and 2.15 for the C stick, plus 128, into an
// unsigned char, so past 127 a stick wraps round and points the other way (the player walks backwards, the view
// turns back). That is big + 0.8 * small within 72 (main) and 59 (C) for the two axes' sizes: a real pad's octagonal
// gate keeps its diagonals inside, at about 40 each way.

#include "game/DwiContainers.h"
#include "game/ISceneNode.h"
#include "game/CScene.h"
#include "game/CPlayerObject.h"
#include "game/CPlayerWeaponObject.h"
#include "game/CWeapon.h"
#include "game/WeaponProperties.h"
#include "game/CAIObject.h"
#include "game/CAISoldierObject.h"
#include "game/CAITankObject.h"
#include "game/CShellMenu.h"
#include "game/ObjectiveList.h"
#include "game/CPathNode.h"
#include "game/CPathNodeList.h"
#include "game/CAIFilterRealPosition.h"
#include "game/CAIFilterGlobal.h"
#include "game/BPDRecords.h"
#include "game/TriggerObject_struct.h"
#include "game/PropBSP.h"
#include "game/_ProximityData.h"
#include "game/BSGO_Player.h"
#include "game/Cheats.h"
#include "game/Pause.h"

#include <math.h>

extern "C" {
int sprintf(char*, const char*, ...);
void pcBotLog(const char* line);
}

extern CScene g_scene;
extern unsigned int g_uiGameState;

struct BotPad {
    unsigned short button;
    signed char stickX, stickY, substickX, substickY;
};

namespace {

const unsigned short kLeft = 0x1, kRight = 0x2, kDown = 0x4, kUp = 0x8, kZ = 0x10, kR = 0x20, kL = 0x40, kA = 0x100,
                     kB = 0x200, kX = 0x400, kY = 0x800, kStart = 0x1000;
const float kPi = 3.14159265f;
const int kMaxNodes = 8192;
const int kMaxTriggers = 2000;
const float kInf = 1e30f;

char g_line[512];

void Log(const char* text) { pcBotLog(text); }

float Wrap(float a) {
    while (a > kPi)
        a -= 2 * kPi;
    while (a < -kPi)
        a += 2 * kPi;
    return a;
}

int Clamp72(float v) {
    if (v > 72)
        return 72;
    if (v < -72)
        return -72;
    return (int)v;
}

// The device manager's limit (above): big + 0.8 * small at most `cap`, in whole steps as the pad sends them.
bool InGate(int x, int y, float cap) {
    int ax = x < 0 ? -x : x, ay = y < 0 ? -y : y;
    int big = ax > ay ? ax : ay, small = ax > ay ? ay : ax;
    return big + 0.8f * small <= cap;
}

// A stick as the bot means it, each axis as if alone, sent so the game sees that: the device manager scales both axes
// up by 1 + 0.8 * small / big, so they are sent that much smaller (the walking direction, and the turn and look
// rates measured one axis at a time, come out as meant), and within the gate.
void Gate(float* x, float* y, float cap) {
    float ax = fabsf(*x), ay = fabsf(*y);
    float big = ax > ay ? ax : ay, small = ax > ay ? ay : ax;
    if (big <= 0)
        return;
    float scale = 1 + 0.8f * small / big;
    float shrink = big > cap ? cap / big : 1.0f;
    *x *= shrink / scale;
    *y *= shrink / scale;
    while (!InGate((int)*x, (int)*y, cap)) {  // rounding: a step in
        *x -= *x > 0 ? 1 : *x < 0 ? -1 : 0;
        *y -= *y > 0 ? 1 : *y < 0 ? -1 : 0;
    }
}

float Dist2(float ax, float ay, float bx, float by) { return sqrtf((ax - bx) * (ax - bx) + (ay - by) * (ay - by)); }

// How fast the C stick turns the view, radians per update, for each deflection 0..59 (measured in 2_1, the same
// for both axes and both ways): nothing up to 24, then about cubic. From 60 the game's scaling overflows and the
// turn goes the other way, slower, so the bot stays within 59.
const float kTurnRate[60] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0.0011f, 0.0011f, 0.0021f, 0.0032f, 0.0032f, 0.0042f, 0.0053f, 0.0063f, 0.0074f, 0.0095f, 0.0116f, 0.0137f,
    0.0148f, 0.0179f, 0.0200f, 0.0243f, 0.0264f, 0.0295f, 0.0327f, 0.0359f, 0.0401f, 0.0443f, 0.0506f, 0.0538f,
    0.0591f, 0.0654f, 0.0686f, 0.0749f, 0.0823f, 0.0918f, 0.0960f, 0.1044f, 0.1110f, 0.1181f, 0.1276f};

// The C stick deflection that turns by about `angle` radians this update (positive: the way positive deflection
// turns), without passing it.
int Turn(float angle) {
    float want = angle < 0 ? -angle : angle;
    want *= 0.5f;  // the view answers a little late: less, or it overshoots
    int v = 0;
    for (int i = 25; i < 60; i++)
        if (kTurnRate[i] <= want)
            v = i;
    return angle < 0 ? -v : v;
}

// ---- the level's data

struct Node {
    float x, y, z;
};
Node g_nodes[kMaxNodes];
int g_nodeCount;
const int kMaxAdj = 12;
unsigned short g_adj[kMaxNodes][kMaxAdj];  // neighbours both ways: the children lists only go one way, and the
unsigned char g_adjCount[kMaxNodes];       // graph's zones touch without links, so nodes close by are linked too
float g_nodeCost[kMaxNodes];  // extra cost a node got by getting the bot stuck
float g_dist[kMaxNodes];
int g_prev[kMaxNodes];

struct Trigger {
    int index;
    float x, y, z;
    float radius;  // a rough size, for the approach
    float bottom, top;  // the volume's heights
    int shape;
    int enter;     // messages sent on entering
    int activate;  // messages sent by ACTION inside
    int visits;    // rounds it has been visited in
    int presses;   // ACTION presses inside it
    int node;      // the nearest path node
    float nodeGap;
    unsigned failedAt;  // the update the bot last gave up going there (0: never)
    int failures;
    unsigned entered;  // the update it was last entered
    bool health;       // a health powerup (Health10, Health25, Health50, ...)
    bool ammo;         // a weapon or ammunition powerup (MP40Weapon, GewehrSniperAmmo, ...)
};
Trigger g_triggers[kMaxTriggers];
int g_triggerCount;
int g_byIndex[kMaxTriggers];  // trigger table index -> g_triggers entry, -1

int g_mission = -1, g_stage = -1;
bool g_ready;
unsigned g_round;

// ---- the plan

enum Op { kGoto, kUse, kTrigger, kLook, kWait, kExplore, kEscort, kUntil, kAwait, kFloorMap, kWalk, kShoot };
struct PlanStep {
    Op op;
    float x, y, z, r;
    int n;
    int id;  // escort, await: the ally's ID (0: the nearest)
    int limit;  // escort, await: give up after this many updates (0: never)
};
PlanStep g_plan[512];
int g_planCount;
int g_planAt;
bool g_planStarted;  // g_planAt's step has started
unsigned g_planStepAt;
bool g_detour;         // off to a health powerup: the plan's step starts again after
unsigned g_detourCheck;
bool g_escorting;      // an escort step: the goal follows g_escort
CAIObject* g_escort;
const float kEscortGap = 5.0f;  // stand when this close to him

// ---- what the bot is doing

bool g_haveGoal;
float g_goalX, g_goalY, g_goalZ, g_goalR;
int g_goalTrigger = -1;  // g_triggers entry, or -1
bool g_goalUse;
int g_path[kMaxNodes];
int g_pathLen;
int g_pathAt;
unsigned g_plannedAt;
unsigned g_goalSince;

float g_lastX, g_lastY;
unsigned g_lastMoveCheck;
int g_stuck;
int g_unstickLeft;  // updates of the unsticking move left
int g_unstickDir;

// The C stick: right turns clockwise seen from above (the heading, counter-clockwise from +x, gets smaller), up looks up.

unsigned g_lastProgress;  // the update the bot last entered a new trigger or saw an objective change
unsigned g_lastObjectives;
unsigned g_lastDone;
int g_lastHealth = -1;
CAIObject* g_target;
unsigned g_targetCheck;
unsigned g_reloadAt;
unsigned g_switchAt;
unsigned g_fireTick;
unsigned g_lastSeenEnemy;
unsigned g_aPressAt;
unsigned g_noPlayerSince;
unsigned g_lastLogPos;
int g_kills;
unsigned g_chooseAt;
unsigned g_targetSince;
float g_targetHealth;
bool g_wantInvincible;
unsigned g_cheatStart, g_readyAt;
int g_cheatTries;
int g_deaths;
bool g_wasDead;
const int kMaxDeaths = 8;

// A thrown weapon (grenades): no projectile, bullet type 3 or 4 (weapon.cpp). The bot doesn't fight with them: at the
// range it shoots from they come back at it.
bool Thrown(CWeapon* w) {
    return w && w->m_properties && w->m_properties->projectile == 0 &&
           (w->m_properties->bulletType == 3 || w->m_properties->bulletType == 4);
}

// ---- reading the level

float ReadFixed(short v) { return v / 16.0f; }

bool Linked(int i, int j) {
    for (int k = 0; k < g_adjCount[i]; k++)
        if (g_adj[i][k] == j)
            return true;
    return false;
}

void Link(int i, int j) {
    if (!Linked(i, j) && g_adjCount[i] < kMaxAdj)
        g_adj[i][g_adjCount[i]++] = (unsigned short)j;
}

unsigned g_cellKey[kMaxNodes];
int g_cellOrder[kMaxNodes];

unsigned CellKeyOf(int cx, int cy) { return ((unsigned)(cx + 32768) << 16) | (unsigned)(cy + 32768); }
unsigned CellKey(float x, float y) { return CellKeyOf((int)floorf(x / 4), (int)floorf(y / 4)); }

void SortByCell(int n) {  // shell sort, by key then index
    for (int gap = n / 2; gap > 0; gap /= 2)
        for (int i = gap; i < n; i++) {
            int v = g_cellOrder[i];
            int j = i;
            while (j >= gap && (g_cellKey[g_cellOrder[j - gap]] > g_cellKey[v] ||
                                (g_cellKey[g_cellOrder[j - gap]] == g_cellKey[v] && g_cellOrder[j - gap] > v))) {
                g_cellOrder[j] = g_cellOrder[j - gap];
                j -= gap;
            }
            g_cellOrder[j] = v;
        }
}

int FirstInCell(unsigned key, int n) {
    int lo = 0, hi = n;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (g_cellKey[g_cellOrder[mid]] < key)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo;
}

void LoadLevel(unsigned update) {
    g_nodeCount = 0;
    CPathNodeList* list = CPathNodeList::s_pnlCurrent;
    if (list) {
        int n = list->m_count;
        if (n > kMaxNodes)
            n = kMaxNodes;
        for (int i = 0; i < n; i++) {
            g_nodes[i].x = list->m_nodes[i].m_position.x;
            g_nodes[i].y = list->m_nodes[i].m_position.y;
            g_nodes[i].z = list->m_nodes[i].m_position.z;
            g_nodeCost[i] = 0;
        }
        g_nodeCount = n;
        for (int i = 0; i < n; i++)
            g_adjCount[i] = 0;
        for (int i = 0; i < n; i++) {
            CPathNode& node = list->m_nodes[i];
            for (int c = 0; c < node.m_childCount; c++) {
                int j = node.m_children[c];
                if (j >= 0 && j < n && j != i) {
                    Link(i, j);
                    Link(j, i);
                }
            }
        }
        // Nodes close by in different zones: a grid of 4 m cells, sorted by cell.
        int bridges = 0;
        for (int i = 0; i < n; i++) {
            g_cellKey[i] = CellKey(g_nodes[i].x, g_nodes[i].y);
            g_cellOrder[i] = i;
        }
        SortByCell(n);
        for (int a = 0; a < n; a++) {
            int i = g_cellOrder[a];
            int cx = (int)floorf(g_nodes[i].x / 4), cy = (int)floorf(g_nodes[i].y / 4);
            for (int dx = -1; dx <= 1; dx++)
                for (int dy = -1; dy <= 1; dy++) {
                    unsigned key = CellKeyOf(cx + dx, cy + dy);
                    int at = FirstInCell(key, n);
                    for (; at < n && g_cellKey[g_cellOrder[at]] == key; at++) {
                        int j = g_cellOrder[at];
                        if (j <= i)
                            continue;
                        float dz = g_nodes[i].z - g_nodes[j].z;
                        if (dz > 1.2f || dz < -1.2f)
                            continue;
                        if (Dist2(g_nodes[i].x, g_nodes[i].y, g_nodes[j].x, g_nodes[j].y) > 2.5f)
                            continue;
                        if (Linked(i, j))
                            continue;
                        Link(i, j);
                        Link(j, i);
                        bridges++;
                    }
                }
        }
        sprintf(g_line, "%d links added between nodes close by\n", bridges);
        Log(g_line);
    }
    g_triggerCount = 0;
    for (int i = 0; i < kMaxTriggers; i++)
        g_byIndex[i] = -1;
    unsigned count = g_pNumTriggers;
    if (count > (unsigned)kMaxTriggers)
        count = kMaxTriggers;
    for (unsigned i = 0; i < count; i++) {
        MOH_core_Struct* core = g_pTriggerObjects[i].core;
        if (!core || !core->type)
            continue;
        int enter = core->enter ? (int)core->enter->count : 0;
        // ACTION inside sends the deactivate list (player.cpp: TriggerActivateMessages(..., false)); activate is
        // the other way, kept in case a level has one.
        int activate = (core->deactivate ? (int)core->deactivate->count : 0) +
                       (core->activate ? (int)core->activate->count : 0);
        // Triggers with a script get its enter message without a list (the buddies' checkpoints): kept for the
        // plan's `trigger`, not explored.
        if (!enter && !activate && !core->triggerScriptName)
            continue;
        Trigger& t = g_triggers[g_triggerCount];
        t.index = i;
        t.x = core->position[0];
        t.y = core->position[1];
        t.z = core->position[2];
        t.shape = core->shape;
        float a = ReadFixed(core->size[0]), b = ReadFixed(core->size[1]);
        t.radius = a > b ? a : b;
        t.enter = enter;
        t.activate = activate;
        t.visits = 0;
        t.presses = 0;
        t.failedAt = 0;
        t.failures = 0;
        t.entered = 0;
        t.health = false;
        t.ammo = false;
        if (core->scriptName) {
            const char* name = (const char*)core->scriptName;
            bool powerup = false;
            for (int c = 0; name[c]; c++) {
                t.health |= (name[c] == 'H' || name[c] == 'h') && !__builtin_strncmp(name + c + 1, "ealth", 5);
                t.ammo |= !__builtin_strncmp(name + c, "Ammo", 4) || !__builtin_strncmp(name + c, "Weapon", 6);
                powerup |= !__builtin_strncmp(name + c, "owerup", 6) || !__builtin_strncmp(name + c, "owerUp", 6);
            }
            t.ammo = t.ammo && powerup;
        }
        t.node = -1;
        t.nodeGap = kInf;
        // The volume's heights: a sphere's radius, else from z + size[2] to z + size[1] (proxtrig.cpp).
        if (t.shape == 0) {
            t.bottom = t.z - a;
            t.top = t.z + a;
        } else {
            t.bottom = t.z + ReadFixed(core->size[2]);
            t.top = t.z + ReadFixed(core->size[1]);
            if (t.bottom > t.top) {
                float swap = t.bottom;
                t.bottom = t.top;
                t.top = swap;
            }
        }
        for (int k = 0; k < g_nodeCount; k++) {
            // A node's height is about the floor's; the player's eyes are some 1.5 above.
            float nz = g_nodes[k].z + 1.0f;
            float dz = nz < t.bottom ? t.bottom - nz : nz > t.top ? nz - t.top : 0;
            float d = Dist2(g_nodes[k].x, g_nodes[k].y, t.x, t.y) + dz * 2;
            if (d < t.nodeGap) {
                t.nodeGap = d;
                t.node = k;
            }
        }
        g_byIndex[i] = g_triggerCount;
        g_triggerCount++;
    }
    sprintf(g_line, "level %d_%d: %d path nodes, %u triggers, %d with messages or a script\n", g_mission, g_stage, g_nodeCount,
            g_pNumTriggers, g_triggerCount);
    Log(g_line);
    for (int k = 0; k < g_triggerCount; k++) {
        Trigger& t = g_triggers[k];
        MOH_core_Struct* core = g_pTriggerObjects[t.index].core;
        const char* script = core->triggerScriptName ? (const char*)core->triggerScriptName : "";
        const char* object = core->scriptName ? (const char*)core->scriptName : "";
        sprintf(g_line, "trigger %d type=%d shape=%d at %.1f,%.1f,%.1f size=%.1f,%.1f,%.1f enter=%d activate=%d "
                        "node=%d gap=%.1f script=%s object=%s\n",
                t.index, core->type, t.shape, t.x, t.y, t.z, ReadFixed(core->size[0]), ReadFixed(core->size[1]),
                ReadFixed(core->size[2]), t.enter, t.activate, t.node, t.nodeGap, script, object);
        Log(g_line);
    }
    g_ready = true;
    g_lastProgress = update;
}

// ---- paths

int NearestNode(float x, float y, float z) {
    int best = -1;
    float bestD = kInf;
    for (int k = 0; k < g_nodeCount; k++) {
        float dz = g_nodes[k].z - z;
        float d = Dist2(g_nodes[k].x, g_nodes[k].y, x, y) + (dz < 0 ? -dz : dz) * 2;
        if (d < bestD) {
            bestD = d;
            best = k;
        }
    }
    return best;
}

// Dijkstra over the live graph (a disabled node is closed) from `from`.
int g_heap[kMaxNodes * 8];
void Search(int from) {
    for (int k = 0; k < g_nodeCount; k++) {
        g_dist[k] = kInf;
        g_prev[k] = -1;
    }
    if (from < 0)
        return;
    CPathNodeList* list = CPathNodeList::s_pnlCurrent;
    int heapCount = 0;
    g_dist[from] = 0;
    g_heap[heapCount++] = from;
    while (heapCount > 0) {
        // the smallest by a linear scan of a small open list
        int bi = 0;
        for (int i = 1; i < heapCount; i++)
            if (g_dist[g_heap[i]] < g_dist[g_heap[bi]])
                bi = i;
        int u = g_heap[bi];
        g_heap[bi] = g_heap[--heapCount];
        for (int c = 0; c < g_adjCount[u]; c++) {
            int v = g_adj[u][c];
            if (v < 0 || v >= g_nodeCount)
                continue;
            if (!list->m_nodes[v].m_enabled)
                continue;
            float dx = g_nodes[v].x - g_nodes[u].x, dy = g_nodes[v].y - g_nodes[u].y, dz = g_nodes[v].z - g_nodes[u].z;
            float d = g_dist[u] + sqrtf(dx * dx + dy * dy + dz * dz) + g_nodeCost[v];
            if (d < g_dist[v]) {
                bool open = g_dist[v] < kInf;
                g_dist[v] = d;
                g_prev[v] = u;
                if (!open && heapCount < kMaxNodes * 8)
                    g_heap[heapCount++] = v;
            }
        }
    }
}

void BuildPath(int to) {
    g_pathLen = 0;
    int n = to;
    while (n >= 0 && g_pathLen < kMaxNodes) {
        g_path[g_pathLen++] = n;
        n = g_prev[n];
    }
    for (int i = 0; i < g_pathLen / 2; i++) {
        int t = g_path[i];
        g_path[i] = g_path[g_pathLen - 1 - i];
        g_path[g_pathLen - 1 - i] = t;
    }
    g_pathAt = 0;
}

// ---- choosing where to go

bool Clear(float x, float y, float z, float angle, float length);

bool g_goalStraight = false;
bool g_melee = false;
int g_ammo = 1000;                 // rounds left in all the guns (counted when choosing a target)
const int kLowAmmo = 15;              // no ammunition left: the target is one in reach, hit with B
const float kMeleeRange = 2.5f;  // the plan's walk: no path nodes

bool PlanGoal(unsigned update, float px, float py, float pz) {
    if (g_goalStraight) {
        g_plannedAt = update;
        g_pathLen = 0;
        return true;
    }
    int from = NearestNode(px, py, pz);
    Search(from);
    g_plannedAt = update;
    float dz = g_goalZ - pz;
    if (Dist2(px, py, g_goalX, g_goalY) < 12 && dz < 3 && dz > -3 &&
        Clear(px, py, pz, atan2f(g_goalY - py, g_goalX - px), Dist2(px, py, g_goalX, g_goalY))) {
        g_pathLen = 0;  // close: straight there
        return true;
    }
    if (g_goalTrigger < 0) {
        int to = NearestNode(g_goalX, g_goalY, g_goalZ);
        if (to < 0 || g_dist[to] >= kInf) {
            g_pathLen = 0;
            return true;  // straight there
        }
        BuildPath(to);
        return true;
    }
    Trigger& t = g_triggers[g_goalTrigger];
    if (t.node < 0 || g_dist[t.node] >= kInf) {
        g_pathLen = 0;
        return t.node < 0;
    }
    BuildPath(t.node);
    return true;
}

// Low on health: the nearest health powerup not taken yet, if it's not far off the way (by path), as a detour from
// the plan (its step starts again afterwards).
// A detour to the nearest powerup not taken yet: health (ammo false) or a weapon or ammunition.
void PowerupDetour(unsigned update, float px, float py, float pz, bool ammo) {
    g_detourCheck = update;
    Search(NearestNode(px, py, pz));
    int best = -1;
    float bestCost = 60;
    for (int k = 0; k < g_triggerCount; k++) {
        Trigger& t = g_triggers[k];
        if (!(ammo ? t.ammo : t.health) || t.entered || (t.failedAt && update - t.failedAt < 3000))
            continue;
        if (t.node < 0 || g_dist[t.node] >= kInf || t.nodeGap > 4)
            continue;
        float cost = g_dist[t.node] + t.nodeGap;
        if (cost < bestCost) {
            bestCost = cost;
            best = k;
        }
    }
    if (best < 0)
        return;
    Trigger& t = g_triggers[best];
    g_detour = true;
    g_goalStraight = false;
    g_escorting = false;
    g_haveGoal = true;
    g_goalTrigger = best;
    g_goalX = t.x;
    g_goalY = t.y;
    g_goalZ = t.z;
    g_goalR = 0.5f;
    g_goalUse = false;
    g_goalSince = update;
    g_stuck = 0;
    BuildPath(t.node);
    g_plannedAt = update;
    sprintf(g_line, "low on %s: to the powerup in trigger %d at %.1f,%.1f,%.1f (%.0f m)\n",
            ammo ? "ammunition" : "health", t.index, t.x, t.y, t.z, bestCost);
    Log(g_line);
}

bool ChooseTrigger(unsigned update, float px, float py, float pz) {
    int from = NearestNode(px, py, pz);
    Search(from);
    for (int attempt = 0; attempt < 2; attempt++) {
        int best = -1;
        float bestCost = kInf;
        for (int k = 0; k < g_triggerCount; k++) {
            Trigger& t = g_triggers[k];
            if (t.visits > (int)g_round || (!t.enter && !t.activate))
                continue;
            if (t.failedAt && update - t.failedAt < 3000u * (unsigned)t.failures)
                continue;
            // Close by at the player's height: straight there, paths or not.
            float direct = Dist2(px, py, t.x, t.y);
            float pzEye = pz + 1.0f;
            bool level = pzEye > t.bottom - 1.5f && pzEye < t.top + 1.5f;
            float cost;
            if (direct < 20 && level && Clear(px, py, pz, atan2f(t.y - py, t.x - px), direct))
                cost = direct;
            else if (t.nodeGap > 6)
                continue;  // off the paths: up in the air, or behind walls
            else if (t.node >= 0 && g_dist[t.node] < kInf)
                cost = g_dist[t.node] + t.nodeGap;
            else
                continue;
            if (cost < bestCost) {
                bestCost = cost;
                best = k;
            }
        }
        if (best >= 0) {
            Trigger& t = g_triggers[best];
            g_haveGoal = true;
            g_goalTrigger = best;
            g_goalStraight = false;
            g_goalX = t.x;
            g_goalY = t.y;
            g_goalZ = t.z;
            g_goalR = 0.5f;
            g_goalUse = t.activate > 0;
            g_goalSince = update;
            g_stuck = 0;
            g_plannedAt = update;
            if (t.node >= 0 && g_dist[t.node] < kInf && t.nodeGap <= 6 &&
                !(Dist2(px, py, t.x, t.y) < 20 && Dist2(px, py, t.x, t.y) <= bestCost &&
                  Clear(px, py, pz, atan2f(t.y - py, t.x - px), Dist2(px, py, t.x, t.y))))
                BuildPath(t.node);
            else
                g_pathLen = 0;
            sprintf(g_line, "goal: trigger %d at %.1f,%.1f,%.1f (round %u, path %d nodes, %.0f m)\n", t.index, t.x, t.y,
                    t.z, g_round, g_pathLen, bestCost);
            Log(g_line);
            return true;
        }
        // Everything visited: go round again.
        int unvisited = 0, offPath = 0, unreachable = 0, failed = 0, disabled = 0;
        for (int k = 0; k < g_triggerCount; k++) {
            Trigger& t = g_triggers[k];
            if (t.visits > (int)g_round || (!t.enter && !t.activate))
                continue;
            unvisited++;
            if (t.failedAt && update - t.failedAt < 3000u * (unsigned)t.failures)
                failed++;
            else if (t.nodeGap > 6)
                offPath++;
            else if (t.node < 0 || g_dist[t.node] >= kInf)
                unreachable++;
        }
        CPathNodeList* list = CPathNodeList::s_pnlCurrent;
        for (int k = 0; k < g_nodeCount; k++)
            if (!list->m_nodes[k].m_enabled)
                disabled++;
        int reached = 0;
        for (int k = 0; k < g_nodeCount; k++)
            if (g_dist[k] < kInf)
                reached++;
        g_round++;
        sprintf(g_line, "every trigger in reach visited: round %u (unvisited %d: failed %d, off the paths %d, "
                        "unreachable %d; nodes reached %d of %d, %d disabled)\n",
                g_round, unvisited, failed, offPath, unreachable, reached, g_nodeCount, disabled);
        Log(g_line);
    }
    return false;
}

void StartPlanStep(unsigned update, float px, float py, float pz) {
    PlanStep& s = g_plan[g_planAt];
    g_planStarted = true;
    g_planStepAt = update;
    g_haveGoal = false;
    g_goalStraight = s.op == kWalk;
    if (s.op == kGoto || s.op == kUse || s.op == kWalk) {
        g_haveGoal = true;
        g_goalTrigger = -1;
        g_goalX = s.x;
        g_goalY = s.y;
        g_goalZ = s.z;
        g_goalR = s.r;
        g_goalUse = s.op == kUse;
        if (s.op == kUse)
            s.n = 0;  // the ACTION presses made (the parser put X there)
        g_goalSince = update;
        g_stuck = 0;
        PlanGoal(update, px, py, pz);
    } else if (s.op == kEscort || s.op == kAwait) {
        g_escorting = true;
        g_escort = 0;
        g_haveGoal = true;
        g_goalTrigger = -1;
        g_goalX = px;
        g_goalY = py;
        g_goalZ = pz;
        g_goalR = 0;  // never arrives: the step ends when he is at the point
        g_goalUse = false;
        g_goalSince = update;
        g_stuck = 0;
    } else if (s.op == kTrigger) {
        g_haveGoal = s.n >= 0 && s.n < kMaxTriggers && g_byIndex[s.n] >= 0;
        if (g_haveGoal) {
            Trigger& t = g_triggers[g_byIndex[s.n]];
            g_goalTrigger = g_byIndex[s.n];
            g_goalX = t.x;
            g_goalY = t.y;
            g_goalZ = t.z;
            g_goalR = 0.5f;
            g_goalUse = t.activate > 0;
            g_goalSince = update;
            g_stuck = 0;
            PlanGoal(update, px, py, pz);
        } else {
            sprintf(g_line, "plan step %d: no trigger %d with messages or a script\n", g_planAt, s.n);
            Log(g_line);
        }
    }
    sprintf(g_line, "plan step %d (op %d) %.1f,%.1f,%.1f n=%d\n", g_planAt, (int)s.op, s.x, s.y, s.z, s.n);
    Log(g_line);
}

// ---- seeing and aiming

bool Visible(const CVector3& eye, float x, float y, float z) {
    CAIFilterRealPosition a(eye.d.v[0], eye.d.v[1], eye.d.v[2]);
    CAIFilterRealPosition b(x, y, z);
    return !CAIFilterGlobal::CheckVisionLineToEnvironment(a, b, 0);
}

float AIHealth(CAIObject* o) {
    if (o->m_kind == 4)
        return ((CAISoldierObject*)o)->m_health;
    if (o->m_kind == 7)
        return ((CAITankObject*)o)->m_health;
    return 0;
}

int PlayerTeam() {
    for (CAIObject* o = CAIObject::GetGlobalListStart(); o; o = o->m_next)
        if (o->m_kind == 5)
            return o->m_team;
    return -1;
}

// Soldiers it gave up on (shot at long, no harm done: out of reach behind something the vision test sees through),
// ignored until an update.
const int kMaxIgnored = 16;
CAIObject* g_ignored[kMaxIgnored];
unsigned g_ignoredUntil[kMaxIgnored];
unsigned g_now;

bool Ignored(CAIObject* o) {
    for (int i = 0; i < kMaxIgnored; i++)
        if (g_ignored[i] == o && g_now < g_ignoredUntil[i])
            return true;
    return false;
}

void Ignore(CAIObject* o, unsigned until) {
    int slot = 0;
    for (int i = 0; i < kMaxIgnored; i++)
        if (g_ignoredUntil[i] < g_ignoredUntil[slot])
            slot = i;
    g_ignored[slot] = o;
    g_ignoredUntil[slot] = until;
}

CAIObject* ChooseTarget(const CVector3& eye, float px, float py) {
    int team = PlayerTeam();
    CAIObject* best = 0;
    float bestD = 40.0f;
    for (CAIObject* o = CAIObject::GetGlobalListStart(); o; o = o->m_next) {
        if (o->m_kind != 4 || o->m_team == team || o->m_team == 0)
            continue;
        if (!(AIHealth(o) > 0) || Ignored(o))
            continue;
        float d = Dist2(o->m_position.x, o->m_position.y, px, py);
        if (d >= bestD)
            continue;
        if (!Visible(eye, o->m_position.x, o->m_position.y, o->m_position.z + 1.2f))
            continue;
        best = o;
        bestD = d;
    }
    return best;
}

bool Alive(CAIObject* target) {
    for (CAIObject* o = CAIObject::GetGlobalListStart(); o; o = o->m_next)
        if (o == target)
            return AIHealth(o) > 0;
    return false;
}

// Whether the player can walk from (x, y) along `angle` for `length`: the world and its objects are tested at the
// knees' and the chest's height, and a shoulder's width either side (the AI's collision test, which only reads).
bool Clear(float x, float y, float z, float angle, float length) {
    float c = cosf(angle), s = sinf(angle);
    static const float kHeights[2] = {0.6f, 1.3f};
    static const float kSides[3] = {0.0f, 0.35f, -0.35f};
    for (int h = 0; h < 2; h++)
        for (int k = 0; k < 3; k++) {
            float ox = -s * kSides[k], oy = c * kSides[k];
            CAIFilterRealPosition a(x + ox, y + oy, z + kHeights[h]);
            CAIFilterRealPosition b(x + ox + c * length, y + oy + s * length, z + kHeights[h]);
            if (CAIFilterGlobal::CheckCollisionLineToEnvironment(a, b, 0))
                return false;
        }
    return true;
}

// The way to walk: towards `want` if it's clear, else the nearest clear way either side, kept a while.
float g_steerOffset;
unsigned g_steerAt;
float Steer(float want, float x, float y, float z, float distance, unsigned update) {
    if (update - g_steerAt < 4)
        return want + g_steerOffset;
    g_steerAt = update;
    float length = distance < 1.6f ? distance : 1.6f;
    if (length < 0.3f) {
        g_steerOffset = 0;
        return want;
    }
    static const float kOffsets[] = {0, 20, -20, 40, -40, 60, -60, 80, -80, 100, -100};
    // Prefer the side it turned to last, so it doesn't swing between two.
    float flip = g_steerOffset < 0 ? -1.0f : 1.0f;
    for (unsigned i = 0; i < sizeof(kOffsets) / sizeof(kOffsets[0]); i++) {
        float offset = flip * kOffsets[i] * kPi / 180;
        if (Clear(x, y, z, want + offset, length)) {
            g_steerOffset = offset;
            return want + offset;
        }
    }
    g_steerOffset = 0;
    return want;
}

// The floor map (the plan's floormap): per cell, the highest floor in [zlo, zhi] the collision test finds.
void FloorMap(float x0, float y0, float x1, float y1, float zlo, float zhi) {
    static const char kDigits[] = "0123456789abcdefghijklmnopqrstuvwxyz";
    if (x1 < x0 || y1 < y0 || zhi <= zlo || (x1 - x0) > 400 || (y1 - y0) > 400)
        return;
    sprintf(g_line, "floormap %.1f %.1f %.1f %.1f %.1f %.1f\n", x0, y0, x1, y1, zlo, zhi);
    Log(g_line);
    for (float y = y1; y >= y0; y -= 1.0f) {
        int c = sprintf(g_line, "fm %.1f %.1f ", y, x0);
        for (float x = x0; x <= x1 && c < 500; x += 1.0f) {
            CAIFilterRealPosition top(x, y, zhi), bottom(x, y, zlo);
            if (!CAIFilterGlobal::CheckCollisionLineToEnvironment(top, bottom, 0)) {
                g_line[c++] = '.';
                continue;
            }
            float hi = zhi, lo = zlo;  // the highest surface is between lo and hi
            while (hi - lo > 0.125f) {
                float mid = (hi + lo) / 2;
                CAIFilterRealPosition a(x, y, zhi), b(x, y, mid);
                if (CAIFilterGlobal::CheckCollisionLineToEnvironment(a, b, 0))
                    lo = mid;
                else
                    hi = mid;
            }
            int level = (int)((lo - zlo) / (zhi - zlo) * 36);
            g_line[c++] = kDigits[level < 0 ? 0 : level > 35 ? 35 : level];
        }
        g_line[c++] = '\n';
        g_line[c] = 0;
        Log(g_line);
    }
}

// The nearest living allied soldier (a buddy), one with an ID first (the buddies the scripts lead have one).
CAIObject* NearestAlly(float px, float py, int id) {
    int team = PlayerTeam();
    CAIObject* best = 0;
    float bestD = kInf;
    for (CAIObject* o = CAIObject::GetGlobalListStart(); o; o = o->m_next) {
        if (o->m_kind != 4 || o->m_team != team || !(AIHealth(o) > 0))
            continue;
        if (id && o->m_propId != id)
            continue;
        if (best && (best->m_propId != 0) != (o->m_propId != 0)) {
            if (o->m_propId != 0) {
                best = o;
                bestD = Dist2(o->m_position.x, o->m_position.y, px, py);
            }
            continue;
        }
        float d = Dist2(o->m_position.x, o->m_position.y, px, py);
        if (d < bestD) {
            bestD = d;
            best = o;
        }
    }
    return best;
}

}  // namespace

extern "C" void ParityBotSetPlan(const char* text) {
    g_planCount = 0;
    const char* p = text;
    while (*p && g_planCount < 512) {
        char word[32];
        int w = 0;
        while (*p == ' ' || *p == '\t')
            p++;
        while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r' && *p != '#' && w < 31)
            word[w++] = *p++;
        word[w] = 0;
        float v[6] = {0, 0, 0, 1.0f, 0, 0};
        int nv = 0;
        while (*p && *p != '\n' && *p != '#' && nv < 6) {
            while (*p == ' ' || *p == '\t' || *p == '\r')
                p++;
            if (!*p || *p == '\n' || *p == '#')
                break;
            // a number
            float sign = 1, value = 0, scale = 0;
            if (*p == '-') {
                sign = -1;
                p++;
            }
            while ((*p >= '0' && *p <= '9') || *p == '.') {
                if (*p == '.')
                    scale = 1;
                else if (scale) {
                    scale *= 10;
                    value += (*p - '0') / scale;
                } else
                    value = value * 10 + (*p - '0');
                p++;
            }
            v[nv++] = sign * value;
            while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '#')
                p++;
        }
        while (*p && *p != '\n')
            p++;
        if (*p == '\n')
            p++;
        if (!w)
            continue;
        PlanStep s;
        s.x = v[0];
        s.y = v[1];
        s.z = v[2];
        s.r = nv >= 4 ? v[3] : 1.0f;
        s.n = (int)v[0];
        s.id = (int)v[4];
        s.limit = (int)v[5];
        bool ok = true;
        if (!__builtin_strcmp(word, "goto"))
            s.op = kGoto;
        else if (!__builtin_strcmp(word, "walk"))
            s.op = kWalk;
        else if (!__builtin_strcmp(word, "shoot")) {
            s.op = kShoot;
            s.r = nv >= 4 ? v[3] : 150.0f;
        }
        else if (!__builtin_strcmp(word, "use"))
            s.op = kUse;
        else if (!__builtin_strcmp(word, "trigger"))
            s.op = kTrigger;
        else if (!__builtin_strcmp(word, "look"))
            s.op = kLook;
        else if (!__builtin_strcmp(word, "wait"))
            s.op = kWait;
        else if (!__builtin_strcmp(word, "explore"))
            s.op = kExplore;
        else if (!__builtin_strcmp(word, "escort") || !__builtin_strcmp(word, "await")) {
            s.op = word[0] == 'e' ? kEscort : kAwait;
            s.r = nv >= 4 ? v[3] : 3.0f;
        } else if (!__builtin_strcmp(word, "until"))
            s.op = kUntil;
        else if (!__builtin_strcmp(word, "floormap") && nv == 6) {
            s.op = kFloorMap;
            s.r = v[3];
            s.id = (int)v[4];
            s.limit = (int)v[5];
        }
        else if (!__builtin_strcmp(word, "invincible")) {
            g_wantInvincible = true;  // not a step: done once, as soon as the level plays
            ok = false;
        } else
            ok = false;
        if (s.op == kUse)
            s.n = 0;  // counts the presses
        if (ok)
            g_plan[g_planCount++] = s;
    }
}

// 0: go on; 1: the level is complete; 2: the bot gives up (the player died, or no progress for long).
extern "C" int ParityBotPad(unsigned int update, BotPad* pad) {
    pad->button = 0;
    pad->stickX = pad->stickY = pad->substickX = pad->substickY = 0;

    if (g_uiGameState & 1) {
        sprintf(g_line, "the level is ending (game state 0x%x, complete %d, objectives %u done 0x%x)\n", g_uiGameState,
                g_Shell.m_complete, theObjectiveList.count, g_lastDone);
        Log(g_line);
        return g_Shell.m_complete ? 1 : 2;
    }
    CPlayerObject* p = g_scene.m_players[0];
    bool playing = p && (g_uiGameState & 4) && !g_Shell.m_shellOn;
    // The plan's "invincible": the game's own cheat, entered as a player would. START pauses; the pause screen
    // takes the code B L B R Y L X DOWN (Pause.cpp's IMMORTAILITY_CHEAT, a button a step); START plays on.
    if (g_wantInvincible && playing && g_ready && !g_cheatStart && (int)(update - g_readyAt) >= 60)
        g_cheatStart = update;
    if (g_cheatStart > 1 && update - g_cheatStart < 1000) {
        static const unsigned short kCode[8] = {kB, kL, kB, kR, kY, kL, kX, kDown};
        unsigned t = update - g_cheatStart;
        if (t < 2)
            pad->button = kStart;
        else if (t >= 60 && t < 60 + 8 * 8 && (t - 60) % 8 == 0)
            pad->button = kCode[(t - 60) / 8];
        else if (t == 180) {
            sprintf(g_line, "invincible cheat entered: %s\n", g_cheats.m_invincible ? "on" : "NOT ON");
            Log(g_line);
            if (!g_cheats.m_invincible && !g_Pause.m_paused && g_cheatTries < 5) {
                // Not paused (a scripted scene, say): again later.
                g_cheatTries++;
                g_cheatStart = 0;
                g_readyAt = update + 600;
                return 0;
            }
        } else if (t >= 190 && (t - 190) % 40 < 2)
            pad->button = kA;  // the pause screen's first item, back to the game
        if (t >= 190 && !g_Pause.m_paused) {
            sprintf(g_line, "playing again\n");
            Log(g_line);
            g_cheatStart = 1;  // done
            g_lastMoveCheck = update;
            pad->button = 0;
        }
        return 0;
    }
    if (!playing) {
        g_ready = false;
        // Briefings and the like: A now and then.
        if (!g_noPlayerSince)
            g_noPlayerSince = update;
        if (update - g_aPressAt >= 120) {
            g_aPressAt = update;
        }
        if (update - g_aPressAt < 6)
            pad->button = kA;
        if (update - g_noPlayerSince > 20000) {
            Log("no play for 20000 updates: giving up\n");
            return 2;
        }
        return 0;
    }
    g_noPlayerSince = 0;
    if (!g_ready) {
        g_readyAt = update;
        g_mission = g_Shell.m_currentMission;
        g_stage = g_Shell.m_currentStage;
        LoadLevel(update);
        g_haveGoal = false;
        g_planAt = 0;
        g_planStarted = false;
        g_escorting = false;
        g_lastMoveCheck = update;
    }
    if (p->m_dead) {
        if (!g_wasDead) {
            g_deaths++;
            sprintf(g_line, "the player died (%d) at %.1f,%.1f,%.1f\n", g_deaths, p->m_tm.pos.d.v[0], p->m_tm.pos.d.v[1],
                    p->m_tm.pos.d.v[2]);
            Log(g_line);
            g_wasDead = true;
            g_haveGoal = false;
            g_target = 0;
            if (g_deaths >= kMaxDeaths) {
                Log("too many deaths: giving up\n");
                return 2;
            }
        }
        return 0;
    }
    g_wasDead = false;

    float px = p->m_tm.pos.d.v[0], py = p->m_tm.pos.d.v[1], pz = p->m_tm.pos.d.v[2];
    float fx = p->m_cameraForward.d.v[0], fy = p->m_cameraForward.d.v[1], fz = p->m_cameraForward.d.v[2];
    float yaw = atan2f(fy, fx);
    // Up is positive here: m_pitch is positive looking down (the C stick's +Y makes it smaller). The camera's
    // forward isn't kept up to date on a moving object (the mine cart), so the pitch comes from m_pitch.
    float pitch = -p->m_pitch;
    (void)fz;
    // m_cameraTM is the eye relative to the player (the camera offset, pitched): straight up from m_tm's position.
    CVector3 eye(px, py, pz + p->m_cameraTM.pos.d.v[2]);

    // Progress: objectives and triggers entered.
    unsigned done = 0;
    for (unsigned i = 0; i < theObjectiveList.count && i < 32; i++)
        if (theObjectiveList.objectives[i].completed)
            done |= 1u << i;
    if (done != g_lastDone || theObjectiveList.count != g_lastObjectives) {
        sprintf(g_line, "objectives %u, done 0x%x\n", theObjectiveList.count, done);
        Log(g_line);
        for (unsigned i = 0; i < theObjectiveList.count && i < 32; i++) {
            const char* text = theObjectiveList.objectives[i].text;
            int n = theObjectiveList.objectives[i].length;
            int c = sprintf(g_line, "  objective %u%s: ", i, theObjectiveList.objectives[i].completed ? " (done)" : "");
            for (int k = 0; text && k < n && k < 300 && text[k]; k++)
                g_line[c++] = text[k] == '\n' ? ' ' : text[k];
            g_line[c++] = '\n';
            g_line[c] = 0;
            Log(g_line);
        }
        g_lastDone = done;
        g_lastObjectives = theObjectiveList.count;
        g_lastProgress = update;
    }
    int health = p->m_scriptObject.m_health;
    if (health != g_lastHealth) {
        sprintf(g_line, "health %d\n", health);
        Log(g_line);
        g_lastHealth = health;
    }
    _ProximityData* prox = p->m_scriptObject.GetProximityData();
    int insideUse = -1;
    if (prox && prox->leaf) {
        unsigned mask = prox->triggers;
        unsigned bit = 1;
        unsigned n = prox->leaf->triggerCount;
        for (unsigned k = 0; k < n && k < 32; k++, bit <<= 1) {
            if (!(mask & bit))
                continue;
            unsigned short entry = prox->leaf->triggers[k];
            if (entry & 0x8000)
                continue;
            int index = entry & 0x7FFF;
            int ti = index < kMaxTriggers ? g_byIndex[index] : -1;
            if (ti < 0)
                continue;
            Trigger& t = g_triggers[ti];
            if (t.visits <= (int)g_round) {
                t.visits = g_round + 1;
                if (t.entered == 0)
                    g_lastProgress = update;
                sprintf(g_line, "in trigger %d (round %u) at %.1f,%.1f,%.1f\n", index, g_round, px, py, pz);
                Log(g_line);
            }
            t.entered = update;
            if (t.activate > 0 && t.presses < 3 * ((int)g_round + 1))
                insideUse = ti;
        }
    }
    if (update - g_lastLogPos >= 150) {
        g_lastLogPos = update;
        sprintf(g_line, "at %.1f,%.1f,%.1f yaw %.0f health %d kills %d (landed %d floor %d ground %d collided %d climbing %d "
                        "path %d mg %d hidden %d wield %d triggers %d speed %d)\n",
                px, py, pz, yaw * 180 / kPi, health, g_kills, (int)p->m_landed, (int)p->m_onFloor, (int)p->m_onGround,
                (int)p->m_collided, (int)p->m_climbing, (int)p->m_onPath, (int)p->m_usingMountedWeapon,
                (int)p->m_weaponHidden, (int)p->m_wielding, (int)p->m_triggerChecks, p->m_speedState);
        Log(g_line);
        if (g_escorting && g_escort && Alive(g_escort)) {
            sprintf(g_line, "  ally %d at %.1f,%.1f,%.1f\n", g_escort->m_propId, g_escort->m_position.x,
                    g_escort->m_position.y, g_escort->m_position.z);
            Log(g_line);
        }
    }
    if (update - g_lastProgress > 24000) {
        Log("no new trigger or objective for 24000 updates: giving up\n");
        return 2;
    }

    // Weapons: reload an empty clip, or take the next weapon when one is out.
    int clip = -1, reserve = -1;
    bool thrown = false;
    if (p->m_currentWeapon >= 0 && p->m_currentWeapon < 45 && p->m_weapons[p->m_currentWeapon] &&
        p->m_weapons[p->m_currentWeapon]->m_weapon) {
        CWeapon* w = p->m_weapons[p->m_currentWeapon]->m_weapon;
        clip = w->m_loaded;
        reserve = w->m_reserve;
        thrown = Thrown(w);
    }
    unsigned short buttons = 0;
    if (clip == 0 && reserve > 0 && update - g_reloadAt > 90) {
        g_reloadAt = update;
    }
    if (update - g_reloadAt < 4)
        buttons |= kZ;
    if (clip == 0 && reserve == 0 && update - g_switchAt > 60)
        g_switchAt = update;
    // Little ammunition (grenades, a bazooka) while another weapon has plenty: take the next weapon. Not while a
    // weapon is being changed (the current one is then the one being put away).
    // A grenade in hand while a gun has ammunition: the next weapon too.
    if (((clip >= 0 && clip <= 1 && clip + reserve < 20) || thrown) && update - g_switchAt > 60) {
        bool better = false;
        for (int i = 0; i < 45; i++) {
            if (i == p->m_currentWeapon || !p->m_weapons[i] || !p->m_weapons[i]->m_weapon)
                continue;
            CWeapon* w = p->m_weapons[i]->m_weapon;
            if (!Thrown(w) && w->m_loaded + w->m_reserve >= (thrown ? 1 : 20))
                better = true;
        }
        if (better)
            g_switchAt = update;
    }
    if (update - g_switchAt < 4)
        buttons |= kDown;

    // Combat.
    if (update - g_targetCheck >= 4 || (g_target && !Alive(g_target))) {
        g_targetCheck = update;
        CAIObject* was = g_target;
        if (was && !Alive(was)) {
            g_kills++;
            sprintf(g_line, "killed %d\n", was->m_propId);
            Log(g_line);
        }
        g_now = update;
        // Nothing to shoot with: melee only (the bot goes on, and may find ammunition).
        bool armed = false;
        g_ammo = 0;
        for (int i = 0; i < 45; i++)
            if (p->m_weapons[i] && p->m_weapons[i]->m_weapon && !Thrown(p->m_weapons[i]->m_weapon) &&
                p->m_weapons[i]->m_weapon->m_loaded + p->m_weapons[i]->m_weapon->m_reserve > 0) {
                armed = true;
                g_ammo += p->m_weapons[i]->m_weapon->m_loaded + p->m_weapons[i]->m_weapon->m_reserve;
            }
        // The same soldier for long and unharmed: leave him for a while.
        if (was && Alive(was) && was == g_target && update - g_targetSince > 900) {
            if (AIHealth(was) >= g_targetHealth) {
                sprintf(g_line, "leaving target %d: unharmed after %u updates\n", was->m_propId, update - g_targetSince);
                Log(g_line);
                Ignore(was, update + 3000);
            }
            g_targetSince = update;
            g_targetHealth = AIHealth(was);
        }
        // Unarmed: only one close enough to hit with the gun's butt (melee, B).
        g_target = ChooseTarget(eye, px, py);
        g_melee = !armed;
        if (g_melee && g_target && Dist2(g_target->m_position.x, g_target->m_position.y, px, py) > kMeleeRange)
            g_target = 0;
        if (g_target != was) {
            g_targetSince = update;
            g_targetHealth = g_target ? AIHealth(g_target) : 0;
        }
        if (g_target && g_target != was) {
            sprintf(g_line, "target %d at %.1f,%.1f,%.1f (%.1f m)\n", g_target->m_propId, g_target->m_position.x,
                    g_target->m_position.y, g_target->m_position.z,
                    Dist2(g_target->m_position.x, g_target->m_position.y, px, py));
            Log(g_line);
        }
    }
    float cx = 0, cy = 0, sx = 0, sy = 0;
    // The plan's shoot: its point is the target while no soldier is.
    const PlanStep* shot = !g_target && g_planStarted && g_planAt < g_planCount && g_plan[g_planAt].op == kShoot
                               ? &g_plan[g_planAt]
                               : nullptr;
    if (g_target || shot) {
        if (g_target)
            g_lastSeenEnemy = update;
        float tx = (g_target ? g_target->m_position.x : shot->x) - eye.d.v[0];
        float ty = (g_target ? g_target->m_position.y : shot->y) - eye.d.v[1];
        float tz = (g_target ? g_target->m_position.z + 1.2f : shot->z) - eye.d.v[2];
        float d = sqrtf(tx * tx + ty * ty);
        float wantYaw = atan2f(ty, tx);
        float wantPitch = atan2f(tz, d);
        float ey = Wrap(wantYaw - yaw);
        float ep = wantPitch - pitch;
        float deg = ey * 180 / kPi;
        float adeg = deg < 0 ? -deg : deg;
        float pdeg = ep * 180 / kPi;
        float apdeg = pdeg < 0 ? -pdeg : pdeg;
        cx = -Turn(ey);
        cy = Turn(ep * 0.5f);  // the pitch turns faster than the heading for the same deflection
        if (update % 20 == 0) {
            sprintf(g_line, "aim: %.1f m, off %.1f deg across %.1f deg up (eye %.2f, target %.2f), c %d,%d, clip %d\n", d,
                    deg, pdeg, eye.d.v[2], g_target ? g_target->m_position.z : shot->z, (int)cx, (int)cy, clip);
            Log(g_line);
        }
        float tolerance = atan2f(0.3f, d) * 180 / kPi;
        if (tolerance < 1.0f)
            tolerance = 1.0f;
        if (g_melee && g_target) {
            if (adeg < 20 && g_fireTick++ % 20 < 3)
                buttons |= kB;
        } else if (adeg < tolerance && apdeg < tolerance * 2 && clip != 0 && !thrown) {
            g_fireTick++;
            if (g_fireTick % 6 < 3)
                buttons |= kR;
        }
    } else {
        // Level the view slowly when not fighting.
        float pdeg = pitch * 180 / kPi;
        if (pdeg > 3 || pdeg < -3)
            cy = Turn(-pitch * 0.3f);
    }

    // Where to go.
    if (!g_target || (g_target && Dist2(g_target->m_position.x, g_target->m_position.y, px, py) > 25)) {
        if (!g_detour && (health < 50 || g_ammo < kLowAmmo) && update - g_detourCheck >= 200)
            PowerupDetour(update, px, py, pz, health >= 50);
        if (!g_haveGoal) {
            if (g_planAt < g_planCount && g_plan[g_planAt].op != kExplore) {
                if (!g_planStarted)
                    StartPlanStep(update, px, py, pz);
                PlanStep& s = g_plan[g_planAt];
                if (s.op == kWait) {
                    if (update - g_planStepAt >= (unsigned)s.n) {
                        g_planAt++;
                        g_planStarted = false;
                    }
                } else if (s.op == kShoot) {
                    if (update - g_planStepAt >= (unsigned)s.r) {
                        g_planAt++;
                        g_planStarted = false;
                    }
                } else if (s.op == kFloorMap) {
                    FloorMap(s.x, s.y, s.z, s.r, (float)s.id, (float)s.limit);
                    g_planAt++;
                    g_planStarted = false;
                } else if (s.op == kUntil) {
                    if (s.n >= 0 && s.n < 32 && (done & (1u << s.n))) {
                        sprintf(g_line, "objective %d done: going on\n", s.n);
                        Log(g_line);
                        g_planAt++;
                        g_planStarted = false;
                    }
                } else if (s.op == kLook) {
                    float want = s.x * kPi / 180;
                    float ey = Wrap(want - yaw) * 180 / kPi;
                    if ((ey < 0 ? -ey : ey) < 2) {
                        g_planAt++;
                        g_planStarted = false;
                    } else if (!g_target) {
                        cx = -Turn(ey * kPi / 180);
                    }
                } else if (s.op == kEscort || s.op == kAwait) {
                    StartPlanStep(update, px, py, pz);  // again, after a death
                } else if (!g_haveGoal) {
                    g_planAt++;
                    g_planStarted = false;
                }
            } else if (update - g_chooseAt >= 60) {
                g_chooseAt = update;
                ChooseTrigger(update, px, py, pz);
            }
        }
        bool hold = false;
        if (g_haveGoal && g_escorting) {
            PlanStep& s = g_plan[g_planAt];
            if (!g_escort || !Alive(g_escort)) {
                g_escort = NearestAlly(px, py, s.id);
                if (g_escort) {
                    sprintf(g_line, "escorting %d at %.1f,%.1f,%.1f\n", g_escort->m_propId, g_escort->m_position.x,
                            g_escort->m_position.y, g_escort->m_position.z);
                    Log(g_line);
                }
            }
            float bx = g_escort ? (float)g_escort->m_position.x : s.x, by = g_escort ? (float)g_escort->m_position.y : s.y;
            float bz = g_escort ? (float)g_escort->m_position.z : s.z;
            bool late = s.limit > 0 && update - g_planStepAt >= (unsigned)s.limit;
            if (!g_escort || Dist2(bx, by, s.x, s.y) < s.r || late) {
                sprintf(g_line, "escort step done (%s) at %.1f,%.1f,%.1f\n",
                        !g_escort ? "no ally" : late ? "out of time" : "he is there", bx, by, bz);
                Log(g_line);
                g_escorting = false;
                g_haveGoal = false;
                g_planAt++;
                g_planStarted = false;
            } else {
                if (Dist2(bx, by, g_goalX, g_goalY) > 2 && update - g_plannedAt > 20) {
                    g_goalX = bx;
                    g_goalY = by;
                    g_goalZ = bz;
                    PlanGoal(update, px, py, pz);
                }
                float bdz = bz - pz;
                hold = s.op == kAwait || (Dist2(bx, by, px, py) < kEscortGap && bdz < 2 && bdz > -2);
                if (hold)
                    g_lastMoveCheck = update;
            }
        }
        if (g_haveGoal) {
            float gd = Dist2(g_goalX, g_goalY, px, py);
            bool arrived = false;
            if (g_goalTrigger >= 0) {
                Trigger& t = g_triggers[g_goalTrigger];
                arrived = t.visits > (int)g_round && (!g_goalUse || t.presses >= 3 * ((int)g_round + 1));
                if (!arrived && t.entered == update && !g_goalUse)
                    arrived = true;
            } else {
                arrived = gd < g_goalR && (pz - g_goalZ < 4.5f && g_goalZ - pz < 4.5f);  // a trigger's centre is some 3 up
                if (arrived && g_goalUse) {
                    if (update - g_aPressAt >= 30 && g_planAt < g_planCount) {
                        g_aPressAt = update;
                        g_plan[g_planAt].n++;
                    }
                    if (update - g_aPressAt < 6)
                        buttons |= kA;
                    arrived = g_plan[g_planAt].n >= 3 && update - g_aPressAt >= 6;
                }
            }
            if (arrived) {
                sprintf(g_line, "arrived at %.1f,%.1f,%.1f\n", px, py, pz);
                Log(g_line);
                g_haveGoal = false;
                if (g_detour) {
                    g_detour = false;  // back to the plan: its step again
                    g_planStarted = false;
                } else if (g_planAt < g_planCount && g_plan[g_planAt].op != kExplore) {
                    g_planAt++;
                    g_planStarted = false;
                }
            } else {
                // Replan now and then (doors open and close).
                if (update - g_plannedAt > 200)
                    PlanGoal(update, px, py, pz);
                // The next point: path nodes, then the goal itself.
                float wx = g_goalX, wy = g_goalY;
                while (g_pathAt < g_pathLen) {
                    Node& n = g_nodes[g_path[g_pathAt]];
                    float nd = Dist2(n.x, n.y, px, py);
                    bool last = g_pathAt == g_pathLen - 1;
                    if (nd < (last ? 0.6f : 1.2f)) {
                        g_pathAt++;
                        continue;
                    }
                    wx = n.x;
                    wy = n.y;
                    break;
                }
                // Off the paths (a goal close by in the open), steer round what's in the way.
                float want = atan2f(wy - py, wx - px);
                if (g_pathAt >= g_pathLen)
                    want = Steer(want, px, py, pz, Dist2(wx, wy, px, py), update);
                float ey = Wrap(want - yaw) * 180 / kPi;
                float aey = ey < 0 ? -ey : ey;
                if (!g_target) {
                    cx = -Turn(ey * kPi / 180);
                }
                // Walk relative to the way the player faces (the target may hold the view elsewhere).
                float rel = Wrap(want - yaw);
                float c = cosf(rel), s = sinf(rel);
                float wd = Dist2(wx, wy, px, py);
                float speed = wd < 1.0f && g_pathAt >= g_pathLen ? 40 : 72;
                sy = c * speed;
                sx = -s * speed;  // left is negative x on the stick
                if (!g_target && aey > 60)
                    sy = sx = 0;  // turn first
                if (hold)
                    sy = sx = 0;  // close behind the one escorted
                // Use: press A at the goal trigger.
                if (g_goalTrigger >= 0 && insideUse == g_goalTrigger) {
                    Trigger& t = g_triggers[g_goalTrigger];
                    if (update - g_aPressAt >= 30) {
                        g_aPressAt = update;
                        t.presses++;
                        sprintf(g_line, "ACTION in trigger %d (%d)\n", t.index, t.presses);
                        Log(g_line);
                    }
                    sx = sy = 0;
                }
                if (update - g_aPressAt < 6)
                    buttons |= kA;

                // Stuck: not nearer the goal for a while.
                if (update - g_lastMoveCheck >= 45) {
                    float moved = Dist2(px, py, g_lastX, g_lastY);
                    g_lastMoveCheck = update;
                    g_lastX = px;
                    g_lastY = py;
                    if (moved < 0.4f && (sx != 0 || sy != 0)) {
                        g_stuck++;
                        g_unstickLeft = 24;
                        g_unstickDir = (g_stuck & 1) ? 1 : -1;
                        if (g_pathAt < g_pathLen)
                            g_nodeCost[g_path[g_pathAt]] += 10;
                        sprintf(g_line, "stuck (%d) at %.1f,%.1f,%.1f\n", g_stuck, px, py, pz);
                        Log(g_line);
                        if (g_escorting && g_stuck >= 6) {
                            g_stuck = 0;  // an escort goes on: he leads elsewhere soon
                            g_goalSince = update;
                            PlanGoal(update, px, py, pz);
                        } else if (g_stuck >= 6 || update - g_goalSince > 6000) {
                            if (g_goalTrigger >= 0) {
                                Trigger& t = g_triggers[g_goalTrigger];
                                t.failedAt = update;
                                t.failures++;
                            }
                            Log("giving up on this goal\n");
                            g_haveGoal = false;
                            if (g_detour) {
                                g_detour = false;
                                g_planStarted = false;
                            } else if (g_planAt < g_planCount && g_plan[g_planAt].op != kExplore) {
                                g_planAt++;
                                g_planStarted = false;
                            }
                        } else {
                            PlanGoal(update, px, py, pz);
                            int c = sprintf(g_line, "  new path: %d nodes", g_pathLen);
                            for (int k = 0; k < g_pathLen && k < 6; k++)
                                c += sprintf(g_line + c, " %.0f,%.0f", g_nodes[g_path[k]].x, g_nodes[g_path[k]].y);
                            sprintf(g_line + c, "\n");
                            Log(g_line);
                        }
                    } else if (moved >= 0.4f) {
                        if (g_stuck > 0 && update - g_goalSince > 0)
                            ;
                    }
                }
                if (g_unstickLeft > 0) {
                    g_unstickLeft--;
                    if (g_unstickLeft >= 18)
                        buttons |= kA;  // a door in the way opens with ACTION
                    if (g_stuck % 3 == 2) {
                        sx = 0;  // every third time, jump forwards (over a kerb or a girder in the way)
                        sy = 72;
                        if (g_unstickLeft == 22)
                            buttons |= kY;
                    } else {
                        sx = g_unstickDir * 72;
                        sy = -30;
                        if (g_unstickLeft == 20)
                            buttons |= kY;
                    }
                }
            }
        }
    }

    pad->button = buttons;
    Gate(&sx, &sy, 72);
    Gate(&cx, &cy, 59);
    pad->stickX = (signed char)Clamp72(sx);
    pad->stickY = (signed char)Clamp72(sy);
    pad->substickX = (signed char)Clamp72(cx);
    pad->substickY = (signed char)Clamp72(cy);
    return 0;
}
