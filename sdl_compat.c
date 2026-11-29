#include "compat.h"
#include <stdio.h>
#include <dirent.h>
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif
#ifdef _WIN32
#include <direct.h>
#define chdir _chdir
#else
#include <unistd.h>
#endif

// PITS_TOUCH: the game in a touch screen's own controls (sdl_touch.c): on
// iOS, or in a desktop build made with -Dtouch=true to try them
#if defined(__IPHONEOS__) && !defined(PITS_TOUCH)
#define PITS_TOUCH 1
#endif
#ifdef PITS_TOUCH
void touch_init(void);
void touch_layout(int w, int h, SDL_Rect *game);
void touch_draw(SDL_Renderer *r);
int touch_event(const SDL_Event *e);
void touch_tick(void);
#endif

// Global SDL variables
SDL_Window *sdl_window = NULL;
SDL_Renderer *sdl_renderer = NULL;
SDL_Texture *sdl_texture = NULL;
SDL_Event sdl_event;

// VGA memory buffer (320x200)
uint8_t *vga_memory_buffer = NULL;

// VGA palette (256 colors, RGB)
static uint8_t vga_palette[256][3];

// Mouse state
static int mouse_x = 160, mouse_y = 100;
static int mouse_moved; // the system's pointer moved: the game's follows
static uint8_t mouse_buttons = 0;

// Keyboard state
static uint8_t key_buffer[256];
static int key_buffer_head = 0;
static int key_buffer_tail = 0;

// Direct keypress handling for inkey
static int pending_inkey = 0;

// typed: characters from the page's phone keyboard (web/shell.html), each
// handed to the game as the key it would get for that character
static unsigned char typed[64];
static int typed_head, typed_tail;

// What the game is reading as typed text: 0 nothing, 1 the level password
// (Esc cancels), 2 a riddle's answer. The web page asks, to bring up the
// phone keyboard on a tap and to offer Cancel.
int pits_text_mode = 0;

#ifdef __EMSCRIPTEN__
EMSCRIPTEN_KEEPALIVE
#endif
int pits_text_entry(void) { return pits_text_mode; }

#ifdef __EMSCRIPTEN__
EMSCRIPTEN_KEEPALIVE
#endif
void pits_type(int c) {
    int next = (typed_tail + 1) % 64;
    if (next != typed_head && c > 0 && c < 256) {
        typed[typed_tail] = (unsigned char)c;
        typed_tail = next;
    }
}

// External keytable array from game code
extern char keytable[256];

// Debug keytable to intercept and log access
static char debug_keytable[256];
static int keytable_access_logged[256] = {0};

// Sync debug keytable to real keytable
static void sync_keytable(void) {
    for (int i = 0; i < 256; i++) {
        keytable[i] = debug_keytable[i];
    }
}

// External mouse and keyboard state from game code
extern int16_t button1, button2; // WORD: 16 bits, as the DOS compiler's int
extern int16_t mx, my;
extern char inkey;

// pointer_at puts the mouse at x, y (the game's pixels), as a finger on the
// game does (sdl_touch.c), its left button down (1), up (0) or as it was (-1)
void pointer_at(int x, int y, int button) {
    mouse_x = x;
    mouse_y = y;
    mouse_moved = 1;
    if (button >= 0) {
        mouse_buttons = button ? mouse_buttons | 1 : mouse_buttons & ~1;
        button1 = button ? 1 : 0;
    }
}

// in the background (iOS) nothing may be drawn: the system ends an app
// that draws there
static int backgrounded;
static int app_events(void *userdata, SDL_Event *e) {
    (void)userdata;
    if (e->type == SDL_APP_WILLENTERBACKGROUND) {
        backgrounded = 1;
    } else if (e->type == SDL_APP_DIDENTERFOREGROUND) {
        backgrounded = 0;
    }
    return 1;
}

// farmalloc and farfree are macros for malloc and free (sdl_compat.h):
// functions here would define malloc and free themselves, calling
// themselves for ever

// Initialize SDL subsystems
// findData goes where the game's files are: the game reads them from the
// current folder: the program's own in a download (they come with it),
// wherever it is started from
static void findData(void) {
    char *base = SDL_GetBasePath();
    if (!base) {
        return;
    }
    // a download, beside it, zig-out/bin in the source, an installed one
    const char *places[] = {"", "PITS95/", "../../PITS95/", "../share/puzzle-pits/"};
    for (int i = 0; i < 4; i++) {
        char dir[1024], file[1100];
        snprintf(dir, sizeof dir, "%s%s", base, places[i]);
        snprintf(file, sizeof file, "%sTITLE.DAT", dir);
        SDL_RWops *f = SDL_RWFromFile(file, "rb");
        if (f) {
            SDL_RWclose(f);
            if (chdir(dir) == 0) {
                break;
            }
        }
    }
    SDL_free(base);
}

