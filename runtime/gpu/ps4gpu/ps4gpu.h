/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * ps4gpu: C interface to the vendored shadPS4 (c9018ee) GPU stack (Liverpool PM4 processor,
 * shader recompiler, Vulkan rasterizer, presenter) for the translated runtime (decision 0004).
 *
 * Address contract: every address crossing this interface is a GUEST address. The library
 * translates through the configured window (guest_base + guest) and fails closed (abort with
 * the guest address) outside it. Host pointers are never accepted as guest addresses.
 *
 * Threads: the command processor (Liverpool) runs on its own thread. on_irq is called on that
 * thread after the packet's memory writes (EOP/RELEASE_MEM labels) are visible through the
 * guest view. on_flip is called on the library's present thread after a frame was presented.
 * Unsupported reached PM4 packets, formats or shader instructions abort (fail closed).
 */
#ifndef PS4GPU_H
#define PS4GPU_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Platform::InterruptId values passed to on_irq. */
enum {
    PS4GPU_IRQ_COMPUTE0_RELMEM = 0x00, /* .. 0x06 for compute pipes 0..6 */
    PS4GPU_IRQ_GFX_FLIP = 0x08,
    PS4GPU_IRQ_GPU_IDLE = 0x09,
    PS4GPU_IRQ_GFX_EOP = 0x40,
};

typedef struct Ps4GpuFlipDone {
    int32_t buffer_index; /* VideoOut buffer slot, -1 = blank frame */
    int64_t flip_arg;
    int is_eop;           /* 1 when requested by a GPU (submit-and-flip) packet */
    uint64_t present_ns;  /* Host monotonic time at presentation (ns) */
} Ps4GpuFlipDone;

#ifdef __linux__
struct SDL_Window;
/* Snapshot the SDL3 Vulkan window's native handles on the main thread before
 * starting the guest. The window must stay alive through ps4gpu_shutdown. */
int ps4gpu_linux_prepare_window(struct SDL_Window *window);
#endif

typedef struct Ps4GpuConfig {
    uint8_t *guest_base;   /* host address of guest 0 */
    uint8_t *backing_base; /* write-through alias, LinuxGuestMemory.backing on Linux */
    uint64_t guest_size;   /* window size (0x80_0000_0000 in the runtime) */
#ifdef __linux__
    struct SDL_Window *linux_window; /* prepared SDL3 window or NULL for headless */
#else
    void *metal_layer;     /* CAMetalLayer* of the game view, or NULL for headless */
#endif
    uint32_t surface_width, surface_height; /* drawable size in pixels */
    int validation;        /* enable Vulkan validation layers when available */
    /* Guest address of 16 u64 VideoOut buffer labels (written 1 by a submit-and-flip packet,
     * reset to 0 when the next buffer is presented, as shadPS4), or 0 for none. */
    uint64_t vo_label_addr;
    void (*on_irq)(uint32_t id, void *user);
    void (*on_flip)(const Ps4GpuFlipDone *done, void *user);
    void *user;
    /* File with the shaders and pipelines of earlier runs, which are built while the game starts
     * instead of when they are first drawn (docs/dev/pipeline-cache.md), or NULL for none. The seed
     * is a read-only file of the same kind that is copied when it knows more, or NULL. */
    const char *pipeline_cache_path;
    const char *pipeline_cache_seed;
} Ps4GpuConfig;

#ifdef __APPLE__
/* mach_vm_remap alias of [guest_base, guest_base + size): writes through it reach the guest
 * pages without faulting on pages the CPU-write tracker protected. 0 on success. */
int ps4gpu_create_backing_view(uint8_t *guest_base, uint64_t size, uint8_t **backing_out);
#endif

int ps4gpu_init(const Ps4GpuConfig *cfg);
void ps4gpu_shutdown(void);

/* GPU-visible guest memory (direct/flexible mappings). */
void ps4gpu_memory_mapped(uint64_t guest_addr, uint64_t size);
void ps4gpu_memory_unmapped(uint64_t guest_addr, uint64_t size);
/* The host is about to write [guest_addr, +size) without the fault path (e.g. a kernel read()
 * into guest memory, which would fail with EFAULT on a tracked page). Invalidates cached GPU
 * copies and unprotects the pages. */
void ps4gpu_invalidate(uint64_t guest_addr, uint64_t size);

