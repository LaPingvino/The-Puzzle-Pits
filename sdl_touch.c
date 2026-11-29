// The touch screen's controls, drawn with SDL around the game (iOS, or a
// desktop build with -Dtouch=true to try them with the mouse): the web
// page's d-pad (web/shell.html) — up, down, left, right and OK, held as
// the keyboard's keys are (pits_key), with its Hold / Toggle / Push mode
// button — in a column beside the game, and above it a Keyboard button
// (the system's keyboard, for the riddles and the password) and, while the
// password is asked, Cancel (Esc). A finger on the game is the mouse: it
// moves the game's pointer there and holds its button, as SDL's own
// touch-to-mouse would, but only on the game, never under the d-pad.
#include "compat.h"
#include <stdio.h>

extern int pits_text_mode;    // sdl_compat.c: 0 nothing, 1 the password, 2 a riddle's answer
void pits_key(int key, int down);
void pits_type(int c);
int pits_moves(void);         // PITS.C: the Moves counter
void pointer_at(int x, int y, int button); // sdl_compat.c: the game's pointer, in its pixels

// the parts, each a box in the renderer's pixels (touch_layout)
enum { UP, DOWN, LEFT, RIGHT, OK, MODE, KBD, CANCEL, GAME, NPARTS, NONE = -1 };
static SDL_Rect box[NPARTS];

enum { HOLD, TOGGLE, PUSH };
static const char *mode_name[] = {"HOLD", "TOGGLE", "PUSH"};
static int mode;

#define MIN_HOLD_MS 150  // a quicker tap would be missed: the game looks at the keys every few frames
#define PUSH_MAX_MS 1500 // Push lets go by then if nothing moved (a wall, a stuck box)

static int held = NONE;      // the d-pad's key down
static uint32_t held_since;
static int release_key = NONE; // a key let go once MIN_HOLD_MS has passed
static uint32_t release_at;
static int pushed = NONE, push_moves; // Push: the arrow held until the game counts a move
static uint32_t push_since;

// fingers: what each finger went down on (its SDL id), so a finger keeps
// the part it started on: sliding from the d-pad over the game moves nobody
#define MAXFINGERS 10
static struct { SDL_FingerID id; int part; int used; } fingers[MAXFINGERS];

static int text_mode_seen;
static int keyboard_up(void) { return SDL_IsTextInputActive(); }

// ---- the mode, kept between games (Hold or Toggle; Push is for one move)
static void mode_file(char *path, size_t n) {
    char *pref = SDL_GetPrefPath("PlasmaWorks", "PuzzlePits");
    snprintf(path, n, "%spad-mode.txt", pref ? pref : "");
    SDL_free(pref);
}

static void mode_set(int m) {
    mode = m;
    if (m == PUSH) {
        return;
    }
    char path[1024];
    mode_file(path, sizeof path);
    FILE *f = fopen(path, "w");
    if (f) {
        fprintf(f, "%s\n", mode_name[m]);
        fclose(f);
    }
}

void touch_init(void) {
    char path[1024], name[16] = "";
    mode_file(path, sizeof path);
    FILE *f = fopen(path, "r");
    if (f) {
        if (fscanf(f, "%15s", name) == 1 && strcmp(name, "TOGGLE") == 0) {
            mode = TOGGLE;
        }
        fclose(f);
    }
    // the system keyboard pushes nothing up: the game moves above it itself
    SDL_Rect top = {0, 0, 1, 1};
    SDL_SetTextInputRect(&top);
}