int init_sdl_compat(void) {
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_TIMER) < 0) {
        fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return -1;
    }
    SDL_AddEventWatch(app_events, NULL);
    {
        FILE *here = fopen("TITLE.DAT", "rb"); // started in the game's folder
        if (here) {
            fclose(here);
        } else {
            findData();
        }
    }

    // the 320x200 screen three times as big, in a window that can be
    // resized (or made full screen with F11 or Alt+Enter)
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0"); // sharp pixels
#ifdef PITS_TOUCH
    // fingers are taken as fingers (sdl_touch.c): one on the d-pad must not
    // also be a click on the game; on its side, the d-pad beside the game
    SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");
    SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
#endif
    sdl_window = SDL_CreateWindow(
        "The Puzzle Pits",
        SDL_WINDOWPOS_CENTERED,
        SDL_WINDOWPOS_CENTERED,
#ifdef __EMSCRIPTEN__
        320, 200, // the page scales the canvas, by whole numbers (shell.html)
#elif defined(PITS_TOUCH)
        1024, 768, // an iPad on its side (on iOS the whole screen, whatever is asked)
#else
        960, 600,
#endif
#ifdef __IPHONEOS__
        SDL_WINDOW_SHOWN | SDL_WINDOW_FULLSCREEN | SDL_WINDOW_BORDERLESS // no status bar
#else
        SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE
#endif
    );
    
    if (!sdl_window) {
        fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
        return -1;
    }

    sdl_renderer = SDL_CreateRenderer(sdl_window, -1, SDL_RENDERER_ACCELERATED);
    if (!sdl_renderer) {
        fprintf(stderr, "SDL_CreateRenderer failed: %s\n", SDL_GetError());
        return -1;
    }
    // drawn at 320x200 whatever the window's size, and the mouse's
    // position told in those pixels
#ifdef PITS_TOUCH
    // the game beside the controls: placed and scaled in present (touch_layout)
    touch_init();
    SDL_StopTextInput(); // the system keyboard when asked for (on a desktop SDL starts it)
#else
    SDL_RenderSetLogicalSize(sdl_renderer, 320, 200);
#endif
#if !defined(__EMSCRIPTEN__) && !defined(PITS_TOUCH)
    SDL_RenderSetIntegerScale(sdl_renderer, SDL_TRUE); // even pixels: whole multiples, a border round them
#endif
    // (the web page sizes the canvas itself — whole multiples where they fit, as large as fits on a phone —
    // so SDL must not round it down again: under twice the size that drew the game at 1x in a black border)

    // Create texture for VGA buffer
    sdl_texture = SDL_CreateTexture(
        sdl_renderer,
        SDL_PIXELFORMAT_RGB888,
        SDL_TEXTUREACCESS_STREAMING,
        320, 200
    );
    
    if (!sdl_texture) {
        fprintf(stderr, "SDL_CreateTexture failed: %s\n", SDL_GetError());
        return -1;
    }

    // Allocate VGA memory buffer
    vga_memory_buffer = (uint8_t*)malloc(320 * 200);
    if (!vga_memory_buffer) {
        fprintf(stderr, "Failed to allocate VGA buffer\n");
        return -1;
    }
    
    // Clear buffer
    memset(vga_memory_buffer, 0, 320 * 200);
    
    // Initialize default VGA palette
    for (int i = 0; i < 256; i++) {
        vga_palette[i][0] = (i & 0xE0) | ((i & 0xE0) >> 3) | ((i & 0xC0) >> 6);
        vga_palette[i][1] = ((i & 0x1C) << 3) | ((i & 0x1C)) | ((i & 0x18) >> 3);
        vga_palette[i][2] = ((i & 0x03) << 6) | ((i & 0x03) << 4) | ((i & 0x03) << 2) | (i & 0x03);
    }

    return 0;
}

void cleanup_sdl_compat(void) {
    if (vga_memory_buffer) {
        free(vga_memory_buffer);
        vga_memory_buffer = NULL;
    }
    
    if (sdl_texture) {
        SDL_DestroyTexture(sdl_texture);
        sdl_texture = NULL;
    }
    
    if (sdl_renderer) {
        SDL_DestroyRenderer(sdl_renderer);
        sdl_renderer = NULL;
    }
    
    if (sdl_window) {
        SDL_DestroyWindow(sdl_window);
        sdl_window = NULL;
    }
    
    SDL_Quit();
}

// Video mode functions
void setmode(int mode) {
    // Mode 0x13 is VGA 320x200 256 colors
    if (mode == 0x13) {
        // Already initialized in init_sdl_compat
        memset(vga_memory_buffer, 0, 320 * 200);
    } else if (mode == 0x03) {
        // Text mode - just clear for now
        memset(vga_memory_buffer, 0, 320 * 200);
    }
}