/* Command processor register state (offline replay seeds state). key = absolute register index
 * (config 0x2000+, sh 0x2C00+, context 0xA000+, uconfig 0xC000+). */
int ps4gpu_set_register(uint32_t index, uint32_t value);

/* Graphics submission: DCB/CCB guest addresses and byte sizes (ccb arrays may be NULL). */
int ps4gpu_submit(uint32_t count, const uint64_t *dcb_addrs, const uint32_t *dcb_bytes,
                  const uint64_t *ccb_addrs, const uint32_t *ccb_bytes);
/* Submit-and-flip: patches the prepareFlip packet in the last 64 dwords of the last DCB (as
 * the Sony driver does), queues an EOP flip of VideoOut buffer `buffer_index`, then submits.
 * Returns a negative value when the flip packet is missing or the buffer is not registered. */
int ps4gpu_submit_flip(uint32_t count, const uint64_t *dcb_addrs, const uint32_t *dcb_bytes,
                       const uint64_t *ccb_addrs, const uint32_t *ccb_bytes, int32_t buffer_index,
                       int64_t flip_arg);
/* sceGnmSubmitDone: end of frame (rasterizer flush; init sequence sent before the next submit). */
void ps4gpu_submit_done(void);
/* Blocks until the command processor drained every submission and the GPU finished. */
void ps4gpu_wait_idle(void);

/* Compute (ASC) queues: returns the vqid (1..64) or a negative error. */
int ps4gpu_map_compute_queue(uint32_t pipe, uint32_t queue, uint64_t ring_addr, uint32_t ring_dw,
                             uint64_t read_ptr_addr);
int ps4gpu_unmap_compute_queue(uint32_t vqid);
int ps4gpu_ding_dong(uint32_t vqid, uint32_t next_offs_dw);

/* VideoOut: SceVideoOutBufferAttribute values. Returns the attribute group index (>= 0). */
typedef struct Ps4GpuBufferAttr {
    uint32_t pixel_format;
    int32_t tiling_mode;
    uint32_t width, height, pitch_in_pixel;
} Ps4GpuBufferAttr;
int ps4gpu_register_buffers(int32_t start_index, const uint64_t *addrs, int32_t count,
                            const Ps4GpuBufferAttr *attr);
int ps4gpu_unregister_buffers(int32_t group_index);
/* CPU flip (sceVideoOutSubmitFlip): prepared in command-processor order, presented by the
 * present thread; on_flip reports completion. buffer_index -1 presents a blank frame. */
int ps4gpu_flip(int32_t buffer_index, int64_t flip_arg);
/* Frames presented so far / flips requested but not presented. */
void ps4gpu_flip_counts(uint64_t *presented, uint32_t *pending);
/* Flip rate (sceVideoOutSetFlipRate): 0 = 60 Hz, 1 = 30 Hz, 2 = 20 Hz. */
void ps4gpu_set_flip_rate(uint32_t rate);
/* Vblank schedule of the present thread (60 Hz, CLOCK_UPTIME_RAW ns; tick n starts at
 * n * 1000/60 ms). ps4gpu_next_flip_tick: tick of the next flip requested at now_ns, given
 * the previous flip's tick (when have_last) and the flip rate. Exposed for tests. */
uint64_t ps4gpu_vblank_tick_ns(uint64_t tick);
uint64_t ps4gpu_next_flip_tick(uint64_t now_ns, int have_last, uint64_t last_tick, uint32_t rate);
/* The same at a present clock of hz ticks per second (60, 120, 240; tick n at n * 1e9 / hz ns, the
 * epoch of the 60 Hz schedule). Guest flip rate 0 = every present tick, rate r > 0 = one flip per
 * (r + 1) * hz / 60 ticks (the PS4's wall time). Exposed for tests. */
uint64_t ps4gpu_present_tick_ns(uint64_t tick, uint32_t hz);
uint64_t ps4gpu_next_present_tick(uint64_t now_ns, int have_last, uint64_t last_tick, uint32_t rate,
                                  uint32_t hz);

