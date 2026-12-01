// Crazy Sheep DS - a tiny 3D sheep-ramming game for Nintendo DS (libnds).
//
// Original game inspired by the "knock everyone off the arena" idea.
// All visuals are generated in code (boxes), no external assets needed.
//
// Controls:  D-Pad Left/Right = turn     D-Pad Up = run    D-Pad Down = back up
//            B or A = dash (ram!)         START = restart round
// Goal:      Knock all 3 rival sheep off the platform. Don't fall off yourself.

#include <nds.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <math.h>

#define PI              3.14159265f

#define NUM_SHEEP       4
#define ARENA_HALF      9.0f      // arena is 18 x 18 units
#define TILE            3.0f      // 6 x 6 checker tiles
#define SHEEP_R         0.9f      // collision radius

#define ACCEL           0.006f    // per frame; top speed = ACCEL / (1 - FRICTION)
#define FRICTION        0.96f
#define DASH_SPEED      0.35f
#define DASH_TIME       18        // frames a dash counts as "ramming"
#define DASH_COOLDOWN   90        // frames before next dash
#define RESTITUTION     0.9f
#define RAM_BONUS       0.25f
#define PLAYER_TURN     0.07f     // radians per frame

// IMPORTANT DS NOTE: glVertex3f vertices are 4.12 fixed point (range about
// +-8). So we place every object with glTranslatef (large range) and keep the
// vertex offsets small.

typedef struct {
    float x, y, z;
    float vx, vy, vz;
    float yaw;           // radians, forward = (sin(yaw), 0, cos(yaw))
    int   state;         // 0 = on arena, 1 = falling, 2 = gone
    int   dashTimer;
    int   cooldown;
    float turnRate;      // AI only
    int   aggression;    // AI only: % chance per frame to dash when lined up
    u8    r, g, b;
} Sheep;

static Sheep sheep[NUM_SHEEP];
static int   gameState = 0;      // 0 = playing, 1 = won, 2 = lost
static int   wins = 0, losses = 0;
static float camYaw = 0.0f;

// ---------------------------------------------------------------- helpers

static float wrapAngle(float a)
{
    while (a >  PI) a -= 2.0f * PI;
    while (a < -PI) a += 2.0f * PI;
    return a;
}