void cls(char *screen) {
    memset(screen, 0, 320 * 200);
}

// draw puts video memory (physical) in the window, in the current palette,
// as the VGA card did all the time; present shows it
static void draw(void) {
    uint8_t *pixels;
    int pitch;
    SDL_LockTexture(sdl_texture, NULL, (void**)&pixels, &pitch);
    for (int y = 0; y < 200; y++) {
        for (int x = 0; x < 320; x++) {
            uint8_t *c = vga_palette[vga_memory_buffer[y * 320 + x]];
            uint8_t *p = pixels + y * pitch + x * 4;
            p[0] = c[2]; p[1] = c[1]; p[2] = c[0]; p[3] = 0xFF; // BGRA
        }
    }
    SDL_UnlockTexture(sdl_texture);
    SDL_SetRenderDrawColor(sdl_renderer, 0, 0, 0, 0xff);
    SDL_RenderClear(sdl_renderer);
#ifdef PITS_TOUCH
    int w, h;
    SDL_Rect game;
    SDL_GetRendererOutputSize(sdl_renderer, &w, &h);
    touch_layout(w, h, &game);
    SDL_RenderCopy(sdl_renderer, sdl_texture, NULL, &game);
    touch_draw(sdl_renderer);
#else
    SDL_RenderCopy(sdl_renderer, sdl_texture, NULL, NULL);
#endif
}

static void present(void) {
    if (backgrounded) {
        return;
    }
    draw();
    SDL_RenderPresent(sdl_renderer);
}

// shoot writes the screen to PITS_SHOT, if set, as a PPM: once, as the
// game ends (each frame took time enough to miss keys)
static void shoot(void) {
    const char *shot = getenv("PITS_SHOT");
    if (shot && vga_memory_buffer) {
        FILE *f = fopen(shot, "wb");
        if (f) {
            fprintf(f, "P6 320 200 255\n");
            for (int i = 0; i < 320 * 200; i++) {
                fwrite(vga_palette[vga_memory_buffer[i]], 1, 3, f);
            }
            fclose(f);
        }
    }
    // PITS_WINDOW_SHOT: the whole window, the touch controls with the game
    const char *wshot = getenv("PITS_WINDOW_SHOT");
    if (wshot && sdl_renderer && sdl_texture) {
        int w, h;
        SDL_GetRendererOutputSize(sdl_renderer, &w, &h);
        uint8_t *px = malloc((size_t)w * h * 3);
        draw();
        FILE *f = fopen(wshot, "wb");
        if (px && f && SDL_RenderReadPixels(sdl_renderer, NULL, SDL_PIXELFORMAT_RGB24, px, w * 3) == 0) {
            fprintf(f, "P6 %d %d 255\n", w, h);
            fwrite(px, 3, (size_t)w * h, f);
        }
        if (f) fclose(f);
        free(px);
    }
}

// refresh shows video memory if a frame's time (1/60 s) has passed: the
// game draws into it and changes the palette without saying when it is
// done, and calls this through its timer and input checks while waiting
static void refresh(void) {
    static uint32_t last;
    uint32_t now = SDL_GetTicks();
    if (sdl_texture && now - last >= 16) {
        last = now;
        present();
#ifdef __EMSCRIPTEN__
        // in a browser, the page draws and hears the keys only when the
        // game lets go: once a frame (Asyncify keeps the game's loops)
        emscripten_sleep(0);
#endif
    }
}

// screenswap copies a page drawn off screen into video memory, and shows it
void screenswap(char *screen) {
    if ((uint8_t *)screen != vga_memory_buffer) {
        memcpy(vga_memory_buffer, screen, 320 * 200);
    }
    present();
}

void setpalette(char *colorlist) {
    // Assume colorlist is 768 bytes (256 colors * 3 bytes RGB)
    for (int i = 0; i < 256; i++) {
        // VGA palette values are 6-bit, scale to 8-bit
        vga_palette[i][0] = (colorlist[i * 3 + 0] & 0x3F) << 2;
        vga_palette[i][1] = (colorlist[i * 3 + 1] & 0x3F) << 2;
        vga_palette[i][2] = (colorlist[i * 3 + 2] & 0x3F) << 2;
    }
}

void clearscreen(char *vscreen) {
    memset(vscreen, 0, 320 * 200);
}

// Mouse functions
uint16_t initmouse(void) {
    SDL_ShowCursor(SDL_DISABLE);
    mouse_x = 160;
    mouse_y = 100;
    // Don't override mx, my - let the game set them in gfxInit()
    return 1;  // Mouse available
}