/* Host pause (the application left the foreground; iOS allows no GPU work there).
 * ps4gpu_pause: the command processor finishes its submitted work, waits for the GPU and parks
 * at its next command point; then the present thread finishes the frame it is presenting and
 * parks. When it returns 0 no thread of this library issues Vulkan work until ps4gpu_resume;
 * queued submissions and flips are kept and callers of the submit/flip functions block as they
 * do behind a busy GPU. Non-zero: a thread did not park within timeout_ms (-1 the command
 * processor, -2 the present thread; named on stderr); it still parks when it gets there.
 * ps4gpu_resume: clock_offset_ns is the total paused time; the present thread's vblank schedule
 * continues on CLOCK_UPTIME_RAW minus that offset (the same clock as the runtime's vblank
 * thread), so no tick is skipped or replayed. Both are idempotent; any thread, not concurrently. */
int ps4gpu_pause(uint32_t timeout_ms);
void ps4gpu_resume(uint64_t clock_offset_ns);

/* Reads the displayed image of a VideoOut buffer (as the presenter shows it) into rgba
 * (width*height*4 bytes, R,G,B,A). Development readback; 0 on success. */
int ps4gpu_read_scanout(uint64_t guest_addr, uint32_t width, uint32_t height, uint32_t pitch,
                        uint32_t pixel_format, int32_t tiling_mode, uint8_t *rgba);
/* Development: the first three presented frames and then every `every`-th are read back and
 * passed to dump (BGRA8, row pitch width*4, seq = 1-based presented-frame number) on the
 * present thread. dump NULL disables. */
void ps4gpu_set_frame_dump(uint32_t every,
                           void (*dump)(const uint8_t *bgra, uint32_t width, uint32_t height,
                                        uint64_t seq, void *user),
                           void *user);

/* Host SIGSEGV/SIGBUS hook: returns 1 when the fault was a tracked guest page and handled. */
int ps4gpu_handle_fault(void *ucontext, void *host_fault_addr);

/* ---- Host settings applied live (callable before ps4gpu_init) ---- */

/* Project performance overlay (present rate, frame time), inside the game image's top-left corner. */
void ps4gpu_set_perf_overlay(int enabled);
/* Host: the overlay's display scale and safe area. pixels_per_point 0 (default, macOS) keeps the
 * unscaled overlay; otherwise the glyphs scale with it. inset_top and inset_left are the safe-area
 * insets in points (0 when none); the overlay stays clear of them. */
void ps4gpu_set_perf_overlay_layout(float pixels_per_point, float inset_top, float inset_left);
/* Graphics options (decision 0007), live from the next presented frame or the next sampler:
 * scaling filter of the game frame into the drawable: 0 = linear blit (default), 1 = FSR 1 (AMD
 * FidelityFX Super Resolution 1: EASU upscale + RCAS sharpening when the frame is smaller than its
 * letterbox rectangle; an area filter in linear light when it is larger). sharpness 0..10 (RCAS;
 * 0 = no sharpening pass). Returns -1 for other values. */
int ps4gpu_set_scaling(int filter, int sharpness);
/* Post-process anti-aliasing at the render size: 0 = off (default), 1 = FXAA. -1 otherwise. */
int ps4gpu_set_post_aa(int mode);
/* Anisotropic filtering: 0 = the game's own sampler settings (default), 2, 4, 8 or 16 = at least
 * that maximum anisotropy for the game's mipmapped linear-filtered textures. Applies to samplers
 * created afterwards (they are keyed by it, so every texture picks it up at its next draw).
 * Returns -1 for other values. */
int ps4gpu_set_anisotropy(int level);
/* Frame-rate cap: 60 (default), 30 (at most one flip per two vblanks, on top of the guest's
 * sceVideoOutSetFlipRate), 120 or 240 (decision 0006: the present clock runs at that rate only
 * while ps4gpu_high_rate_frame was called within the last 250 ms, else at 60). The guest-visible
 * vblank stays 60 Hz. Returns -1 for other values. */
int ps4gpu_set_frame_cap(uint32_t fps);
/* Host, any thread: the title is in a state whose timing follows wall time or the audio (P3D: a song
 * is being played), so a cap above 60 may apply for the next 250 ms (game clock). */
void ps4gpu_high_rate_frame(void);
/* Present clock rate in ticks per second now (60, 120 or 240). */
uint32_t ps4gpu_present_hz(void);
/* Host, any thread: the game view's drawable size in pixels changed (window resize, full screen, move to
 * another display). The swapchain (and so the drawable) is recreated at the next present, at this size; the
 * presenter letterboxes the game frame into it. Ignored before ps4gpu_init and when headless. */
