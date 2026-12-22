#include "appcontext.h"
#include "config.h"
#include "dialogs.h"
#include "diskinfo.h"
#include "explorer.h"
#include "fileactions.h"
#include "fileop.h"
#include "fonts.h"
#include "hexview.h"
#include "icons.h"
#include "imgview.h"
#include "keyboard.h"
#include "lang.h"
#include "menu.h"
#include "paste.h"
#include "perf.h"
#include "redraw.h"
#include "render.h"
#include "settings.h"
#include "ui_draw.h"
#include "snake.h"
#include "ui_audio.h"
#include "version.h"
#include "viewer.h"
#include <SDL2/SDL_image.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>

// ---------------------------------------------------------------------------
// Globals
// ---------------------------------------------------------------------------
/* Single owned AppContext — all state shared between modules lives here.
 * File scope gives it program lifetime and zero initialisation; static, so
 * other modules can only reach it through the ctx pointer they are passed. */
static AppContext g_app;

// ---------------------------------------------------------------------------
// Logging — writes to stdout + optional log file, with a wall-clock timestamp.
// Uses SDL_GetTicks() (ms since SDL_Init); shows 0 for the two pre-init lines.
// Only emits output when g_app.diag.debug_mode is true.
// Takes no ctx parameter, so it can be called from anywhere.
// ---------------------------------------------------------------------------
void vtree_log(const char *fmt, ...) {
    if (!g_app.diag.debug_mode) return;
    Uint32 ms = SDL_GetTicks();
    char ts[20];
    snprintf(ts, sizeof(ts), "[%4u.%03u] ", (unsigned)(ms / 1000), (unsigned)(ms % 1000));

    va_list ap;
    va_start(ap, fmt); fputs(ts, stdout); vprintf(fmt, ap); va_end(ap);
    if (g_app.diag.debug_log_file) {
        va_start(ap, fmt);
        fputs(ts, g_app.diag.debug_log_file); vfprintf(g_app.diag.debug_log_file, fmt, ap);
        fflush(g_app.diag.debug_log_file);
        va_end(ap);
    }
}

static int phys_w = 0, phys_h = 0;        // physical display dims (set once at startup)
static SDL_Texture *render_target = NULL;  // off-screen target for rotation; NULL = no rotation
static void init_exe_dir(void) {
    char buf[MAX_PATH];
    ssize_t len = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (len > 0) {
        buf[len] = '\0';
        char *sl = strrchr(buf, '/');
        if (sl) { *sl = '\0'; copy_str(g_app.render.exe_dir, buf, sizeof(g_app.render.exe_dir)); return; }
    }
    strncpy(g_app.render.exe_dir, ".", MAX_PATH - 1);
}

// ---------------------------------------------------------------------------
// Re-apply cfg.rotation after it may have changed (settings close).
// ---------------------------------------------------------------------------
// The logical size (what is rendered) from the physical size and the rotation.  The
// one derivation, used at startup and when the rotation changes, so that the same
// display and rotation always give the same UI scale.  view_w/h are the size really
// rendered, not the Screen Width/Height rows being edited.
static void derive_view(AppContext *ctx) {
    const bool swapped = ctx->config.cfg.rotation == 1 || ctx->config.cfg.rotation == 3;
    ctx->config.cfg.screen_w = swapped ? phys_h : phys_w;
    ctx->config.cfg.screen_h = swapped ? phys_w : phys_h;
    ctx->config.cfg.screen_rotation = ctx->config.cfg.rotation;
    ctx->render.view_w = ctx->config.cfg.screen_w;
    ctx->render.view_h = ctx->config.cfg.screen_h;
    render_set_view_size(ctx->render.view_w, ctx->render.view_h);
}