// Convert SDL keycode directly to game inkey value
static int sdl_to_inkey(SDL_Keycode key) {
    const Uint8* state = SDL_GetKeyboardState(NULL);
    int shift = state[SDL_SCANCODE_LSHIFT] || state[SDL_SCANCODE_RSHIFT];
    
    switch (key) {
        case SDLK_BACKSPACE: return 8;
        case SDLK_RETURN: return 13;
        case SDLK_ESCAPE: return 27;
        case SDLK_DELETE: return 127;
        case SDLK_UP: return 28;
        case SDLK_DOWN: return 29;
        case SDLK_RIGHT: return 30;
        case SDLK_LEFT: return 31;
        case SDLK_SPACE: return ' ';
        
        // Function keys
        case SDLK_F1: return 129;
        case SDLK_F2: return 130;
        case SDLK_F3: return 131;
        case SDLK_F4: return 132;
        case SDLK_F5: return 133;
        case SDLK_F6: return 134;
        case SDLK_F7: return 135;
        case SDLK_F8: return 136;
        case SDLK_F9: return 137;
        case SDLK_F10: return 138;
        
        // Letters
        case SDLK_a: case SDLK_b: case SDLK_c: case SDLK_d: case SDLK_e:
        case SDLK_f: case SDLK_g: case SDLK_h: case SDLK_i: case SDLK_j:
        case SDLK_k: case SDLK_l: case SDLK_m: case SDLK_n: case SDLK_o:
        case SDLK_p: case SDLK_q: case SDLK_r: case SDLK_s: case SDLK_t:
        case SDLK_u: case SDLK_v: case SDLK_w: case SDLK_x: case SDLK_y:
        case SDLK_z:
            return shift ? (key - 32) : key;
            
        // Numbers and symbols
        case SDLK_0: return shift ? ')' : '0';
        case SDLK_1: return shift ? '!' : '1';
        case SDLK_2: return shift ? '@' : '2';
        case SDLK_3: return shift ? '#' : '3';
        case SDLK_4: return shift ? '$' : '4';
        case SDLK_5: return shift ? '%' : '5';
        case SDLK_6: return shift ? '^' : '6';
        case SDLK_7: return shift ? '&' : '7';
        case SDLK_8: return shift ? '*' : '8';
        case SDLK_9: return shift ? '(' : '9';
        
        default: return 0;
    }
}

// Process SDL events (called from CheckMouse and kbhit)
// key_event is a key pressed or let go: the keyboard table the game reads
// for moving (its DOS scan codes), and on a first press, the key for inkey
static void key_event(SDL_Keycode sym, int down, int repeat) {
    int scan = 0;
    switch (sym) {
        case SDLK_UP: scan = 72; break;
        case SDLK_DOWN: scan = 80; break;
        case SDLK_LEFT: scan = 75; break;
        case SDLK_RIGHT: scan = 77; break;
        case SDLK_RETURN: scan = 28; break;
        case SDLK_SPACE: scan = 58; break; // the game's SPKEY
        case SDLK_F1: scan = 59; break;
        case SDLK_F4: scan = 62; break;
        case SDLK_ESCAPE: scan = 1; break;
        case SDLK_LSHIFT: scan = 42; break;
        case SDLK_RSHIFT: scan = 54; break;
    }
    if (scan) {
        debug_keytable[scan] = down ? scan : 0;
    }
    if (down && !repeat && pending_inkey == 0) {
        pending_inkey = sdl_to_inkey(sym);
    }
    sync_keytable();
}

// pits_key is the web page's on-screen d-pad: key 0 up, 1 down, 2 left,
// 3 right, 4 Enter, pressed (down 1) or let go (0) as the keyboard's own
// keys are, so the game sees exactly what an arrow key held down gives it.
#ifdef __EMSCRIPTEN__
EMSCRIPTEN_KEEPALIVE
#endif
void pits_key(int key, int down) {
    static const SDL_Keycode syms[5] = { SDLK_UP, SDLK_DOWN, SDLK_LEFT, SDLK_RIGHT, SDLK_RETURN };
    if (key >= 0 && key < 5) key_event(syms[key], down != 0, 0);
}