void ps4gpu_set_surface_size(uint32_t width, uint32_t height);
/* Host, any thread, also before ps4gpu_init: the part of the drawable the game frame is fitted into
 * (largest centred 16:9 rectangle of it), as fractions of the drawable: x, y from the top-left, w, h. The
 * default is the whole drawable. The host passes the same area to the runtime's touch mapping
 * (ps4_game_mouse_set_image_area); the pause button and the performance overlay follow the image. iOS
 * keeps the image out of reserved regions (a camera, the fold of a partially folded device) with it.
 * Returns -1 (and uses the whole drawable) for an area outside [0,1]. */
int ps4gpu_set_image_area(float x, float y, float w, float h);

/* ---- In-game settings menu (Dear ImGui drawn by the presenter while open) ----
 * Input functions may be called from any thread; the menu is built on the present thread, so it
 * updates only while the game presents frames. While the menu is open the host must keep game
 * input neutral (ps4gpu_menu_pad returns 1 then). */

typedef struct Ps4GpuMenuSettings {
    int show_fps_counter; /* 0/1 */
    int metal_hud;        /* 0/1 */
    int frame_rate_cap;   /* 30, 60, 120 or 240 */
    int is_ps4_pro;       /* 0/1, applies at next launch */
    int render_height;    /* 0 = the game's choice, else 540..2160 in steps of 180 (16:9); next launch */
    int fullscreen;       /* 0/1: native macOS full screen; applied live by the host */
    int window_height;    /* 0 = the default window size, else the 16:9 content height 360..4320 (x9); live */
    int game_mouse;       /* 0/1: [input] mouse, mouse and touch in the game's own menus and songs; live */
    /* Graphics options (decision 0007); live, applied by the menu through the ps4gpu_set_* calls above. */
    int scaling_filter;   /* 0 = linear, 1 = FSR 1 */
    int sharpness;        /* 0..10, FSR 1 sharpening */
    int anisotropy;       /* 0 = the game's own, 2, 4, 8, 16 */
    int anti_aliasing;    /* 0 = off, 1 = FXAA */
    /* What the game draws; the host's game code reads these (0 or 1). */
    int game_anti_aliasing; /* [display] gameAntiAliasing, live */
    int depth_of_field;   /* [display] depthOfField, live */
    int full_shadows;     /* [display] fullShadows, next launch */
    int pause_button;     /* [display] pauseButton: 0 = auto (touch screens), 1 = on, 2 = off; live */
    int touch_controls;   /* [display] touchControls (iOS): 0 = auto (no controller), 1 = on, 2 = off; live */
    int button_icons;     /* [display] buttonIcons: 0 = the controller's own, 1 = DualShock 4, 2 = Xbox; live */
    int menu_look;        /* [display] menuLook: 0 = this game's menus, 1 = Persona 3, 2 = Persona 5; the main menu changes to it */
    int skip_intro;       /* [system] skipIntro, next launch */
} Ps4GpuMenuSettings;

enum {
    PS4GPU_MENU_PAGE_GAMES,
    PS4GPU_MENU_PAGE_DISPLAY,
    PS4GPU_MENU_PAGE_SYSTEM,
    PS4GPU_MENU_PAGE_PROGRESS,
    PS4GPU_MENU_PAGE_CROSS_SAVE,
    PS4GPU_MENU_PAGE_CONTROLS,
    PS4GPU_MENU_PAGE_DLC,
    PS4GPU_MENU_PAGE_COUNT
};

enum {
    PS4GPU_MENU_ENV_IS_PS4_PRO = 1u << 0,
    PS4GPU_MENU_ENV_SHOW_FPS_COUNTER = 1u << 1,
    PS4GPU_MENU_ENV_METAL_HUD = 1u << 2,
    PS4GPU_MENU_ENV_FRAME_RATE_CAP = 1u << 3,
    PS4GPU_MENU_ENV_RENDER_HEIGHT = 1u << 4,
    PS4GPU_MENU_ENV_DLC_FOLDER = 1u << 5, /* PS4_ADDCONT_DIR */
    PS4GPU_MENU_ENV_SAVE_FOLDER = 1u << 6, /* PS4_SAVEDATA_DIR */
    PS4GPU_MENU_ENV_FULLSCREEN = 1u << 7,      /* PS4_FULLSCREEN */
    PS4GPU_MENU_ENV_WINDOW_HEIGHT = 1u << 8,   /* PS4_WINDOW_HEIGHT */
};
#define PS4GPU_MENU_ENV_COUNT 9