static float clampf(float v, float lo, float hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

// ---------------------------------------------------------------- drawing

// Box centred at (cx,cy,cz), rotated by yaw (given as sin/cos), half sizes hx..hz.
static void drawBox(float cx, float cy, float cz, float s, float c,
                    float hx, float hy, float hz, u8 r, u8 g, u8 b)
{
    static const int faces[6][4] = {
        {2, 3, 7, 6},   // top
        {0, 1, 5, 4},   // bottom
        {4, 5, 7, 6},   // front
        {0, 1, 3, 2},   // back
        {1, 3, 7, 5},   // right
        {0, 2, 6, 4}    // left
    };
    static const float shade[6] = { 1.0f, 0.4f, 0.8f, 0.8f, 0.65f, 0.65f };

    float vx[8], vy[8], vz[8];
    for (int i = 0; i < 8; i++) {
        float lx = (i & 1) ? hx : -hx;
        float ly = (i & 2) ? hy : -hy;
        float lz = (i & 4) ? hz : -hz;
        vx[i] =  lx * c + lz * s;
        vy[i] =  ly;
        vz[i] = -lx * s + lz * c;
    }

    glPushMatrix();
    glTranslatef(cx, cy, cz);
    glBegin(GL_QUADS);
    for (int f = 0; f < 6; f++) {
        glColor3b((u8)(r * shade[f]), (u8)(g * shade[f]), (u8)(b * shade[f]));
        for (int k = 0; k < 4; k++) {
            int idx = faces[f][k];
            glVertex3f(vx[idx], vy[idx], vz[idx]);
        }
    }
    glEnd();
    glPopMatrix(1);(1);(1);();
}

// Flat square tile on the arena surface (only the top face, to save polygons).
static void drawTile(float cx, float cz, float h, u8 r, u8 g, u8 b)
{
    glPushMatrix();
    glTranslatef(cx, 0.0f, cz);
    glBegin(GL_QUADS);
    glColor3b(r, g, b);
    glVertex3f(-h, 0.0f, -h);
    glVertex3f( h, 0.0f, -h);
    glVertex3f( h, 0.0f,  h);
    glVertex3f(-h, 0.0f,  h);
    glEnd();
    glPopMatrix(1);(1);(1);();
}

static void drawArena(void)
{
    // Slab under the tiles: 2x2 boxes (each half-size 4.5 stays inside +-8).
    float q = ARENA_HALF * 0.5f;
    for (int i = 0; i < 2; i++)
        for (int j = 0; j < 2; j++)
            drawBox((i ? q : -q), -0.62f, (j ? q : -q), 0.0f, 1.0f,
                    q, 0.5f, q, 120, 85, 50);

    int n = (int)(ARENA_HALF * 2.0f / TILE);
    for (int i = 0; i < n; i++) {
        for (int j = 0; j < n; j++) {
            float cx = -ARENA_HALF + TILE * 0.5f + i * TILE;
            float cz = -ARENA_HALF + TILE * 0.5f + j * TILE;
            if ((i + j) & 1) drawTile(cx, cz, TILE * 0.5f, 90, 170, 80);
            else             drawTile(cx, cz, TILE * 0.5f, 120, 200, 100);
        }
    }
}

static void drawPart(const Sheep *p, float s, float c,
                     float ox, float oy, float oz,
                     float hx, float hy, float hz, u8 r, u8 g, u8 b)
{
    float wx = p->x + ox * c + oz * s;
    float wy = p->y + oy;
    float wz = p->z - ox * s + oz * c;
    drawBox(wx, wy, wz, s, c, hx, hy, hz, r, g, b);
}

static void drawSheep(const Sheep *p)
{
    if (p->state == 2) return;

    float s = sinf(p->yaw), c = cosf(p->yaw);

    drawPart(p, s, c, 0.0f, 0.85f, 0.0f,  0.55f, 0.45f, 0.80f, p->r, p->g, p->b); // body
    drawPart(p, s, c, 0.0f, 1.00f, 0.95f, 0.28f, 0.28f, 0.30f, 60, 50, 50);       // head
    drawPart(p, s, c,  0.35f, 0.2f,  0.5f, 0.10f, 0.20f, 0.10f, 50, 40, 40);      // legs
    drawPart(p, s, c, -0.35f, 0.2f,  0.5f, 0.10f, 0.20f, 0.10f, 50, 40, 40);
    drawPart(p, s, c,  0.35f, 0.2f, -0.5f, 0.10f, 0.20f, 0.10f, 50, 40, 40);
    drawPart(p, s, c, -0.35f, 0.2f, -0.5f, 0.10f, 0.20f, 0.10f, 50, 40, 40);
}

// ---------------------------------------------------------------- game logic

static void resetRound(void)
{
    static const float startX[NUM_SHEEP]   = { 0.0f, -6.0f,  6.0f, 0.0f };
    static const float startZ[NUM_SHEEP]   = { -6.0f, 0.0f,  0.0f, 6.0f };
    static const float startYaw[NUM_SHEEP] = { 0.0f, PI / 2.0f, -PI / 2.0f, PI };
    static const u8 col[NUM_SHEEP][3] = {
        { 255, 255, 255 },   // you
        { 255, 150, 150 },
        { 150, 190, 255 },
        { 255, 230, 140 }
    };

    for (int i = 0; i < NUM_SHEEP; i++) {
        Sheep *s = &sheep[i];
        s->x = startX[i];  s->y = 0.0f;  s->z = startZ[i];
        s->vx = s->vy = s->vz = 0.0f;
        s->yaw = startYaw[i];
        s->state = 0;
        s->dashTimer = 0;
        s->cooldown = 0;
        s->turnRate = 0.035f + 0.008f * i;
        s->aggression = 3 + 2 * i;
        s->r = col[i][0]; s->g = col[i][1]; s->b = col[i][2];
    }
    camYaw = sheep[0].yaw;
    gameState = 0;

    consoleClear();
    iprintf("\x1b[1;1H  CRAZY SHEEP DS");
    iprintf("\x1b[3;1H Left/Right : turn");
    iprintf("\x1b[4;1H Up / Down  : run / back");
    iprintf("\x1b[5;1H B or A     : DASH (ram!)");
    iprintf("\x1b[6;1H START      : restart");
    iprintf("\x1b[8;1H Knock all rivals off the");
    iprintf("\x1b[9;1H platform. Don't fall!");
}

static void stepSheep(Sheep *s, float thrust, float turn, int dash)
{
    if (s->state == 0) {
        s->yaw = wrapAngle(s->yaw + turn);
        float fx = sinf(s->yaw), fz = cosf(s->yaw);
        s->vx += fx * ACCEL * thrust;
        s->vz += fz * ACCEL * thrust;
        if (dash && s->cooldown == 0) {
            s->vx += fx * DASH_SPEED;
            s->vz += fz * DASH_SPEED;
            s->dashTimer = DASH_TIME;
            s->cooldown  = DASH_COOLDOWN;
        }
    }

    if (s->dashTimer > 0) s->dashTimer--;
    if (s->cooldown  > 0) s->cooldown--;

    s->vx *= FRICTION;
    s->vz *= FRICTION;
    s->x  += s->vx;
    s->z  += s->vz;

    if (s->state == 0) {
        if (fabsf(s->x) > ARENA_HALF || fabsf(s->z) > ARENA_HALF)
            s->state = 1;                 // went over the edge
    } else if (s->state == 1) {
        s->vy -= 0.02f;
        s->y  += s->vy;
        if (s->y < -12.0f) s->state = 2;
    }
}

static void collide(Sheep *a, Sheep *b)
{
    if (a->state != 0 || b->state != 0) return;

    float dx = b->x - a->x, dz = b->z - a->z;
    float d2 = dx * dx + dz * dz;
    float minD = SHEEP_R * 2.0f;
    if (d2 >= minD * minD || d2 < 0.0001f) return;

    float d  = sqrtf(d2);
    float nx = dx / d, nz = dz / d;      // from a to b

    // push apart
    float overlap = minD - d;
    a->x -= nx * overlap * 0.5f;  a->z -= nz * overlap * 0.5f;
    b->x += nx * overlap * 0.5f;  b->z += nz * overlap * 0.5f;

    // bounce (equal masses)
    float rv = (a->vx - b->vx) * nx + (a->vz - b->vz) * nz;
    if (rv > 0.0f) {
        float j = rv * (1.0f + RESTITUTION) * 0.5f;
        a->vx -= nx * j;  a->vz -= nz * j;
        b->vx += nx * j;  b->vz += nz * j;
    }

    // dash bonus: a dashing sheep launches the other one (once per dash)
    if (a->dashTimer > 0) {
        b->vx += nx * RAM_BONUS;  b->vz += nz * RAM_BONUS;
        a->vx -= nx * RAM_BONUS * 0.3f;  a->vz -= nz * RAM_BONUS * 0.3f;
        a->dashTimer = 0;
    }
    if (b->dashTimer > 0) {
        a->vx -= nx * RAM_BONUS;  a->vz -= nz * RAM_BONUS;
        b->vx += nx * RAM_BONUS * 0.3f;  b->vz += nz * RAM_BONUS * 0.3f;
        b->dashTimer = 0;
    }
}

static void aiThink(int i, float *thrust, float *turn, int *dash)
{
    Sheep *me = &sheep[i];

    // nearest rival still on the arena
    int best = -1;
    float bestD = 1e9f;
    for (int j = 0; j < NUM_SHEEP; j++) {
        if (j == i || sheep[j].state != 0) continue;
        float dx = sheep[j].x - me->x, dz = sheep[j].z - me->z;
        float d2 = dx * dx + dz * dz;
        if (d2 < bestD) { bestD = d2; best = j; }
    }

    float edge = fmaxf(fabsf(me->x), fabsf(me->z));
    float tx = 0.0f, tz = 0.0f;
    int chasing = 0;

    if (best >= 0 && edge < ARENA_HALF - 2.5f) {
        tx = sheep[best].x + sheep[best].vx * 6.0f;   // lead the target a bit
        tz = sheep[best].z + sheep[best].vz * 6.0f;
        chasing = 1;
    }                                                 // else: head to centre

    float desired = atan2f(tx - me->x, tz - me->z);
    float diff = wrapAngle(desired - me->yaw);

    *turn   = clampf(diff, -me->turnRate, me->turnRate);
    *thrust = chasing ? 1.0f : 0.6f;
    *dash   = 0;

    if (chasing && fabsf(diff) < 0.25f && bestD < 25.0f &&
        me->cooldown == 0 && edge < ARENA_HALF - 3.0f &&
        (rand() % 100) < me->aggression)
        *dash = 1;
}

static void updateGame(u32 held, u32 down)
{
    // player
    float thrust = 0.0f, turn = 0.0f;
    int dash = 0;
    if (sheep[0].state == 0) {
        if (held & KEY_UP)        thrust = 1.0f;
        else if (held & KEY_DOWN) thrust = -0.6f;
        if (held & KEY_LEFT)      turn =  PLAYER_TURN;   // yaw+ = turn left
        if (held & KEY_RIGHT)     turn = -PLAYER_TURN;
        if (down & (KEY_B | KEY_A)) dash = 1;
    }
    stepSheep(&sheep[0], thrust, turn, dash);

    // rivals
    for (int i = 1; i < NUM_SHEEP; i++) {
        float t = 0, tn = 0; int d = 0;
        if (sheep[i].state == 0) aiThink(i, &t, &tn, &d);
        stepSheep(&sheep[i], t, tn, d);
    }

    // collisions
    for (int i = 0; i < NUM_SHEEP; i++)
        for (int j = i + 1; j < NUM_SHEEP; j++)
            collide(&sheep[i], &sheep[j]);

    // win / lose
    if (gameState == 0) {
        if (sheep[0].state != 0) {
            gameState = 2;
            losses++;
        } else {
            int left = 0;
            for (int i = 1; i < NUM_SHEEP; i++) if (sheep[i].state == 0) left++;
            if (left == 0) { gameState = 1; wins++; }
        }
    }
}

static void drawHud(void)
{
    int left = 0;
    for (int i = 1; i < NUM_SHEEP; i++) if (sheep[i].state == 0) left++;

    char bar[16];
    int filled = 8 - (sheep[0].cooldown * 8) / DASH_COOLDOWN;
    for (int i = 0; i < 8; i++) bar[i] = (i < filled) ? '#' : '.';
    bar[8] = '\0';

    iprintf("\x1b[11;1H Rivals left: %d   ", left);
    iprintf("\x1b[12;1H Dash: [%s] %s", bar, sheep[0].cooldown == 0 ? "READY" : "     ");
    iprintf("\x1b[14;1H Wins: %d   Losses: %d   ", wins, losses);

    if (gameState == 1)      iprintf("\x1b[17;1H %-28s", "YOU WIN!  Press START");
    else if (gameState == 2) iprintf("\x1b[17;1H %-28s", "You fell!  Press START");
    else                     iprintf("\x1b[17;1H %-28s", "");
}

// ---------------------------------------------------------------- main

int main(void)
{
    videoSetMode(MODE_0_3D);
    glInit();
    glEnable(GL_ANTIALIAS);
    glClearColor(12, 22, 31, 31);       // sky blue (5-bit channels)
    glClearPolyID(63);
    glClearDepth(0x7FFF);
    glViewport(0, 0, 255, 191);

    consoleDemoInit();                  // text on the bottom screen
    srand((unsigned)time(NULL));
    resetRound();

    while (1) {
        scanKeys();
        u32 held = keysHeld();
        u32 down = keysDown();

        if (down & KEY_START) resetRound();
        updateGame(held, down);

        // chase camera behind the player's sheep
        const Sheep *p = &sheep[0];
        camYaw += wrapAngle(p->yaw - camYaw) * 0.12f;
        float cs = sinf(camYaw), cc = cosf(camYaw);
        float ty = p->y > -3.0f ? p->y : -3.0f;

        glMatrixMode(GL_PROJECTION);
        glLoadIdentity();
        gluPerspective(60, 256.0 / 192.0, 1.0, 60.0);

        glMatrixMode(GL_MODELVIEW);
        glLoadIdentity();
        gluLookAt(p->x - cs * 7.0f, 5.0f, p->z - cc * 7.0f,     // eye
                  p->x + cs * 2.0f, ty + 0.5f, p->z + cc * 2.0f, // look at
                  0.0f, 1.0f, 0.0f);                             // up

        glPolyFmt(POLY_ALPHA(31) | POLY_CULL_NONE | POLY_ID(1));

        drawArena();
        for (int i = 0; i < NUM_SHEEP; i++) drawSheep(&sheep[i]);

        drawHud();

        glFlush(0);
        swiWaitForVBlank();
    }
    return 0;
}