// scripted presses PITS_KEYS="ms:Key,ms:Key" for testing without a
// keyboard: each key (an SDL key name) is pressed at its time and held
// for 250 ms, as a finger would (the game looks at the keys held a few
// times a second, and waits for them to be let go); "@x;y" moves the mouse
// to x, y (the game's pixels) and "Click" holds its left button; "'text"
// types text as the page's phone keyboard does (pits_type; \b in it is
// Backspace); "%x;y" puts a finger on the window at x, y (its pixels: the
// touch controls, sdl_touch.c) and lifts it after the same 250 ms.
static void scripted_keys(void) {
    static const char *next;
    static int started;
    static SDL_Keycode held;
    static uint32_t release;
    static float fx, fy; // a finger's place, 0..1 of the window
    if (held && SDL_GetTicks() >= release) {
        if (held == SDLK_UNKNOWN - 1) { // a click
            mouse_buttons &= ~1;
            button1 = 0;
        } else if (held == SDLK_UNKNOWN - 2) { // a finger
            SDL_Event e = {0};
            e.type = SDL_FINGERUP;
            e.tfinger.fingerId = 99;
            e.tfinger.x = fx;
            e.tfinger.y = fy;
            SDL_PushEvent(&e);
        } else {
            key_event(held, 0, 0);
        }
        held = 0;
    }
    if (held) {
        return;
    }
    if (!started) {
        started = 1;
        next = getenv("PITS_KEYS");
    }
    while (next && *next) {
        char name[32];
        unsigned at;
        int len = 0;
        if (sscanf(next, "%u:%31[^,]%n", &at, name, &len) < 2) {
            next = NULL;
            return;
        }
        if (SDL_GetTicks() < at) {
            return;
        }
        next += len + (next[len] == ',');
        if (name[0] == '@') { // @x;y: the mouse to x, y
            sscanf(name + 1, "%d;%d", &mouse_x, &mouse_y);
            mouse_moved = 1;
            continue;
        }
        if (name[0] == '%') { // %x;y: a finger on the window
            int x = 0, y = 0, w = 1, h = 1;
            sscanf(name + 1, "%d;%d", &x, &y);
            SDL_GetRendererOutputSize(sdl_renderer, &w, &h);
            fx = (float)x / w;
            fy = (float)y / h;
            SDL_Event e = {0};
            e.type = SDL_FINGERDOWN;
            e.tfinger.fingerId = 99;
            e.tfinger.x = fx;
            e.tfinger.y = fy;
            SDL_PushEvent(&e);
            held = SDLK_UNKNOWN - 2;
            release = SDL_GetTicks() + 250;
            return;
        }
        if (name[0] == '\'') { // 'text: typed through pits_type
            for (const char *c = name + 1; *c; c++) {
                if (c[0] == '\\' && c[1] == 'b') {
                    pits_type(8);
                    c++;
                } else {
                    pits_type((unsigned char)*c);
                }
            }
            continue;
        }
        if (strcmp(name, "Click") == 0) { // the left button, held as a key
            mouse_buttons |= 1;
            button1 = 1;
            held = SDLK_UNKNOWN - 1;
        } else {
            held = SDL_GetKeyFromName(name);
            key_event(held, 1, 0);
        }
        release = SDL_GetTicks() + 250;
        return;
    }
}

static void process_sdl_events(void) {
    refresh();
    scripted_keys();
#ifdef PITS_TOUCH
    touch_tick();
#endif
    static long quit_after = -1; // PITS_QUIT_AFTER=ms: write PITS_SHOT and quit then
    if (quit_after < 0) {
        const char *q = getenv("PITS_QUIT_AFTER");
        quit_after = q ? atol(q) : 0;
    }
    if (quit_after > 0 && SDL_GetTicks() >= (Uint32)quit_after) {
        shoot();
        cleanup_sdl_compat();
        exit(0);
    }
    while (SDL_PollEvent(&sdl_event)) {
        SDL_Keycode sym = sdl_event.key.keysym.sym;
#ifndef __EMSCRIPTEN__ // in a browser, its own F11 and the page's button (shell.html)
        if (sdl_event.type == SDL_KEYDOWN && !sdl_event.key.repeat &&
            (sym == SDLK_F11 || sym == SDLK_RETURN && (sdl_event.key.keysym.mod & KMOD_ALT))) {
            // full screen, or a window again
            int full = SDL_GetWindowFlags(sdl_window) & SDL_WINDOW_FULLSCREEN_DESKTOP;
            SDL_SetWindowFullscreen(sdl_window, full ? 0 : SDL_WINDOW_FULLSCREEN_DESKTOP);
            continue;
        }
#endif
#ifdef PITS_TOUCH
        if (touch_event(&sdl_event)) {
            continue;
        }
        // the system keyboard (Keyboard, or the game reading text): its
        // characters as the web page's phone keyboard sends them
        // (pits_type); it also sends each as a key, left out here so none
        // comes twice (Return, Backspace and the arrows stay keys)
        if (SDL_IsTextInputActive()) {
            if (sdl_event.type == SDL_TEXTINPUT) {
                for (const char *c = sdl_event.text.text; *c; c++) {
                    if (*c >= 32 && *c <= 126) {
                        pits_type(*c);
                    }
                }
                continue;
            }
            if ((sdl_event.type == SDL_KEYDOWN || sdl_event.type == SDL_KEYUP) &&
                ((sym >= 32 && sym <= 126) || sym == SDLK_LSHIFT || sym == SDLK_RSHIFT)) {
                continue;
            }
        }
#endif
        if (sdl_event.type == SDL_KEYDOWN || sdl_event.type == SDL_KEYUP) {
            key_event(sdl_event.key.keysym.sym, sdl_event.type == SDL_KEYDOWN, sdl_event.key.repeat);
        } else if (sdl_event.type == SDL_MOUSEBUTTONDOWN) {
            if (sdl_event.button.button == SDL_BUTTON_LEFT) {
                mouse_buttons |= 1;
                button1 = 1;
            }
            if (sdl_event.button.button == SDL_BUTTON_RIGHT) {
                mouse_buttons |= 2;
                button2 = 1;
            }
        } else if (sdl_event.type == SDL_MOUSEBUTTONUP) {
            if (sdl_event.button.button == SDL_BUTTON_LEFT) {
                mouse_buttons &= ~1;
                button1 = 0;
            }
            if (sdl_event.button.button == SDL_BUTTON_RIGHT) {
                mouse_buttons &= ~2;
                button2 = 0;
            }
        } else if (sdl_event.type == SDL_MOUSEMOTION) {
            mouse_x = sdl_event.motion.x; // in the game's pixels (logical size)
            mouse_y = sdl_event.motion.y;
            mouse_moved = 1;
        } else if (sdl_event.type == SDL_QUIT) {
            // Handle quit event - this is critical for window closing!
            shoot();
            cleanup_sdl_compat();
            exit(0);
        }
    }
}