/* DLC page: the folder the next launch reads for add-ons (config.toml [dlc] folder, or
 * PS4_ADDCONT_DIR for one run). The host scans it when the menu opens or the folder is saved; the
 * menu shows that snapshot and sends the folder typed by the player. */
#define PS4GPU_DLC_MAX_ENTRIES 128
typedef struct Ps4GpuDlcView {
    char folder[1024];       /* the folder the next launch reads (resolved) */
    char folder_value[1024]; /* [dlc] folder as saved ("" = the default folder next to config.toml) */
    char source[128];        /* what sets it: "config.toml", "the default folder", or PS4_ADDCONT_DIR */
    int env_fixed;           /* PS4_ADDCONT_DIR is set: it wins over the saved folder for this run */
    int folder_exists;       /* 0: the folder is missing (the default one is created at launch) */
    int entry_count;         /* valid add-ons found (all are listed to the game at launch) */
    int skipped_count;       /* folder entries that are not add-ons (one WARNING each at launch) */
    int shown;               /* entries[] holds the first `shown` of the valid add-ons */
    struct {
        char title[128];
        char content_id[64];
    } entries[PS4GPU_DLC_MAX_ENTRIES];
    char error[256];         /* the folder could not be read (empty if it could) */
} Ps4GpuDlcView;

/* System page, save folder: the save-data root this run uses (config.toml [saves] folder, or
 * PS4_SAVEDATA_DIR for one run). Saves are never moved; the next launch uses the saved folder. */
typedef struct Ps4GpuSaveView {
    char folder[1024];       /* the save root this run uses (resolved) */
    char folder_value[1024]; /* [saves] folder as saved ("" = the default save root) */
    char source[128];        /* what sets it: "the default save folder", "config.toml [saves] folder" or PS4_SAVEDATA_DIR */
    int env_fixed;           /* PS4_SAVEDATA_DIR is set: it wins over the saved folder for this run */
} Ps4GpuSaveView;

/* Controls page: bindings and the controller choice are owned by the host (libScePad); the menu
 * shows a snapshot each frame and sends commands. Rows are PS4 inputs (16 buttons, then 8 stick
 * directions); devices are PS4GPU_CONTROLS_KEYBOARD and PS4GPU_CONTROLS_PAD. */
#define PS4GPU_CONTROLS_MAX_ROWS 24
#define PS4GPU_CONTROLS_MAX_CHOICES 10
enum { PS4GPU_CONTROLS_KEYBOARD = 0, PS4GPU_CONTROLS_PAD = 1 };

typedef struct Ps4GpuControlsView {
    int row_count;
    struct {
        char label[48];
        char binding[2][128]; /* per device, e.g. "Space, Return" or "(none)" */
        int conflict[2];      /* per device: a source also drives another input of the same kind */
    } rows[PS4GPU_CONTROLS_MAX_ROWS];
    int choice_count;         /* controller choices: Automatic, Keyboard only, then controllers */
    char choices[PS4GPU_CONTROLS_MAX_CHOICES][160];
    int choice;               /* selected choice */
    char active[192];         /* what drives the game now */
    char pad_column[64];      /* controller column title, e.g. "Controller (DualSense labels)" */
    int capture_row;          /* -1: no capture; else waiting for an input for this row */
    int capture_device;
    int capture_add;          /* 1: the input is added; 0: it replaces the row's binding */
    int capture_ms_left;
    int question;             /* 1: a captured input conflicts; question_text asks what to do */
    char question_text[256];
    char message[256];        /* result of the last command */
    int message_error;
    int playstation_labels;   /* 1: the controller column uses PlayStation names (also the menu's prompts
                                 when [display] buttonIcons is auto); 0: Xbox-style names */
} Ps4GpuControlsView;

enum {
    PS4GPU_CONTROLS_CAPTURE = 1, /* row, device; arg 1 = add instead of replace */
    PS4GPU_CONTROLS_CANCEL,      /* the capture or the conflict question */
    PS4GPU_CONTROLS_CLEAR,       /* row, device */
    PS4GPU_CONTROLS_RESET,       /* device, or -1: both devices and the controller choice */
    PS4GPU_CONTROLS_CHOOSE,      /* arg = choice index */
    PS4GPU_CONTROLS_RESOLVE,     /* arg 1: move the input here (unbind it elsewhere); 0: keep both */
};