void app_apply_rotation(AppContext *ctx) {
    derive_view(ctx);

    // Recreate render target for the new rotation
    if (render_target) { SDL_DestroyTexture(render_target); render_target = NULL; }
    if (ctx->config.cfg.rotation != 0) {
        render_target = SDL_CreateTexture(ctx->render.renderer, SDL_PIXELFORMAT_RGBA8888,
                                          SDL_TEXTUREACCESS_TARGET,
                                          ctx->config.cfg.screen_w, ctx->config.cfg.screen_h);
        if (render_target) SDL_SetRenderTarget(ctx->render.renderer, render_target);
    } else {
        SDL_SetRenderTarget(ctx->render.renderer, NULL);
    }

    SDL_SetWindowSize(ctx->render.window, phys_w, phys_h);
    SDL_SetWindowPosition(ctx->render.window, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
}

// ---------------------------------------------------------------------------
// Symlink paste — creates symlinks from clipboard into destination pane
// ---------------------------------------------------------------------------
static void do_symlink(int pane_idx) {
    if (!fs_supports_symlinks(g_app.explorer.panes[pane_idx].current_path)) {
        dialogs_message_open(&g_app, tr("Error_CannotSymlinkTitle"), tr("Error_NoSymlinkSupport"));
        paste_dest_close(&g_app);
        return;
    }
    fileactions_symlink(&g_app, pane_idx);
    paste_dest_close(&g_app);
    g_app.explorer.current_mode = MODE_EXPLORER;
}

// ---------------------------------------------------------------------------
// With Remember Directories on, make each pane's folder its start folder and
// save the configuration.  A pane still showing "/" in place of a start folder
// that could not be opened leaves that setting as it was.
// ---------------------------------------------------------------------------
static void remember_start_dirs(AppContext *ctx) {
    AppConfig *c = &ctx->config.cfg;
    const AppState *left  = &ctx->explorer.panes[0];
    const AppState *right = &ctx->explorer.panes[1];
    if (!c->remember_dirs) return;
    // A path with a line break in it would be written as a second config line, so such
    // a directory is not remembered: the previous value stays
    if (!left->keep_start_dir) {
        if (config_value_is_safe(left->current_path))
            copy_str(c->start_left,  left->current_path,  sizeof(c->start_left));
        else vtree_log("[config] left directory has a line break in its name; not remembered\n");
    }
    if (!right->keep_start_dir) {
        if (config_value_is_safe(right->current_path))
            copy_str(c->start_right, right->current_path, sizeof(c->start_right));
        else vtree_log("[config] right directory has a line break in its name; not remembered\n");
    }
    save_config(ctx);
}

// ---------------------------------------------------------------------------
// Script executor — fork; the child execs the script while the parent tears
// down SDL, waits for it and exits
// ---------------------------------------------------------------------------
static void vtree_exec_script(const char *path) {
    struct stat st;
    if (stat(path, &st) == 0 && !(st.st_mode & (S_IXUSR | S_IXGRP | S_IXOTH))) {
        const char *base = strrchr(path, '/');
        base = base ? base + 1 : path;
        char msg[DIALOGS_MESSAGE_MAX];
        snprintf(msg, sizeof(msg), tr("Error_NotExecutable"), base);
        dialogs_message_open(&g_app, tr("Error_CannotExecuteTitle"), msg);
        g_app.explorer.current_mode = MODE_EXPLORER;
        return;
    }
    vtree_log("[exec] %s\n", path);

    /* MuOS mux_launch.sh scripts expect their containing directory as $1
       (the launcher always passes it so the script can cd into it and run
       the binary with a relative path).  Derive it from the script path. */
    char script_dir[MAX_PATH];
    strncpy(script_dir, path, MAX_PATH - 1);
    script_dir[MAX_PATH - 1] = '\0';
    char *last_slash = strrchr(script_dir, '/');
    if (last_slash == script_dir) script_dir[1] = '\0';   /* script in "/" */
    else if (last_slash) *last_slash = '\0';
    else strcpy(script_dir, ".");

    /* The child changes into script_dir, after which a relative path (and a
       relative $1) would no longer resolve, so name both from inside it. */
    const char *exec_path = path;
    const char *dir_arg   = script_dir;
    char local_path[MAX_PATH];
    if (path[0] != '/') {
        const char *base = strrchr(path, '/');
        snprintf(local_path, sizeof(local_path), "./%s", base ? base + 1 : path);
        exec_path = local_path;
        dir_arg   = ".";
    }

    char *direct_args[] = { (char *)exec_path, (char *)dir_arg, NULL };
    char *sh_args[]     = { "sh", (char *)exec_path, (char *)dir_arg, NULL };

    /* Fork so the child can exec the script in a clean process while the
       parent tears down SDL fully and exits.  This ensures the display/
       audio/input devices are released before the new app tries to claim
       them — a plain execv() leaves SDL's fds alive in the replaced
       process long enough to race with the new app's SDL_Init. */
    pid_t pid = fork();
    if (pid == 0) {
        /* Child: close every fd we inherited above stderr so the script
           starts completely clean, then wait for the parent to finish
           releasing display/audio hardware before we exec. */
        for (int fd = 3; fd < 256; fd++) close(fd);
        struct timespec _ts = {0, 300000000L}; /* 300 ms */
        nanosleep(&_ts, NULL);
        /* Scripts use paths relative to their own folder; never run one
           anywhere else. */
        if (chdir(script_dir) != 0) _exit(126);
        execv(exec_path, direct_args);
        execvp("sh", sh_args);
        _exit(127);
    }

    /* Parent: save dirs if requested (counts as a clean exit), then tear
       down SDL and wait for the child app to finish before exiting.
       muOS tracks the original process — staying alive keeps the session
       slot open so the frontend doesn't reload over the launched app. */
    remember_start_dirs(&g_app);
    if (g_app.diag.debug_log_file) { fclose(g_app.diag.debug_log_file); g_app.diag.debug_log_file = NULL; }
    fonts_close(&g_app);
    if (g_app.render.renderer)    SDL_DestroyRenderer(g_app.render.renderer);
    if (g_app.render.window)      SDL_DestroyWindow(g_app.render.window);
    TTF_Quit();
    IMG_Quit();
    SDL_Quit();
    if (pid > 0) { int st; waitpid(pid, &st, 0); }
    exit(0);
}

// ---------------------------------------------------------------------------
// Rotation helper — blits the render_target to the physical screen rotated.
// When render_target is NULL (no rotation) this is a plain SDL_RenderPresent.
// ---------------------------------------------------------------------------
static void present_frame(void) {
    perf_draw_end();
    if (!render_target) {
        SDL_RenderPresent(g_app.render.renderer);
        perf_present_end();
        return;
    }
    SDL_SetRenderTarget(g_app.render.renderer, NULL);
    SDL_SetRenderDrawColor(g_app.render.renderer, 0, 0, 0, 255);
    SDL_RenderClear(g_app.render.renderer);
    double angle = g_app.config.cfg.rotation * 90.0;
    if (g_app.config.cfg.rotation == 2) {
        // 180°: logical == physical size, so a simple scaled copy works
        SDL_Rect dst = {0, 0, phys_w, phys_h};
        SDL_RenderCopyEx(g_app.render.renderer, render_target, NULL, &dst, angle, NULL, SDL_FLIP_NONE);
    } else {
        // 90° or 270°: logical is (phys_h × phys_w).
        // Place dst so its centre aligns with the physical screen centre;
        // after rotation the texture fills the physical screen exactly.
        SDL_Rect dst = {phys_w/2 - phys_h/2, phys_h/2 - phys_w/2, phys_h, phys_w};
        SDL_RenderCopyEx(g_app.render.renderer, render_target, NULL, &dst, angle, NULL, SDL_FLIP_NONE);
    }
    SDL_RenderPresent(g_app.render.renderer);
    perf_present_end();
    // Restore render target for the next frame
    SDL_SetRenderTarget(g_app.render.renderer, render_target);
}

// ---------------------------------------------------------------------------
// Keyboard mode: translate SDL_Keycode → SDL_GameControllerButton so the rest
// of the event loop (and all viewer handle_button functions) need no changes.
// Returns SDL_CONTROLLER_BUTTON_INVALID if the key isn't bound.
// ---------------------------------------------------------------------------
static SDL_GameControllerButton logical_btn_from_keydown(SDL_Keycode k) {
    if (k == g_app.config.cfg.kbd_k_confirm) return g_app.config.cfg.k_confirm;
    if (k == g_app.config.cfg.kbd_k_back)    return g_app.config.cfg.k_back;
    if (k == g_app.config.cfg.kbd_k_menu)    return g_app.config.cfg.k_menu;
    if (k == g_app.config.cfg.kbd_k_mark)    return g_app.config.cfg.k_mark;
    if (k == g_app.config.cfg.kbd_k_pgup)    return g_app.config.cfg.k_pgup;
    if (k == g_app.config.cfg.kbd_k_pgdn)    return g_app.config.cfg.k_pgdn;
    if (k == g_app.config.cfg.kbd_k_menu2)   return g_app.config.cfg.k_menu2;
    if (k == g_app.config.cfg.kbd_k_x)       return SDL_CONTROLLER_BUTTON_X;
    if (k == g_app.config.cfg.kbd_k_start)   return SDL_CONTROLLER_BUTTON_START;
    if (k == SDLK_UP)           return SDL_CONTROLLER_BUTTON_DPAD_UP;
    if (k == SDLK_DOWN)         return SDL_CONTROLLER_BUTTON_DPAD_DOWN;
    if (k == SDLK_LEFT)         return SDL_CONTROLLER_BUTTON_DPAD_LEFT;
    if (k == SDLK_RIGHT)        return SDL_CONTROLLER_BUTTON_DPAD_RIGHT;
    return SDL_CONTROLLER_BUTTON_INVALID;
}

// ---------------------------------------------------------------------------
// Show a pane's configured start folder, or "/" if it cannot be opened (e.g.
// a card that is not mounted).  In that case Remember Directories keeps the
// configured folder unless the pane is then moved to another path.
static void load_start_dir(AppContext *ctx, int p_idx, const char *path) {
    if (load_dir(ctx, p_idx, path)) return;
    vtree_log("[start] pane %d: cannot open \"%s\", showing / instead\n", p_idx + 1, path);
    load_dir(ctx, p_idx, "/");
    ctx->explorer.panes[p_idx].keep_start_dir = true;   // after load_dir, which clears it
}

// ---------------------------------------------------------------------------
int main(int argc, char *argv[]) {
    AppContext *ctx = &g_app;    /* the owned context, as passed to the modules */
    // ── Argument parsing ──────────────────────────────────────────────────────
    int  cmdline_rotation = -1;   // -1 = not set; overrides Rotation= in config.ini when >= 0
    bool cmdline_keyb     = false;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            printf("vTree " VTREE_VERSION " — dual-pane file manager for gamepad devices\n\n");
            printf("Usage: vtree [options]\n\n");
            printf("Options:\n");
            printf("  -h, --help               Show this help and exit\n");
            printf("  -v, --version            Show version and exit\n");
            printf("  -c, --config <file>      Use <file> instead of config.ini in same folder\n");
            printf("  --debug                  Enable debug logging to stdout\n");
            printf("  --logfile <file>         Write debug log to <file> (implies --debug)\n");
            printf("  --logfile=<file>         Same as above, alternative syntax\n");
            printf("  --perf                   Log performance figures every 5 s (implies --debug)\n");
            printf("  --rotate=<0-3>         Override display rotation: 0=none, 1=90 CW, 2=180, 3=270 CW\n");
            printf("  --keyb                   Use keyboard input instead of gamepad (no gamecontrollerdb needed)\n");
            printf("\nFiles (loaded from the directory containing the vtree binary):\n");
            printf("  config.ini               Main configuration (keys, display, active theme)\n");
            printf("  theme.ini                Additional named theme presets\n");
            printf("  fonts/                   Font files (.ttf/.otf) — first found is used if\n");
            printf("                           FontFile= is blank in config.ini\n");
            printf("\nDebug log includes: startup info, SDL/TTF/image versions, directory loads,\n");
            printf("file operations (copy, move, delete, rename), and any errors encountered.\n");
            return 0;
        } else if (strcmp(argv[i], "--version") == 0 || strcmp(argv[i], "-v") == 0) {
            printf("vTree " VTREE_VERSION "\n");
            return 0;
        } else if ((strcmp(argv[i], "-c") == 0 || strcmp(argv[i], "--config") == 0) && i + 1 < argc) {
            if (!config_set_file(&g_app, argv[i + 1])) {
                fprintf(stderr, "vtree: the -c path is empty or too long (at most %d characters)\n",
                        (int)sizeof(g_app.config.configfile) - 1);
                return 1;
            }
            i++;
        } else if (strcmp(argv[i], "--debug") == 0) {
            g_app.diag.debug_mode = true;
        } else if (strcmp(argv[i], "--logfile") == 0 && i + 1 < argc) {
            g_app.diag.debug_log_file = fopen(argv[++i], "w");
            g_app.diag.debug_mode = true;  // --logfile implies --debug
        } else if (strncmp(argv[i], "--logfile=", 10) == 0) {
            g_app.diag.debug_log_file = fopen(argv[i] + 10, "w");
            g_app.diag.debug_mode = true;
        } else if (strcmp(argv[i], "--perf") == 0) {
            perf_enable();
            g_app.diag.debug_mode = true;  // the figures go through the debug log
        } else if (strncmp(argv[i], "--rotate=", 9) == 0) {
            int r;
            if (ui_parse_uint(argv[i] + 9, 3, &r)) cmdline_rotation = r;
            else { fprintf(stderr, "vtree: --rotate value must be 0-3\n"); return 1; }
        } else if (strcmp(argv[i], "--keyb") == 0) {
            cmdline_keyb = true;
        } else {
            fprintf(stderr, "vtree: unknown option '%s'\n", argv[i]);
            fprintf(stderr, "Try 'vtree --help' for usage.\n");
            return 1;
        }
    }
    if (g_app.diag.debug_mode) setvbuf(stdout, NULL, _IONBF, 0);
    vtree_log("vTree Gold " VTREE_VERSION " starting\n");
    if (g_app.diag.debug_log_file) vtree_log("Log file opened\n");

    // Before SDL_Init(), so that failure has nothing to tear down.
    if (!settings_init(ctx) || !diskinfo_init(ctx) || !paste_init(ctx) || !dialogs_init(ctx) ||
        !menu_init(ctx)) {
        // Out of memory, or (settings_init) a row table that disagrees with settings_tabs.h
        fprintf(stderr, "vtree: initialisation failed (see log)\n");
        menu_shutdown(ctx);
        dialogs_shutdown(ctx);
        paste_shutdown(ctx);
        diskinfo_shutdown(ctx);
        settings_shutdown(ctx);
        return 1;
    }

    SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER | SDL_INIT_AUDIO);
    TTF_Init(); IMG_Init(IMG_INIT_PNG);

    // Log SDL/TTF/IMG versions
    if (g_app.diag.debug_mode) {
        SDL_version sv; SDL_GetVersion(&sv);
        const SDL_version *tv = TTF_Linked_Version();
        const SDL_version *iv = IMG_Linked_Version();
        vtree_log("SDL %d.%d.%d  SDL_ttf %d.%d.%d  SDL_image %d.%d.%d\n",
                  sv.major, sv.minor, sv.patch,
                  tv->major, tv->minor, tv->patch,
                  iv->major, iv->minor, iv->patch);
    }

    load_config(ctx);
    if (cmdline_rotation >= 0) g_app.config.cfg.rotation     = cmdline_rotation;
    if (cmdline_keyb)          g_app.config.cfg.keyboard_mode = true;
    ui_audio_sync(ctx);
    lang_init(ctx);
    init_exe_dir();
    fonts_scan(ctx);   // builds the font list and selects cfg.font_path

    // Log config / display / theme
    if (g_app.diag.debug_mode) {
        vtree_log("Screen: %dx%d\n", g_app.config.cfg.screen_w, g_app.config.cfg.screen_h);
        vtree_log("Start dirs: left=%s  right=%s\n", g_app.config.cfg.start_left, g_app.config.cfg.start_right);
        if (g_app.config.current_named_theme >= 0 && g_app.config.current_named_theme < g_app.config.named_theme_count)
            vtree_log("Active theme: %s\n", g_app.config.named_themes[g_app.config.current_named_theme].name);
        else
            vtree_log("Active theme: (none / fallback)\n");
        vtree_log("Themes loaded: %d\n", g_app.config.named_theme_count);

        fonts_log_list();
    }

    // Load gamecontrollerdb — skipped in keyboard mode
    if (!g_app.config.cfg.keyboard_mode) {
        bool db_loaded = false;
        if (g_app.config.cfg.gamecontrollerdb[0]) {
            // Explicit path from config
            db_loaded = SDL_GameControllerAddMappingsFromFile(g_app.config.cfg.gamecontrollerdb) >= 0;
            vtree_log("Gamecontrollerdb %s: %s\n", db_loaded ? "loaded" : "not found", g_app.config.cfg.gamecontrollerdb);
        } else {
            // Try sibling to executable, then system path
            static const char *fallbacks[] = { NULL, "/usr/lib/gamecontrollerdb.txt" };
            char sibling[MAX_PATH];
            snprintf(sibling, sizeof(sibling), "%s/gamecontrollerdb.txt", g_app.render.exe_dir);
            fallbacks[0] = sibling;
            for (int fi = 0; fi < 2 && !db_loaded; fi++) {
                if (SDL_GameControllerAddMappingsFromFile(fallbacks[fi]) >= 0) {
                    db_loaded = true;
                    vtree_log("Gamecontrollerdb loaded: %s\n", fallbacks[fi]);
                }
            }
            if (!db_loaded)
                vtree_log("Gamecontrollerdb not found in app dir or /usr/lib/\n");
        }
    } else {
        vtree_log("Keyboard mode: gamecontrollerdb skipped\n");
    }

    // At this point cfg.screen_w/h are physical (auto-detected or explicitly set as physical).
    // Create the window at physical size, then compute logical dims from rotation.
    g_app.render.window   = SDL_CreateWindow("vTree Gold", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, g_app.config.cfg.screen_w, g_app.config.cfg.screen_h, 0);
    g_app.render.renderer = SDL_CreateRenderer(g_app.render.window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    render_init(g_app.render.renderer);

    // Store physical dims; swap cfg.screen_w/h to logical if rotating 90° or 270°
    SDL_GetRendererOutputSize(g_app.render.renderer, &phys_w, &phys_h);
    if (phys_w <= 0) phys_w = g_app.config.cfg.screen_w;
    if (phys_h <= 0) phys_h = g_app.config.cfg.screen_h;
    derive_view(&g_app);                                  // logical size = the base of the UI scale
    // Create off-screen render target for rotation (logical size)
    if (g_app.config.cfg.rotation != 0) {
        render_target = SDL_CreateTexture(g_app.render.renderer, SDL_PIXELFORMAT_RGBA8888,
                                          SDL_TEXTUREACCESS_TARGET,
                                          g_app.config.cfg.screen_w, g_app.config.cfg.screen_h);
        if (render_target) SDL_SetRenderTarget(g_app.render.renderer, render_target);
    }
    vtree_log("Window: %dx%d (physical)  logical: %dx%d  rotation: %d\n",
              phys_w, phys_h, g_app.config.cfg.screen_w, g_app.config.cfg.screen_h, g_app.config.cfg.rotation);

    fonts_open(ctx);

    icons_load(g_app.render.renderer);

    g_app.render.pad = NULL;
    if (!g_app.config.cfg.keyboard_mode) {
        int nj = SDL_NumJoysticks();
        vtree_log("Joysticks found: %d\n", nj);
        for (int i = 0; i < nj; ++i) {
            if (SDL_IsGameController(i)) {
                g_app.render.pad = SDL_GameControllerOpen(i);
                if (g_app.render.pad) vtree_log("Gamepad opened: %s\n", SDL_GameControllerName(g_app.render.pad));
                else                  vtree_log("Gamepad open FAILED (joystick %d)\n", i);
                break;
            }
        }
        if (!g_app.render.pad) vtree_log("No gamepad found — keyboard/touch only\n");
    } else {
        vtree_log("Keyboard mode: gamepad init skipped\n");
    }

    load_start_dir(ctx, 0, g_app.config.cfg.start_left);
    load_start_dir(ctx, 1, g_app.config.cfg.start_right);

    bool running = true;
    SDL_Event ev;

    bool   dpad_up_held    = false, dpad_down_held   = false;
    bool   dpad_left_held  = false, dpad_right_held  = false;
    bool   osk_bksp_held   = false;   // backspace auto-repeat in OSK
    // Dedicated OSK caret held flags — separate from dpad so they never alias
    bool   osk_cur_l_held  = false, osk_cur_r_held  = false;
    // Viewer page-up / page-down hold-repeat
    bool   tv_pgup_held    = false, tv_pgdn_held    = false;
    Uint32 next_up_tick    = 0, next_down_tick   = 0;
    Uint32 next_left_tick  = 0, next_right_tick  = 0;
    Uint32 next_bksp_tick  = 0;
    Uint32 next_cur_l_tick = 0, next_cur_r_tick  = 0;
    Uint32 next_tv_pgup_tick = 0, next_tv_pgdn_tick = 0;
    const Uint32 REPEAT_DELAY = 400, REPEAT_RATE = 60;

    // A frame is drawn only when one is due (redraw.h); the first one at once
    bool   dirty     = true;
    Uint32 last_draw = 0;

    while (running) {
        Uint32 now = SDL_GetTicks();

        // Check background paste completion
        if (paste_poll(ctx)) dirty = true;

        while (SDL_PollEvent(&ev)) {
            if (redraw_event_relevant(ev.type)) dirty = true;
            // The textures are lost: render the text again
            if (ev.type == SDL_RENDER_DEVICE_RESET) destroy_glyph_cache();

            if (ev.type == SDL_QUIT) {
                remember_start_dirs(ctx);
                running = false;
            }

            if (ev.type == SDL_CONTROLLERBUTTONUP) {
                SDL_GameControllerButton b = ev.cbutton.button;
                if (b == SDL_CONTROLLER_BUTTON_DPAD_UP)       dpad_up_held    = false;
                if (b == SDL_CONTROLLER_BUTTON_DPAD_DOWN)     dpad_down_held  = false;
                if (b == SDL_CONTROLLER_BUTTON_DPAD_LEFT)     dpad_left_held  = false;
                if (b == SDL_CONTROLLER_BUTTON_DPAD_RIGHT)    dpad_right_held = false;
                if (b == g_app.config.cfg.osk_k_bksp)                      osk_bksp_held   = false;
                if (b == SDL_CONTROLLER_BUTTON_LEFTSHOULDER)  osk_cur_l_held  = false;
                if (b == SDL_CONTROLLER_BUTTON_RIGHTSHOULDER) osk_cur_r_held  = false;
                if (b == g_app.config.cfg.k_pgup)                          tv_pgup_held    = false;
                if (b == g_app.config.cfg.k_pgdn)                          tv_pgdn_held    = false;
                dialogs_about_handle_release(ctx, b);
            }

            // Keyboard mode: translate key-up into button-up hold-flag clears
            if (g_app.config.cfg.keyboard_mode && ev.type == SDL_KEYUP) {
                SDL_GameControllerButton b = logical_btn_from_keydown(ev.key.keysym.sym);
                if (b == SDL_CONTROLLER_BUTTON_DPAD_UP)       dpad_up_held    = false;
                if (b == SDL_CONTROLLER_BUTTON_DPAD_DOWN)     dpad_down_held  = false;
                if (b == SDL_CONTROLLER_BUTTON_DPAD_LEFT)     dpad_left_held  = false;
                if (b == SDL_CONTROLLER_BUTTON_DPAD_RIGHT)    dpad_right_held = false;
                if (b == g_app.config.cfg.osk_k_bksp)                      osk_bksp_held   = false;
                if (b == SDL_CONTROLLER_BUTTON_LEFTSHOULDER)  osk_cur_l_held  = false;
                if (b == SDL_CONTROLLER_BUTTON_RIGHTSHOULDER) osk_cur_r_held  = false;
                if (b == g_app.config.cfg.k_pgup)                          tv_pgup_held    = false;
                if (b == g_app.config.cfg.k_pgdn)                          tv_pgdn_held    = false;
                dialogs_about_handle_release(ctx, b);
            }

            if (ev.type == SDL_CONTROLLERBUTTONDOWN) {
                SDL_GameControllerButton btn = ev.cbutton.button;
                AppState *s = &g_app.explorer.panes[g_app.explorer.active_pane];

                // ── PASTE IN PROGRESS ─────────────────────────────────────
                if (paste_is_running(ctx)) {
                    if (btn == g_app.config.cfg.k_back) paste_abort_request(ctx);
                    continue;
                }

                // ── SNAKE ────────────────────────────────────────────────────
                if (g_app.explorer.current_mode == MODE_SNAKE) {
                    snake_handle_button(ctx, btn);
                    continue;
                }

                // ── EXPLORER ────────────────────────────────────────────────
                if (g_app.explorer.current_mode == MODE_EXPLORER) {
                    if (dialogs_dismiss(ctx)) continue;
                    if (btn == g_app.config.cfg.k_menu) {
                        dialogs_about_hide(ctx);
                        menu_open(ctx);
                    } else if (g_app.config.cfg.two_menu_mode && btn == g_app.config.cfg.k_menu2) {
                        dialogs_about_hide(ctx);
                        menu_open_system(ctx);
                    } else {
                        switch (explorer_handle_button(ctx, btn)) {
                        case EXPLORER_HOLD_UP:        dpad_up_held   = true; next_up_tick      = now + REPEAT_DELAY; break;
                        case EXPLORER_HOLD_DOWN:      dpad_down_held = true; next_down_tick    = now + REPEAT_DELAY; break;
                        case EXPLORER_HOLD_PAGE_UP:   tv_pgup_held   = true; next_tv_pgup_tick = now + REPEAT_DELAY; break;
                        case EXPLORER_HOLD_PAGE_DOWN: tv_pgdn_held   = true; next_tv_pgdn_tick = now + REPEAT_DELAY; break;
                        case EXPLORER_OPEN: {
                            const FileEntry *fe = &s->files[s->selected_index];
                            char full[MAX_PATH];
                            join_path(full, s->current_path, fe->name);
                            dialogs_chooser_open(ctx, full, fe->name);
                            break;
                        }
                        case EXPLORER_DONE: break;
                        }
                    }

                // ── CONTEXT MENU ─────────────────────────────────────────────
                } else if (g_app.explorer.current_mode == MODE_CONTEXT_MENU) {
                    bool leave_events = false;
                    // ── Destination picker and conflict prompt eat input first ─
                    if (paste_modal_is_active(ctx)) {
                        int symlink_pane = paste_handle_button(ctx, btn);
                        if (symlink_pane >= 0) do_symlink(symlink_pane);
                    // ── About modal ───────────────────────────────────────────
                    } else if (dialogs_about_is_active(ctx)) {
                        if (dialogs_about_handle_button(ctx, btn)) {
                            snake_enter(ctx);
                            g_app.explorer.current_mode = MODE_SNAKE;
                        }
                    // ── Disk info modal ───────────────────────────────────────
                    } else if (diskinfo_is_active(ctx)) {
                        diskinfo_handle_button(ctx, btn);
                    // ── The menu itself ───────────────────────────────────────
                    } else {
                        MenuAction action = menu_handle_button(ctx, btn);
                        switch (action) {
                        case MENU_HOLD_UP:   dpad_up_held   = true; next_up_tick   = now + REPEAT_DELAY; break;
                        case MENU_HOLD_DOWN: dpad_down_held = true; next_down_tick = now + REPEAT_DELAY; break;
                        case MENU_COPY:
                        case MENU_CUT: {
                            FileactionsClip taken = fileactions_clipboard_take(ctx, (action == MENU_COPY) ? OP_COPY : OP_CUT);
                            g_app.explorer.current_mode = MODE_EXPLORER;
                            if (taken == FILEACTIONS_CLIP_CLEARED) explorer_show_toast(tr("Clipboard_Cleared"));
                            if (taken == FILEACTIONS_CLIP_NO_MEMORY)
                                dialogs_message_open(ctx, tr("Error_NoMemoryTitle"), tr("Error_NoMemory"));
                            leave_events = taken != FILEACTIONS_CLIP_TAKEN;
                            break;
                        }
                        case MENU_PASTE: paste_request(ctx); break;
                        case MENU_SYMLINK: {
                            bool p0_ok = fs_supports_symlinks(g_app.explorer.panes[0].current_path);
                            bool p1_ok = fs_supports_symlinks(g_app.explorer.panes[1].current_path);
                            if (!p0_ok && !p1_ok) {
                                // Neither pane supports symlinks — error immediately
                                g_app.explorer.current_mode = MODE_EXPLORER;
                                dialogs_message_open(ctx, tr("Symlink_ErrorTitle"), tr("Symlink_ErrorMsg"));
                            } else {
                                bool diff_paths = !g_app.config.cfg.single_pane &&
                                    strcmp(g_app.explorer.panes[0].current_path, g_app.explorer.panes[1].current_path) != 0;
                                if (diff_paths && p0_ok && p1_ok) {
                                    if (g_app.config.cfg.paste_to_opposite) {
                                        do_symlink(1 - g_app.explorer.active_pane);
                                    } else {
                                        paste_choose_symlink_dest(ctx);
                                    }
                                } else if (diff_paths) {
                                    // Only one pane is a valid destination — route there directly
                                    do_symlink(p0_ok ? 0 : 1);
                                } else {
                                    do_symlink(g_app.explorer.active_pane);
                                }
                            }
                            break;
                        }
                        case MENU_RENAME: {
                            if (s->file_count == 0) break;
                            FileEntry *fe = &s->files[s->selected_index];
                            if (strcmp(fe->name, "..") != 0) osk_enter(ctx, s->current_path, fe->name);
                            break;
                        }
                        case MENU_DELETE:
                            fileactions_delete(ctx);
                            g_app.explorer.current_mode = MODE_EXPLORER;
                            break;
                        case MENU_NEW_FILE: osk_enter_new(ctx, s->current_path, false); break;
                        case MENU_NEW_DIR:  osk_enter_new(ctx, s->current_path, true);  break;
                        case MENU_SETTINGS: settings_open(ctx);      break;
                        case MENU_ABOUT:    dialogs_about_open(ctx); break;
                        case MENU_DISKINFO: diskinfo_open(ctx);      break;
                        case MENU_EXIT:
                            remember_start_dirs(ctx);
                            running = false;
                            break;
                        case MENU_DONE: break;
                        }
                    }
                    // A copy/cut toggle leaves the rest of the events for the next frame
                    if (leave_events) break;

                // ── SETTINGS ─────────────────────────────────────────────────
                } else if (g_app.explorer.current_mode == MODE_SETTINGS) {
                    if (settings_handle_button(ctx, btn)) {   // row cursor moved
                        if (btn == SDL_CONTROLLER_BUTTON_DPAD_UP) { dpad_up_held   = true; next_up_tick   = now + REPEAT_DELAY; }
                        else                                      { dpad_down_held = true; next_down_tick = now + REPEAT_DELAY; }
                    }

                // ── OSK ───────────────────────────────────────────────────────
                } else if (g_app.explorer.current_mode == MODE_OSK) {
                    switch (osk_handle_button(ctx, btn)) {
                    case OSK_HOLD_UP:          dpad_up_held    = true; next_up_tick    = now + REPEAT_DELAY; break;
                    case OSK_HOLD_DOWN:        dpad_down_held  = true; next_down_tick  = now + REPEAT_DELAY; break;
                    case OSK_HOLD_LEFT:        dpad_left_held  = true; next_left_tick  = now + REPEAT_DELAY; break;
                    case OSK_HOLD_RIGHT:       dpad_right_held = true; next_right_tick = now + REPEAT_DELAY; break;
                    case OSK_HOLD_BKSP:        osk_bksp_held   = true; next_bksp_tick  = now + REPEAT_DELAY; break;
                    case OSK_HOLD_CARET_LEFT:  osk_cur_l_held  = true; next_cur_l_tick = now + REPEAT_DELAY; break;
                    case OSK_HOLD_CARET_RIGHT: osk_cur_r_held  = true; next_cur_r_tick = now + REPEAT_DELAY; break;
                    case OSK_DONE:             break;
                    }

                // ── OPEN-AS CHOOSER ───────────────────────────────────────────
                } else if (g_app.explorer.current_mode == MODE_VIEW_CHOOSE) {
                    switch (dialogs_chooser_handle_button(ctx, btn)) {
                    case DIALOGS_OPEN_TEXT:
                        perf_mark("open text");
                        viewer_open(ctx, dialogs_chooser_path(ctx));
                        perf_mark("open text done");
                        break;
                    case DIALOGS_OPEN_HEX:
                        perf_mark("open hex");
                        hexview_open(ctx, dialogs_chooser_path(ctx));
                        perf_mark("open hex done");
                        break;
                    case DIALOGS_OPEN_IMAGE:
                        perf_mark("open image");
                        imgview_open(ctx, dialogs_chooser_path(ctx));
                        perf_mark("open image done");
                        break;
                    case DIALOGS_OPEN_EXEC:  vtree_exec_script(dialogs_chooser_path(ctx)); break;
                    case DIALOGS_OPEN_NONE:  break;
                    }

                // ── TEXT VIEWER / EDITOR ──────────────────────────────────────
                } else if (g_app.explorer.current_mode == MODE_VIEW_TEXT) {
                    viewer_handle_button(ctx, btn, now);
                    if (btn == SDL_CONTROLLER_BUTTON_DPAD_UP)    { dpad_up_held    = true; next_up_tick    = now + REPEAT_DELAY; }
                    if (btn == SDL_CONTROLLER_BUTTON_DPAD_DOWN)  { dpad_down_held  = true; next_down_tick  = now + REPEAT_DELAY; }
                    if (btn == SDL_CONTROLLER_BUTTON_DPAD_LEFT)  { dpad_left_held  = true; next_left_tick  = now + REPEAT_DELAY; }
                    if (btn == SDL_CONTROLLER_BUTTON_DPAD_RIGHT) { dpad_right_held = true; next_right_tick = now + REPEAT_DELAY; }
                    if (btn == g_app.config.cfg.k_pgup) { tv_pgup_held = true; next_tv_pgup_tick = now + REPEAT_DELAY; }
                    if (btn == g_app.config.cfg.k_pgdn) { tv_pgdn_held = true; next_tv_pgdn_tick = now + REPEAT_DELAY; }
                    if (viewer_osk_is_pending()) {
                        int li = viewer_osk_line_index();
                        osk_enter_tv(ctx, viewer_get_line(li));
                    }
                    if (viewer_search_osk_is_pending()) {
                        osk_enter_search(ctx, viewer_search_current_query());
                    }

                // ── HEX VIEWER / EDITOR ───────────────────────────────────────
                } else if (g_app.explorer.current_mode == MODE_VIEW_HEX) {
                    hexview_handle_button(ctx, btn, now);
                    if (btn == SDL_CONTROLLER_BUTTON_DPAD_UP)    { dpad_up_held    = true; next_up_tick    = now + REPEAT_DELAY; }
                    if (btn == SDL_CONTROLLER_BUTTON_DPAD_DOWN)  { dpad_down_held  = true; next_down_tick  = now + REPEAT_DELAY; }
                    if (btn == SDL_CONTROLLER_BUTTON_DPAD_LEFT)  { dpad_left_held  = true; next_left_tick  = now + REPEAT_DELAY; }
                    if (btn == SDL_CONTROLLER_BUTTON_DPAD_RIGHT) { dpad_right_held = true; next_right_tick = now + REPEAT_DELAY; }

                // ── IMAGE VIEWER ──────────────────────────────────────────────
                } else if (g_app.explorer.current_mode == MODE_VIEW_IMAGE) {
                    imgview_handle_button(ctx, btn, now);
                    // pan repeat — all four directions
                    if (btn == SDL_CONTROLLER_BUTTON_DPAD_UP)    { dpad_up_held    = true; next_up_tick    = now + REPEAT_DELAY; }
                    if (btn == SDL_CONTROLLER_BUTTON_DPAD_DOWN)  { dpad_down_held  = true; next_down_tick  = now + REPEAT_DELAY; }
                    if (btn == SDL_CONTROLLER_BUTTON_DPAD_LEFT)  { dpad_left_held  = true; next_left_tick  = now + REPEAT_DELAY; }
                    if (btn == SDL_CONTROLLER_BUTTON_DPAD_RIGHT) { dpad_right_held = true; next_right_tick = now + REPEAT_DELAY; }
                }
            }

            // Keyboard mode: translate SDL_KEYDOWN to a synthetic SDL_CONTROLLERBUTTONDOWN
            // so all existing mode dispatch code handles it without modification.
            if (g_app.config.cfg.keyboard_mode && ev.type == SDL_KEYDOWN && !ev.key.repeat) {
                SDL_GameControllerButton b = logical_btn_from_keydown(ev.key.keysym.sym);
                if (b != SDL_CONTROLLER_BUTTON_INVALID) {
                    SDL_Event fake;
                    SDL_memset(&fake, 0, sizeof(fake));
                    fake.type          = SDL_CONTROLLERBUTTONDOWN;
                    fake.cbutton.button = (Uint8)b;
                    SDL_PushEvent(&fake);
                }
            }
        }

        // ── D-pad + shoulder + backspace auto-repeat ─────────────────────────
        const Uint32 VIEWER_RATE = 150;
        if (dpad_up_held && now >= next_up_tick) {
            if      (g_app.explorer.current_mode == MODE_EXPLORER)     { explorer_handle_repeat(ctx, EXPLORER_UP); }
            else if (g_app.explorer.current_mode == MODE_CONTEXT_MENU) { menu_handle_repeat(ctx, MENU_UP); }
            else if (g_app.explorer.current_mode == MODE_SETTINGS)     { settings_handle_repeat(ctx, SDL_CONTROLLER_BUTTON_DPAD_UP); }
            else if (g_app.explorer.current_mode == MODE_OSK && g_app.input.osk.kb_visible) { osk_move(ctx, -1, 0); }
            else if (g_app.explorer.current_mode == MODE_VIEW_TEXT)    { viewer_handle_button(ctx, SDL_CONTROLLER_BUTTON_DPAD_UP,   now); }
            else if (g_app.explorer.current_mode == MODE_VIEW_HEX)     { hexview_handle_button(ctx, SDL_CONTROLLER_BUTTON_DPAD_UP,  now); }
            else if (g_app.explorer.current_mode == MODE_VIEW_IMAGE)   { imgview_handle_repeat(ctx, SDL_CONTROLLER_BUTTON_DPAD_UP,  now); }
            next_up_tick = now + ((g_app.explorer.current_mode == MODE_VIEW_TEXT || g_app.explorer.current_mode == MODE_VIEW_HEX || g_app.explorer.current_mode == MODE_VIEW_IMAGE) ? VIEWER_RATE : REPEAT_RATE);
        }
        if (dpad_down_held && now >= next_down_tick) {
            if      (g_app.explorer.current_mode == MODE_EXPLORER)     { explorer_handle_repeat(ctx, EXPLORER_DOWN); }
            else if (g_app.explorer.current_mode == MODE_CONTEXT_MENU) { menu_handle_repeat(ctx, MENU_DOWN); }
            else if (g_app.explorer.current_mode == MODE_SETTINGS)     { settings_handle_repeat(ctx, SDL_CONTROLLER_BUTTON_DPAD_DOWN); }
            else if (g_app.explorer.current_mode == MODE_OSK && g_app.input.osk.kb_visible) { osk_move(ctx, +1, 0); }
            else if (g_app.explorer.current_mode == MODE_VIEW_TEXT)    { viewer_handle_button(ctx, SDL_CONTROLLER_BUTTON_DPAD_DOWN,  now); }
            else if (g_app.explorer.current_mode == MODE_VIEW_HEX)     { hexview_handle_button(ctx, SDL_CONTROLLER_BUTTON_DPAD_DOWN, now); }
            else if (g_app.explorer.current_mode == MODE_VIEW_IMAGE)   { imgview_handle_repeat(ctx, SDL_CONTROLLER_BUTTON_DPAD_DOWN, now); }
            next_down_tick = now + ((g_app.explorer.current_mode == MODE_VIEW_TEXT || g_app.explorer.current_mode == MODE_VIEW_HEX || g_app.explorer.current_mode == MODE_VIEW_IMAGE) ? VIEWER_RATE : REPEAT_RATE);
        }
        if (dpad_left_held && now >= next_left_tick) {
            if      (g_app.explorer.current_mode == MODE_EXPLORER) explorer_handle_repeat(ctx, EXPLORER_LEFT);
            else if (g_app.explorer.current_mode == MODE_OSK && g_app.input.osk.kb_visible)  osk_move(ctx, 0, -1);
            else if (g_app.explorer.current_mode == MODE_OSK && !g_app.input.osk.kb_visible) osk_cursor_left(ctx);
            else if (g_app.explorer.current_mode == MODE_VIEW_TEXT)   viewer_handle_button(ctx, SDL_CONTROLLER_BUTTON_DPAD_LEFT,  now);
            else if (g_app.explorer.current_mode == MODE_VIEW_HEX)    hexview_handle_button(ctx, SDL_CONTROLLER_BUTTON_DPAD_LEFT, now);
            else if (g_app.explorer.current_mode == MODE_VIEW_IMAGE)  imgview_handle_repeat(ctx, SDL_CONTROLLER_BUTTON_DPAD_LEFT, now);
            next_left_tick = now + (g_app.explorer.current_mode == MODE_VIEW_TEXT || g_app.explorer.current_mode == MODE_VIEW_HEX || g_app.explorer.current_mode == MODE_VIEW_IMAGE ? VIEWER_RATE : REPEAT_RATE);
        }
        if (dpad_right_held && now >= next_right_tick) {
            if      (g_app.explorer.current_mode == MODE_EXPLORER) explorer_handle_repeat(ctx, EXPLORER_RIGHT);
            else if (g_app.explorer.current_mode == MODE_OSK && g_app.input.osk.kb_visible)  osk_move(ctx, 0, +1);
            else if (g_app.explorer.current_mode == MODE_OSK && !g_app.input.osk.kb_visible) osk_cursor_right(ctx);
            else if (g_app.explorer.current_mode == MODE_VIEW_TEXT)   viewer_handle_button(ctx, SDL_CONTROLLER_BUTTON_DPAD_RIGHT,  now);
            else if (g_app.explorer.current_mode == MODE_VIEW_HEX)    hexview_handle_button(ctx, SDL_CONTROLLER_BUTTON_DPAD_RIGHT, now);
            else if (g_app.explorer.current_mode == MODE_VIEW_IMAGE)  imgview_handle_repeat(ctx, SDL_CONTROLLER_BUTTON_DPAD_RIGHT, now);
            next_right_tick = now + (g_app.explorer.current_mode == MODE_VIEW_TEXT || g_app.explorer.current_mode == MODE_VIEW_HEX || g_app.explorer.current_mode == MODE_VIEW_IMAGE ? VIEWER_RATE : REPEAT_RATE);
        }
        if (osk_bksp_held && now >= next_bksp_tick) {
            if (g_app.explorer.current_mode == MODE_OSK) osk_backspace(ctx);
            next_bksp_tick = now + REPEAT_RATE;
        }
        // OSK caret auto-repeat (L1 / R1) — bounded and independent of dpad
        if (osk_cur_l_held && now >= next_cur_l_tick) {
            if (g_app.explorer.current_mode == MODE_OSK) osk_cursor_left(ctx);
            next_cur_l_tick = now + REPEAT_RATE;
        }
        if (osk_cur_r_held && now >= next_cur_r_tick) {
            if (g_app.explorer.current_mode == MODE_OSK) osk_cursor_right(ctx);
            next_cur_r_tick = now + REPEAT_RATE;
        }
        // Page-up / page-down hold-repeat (viewer and file browser)
        if (tv_pgup_held && now >= next_tv_pgup_tick) {
            if (g_app.explorer.current_mode == MODE_VIEW_TEXT) {
                viewer_handle_button(ctx, g_app.config.cfg.k_pgup, now);
            } else if (g_app.explorer.current_mode == MODE_EXPLORER) {
                explorer_handle_repeat(ctx, EXPLORER_PAGE_UP);
            }
            next_tv_pgup_tick = now + VIEWER_RATE;
        }
        if (tv_pgdn_held && now >= next_tv_pgdn_tick) {
            if (g_app.explorer.current_mode == MODE_VIEW_TEXT) {
                viewer_handle_button(ctx, g_app.config.cfg.k_pgdn, now);
            } else if (g_app.explorer.current_mode == MODE_EXPLORER) {
                explorer_handle_repeat(ctx, EXPLORER_PAGE_DOWN);
            }
            next_tv_pgdn_tick = now + VIEWER_RATE;
        }

        ui_audio_sync(ctx);     // the UI Sounds setting may have changed

        // ── Is a frame due? ──────────────────────────────────────────────────
        // A held button (its repeats scroll and pan) and Snake move without
        // further events; a finished disk scan is collected by the drawing.
        const bool active =
            dpad_up_held || dpad_down_held || dpad_left_held || dpad_right_held ||
            osk_bksp_held || osk_cur_l_held || osk_cur_r_held ||
            tv_pgup_held || tv_pgdn_held ||
            g_app.explorer.current_mode == MODE_SNAKE ||
            (g_app.explorer.current_mode == MODE_CONTEXT_MENU && diskinfo_results_ready(ctx));
        if (!redraw_due(dirty, active, now, last_draw)) {
            SDL_Delay(REDRAW_IDLE_DELAY_MS);
            continue;
        }
        dirty     = false;
        last_draw = now;

        render_next_frame();
        perf_draw_begin();

        // The small fonts, the OSK's and the settings page's must be ready before the
        // first draw call of the frame
        ui_frame_prepare(ctx);
        if (g_app.explorer.current_mode == MODE_OSK) osk_prepare(ctx);
        if (g_app.explorer.current_mode == MODE_SETTINGS) settings_prepare(ctx);

        // ── RENDER ───────────────────────────────────────────────────────────
        if (g_app.explorer.current_mode == MODE_SETTINGS) {
            settings_draw(ctx); present_frame(); continue;
        }
        if (g_app.explorer.current_mode == MODE_VIEW_TEXT) {
            viewer_draw(ctx); present_frame(); continue;
        }
        if (g_app.explorer.current_mode == MODE_OSK && (g_app.input.osk_purpose == OSK_FOR_TEXT_EDIT || g_app.input.osk_purpose == OSK_FOR_TV_SEARCH)) {
            viewer_draw(ctx); draw_osk(ctx); present_frame(); continue;
        }
        if (g_app.explorer.current_mode == MODE_VIEW_HEX) {
            hexview_draw(ctx); present_frame(); continue;
        }
        if (g_app.explorer.current_mode == MODE_VIEW_IMAGE) {
            imgview_draw(ctx); present_frame(); continue;
        }
        if (g_app.explorer.current_mode == MODE_SNAKE) {
            snake_tick(ctx, now); snake_draw(ctx); present_frame(); continue;
        }

        explorer_draw(ctx);

        // Context menu overlay
        if (g_app.explorer.current_mode == MODE_CONTEXT_MENU) {
            menu_draw(ctx);

            // About modal on top of context menu
            if (dialogs_about_is_active(ctx)) dialogs_about_draw(ctx);
            if (diskinfo_is_active(ctx)) diskinfo_draw(ctx);
        }

        // OSK overlay (on top of the explorer background)
        if (g_app.explorer.current_mode == MODE_OSK) draw_osk(ctx);

        // Paste destination picker, conflict prompt and progress overlays
        paste_draw(ctx);

        // Open-as chooser, message box and file info overlays
        dialogs_draw(ctx);

        // Explorer toast (e.g. Clipboard Cleared)
        explorer_draw_toast(ctx);

        present_frame();
    }

    // ── Cleanup ───────────────────────────────────────────────────────────────
    viewer_close(ctx);
    hexview_close(ctx);
    imgview_close(ctx);
    paste_shutdown(ctx);      // aborts and joins any paste, before the renderer goes
    // A paste thread that could not be joined keeps reading the clipboard
    if (!g_app.paste) fileactions_clipboard_clear(ctx);
    diskinfo_shutdown(ctx);   // joins any scan, before the renderer goes
    settings_shutdown(ctx);
    dialogs_shutdown(ctx);
    menu_shutdown(ctx);
    if (g_app.render.pad) SDL_GameControllerClose(g_app.render.pad);
    fonts_close(ctx);
    icons_destroy();
    destroy_glyph_cache();
    if (render_target) SDL_DestroyTexture(render_target);
    SDL_DestroyRenderer(g_app.render.renderer); SDL_DestroyWindow(g_app.render.window);
    ui_audio_close();
    IMG_Quit(); TTF_Quit(); SDL_Quit();
    vtree_log("Clean exit.\n");
    if (g_app.diag.debug_log_file) { fclose(g_app.diag.debug_log_file); g_app.diag.debug_log_file = NULL; }
    return 0;
}