uint16_t readmbutton(void) {
    // Process SDL events first to handle window closing and input
    process_sdl_events();
    
    // Check for access to unmapped keys
    for (int i = 0; i < 256; i++) {
        if (keytable[i] != 0 && debug_keytable[i] == 0 && !keytable_access_logged[i]) {
            keytable_access_logged[i] = 1;
        }
    }
    
    // Return current mouse button state
    return mouse_buttons;
}

// warpmouse puts the system's pointer where the game put its own (x, y in
// its pixels), so the game's does not follow it back; only while the
// window has the focus, not to take the pointer from another one
void warpmouse(int x, int y) {
    mouse_x = x;
    mouse_y = y;
#ifdef PITS_TOUCH
    return; // no system pointer to move along (a finger; the mouse in a desktop try)
#endif
    if (sdl_window && (SDL_GetWindowFlags(sdl_window) & SDL_WINDOW_INPUT_FOCUS)) {
        int wx, wy;
        SDL_RenderLogicalToWindow(sdl_renderer, (float)x, (float)y, &wx, &wy);
        SDL_WarpMouseInWindow(sdl_window, wx, wy);
    }
}

// relpos is how far the mouse moved since it was last asked: here, from
// where the game's pointer is (mx, my) to the system's, so it follows it
void relpos(int16_t *x, int16_t *y) {
    process_sdl_events();
    *x = *y = 0;
    if (mouse_moved) { // not before: the game took that for a move
        *x = mouse_x - mx;
        *y = mouse_y - my;
    }
}

// Keyboard functions
void setkb(void) {
    // Clear keyboard buffer
    key_buffer_head = 0;
    key_buffer_tail = 0;
    memset(key_buffer, 0, sizeof(key_buffer));
}

void resetkb(void) {
    // Nothing special needed for SDL
}

int kbhit(void) {
    // Process SDL events
    process_sdl_events();
    
    return key_buffer_head != key_buffer_tail;
}

int getch(void) {
    // Wait for key if buffer is empty
    while (key_buffer_head == key_buffer_tail) {
        kbhit();
        SDL_Delay(10);
    }
    
    uint8_t key = key_buffer[key_buffer_head];
    key_buffer_head = (key_buffer_head + 1) % 256;
    return key;
}

// Get next keypress for inkey processing
int get_next_keypress(void) {
    // Process SDL events first
    process_sdl_events();
    
    if (pending_inkey > 0) {
        int key = pending_inkey;
        pending_inkey = 0;
        return key;
    }
    if (typed_head != typed_tail) {
        int key = typed[typed_head];
        typed_head = (typed_head + 1) % 64;
        return key;
    }
    
    return 0;
}



// Timer functions
uint32_t get_ticks(void) {
    process_sdl_events(); // the game polls the timer while it waits
    // Return ticks at 18.2 Hz like DOS timer
    return (SDL_GetTicks() * 182) / 10000;
}

void delay(uint32_t ms) {
    SDL_Delay(ms);
}
// Sound: the DiamondWare mixer of DIG.C, with SDL's audio in place of the
// Sound Blaster and its interrupt: up to dig_NUMSOUNDS sounds at once,
// signed 8-bit samples added onto the middle and clipped, at 11000 Hz.
#define dig_NUMSOUNDS 16
static SDL_AudioDeviceID audio;
static INT8 *sndptr[dig_NUMSOUNDS];
static uint32_t sndlen[dig_NUMSOUNDS];
static int numsnds;