/* Host action rows (iOS: folder pickers, save import, licenses): extra rows the host adds to a page, at the
 * end of it, under their section label. The menu shows a snapshot each frame and calls action(index) when one
 * is chosen; the host does the work (for example on its main thread) and reports in status. */
#define PS4GPU_MENU_MAX_ACTIONS 16
typedef struct Ps4GpuMenuActions {
    int count;
    struct {
        int page;            /* PS4GPU_MENU_PAGE_* */
        char section[48];    /* section label, e.g. "Saves" */
        char label[64];      /* e.g. "Import saves" */
        char value[192];     /* shown at the row's end, e.g. the chosen folder ("" = none) */
        int disabled;        /* shown dimmed, does nothing (e.g. an import is running) */
    } items[PS4GPU_MENU_MAX_ACTIONS];
    char status[256];        /* result of the last action, shown on the help line ("" = none) */
    int status_error;
} Ps4GpuMenuActions;

/* Progress page: what the running game can unlock in its loaded save. The game fills the view (present thread,
 * every frame while the page is shown) and does the work on its own thread after run(item). */
#define PS4GPU_MENU_MAX_PROGRESS 8
typedef struct Ps4GpuProgressView {
    int ready; /* 0: no save is loaded yet */
    int count;
    struct {
        const char *section, *label, *note; /* static strings; items of one section follow each other */
        char value[32];  /* e.g. "12 / 64" */
        int on;          /* a switch: 0 or 1; -1: an action, which asks for a second press */
    } items[PS4GPU_MENU_MAX_PROGRESS];
} Ps4GpuProgressView;
/* Game, any thread, once a save is loaded; before it the page says there is none. */
void ps4gpu_menu_set_progress(void (*view)(Ps4GpuProgressView *view), void (*run)(int item));

/* Cross-save page: the server and the code that joins devices. The view is asked for every frame while the page is
 * shown; a command starts its work and returns. */
typedef struct Ps4GpuCrossSaveView {
    int linked, busy;
    char server[256];  /* "" = none */
    char code[24];     /* "" = none */
    char note[200];    /* what happened last ("" = nothing) */
    int error;         /* the note is about something that failed */
} Ps4GpuCrossSaveView;
enum { PS4GPU_CROSS_SAVE_SERVER, PS4GPU_CROSS_SAVE_ENTER, PS4GPU_CROSS_SAVE_CREATE, PS4GPU_CROSS_SAVE_UNLINK };
/* text: the address or the code that was typed, "" for the others. */
void ps4gpu_menu_set_cross_save(void (*view)(Ps4GpuCrossSaveView *view), void (*run)(int command, const char *text));

/* Games and DLC pages: the games this run has and the add-ons it found. The game fills the view (present
 * thread, when the menu opens). Without it the menu knows the running game only. */
enum { PS4GPU_GAME_PERSONA3, PS4GPU_GAME_PERSONA5, PS4GPU_GAME_PERSONA4, PS4GPU_GAMES };
enum {
    PS4GPU_GAME_NOT_CHOSEN,  /* no folder is set */
    PS4GPU_GAME_NOT_USABLE,  /* a folder is set, but the game could not be used (the log says why) */
    PS4GPU_GAME_UNSUPPORTED, /* cannot be added to the running game */
    PS4GPU_GAME_ADDED,       /* its songs are in the running game */
    PS4GPU_GAME_RUNNING
};
typedef struct Ps4GpuGamesView {
    struct {
        int state;       /* PS4GPU_GAME_* */
        int songs;       /* on its disc, that this run can play */
        char note[64];   /* one more fact, e.g. "Japanese voices" ("" = none) */
        Ps4GpuDlcView dlc; /* the add-ons in its folder: counts, shown and entries only */
    } games[PS4GPU_GAMES];
} Ps4GpuGamesView;
void ps4gpu_menu_set_games(void (*view)(Ps4GpuGamesView *view));