// ---- layout: a column on the left for the controls, the game in the rest
// as large as fits (in the top part while the system keyboard is up, which
// takes about the lower half of an iPad on its side)
void touch_layout(int w, int h, SDL_Rect *game) {
    int col = w * 22 / 100;
    if (col > h * 30 / 100) {
        col = h * 30 / 100;
    }
    int gap = col / 40 + 2, cell = (col - 4 * gap) / 3;
    int room_h = keyboard_up() ? h * 47 / 100 : h;
    int gw = w - col, gh = room_h;
    if (gw * 200 > gh * 320) {
        gw = gh * 320 / 200;
    } else {
        gh = gw * 200 / 320;
    }
    box[GAME] = (SDL_Rect){col + (w - col - gw) / 2, keyboard_up() ? 0 : (h - gh) / 2, gw, gh};
    *game = box[GAME];

    // the buttons at the top, out from under the system keyboard
    int bh = cell * 2 / 3, bw = col - 2 * gap;
    box[KBD] = (SDL_Rect){gap, gap, bw, bh};
    box[CANCEL] = (SDL_Rect){gap, 2 * gap + bh, bw, bh};
    // the d-pad and its mode button under them, in the middle of the rest
    int padh = 3 * cell + 2 * gap + gap + bh;
    int y0 = 3 * gap + 2 * bh + (h - (3 * gap + 2 * bh) - padh) / 2;
    int x0 = gap;
    box[UP] = (SDL_Rect){x0 + cell + gap, y0, cell, cell};
    box[LEFT] = (SDL_Rect){x0, y0 + cell + gap, cell, cell};
    box[OK] = (SDL_Rect){x0 + cell + gap, y0 + cell + gap, cell, cell};
    box[RIGHT] = (SDL_Rect){x0 + 2 * (cell + gap), y0 + cell + gap, cell, cell};
    box[DOWN] = (SDL_Rect){x0 + cell + gap, y0 + 2 * (cell + gap), cell, cell};
    box[MODE] = (SDL_Rect){x0, y0 + 3 * (cell + gap), 3 * cell + 2 * gap, bh};
}

static int part_at(int x, int y) {
    SDL_Point p = {x, y};
    for (int i = 0; i < NPARTS; i++) {
        if (i == CANCEL && pits_text_mode != 1) {
            continue;
        }
        if (SDL_PointInRect(&p, &box[i])) {
            return i;
        }
    }
    return NONE;
}

// ---- drawing: grey boxes as the web page's, the held one lit, arrows as
// triangles and the words in a small block font
static const char *glyph(char c) { // 5x7, a row a string, '#' set
    switch (c) {
    case 'A': return " ### #   ##   #######   ##   ##   #";
    case 'B': return "#### #   ##   ##### #   ##   ##### ";
    case 'C': return " ### #   ##    #    #    #   # ### ";
    case 'D': return "#### #   ##   ##   ##   ##   ##### ";
    case 'E': return "######    #    #### #    #    #####";
    case 'G': return " ### #   ##    # ####   ##   # ####";
    case 'H': return "#   ##   ##   #######   ##   ##   #";
    case 'K': return "#   ##  # # #  ##   # #  #  # #   #";
    case 'L': return "#    #    #    #    #    #    #####";
    case 'N': return "#   ###  ## # ##  ###   ##   ##   #";
    case 'O': return " ### #   ##   ##   ##   ##   # ### ";
    case 'P': return "#### #   ##   ##### #    #    #    ";
    case 'R': return "#### #   ##   ##### # #  #  # #   #";
    case 'S': return " #####    #     ###     #    ##### ";
    case 'T': return "#####  #    #    #    #    #    #  ";
    case 'U': return "#   ##   ##   ##   ##   ##   # ### ";
    case 'Y': return "#   ##   # # #   #    #    #    #  ";
    }
    return NULL;
}

static void text(SDL_Renderer *r, const char *s, SDL_Rect b) {
    int n = strlen(s);
    int px = b.w / (n * 6 + 2), py = b.h / 11; // a pixel of the font
    if (px > py) px = py;
    if (px < 1) px = 1;
    int x = b.x + (b.w - (n * 6 - 1) * px) / 2, y = b.y + (b.h - 7 * px) / 2;
    for (; *s; s++, x += 6 * px) {
        const char *g = glyph(*s);
        for (int i = 0; g && i < 35; i++) {
            if (g[i] == '#') {
                SDL_Rect p = {x + i % 5 * px, y + i / 5 * px, px, px};
                SDL_RenderFillRect(r, &p);
            }
        }
    }
}