static void mix(void *userdata, Uint8 *out, int len) {
    (void)userdata;
    for (int i = 0; i < len; i++) {
        int sample = 0x80;
        for (int s = 0; s < numsnds;) {
            sample += *sndptr[s]++;
            if (--sndlen[s] == 0) { // done: the later ones move up
                numsnds--;
                memmove(&sndptr[s], &sndptr[s + 1], (numsnds - s) * sizeof sndptr[0]);
                memmove(&sndlen[s], &sndlen[s + 1], (numsnds - s) * sizeof sndlen[0]);
                continue;
            }
            s++;
        }
        out[i] = sample < 0 ? 0 : sample > 0xff ? 0xff : sample;
    }
}

INT8 dig_Init(env_BLASTER *blaster) {
    (void)blaster;
    SDL_AudioSpec want = {0}, have;
    want.freq = 11000;
    want.format = AUDIO_U8;
    want.channels = 1;
    want.samples = 256;
    want.callback = mix;
    audio = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    if (!audio) {
        return 0; // no sound, the game plays on
    }
    SDL_PauseAudioDevice(audio, 0);
    return 1;
}

void dig_Play(SOUND *sound) {
    if (!audio || sound->length == 0) {
        return;
    }
    SDL_LockAudioDevice(audio);
    if (numsnds == dig_NUMSOUNDS) { // full: the oldest goes
        numsnds--;
        memmove(&sndptr[0], &sndptr[1], numsnds * sizeof sndptr[0]);
        memmove(&sndlen[0], &sndlen[1], numsnds * sizeof sndlen[0]);
    }
    sndptr[numsnds] = sound->samples;
    sndlen[numsnds] = sound->length;
    numsnds++;
    SDL_UnlockAudioDevice(audio);
}

void dig_Kill(void) {
    if (audio) {
        SDL_CloseAudioDevice(audio);
        audio = 0;
    }
}

// Progress: the furthest level reached, kept between games (Resume and
// Choose Level on the title screen): in a file in the user's data folder
// (PITS_PROGRESS=file instead, for testing), or the page's storage in a
// browser

// level_number is the number a level's name ends with (Level05: 5).
static int level_number(const char *name) {
    int n = 0, i = strlen(name);
    while (i > 0 && name[i - 1] >= '0' && name[i - 1] <= '9') {
        i--;
    }
    for (; name[i]; i++) {
        n = n * 10 + name[i] - '0';
    }
    return n;
}

static char pack_id[64]; // the pack played, "" for Abe's (pack_use)

// progress_file: progress.txt for Abe's pack, progress-ID.txt for others
static void progress_file(char *path, size_t n) {
    const char *test = getenv("PITS_PROGRESS");
    char *pref = test ? NULL : SDL_GetPrefPath("PlasmaWorks", "PuzzlePits");
    if (test) {
        snprintf(path, n, "%s%s%s", test, pack_id[0] ? "-" : "", pack_id);
    } else {
        snprintf(path, n, "%sprogress%s%s.txt", pref ? pref : "", pack_id[0] ? "-" : "", pack_id);
    }
    SDL_free(pref);
}

// progress_get puts the furthest level reached in level (16 bytes) and
// returns its number, or 0 if none yet.
int progress_get(char *level) {
    level[0] = 0;
#ifdef __EMSCRIPTEN__
    char *saved = emscripten_run_script_string("localStorage.getItem('puzzle-pits-level') || ''");
    snprintf(level, 16, "%s", saved);
#else
    char path[1024];
    progress_file(path, sizeof path);
    FILE *f = fopen(path, "r");
    if (f) {
        if (fscanf(f, "%15s", level) != 1) {
            level[0] = 0;
        }
        fclose(f);
    }
#endif
    return level[0] ? level_number(level) : 0;
}

// progress_reached keeps level as the furthest reached, if it is further.
void progress_reached(const char *level) {
    char saved[16];
    if (level_number(level) <= progress_get(saved)) {
        return;
    }
#ifdef __EMSCRIPTEN__
    EM_ASM({ try { localStorage.setItem('puzzle-pits-level', UTF8ToString($0)); } catch (e) {} }, level);
#else
    char path[1024];
    progress_file(path, sizeof path);
    FILE *f = fopen(path, "w");
    if (f) {
        fprintf(f, "%s\n", level);
        fclose(f);
    }
#endif
}

// A level to play straight away, from a file (puzzle-pits level.pit) or,
// in a browser, from the editor's Play (it leaves the level in the page's
// storage and opens the game with ?play): it is played as PLAYLEVEL, from
// play_path. After it the next level (Play01) is not there, so the game
// goes on to the title screen.
const char *play_path;