typedef struct Ps4GpuMenuHost {
    Ps4GpuMenuSettings settings; /* values in effect now */
    int ps4_pro_at_launch;       /* value the running game was given */
    int full_shadows_at_launch;  /* the same */
    int metal_hud_live;          /* Apple's HUD was enabled at launch, so it can be shown/hidden */
    unsigned env_mask;           /* PS4GPU_MENU_ENV_* fixed by an environment variable at launch */
    const char *env_names[PS4GPU_MENU_ENV_COUNT]; /* per bit index: the variable name (or NULL) */
    /* Largest 16:9 window content height that fits the screen (multiple of 9; 0 = unknown). Window
     * sizes above it are shown disabled on the Display page, and the host clamps them. */
    int window_max_height;
    /* Render size of this run (the game's init asked once at boot): render_size_known 0 = the
     * build has no render-size hook or it did not run, so renderHeight has no effect. */
    int render_size_known;
    int game_render_width, game_render_height; /* what the game chose (Neo or base) */
    int render_width, render_height;           /* what it renders at */
    const char *title;           /* header, e.g. "Persona 3: Dancing in Moonlight (CUSA12636)" */
    const char *config_path;
    const char *config_error;    /* non-empty: the file is malformed and is not saved */
    /* Present thread, after the menu changed a setting (overlay and frame cap are already
     * applied). The host applies the rest and saves. Returns 0, or -1 with a message in error. */
    int (*on_change)(const Ps4GpuMenuSettings *settings, char *error, size_t error_size, void *user);
    void *user;
    /* Controls page (present thread; may be NULL: the page then says controls are unavailable). */
    void (*controls_view)(Ps4GpuControlsView *view, void *user);
    void (*controls_command)(int command, int row, int device, int arg, void *user);
    void *controls_user;
    /* DLC page (present thread; may be NULL: the page then says it is unavailable). dlc_view fills
     * the snapshot; dlc_set_folder saves the typed folder to the file (0, or -1 with error). */
    void (*dlc_view)(Ps4GpuDlcView *view, void *user);
    int (*dlc_set_folder)(const char *folder, char *error, size_t error_size, void *user);
    void *dlc_user;
    /* Save folder on the System page (present thread; may be NULL: the page then says it is unavailable).
     * save_view fills the snapshot; save_set_folder saves the typed folder to the file (0, or -1 with error). */
    void (*save_view)(Ps4GpuSaveView *view, void *user);
    int (*save_set_folder)(const char *folder, char *error, size_t error_size, void *user);
    void *save_user;
    /* Action rows (present thread; may be NULL: none). Hosts that offer folder actions here may leave the
     * typed folder fields out with no_typed_folders = 1 (iOS has no hardware keyboard to rely on). */
    void (*actions_view)(Ps4GpuMenuActions *view, void *user);
    void (*action)(int index, void *user);
    void *actions_user;
    int no_typed_folders; /* 1: hide the typed save and DLC folder fields */
    /* Asks for a text in a dialog of the system and calls done with it, on any thread, or not at all. NULL: the
     * Cross-save page's fields are typed in the menu. */
    void (*ask_text)(const char *title, const char *text, void (*done)(const char *text));
    /* Called when the menu or the quit prompt starts (active = 1) or stops (0) taking the input, from the
     * thread that opened or closed it, with the menu's lock held: the host must not call ps4gpu_menu_*
     * from it (the iOS host hides its on-screen controls on the main queue). May be NULL; gets user. */
    void (*input_changed)(int active, void *user);
} Ps4GpuMenuHost;

/* Copies the host description (strings included). Without it the menu still opens and shows
 * that no host settings are attached. */
void ps4gpu_menu_configure(const Ps4GpuMenuHost *host);
void ps4gpu_menu_set_open(int open);
/* Open at a page, or go to it when the menu is open. Returns zero if a question owns the input or the host is absent. */
int ps4gpu_menu_open_page(int page);
void ps4gpu_menu_toggle(void);
/* Host, Escape key down (not a repeat). With the settings menu open it closes the menu; with the
 * quit prompt open it dismisses the prompt; otherwise it asks "Quit the game?" (Quit or Cancel).
 * While anything is open (ps4gpu_menu_is_open) the game receives no input. */
void ps4gpu_menu_escape(void);
/* Host: drawable pixels per point of the settings surface (the iOS view's content scale). 0, the
 * default, keeps the macOS layout, which follows the drawable height. */
void ps4gpu_menu_set_pixels_per_point(float pixels_per_point);
/* Host, iOS: the left and right screen insets in points (notch or Dynamic Island side); the menu keeps
 * its window clear of them. */
void ps4gpu_menu_set_side_insets(float left, float right);
/* Host: called on the present thread when the player confirms Quit, or on the game's thread by
 * ps4gpu_menu_quit_now. The host must not return control to the game from it
 * (ps4_macos_host_user_quit exits the process). NULL: Quit only closes the prompt. */