static void arrow(SDL_Renderer *r, SDL_Rect b, int dir) {
    float cx = b.x + b.w / 2.0f, cy = b.y + b.h / 2.0f, s = b.w * 0.26f;
    SDL_FPoint p[3];
    switch (dir) {
    case UP:    p[0] = (SDL_FPoint){cx, cy - s}; p[1] = (SDL_FPoint){cx - s, cy + s * .7f}; p[2] = (SDL_FPoint){cx + s, cy + s * .7f}; break;
    case DOWN:  p[0] = (SDL_FPoint){cx, cy + s}; p[1] = (SDL_FPoint){cx - s, cy - s * .7f}; p[2] = (SDL_FPoint){cx + s, cy - s * .7f}; break;
    case LEFT:  p[0] = (SDL_FPoint){cx - s, cy}; p[1] = (SDL_FPoint){cx + s * .7f, cy - s}; p[2] = (SDL_FPoint){cx + s * .7f, cy + s}; break;
    default:    p[0] = (SDL_FPoint){cx + s, cy}; p[1] = (SDL_FPoint){cx - s * .7f, cy - s}; p[2] = (SDL_FPoint){cx - s * .7f, cy + s}; break;
    }
    SDL_Vertex v[3];
    for (int i = 0; i < 3; i++) {
        v[i] = (SDL_Vertex){p[i], {0xdd, 0xdd, 0xdd, 0xff}, {0, 0}};
    }
    SDL_RenderGeometry(r, NULL, v, 3, NULL, 0);
}

static void button(SDL_Renderer *r, int part, int lit, const char *label) {
    SDL_Rect b = box[part];
    SDL_SetRenderDrawColor(r, lit ? 120 : 60, lit ? 120 : 60, lit ? 160 : 60, 0xff);
    SDL_RenderFillRect(r, &b);
    SDL_SetRenderDrawColor(r, 0x66, 0x66, 0x66, 0xff);
    SDL_RenderDrawRect(r, &b);
    SDL_SetRenderDrawColor(r, 0xdd, 0xdd, 0xdd, 0xff);
    if (label) {
        text(r, label, b);
    } else {
        arrow(r, b, part);
    }
}

void touch_draw(SDL_Renderer *r) {
    for (int k = UP; k <= RIGHT; k++) {
        button(r, k, held == k || pushed == k, NULL);
    }
    button(r, OK, held == OK, "OK");
    button(r, MODE, mode != HOLD, mode_name[mode]);
    button(r, KBD, keyboard_up(), "KEYBOARD");
    if (pits_text_mode == 1) {
        button(r, CANCEL, 0, "CANCEL");
    }
}

// ---- the d-pad's keys, as web/shell.html presses them
static void release(void) {
    if (held == NONE) {
        return;
    }
    uint32_t age = SDL_GetTicks() - held_since;
    if (release_key != NONE) { // one still waiting: let it go now
        pits_key(release_key, 0);
    }
    release_key = held;
    release_at = SDL_GetTicks() + (age < MIN_HOLD_MS ? MIN_HOLD_MS - age : 0);
    held = NONE;
}

static void press(int k) {
    if (k == held) {
        return;
    }
    release();
    if (k < UP || k > OK) {
        return;
    }
    if (k == release_key) { // the same key again before it was let go
        release_key = NONE;
    } else {
        pits_key(k, 1);
    }
    held = k;
    held_since = SDL_GetTicks();
}

static void down_on(int part) {
    switch (part) {
    case MODE:
        release();
        pushed = NONE;
        mode_set((mode + 1) % 3);
        return;
    case KBD:
        if (keyboard_up()) SDL_StopTextInput(); else SDL_StartTextInput();
        return;
    case CANCEL:
        pits_type(27); // Esc: out of the password, as Enter on an empty line
        return;
    }
    int arrow = part >= UP && part <= RIGHT;
    if (mode == PUSH && arrow) { // held for one move, then back to Hold
        press(part);
        pushed = part;
        push_moves = pits_moves();
        push_since = SDL_GetTicks();
        mode_set(HOLD);
        return;
    }
    if (mode == TOGGLE && arrow) { // down until tapped again, or another arrow is
        if (part == held) release(); else press(part);
        return;
    }
    press(part);
}

static void up_from(int part) {
    // Toggle and Push let go by themselves
    if (held != NONE && held == part && held != pushed && (mode == HOLD || held == OK)) {
        release();
    }
}

// touch_tick: what waits for time or for the game, from the game's event loop
void touch_tick(void) {
    uint32_t now = SDL_GetTicks();
    if (release_key != NONE && now >= release_at) {
        pits_key(release_key, 0);
        release_key = NONE;
    }
    if (pushed != NONE && (pits_moves() != push_moves || now - push_since >= PUSH_MAX_MS)) {
        if (held == pushed) {
            release();
        }
        pushed = NONE;
    }
    // the system keyboard comes up by itself when the game reads typed
    // text, and goes away when it stops
    if (pits_text_mode != text_mode_seen) {
        if (pits_text_mode && !keyboard_up()) SDL_StartTextInput();
        if (!pits_text_mode && keyboard_up()) SDL_StopTextInput();
        text_mode_seen = pits_text_mode;
    }
}