int play_level(const char *path) {
#ifdef __EMSCRIPTEN__
    (void)path;
    int got = EM_ASM_INT({
        if (location.search.indexOf('play') < 0) return 0;
        let b64 = null;
        try { b64 = localStorage.getItem('puzzle-pits-play'); } catch (e) {}
        if (!b64) return 0;
        FS.writeFile('/play.pit', Uint8Array.from(atob(b64), c => c.charCodeAt(0)));
        return 1;
    });
    if (got) {
        play_path = "/play.pit";
    }
    return got;
#else
    if (!path) {
        return 0;
    }
    FILE *f = fopen(path, "rb"); // given on the command line
    if (!f) {
        fprintf(stderr, "puzzle-pits: cannot open %s\n", path);
        return 0;
    }
    fclose(f);
    // the whole path: the game goes to its data's folder next
    static char whole[2048];
    char here[1024];
    int absolute = path[0] == '/' || path[0] == '\\' || (path[0] && path[1] == ':');
    if (!absolute && getcwd(here, sizeof here)) {
        snprintf(whole, sizeof whole, "%s/%s", here, path);
        play_path = whole;
    } else {
        play_path = path;
    }
    return 1;
#endif
}

// Level packs, as Rocks'n'Diamonds has them: Abe's forty in LEVELS, and
// any folder of LEVEL01.PIT, LEVEL02.PIT ... in PACKS beside the game's
// data or in packs in the user's data folder, named in its pack.txt
// (name=...) or by the folder. The game reads the levels of the pack in
// use from levelpath (TILEDEFS.H LEVELPATH).
char levelpath[1024] = "levels/";

#define MAXPACKS 32
static struct { char name[48]; char path[1024]; char id[64]; } packs[MAXPACKS];
static int npacks = -1;

static int has_levels(const char *dir) {
    char f[1100];
    const char *names[] = {"LEVEL01.PIT", "level01.pit", "Level01.pit", "LEVEL01.pit"};
    for (int i = 0; i < 4; i++) {
        snprintf(f, sizeof f, "%s/%s", dir, names[i]);
        FILE *fp = fopen(f, "rb");
        if (fp) {
            fclose(fp);
            return 1;
        }
    }
    return 0;
}

static void add_packs(const char *root) {
#ifndef __EMSCRIPTEN__
    DIR *d = opendir(root);
    if (!d) {
        return;
    }
    struct dirent *e;
    while ((e = readdir(d)) && npacks < MAXPACKS) {
        if (e->d_name[0] == '.') {
            continue;
        }
        char dir[1024];
        snprintf(dir, sizeof dir, "%s/%s", root, e->d_name);
        if (!has_levels(dir)) {
            continue;
        }
        int k = npacks++;
        snprintf(packs[k].path, sizeof packs[k].path, "%s/", dir);
        snprintf(packs[k].name, sizeof packs[k].name, "%s", e->d_name);
        snprintf(packs[k].id, sizeof packs[k].id, "%s", e->d_name);
        char info[1100], line[256];
        snprintf(info, sizeof info, "%s/pack.txt", dir);
        FILE *f = fopen(info, "r");
        while (f && fgets(line, sizeof line, f)) {
            if (strncmp(line, "name=", 5) == 0) {
                line[strcspn(line, "\r\n")] = 0;
                snprintf(packs[k].name, sizeof packs[k].name, "%s", line + 5);
            }
        }
        if (f) {
            fclose(f);
        }
    }
    closedir(d);
#else
    (void)root;
#endif
}

// packs_count finds the packs (once) and says how many there are
int packs_count(void) {
    if (npacks < 0) {
        npacks = 1;
        snprintf(packs[0].name, sizeof packs[0].name, "The Puzzle Pits");
        snprintf(packs[0].path, sizeof packs[0].path, "levels/");
        packs[0].id[0] = 0;
        add_packs("PACKS"); // beside the game's data (one name: Windows ignores case)
        char *pref = SDL_GetPrefPath("PlasmaWorks", "PuzzlePits");
        if (pref) {
            char dir[1024];
            snprintf(dir, sizeof dir, "%spacks", pref);
            add_packs(dir);
            SDL_free(pref);
        }
    }
    return npacks;
}

const char *pack_name(int i) { return i >= 0 && i < packs_count() ? packs[i].name : ""; }

// pack_use plays pack i from now on: its levels, its progress
void pack_use(int i) {
    if (i < 0 || i >= packs_count()) {
        return;
    }
    snprintf(levelpath, sizeof levelpath, "%s", packs[i].path);
    snprintf(pack_id, sizeof pack_id, "%s", packs[i].id);
}