void ps4gpu_menu_set_quit_handler(void (*quit)(void));
/* Any thread: quit now through the host's quit handler, which does not return (the game's own quit
 * choice, games/p3d/p3d_main_menu.c). Returns 0 when no handler is set. */
int ps4gpu_menu_quit_now(void);
/* Host: called on the present thread when the player confirms "Restart now" for launch-only settings
 * (render resolution, PS4 Pro mode) that differ from this run. The host re-executes the game; it must
 * not return. NULL: the menu only says the change applies at next launch. */
void ps4gpu_menu_set_restart_handler(void (*restart)(void));
/* Host, any thread: native full screen changed outside the menu (green button, Ctrl-Cmd-F). The Display page
 * shows the new state, so a later change from the menu starts from it. */
void ps4gpu_menu_note_fullscreen(int on);
/* Host, any thread: the menu's copy of the settings. Returns 0, or -1 before ps4gpu_menu_configure. */
int ps4gpu_menu_settings(Ps4GpuMenuSettings *out);
/* Host, any thread: settings changed outside the menu (the game's own settings screen). The menu shows them,
 * so a later change from the menu starts from them. Ignored before ps4gpu_menu_configure. */
void ps4gpu_menu_update_settings(const Ps4GpuMenuSettings *settings);
/* 1 while the settings menu or the quit prompt owns the input (the game gets neutral pad input). */
int ps4gpu_menu_is_open(void);

enum {
    PS4GPU_KEY_UP = 1,
    PS4GPU_KEY_DOWN,
    PS4GPU_KEY_LEFT,
    PS4GPU_KEY_RIGHT,
    PS4GPU_KEY_ENTER,
    PS4GPU_KEY_SPACE,
    PS4GPU_KEY_ESCAPE,
    PS4GPU_KEY_TAB,
    PS4GPU_KEY_BACKSPACE,
    PS4GPU_KEY_PAGE_PREV, /* previous settings page (the host maps Q) */
    PS4GPU_KEY_PAGE_NEXT, /* next settings page (the host maps E) */
};
/* Keyboard navigation while the menu is open (key = PS4GPU_KEY_*). */
void ps4gpu_menu_key(int key, int down);
/* Host, typed text while the menu is open (one Unicode codepoint per call; the DLC folder field
 * takes it). Control characters are the host's to drop. */
void ps4gpu_menu_text(unsigned int codepoint);
/* Mouse position normalized to the presented surface (0..1, origin top-left; negative = outside)
 * and button mask (bit 0 left, bit 1 right, bit 2 a finger: a vertical drag scrolls the menu). */
void ps4gpu_menu_mouse(float x, float y, int buttons);
void ps4gpu_menu_wheel(float dy);
/* Physical pad state (ORBIS_PAD_BUTTON_* bits, left stick 0..255) from every pad read. Detects
 * L3+R3 held for PS4GPU_MENU_HOLD_CHORD_MS (menu_gesture.h), which opens or closes the menu, and
 * drives menu navigation. Returns 1 when the game must receive neutral input (menu open, or the
 * chord that closed it is still held). */
int ps4gpu_menu_pad(uint32_t buttons, uint8_t lx, uint8_t ly);

/* Runtime, any thread, at every pad update: the song screen's pause button (menu_gesture.h
 * PS4GPU_PAUSE_BUTTON_*), drawn over the game image after it is scaled into the drawable, while
 * visible and the settings menu and quit prompt are closed. pressed: a finger or the mouse is on it;
 * hold: progress of the long press that opens the settings menu, 0..1, or < 0 for none. Without a
 * call for 500 ms the button is hidden (the game stopped updating its pad). */
void ps4gpu_set_pause_button(int visible, int pressed, float hold);
/* Any thread: the pause button's sideways offset in layout units (menu_gesture.h
 * ps4gpu_pause_button_shift_for_fold), the same value as the runtime's hit test; 0 = top centre. */
void ps4gpu_set_pause_button_shift(float layout_units);
/* Host or runtime, any thread: progress 0..1 of another hold that opens the settings menu (two
 * fingers held on iOS), < 0 = none. Drawn as a small "Settings" bar at the top centre; hidden when
 * not refreshed for 500 ms. (The L3+R3 hold draws its own.) */
void ps4gpu_menu_set_hold_progress(float progress);

#ifdef __cplusplus
}
#endif

#endif /* PS4GPU_H */