// ---- fingers (and, in a desktop build, the mouse as one finger)
static void game_pointer(int x, int y, int button) {
    SDL_Rect g = box[GAME];
    int gx = (x - g.x) * 320 / (g.w ? g.w : 1), gy = (y - g.y) * 200 / (g.h ? g.h : 1);
    gx = gx < 0 ? 0 : gx > 319 ? 319 : gx;
    gy = gy < 0 ? 0 : gy > 199 ? 199 : gy;
    pointer_at(gx, gy, button);
}

static int finger_slot(SDL_FingerID id, int make) {
    for (int i = 0; i < MAXFINGERS; i++) {
        if (fingers[i].used && fingers[i].id == id) return i;
    }
    for (int i = 0; make && i < MAXFINGERS; i++) {
        if (!fingers[i].used) {
            fingers[i].used = 1;
            fingers[i].id = id;
            return i;
        }
    }
    return -1;
}

// finger: a finger (or the mouse) at x, y in the renderer's pixels went
// down (1), moved (0) or lifted (-1)
static void finger(SDL_FingerID id, int x, int y, int what) {
    int s = finger_slot(id, what == 1);
    if (s < 0) {
        return;
    }
    if (what == 1) {
        int part = part_at(x, y);
        fingers[s].part = part;
        if (part == GAME) {
            if (pits_text_mode && !keyboard_up()) SDL_StartTextInput(); // a tap on the game: the keyboard back
            game_pointer(x, y, 1);
        } else if (part != NONE) {
            down_on(part);
        }
        return;
    }
    int part = fingers[s].part;
    if (part == GAME) {
        game_pointer(x, y, what < 0 ? 0 : 1);
    } else if (what == 0 && held != NONE && held == part && mode == HOLD) { // sliding switches arrows
        int to = part_at(x, y);
        if (to >= UP && to <= OK && to != held) {
            press(to);
            fingers[s].part = to;
        }
    } else if (what < 0) {
        up_from(part);
    }
    if (what < 0) {
        fingers[s].used = 0;
    }
}

// touch_event takes the touch screen's events, and the mouse's in a desktop
// build; 1 if it took it
int touch_event(const SDL_Event *e) {
    int w = 0, h = 0;
    SDL_GetRendererOutputSize(sdl_renderer, &w, &h);
    switch (e->type) {
    case SDL_FINGERDOWN:
    case SDL_FINGERMOTION:
    case SDL_FINGERUP:
        finger(e->tfinger.fingerId, (int)(e->tfinger.x * w), (int)(e->tfinger.y * h),
               e->type == SDL_FINGERDOWN ? 1 : e->type == SDL_FINGERUP ? -1 : 0);
        return 1;
    case SDL_MOUSEBUTTONDOWN:
    case SDL_MOUSEBUTTONUP:
    case SDL_MOUSEMOTION: {
        if (e->type == SDL_MOUSEMOTION ? e->motion.which == SDL_TOUCH_MOUSEID : e->button.which == SDL_TOUCH_MOUSEID) {
            return 1; // a finger's, already taken as a finger
        }
        // the window's points to the renderer's pixels
        int ww = 1, wh = 1;
        SDL_GetWindowSize(sdl_window, &ww, &wh);
        int x = (e->type == SDL_MOUSEMOTION ? e->motion.x : e->button.x) * w / ww;
        int y = (e->type == SDL_MOUSEMOTION ? e->motion.y : e->button.y) * h / wh;
        if (e->type == SDL_MOUSEMOTION && !(e->motion.state & SDL_BUTTON_LMASK)) {
            if (part_at(x, y) == GAME) game_pointer(x, y, -1); // the pointer over the game, no button
            return 1;
        }
        if (e->type != SDL_MOUSEMOTION && e->button.button != SDL_BUTTON_LEFT) {
            return 0;
        }
        finger(-1, x, y, e->type == SDL_MOUSEBUTTONDOWN ? 1 : e->type == SDL_MOUSEBUTTONUP ? -1 : 0);
        return 1;
    }
    }
    return 0;
}
