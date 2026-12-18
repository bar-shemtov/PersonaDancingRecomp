// SPDX-License-Identifier: GPL-2.0-or-later
// Development preview of the iOS native screens for the iOS simulator, built by
// tools/dev/ios_settings_preview.py: the settings (ps4_ios_settings.m), the setup screen (ps4_ios_setup.m),
// the dialogs and the launch-problem view (ps4_ui_kit.m). No game code and no GPU backend: the host
// functions the settings call (ps4_settings_menu.h, libScePad, the host pause) are stubs that keep the
// values in memory and log every call, so the layout, scrolling, controls and navigation can be checked
// without a device. It does not check that a change reaches the game or
// config.toml: that path is the shared host code (ps4_settings_apply), checked on a device.
#import <UIKit/UIKit.h>
#import <GameController/GameController.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ps4_host_pause.h"
#include "ps4_ios_settings.h"
#include "ps4_ios_setup.h"
#include "ps4_settings_menu.h"
#include "ps4_ios_view_area.h"
#include "ps4_ui_kit.h"
#include "ps4_ios_touch_pad.h"
#include "ps4_touch_pad.h"

// ---- stubbed host ----

static Ps4GpuMenuSettings g_settings = {
    .show_fps_counter = 1, .frame_rate_cap = 60, .render_height = 540, .game_mouse = 1,
    .scaling_filter = 1, .sharpness = 8, .anisotropy = 0, .anti_aliasing = 0, .pause_button = 0,
};
static int g_open;

static const char *env_names[PS4GPU_MENU_ENV_COUNT];

static void preview_save_view(Ps4GpuSaveView *view, void *user) {
    (void)user;
    NSString *documents = NSSearchPathForDirectoriesInDomains(NSDocumentDirectory, NSUserDomainMask, YES).firstObject;
    snprintf(view->folder, sizeof(view->folder), "%s/saves", documents.UTF8String);
    snprintf(view->source, sizeof(view->source), "PS4_SAVEDATA_DIR, this run");
    view->env_fixed = 1;
}

static void preview_dlc_view(Ps4GpuDlcView *view, void *user) {
    (void)user;
    NSString *documents = NSSearchPathForDirectoriesInDomains(NSDocumentDirectory, NSUserDomainMask, YES).firstObject;
    snprintf(view->folder, sizeof(view->folder), "%s/addcont", documents.UTF8String);
    view->folder_exists = 1;
    // Placeholder entries (no game data in this preview).
    const char *titles[] = {"Sample Add-on One", "Sample Add-on Two", "Sample Add-on Three"};
    for (int i = 0; i < 3; i++) {
        snprintf(view->entries[i].title, sizeof(view->entries[i].title), "%s", titles[i]);
        snprintf(view->entries[i].content_id, sizeof(view->entries[i].content_id), "XX0000-SAMPLE000_00-SAMPLE%07d", i);
    }
    view->shown = view->entry_count = 3;
    view->skipped_count = 1;
}

// Controls: placeholder labels and bindings with the same shapes as libScePad's view.
static const char *g_labels[] = {"Cross", "Circle", "Square", "Triangle", "L1", "R1", "L2", "R2", "L3", "R3",
                                 "Options", "Touch pad", "D-pad up", "D-pad down", "D-pad left", "D-pad right",
                                 "Left stick up", "Left stick down", "Left stick left", "Left stick right",
                                 "Right stick up", "Right stick down", "Right stick left", "Right stick right"};
static char g_pad[24][128], g_key[24][128];
static int g_choice, g_capture_row = -1, g_capture_device, g_capture_add, g_question;
static char g_message[256];
static CFAbsoluteTime g_capture_start;

static void preview_controls_view(Ps4GpuControlsView *v, void *user) {
    (void)user;
    memset(v, 0, sizeof(*v));
    if (!g_pad[0][0]) {
        for (int i = 0; i < 24; i++) {
            snprintf(g_pad[i], sizeof(g_pad[i]), "%s", g_labels[i]);
            snprintf(g_key[i], sizeof(g_key[i]), "%s", i == 0 ? "Space, Return" : i == 1 ? "Backspace" : "(none)");
        }
    }
    v->row_count = 24;
    for (int i = 0; i < 24; i++) {
        snprintf(v->rows[i].label, sizeof(v->rows[i].label), "%s", g_labels[i]);
        snprintf(v->rows[i].binding[PS4GPU_CONTROLS_KEYBOARD], 128, "%s", g_key[i]);
        snprintf(v->rows[i].binding[PS4GPU_CONTROLS_PAD], 128, "%s", g_pad[i]);
    }
    v->rows[5].conflict[PS4GPU_CONTROLS_PAD] = 1;
    v->choice_count = 3;
    snprintf(v->choices[0], 160, "Automatic (first connected controller)");
    snprintf(v->choices[1], 160, "Keyboard only (ignore controllers)");
    snprintf(v->choices[2], 160, "DualSense Wireless Controller (DualSense)");
    v->choice = g_choice;
    snprintf(v->active, sizeof(v->active), "%s", g_choice == 1 ? "The keyboard (controllers are ignored)"
                                                                : "DualSense Wireless Controller and the keyboard");
    if (g_capture_row >= 0 && CFAbsoluteTimeGetCurrent() - g_capture_start > 5.0) {
        g_capture_row = -1;
        snprintf(g_message, sizeof(g_message), "No input within 5 seconds; nothing changed");
    }
    v->capture_row = g_capture_row;
    v->capture_device = g_capture_device;
    v->capture_add = g_capture_add;
    v->capture_ms_left = g_capture_row >= 0 ? (int)((5.0 - (CFAbsoluteTimeGetCurrent() - g_capture_start)) * 1000) : 0;
    v->question = g_question;
    snprintf(v->question_text, sizeof(v->question_text), "Space is already bound to Cross. Use it for Circle?");
    snprintf(v->message, sizeof(v->message), "%s", g_message);
}

static void preview_controls_command(int command, int row, int device, int arg, void *user) {
    (void)user;
    fprintf(stderr, "[preview] controls command %d row %d device %d arg %d\n", command, row, device, arg);
    switch (command) {
    case PS4GPU_CONTROLS_CAPTURE:
        g_capture_row = row;
        g_capture_device = device;
        g_capture_add = arg;
        g_capture_start = CFAbsoluteTimeGetCurrent();
        g_message[0] = 0;
        break;
    case PS4GPU_CONTROLS_CANCEL:
        if (g_capture_row >= 0 || g_question) snprintf(g_message, sizeof(g_message), "Cancelled; nothing changed");
        g_capture_row = -1;
        g_question = 0;
        break;
    case PS4GPU_CONTROLS_RESOLVE:
        g_question = 0;
        snprintf(g_message, sizeof(g_message), "Circle (keyboard) = Space");
        break;
    case PS4GPU_CONTROLS_CLEAR:
        snprintf(device == PS4GPU_CONTROLS_PAD ? g_pad[row] : g_key[row], 128, "(none)");
        snprintf(g_message, sizeof(g_message), "%s unbound", g_labels[row]);
        break;
    case PS4GPU_CONTROLS_RESET:
        g_pad[0][0] = 0;
        snprintf(g_message, sizeof(g_message), "Reset to defaults");
        break;
    case PS4GPU_CONTROLS_CHOOSE:
        g_choice = arg;
        break;
    }
}

int ps4_settings_host_snapshot(Ps4GpuMenuHost *out) {
    memset(out, 0, sizeof(*out));
    out->settings = g_settings;
    out->ps4_pro_at_launch = 0;
    out->render_size_known = 1;
    out->game_render_width = 1920;
    out->game_render_height = 1080;
    out->render_width = 960;
    out->render_height = 540;
    // PS4_PREVIEW_ENV_LOCK=1 shows the frame-rate cap as fixed by an environment variable.
    if (getenv("PS4_PREVIEW_ENV_LOCK")) {
        out->env_mask = PS4GPU_MENU_ENV_FRAME_RATE_CAP;
        env_names[3] = "PS4_FRAME_RATE_CAP";
    }
    memcpy(out->env_names, env_names, sizeof(env_names));
    out->title = "Preview Title (CUSA00000)";
    out->config_path = [NSSearchPathForDirectoriesInDomains(NSDocumentDirectory, NSUserDomainMask, YES).firstObject
                           stringByAppendingPathComponent:@"config.toml"].UTF8String;
    out->config_error = "";
    out->controls_view = preview_controls_view;
    out->controls_command = preview_controls_command;
    out->dlc_view = preview_dlc_view;
    out->save_view = preview_save_view;
    return 0;
}

int ps4_settings_apply(const Ps4GpuMenuSettings *next, char *error, size_t error_size) {
    (void)error;
    (void)error_size;
    g_settings = *next;
    fprintf(stderr, "[preview] apply: fps=%d cap=%d pro=%d render=%d mouse=%d filter=%d sharp=%d aniso=%d aa=%d pause=%d\n",
            next->show_fps_counter, next->frame_rate_cap, next->is_ps4_pro, next->render_height, next->game_mouse,
            next->scaling_filter, next->sharpness, next->anisotropy, next->anti_aliasing, next->pause_button);
    return 0;
}

void ps4_settings_native_set_open(int open) {
    g_open = open;
    fprintf(stderr, "[preview] native open %d\n", open);
}

void ps4_pad_capture_poll(void) {}

void ps4_pad_set_touch(uint32_t buttons, uint8_t lx, uint8_t ly, uint8_t rx, uint8_t ry) {
    fprintf(stderr, "[preview] touch pad buttons 0x%x sticks %u,%u %u,%u\n", buttons, lx, ly, rx, ry);
}

int ps4_pad_capture_key(unsigned short key_code, int is_down, int is_repeat) {
    (void)is_repeat;
    if (g_capture_row < 0 || g_capture_device != PS4GPU_CONTROLS_KEYBOARD || !is_down) return 0;
    if (key_code == 53) {
        g_capture_row = -1;
        snprintf(g_message, sizeof(g_message), "Cancelled; nothing changed");
        return 1;
    }
    if (key_code == 49 && g_capture_row != 0) { // Space: the conflict question
        g_capture_row = -1;
        g_question = 1;
        return 1;
    }
    snprintf(g_key[g_capture_row], 128, "key %u", key_code);
    snprintf(g_message, sizeof(g_message), "%s (keyboard) = key %u", g_labels[g_capture_row], key_code);
    g_capture_row = -1;
    return 1;
}

void ps4_host_pause_set(unsigned reason, int on) {
    fprintf(stderr, "[preview] host pause reason 0x%x %s\n", reason, on ? "on" : "off");
}

// ---- a stand-in for the game view ----
//
// Shows the image area the iOS host computes for the game view (ps4_ios_view_area.h, the same code): black
// bars, the 16:9 game image (a gradient), reserved regions outlined (red: the fold's division region, orange:
// a camera's occlusion region) and the numbers as text. Each layout, safe-area, display-scale or hinge change
// recomputes it and writes one line to stderr when it changes, so the iPhone Duo simulator's postures can be
// checked. Launch argument -PreviewArea: do not open the settings at launch (screenshots of the area).

@interface PreviewGameView : UIView
@property(nonatomic, strong) CAGradientLayer *image;
@property(nonatomic, strong) CAShapeLayer *regions;
@property(nonatomic, strong) UILabel *info;
@property(nonatomic, strong) UIButton *open;
@end
static BOOL argument(NSString *name) { return [NSProcessInfo.processInfo.arguments containsObject:name]; }

@implementation PreviewGameView
- (instancetype)initWithFrame:(CGRect)frame {
    self = [super initWithFrame:frame];
    self.backgroundColor = UIColor.blackColor;
    _image = [CAGradientLayer layer];
    _image.colors = @[ (id)[UIColor colorWithRed:0.1 green:0.15 blue:0.6 alpha:1].CGColor,
                       (id)[UIColor colorWithRed:0.55 green:0.2 blue:0.7 alpha:1].CGColor ];
    _image.startPoint = CGPointMake(0, 0);
    _image.endPoint = CGPointMake(1, 1);
    [self.layer addSublayer:_image];
    _regions = [CAShapeLayer layer];
    _regions.fillColor = [UIColor colorWithRed:1 green:0.3 blue:0.2 alpha:0.35].CGColor;
    _regions.strokeColor = [UIColor colorWithRed:1 green:0.5 blue:0.1 alpha:1].CGColor;
    _regions.lineWidth = 2;
    [self.layer addSublayer:_regions];
    _info = [UILabel new];
    _info.numberOfLines = 0;
    _info.font = [UIFont monospacedSystemFontOfSize:11 weight:UIFontWeightRegular];
    _info.textColor = UIColor.whiteColor;
    [self addSubview:_info];
    UIButtonConfiguration *c = UIButtonConfiguration.filledButtonConfiguration;
    c.title = @"Open Settings";
    _open = [UIButton buttonWithConfiguration:c primaryAction:[UIAction actionWithHandler:^(UIAction *a) {
                          (void)a;
                          ps4_ios_settings_present("the preview button");
                      }]];
    [self addSubview:_open];
    [self registerForTraitChanges:@[ UITraitDisplayScale.class ]
                      withHandler:^(__kindof id<UITraitEnvironment> view, UITraitCollection *previous) {
                          (void)previous;
                          [(UIView *)view setNeedsLayout];
                      }];
#if PS4_IOS_HAVE_RESERVED_REGIONS
    if (@available(iOS 27.1, *)) {
        __weak UIView *weak = self;
        [self addInteraction:[[UIHingeInteraction alloc]
                                 initWithUpdateHandler:^(UIHingeInteraction *interaction, UIHingeInteractionUpdate *update) {
                                     (void)interaction;
                                     static const char *names[] = {"unknown", "closed", "partially open", "fully open"};
                                     const NSInteger s = update.hinge ? (NSInteger)update.hinge.status : -1;
                                     fprintf(stderr, "[preview] hinge %s, angle %.1f deg\n",
                                             s >= 0 && s <= 3 ? names[s] : "not reported (no hinge)",
                                             update.hinge ? update.hinge.angle * 180.0 / M_PI : 0.0);
                                     [weak setNeedsLayout];
                                 }]];
    }
#endif
    return self;
}
- (void)safeAreaInsetsDidChange {
    [super safeAreaInsetsDidChange];
    [self setNeedsLayout];
}
- (void)layoutSubviews {
    [super layoutSubviews];
    Ps4IosViewArea a = ps4_ios_view_area(self);
    // As the host (ps4_ios_host.m): the on-screen controls go under the picture when there is room.
    if (argument(@"-PreviewFold") && a.count < PS4_IOS_VIEW_AREA_MAX_REGIONS) {
        a.regions[a.count] = (Ps4ViewRect){0, a.view.h / 2 - 20, a.view.w, 40};
        a.kinds[a.count++] = PS4_VIEW_REGION_DIVISION;
    }
    const Ps4ViewRect controls = ps4_ios_view_area_controls(&a, ps4_ios_touch_controls_wanted(g_settings.touch_controls),
                                                            self.safeAreaInsets.bottom);
    ps4_ios_touch_pad_place(self, controls);
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    self.image.frame = CGRectMake(a.image.x, a.image.y, a.image.w, a.image.h);
    UIBezierPath *path = [UIBezierPath bezierPath];
    for (int i = 0; i < a.count; ++i)
        [path appendPath:[UIBezierPath bezierPathWithRect:CGRectMake(a.regions[i].x, a.regions[i].y, a.regions[i].w,
                                                                     a.regions[i].h)]];
    self.regions.path = path.CGPath;
    [CATransaction commit];
    UIScreen *screen = self.window.windowScene.screen;
    const UIEdgeInsets s = self.safeAreaInsets;
    NSString *text = [NSString stringWithFormat:@"%@\nsafe area t %.0f l %.0f b %.0f r %.0f; screen %.0fx%.0f pt, native scale %.2f, "
                                                @"up to %ld Hz; size classes h %ld v %ld",
                                                ps4_ios_view_area_describe(&a), s.top, s.left, s.bottom, s.right,
                                                screen.bounds.size.width, screen.bounds.size.height, screen.nativeScale,
                                                (long)screen.maximumFramesPerSecond,
                                                (long)self.traitCollection.horizontalSizeClass,
                                                (long)self.traitCollection.verticalSizeClass];
    static NSString *last;
    if (![text isEqualToString:last]) {
        last = text;
        fprintf(stderr, "[preview] %s\n", [text stringByReplacingOccurrencesOfString:@"\n" withString:@"; "].UTF8String);
    }
    self.info.text = text;
    const CGRect inner = CGRectMake(a.image.x + 8, a.image.y + 8, MAX(0, a.image.w - 16), MAX(0, a.image.h - 16));
    self.info.frame = CGRectMake(inner.origin.x, inner.origin.y, inner.size.width,
                                 [self.info sizeThatFits:CGSizeMake(inner.size.width, CGFLOAT_MAX)].height);
    [self.open sizeToFit];
    self.open.center = CGPointMake(a.image.x + a.image.w * 0.5f, a.image.y + a.image.h * 0.7f);
}
@end

// The launch arguments that show one screen for a screenshot; each logs what it showed.

static void show_setup(UIViewController *parent) {
    PS4SetupViewController *setup = [[PS4SetupViewController alloc] initWithReason:@"Welcome." start:^{
        fprintf(stderr, "[preview] setup: start\n");
    }];
    [parent addChildViewController:setup];
    setup.view.frame = parent.view.bounds;
    setup.view.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
    [parent.view addSubview:setup.view];
    [setup didMoveToParentViewController:parent];
}

static void show_problem(UIViewController *parent) {
    UIView *view = ps4_ui_problem_view(@"The game cannot start",
                                       @"The game folder has no eboot.bin. Choose the folder that contains it.",
                                       @"iOS 27.1 · 8 GB memory · preview, not a game");
    view.frame = parent.view.bounds;
    view.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
    [parent.view addSubview:view];
}

static GCVirtualController *virtual_controller;
static long dialog_answer = -1;

// -PreviewDialog: a two-button question; -PreviewTextDialog: the text-entry dialog with the keyboard.
static void show_dialog(UIViewController *parent, BOOL text) {
    PS4UIDialog *dialog = [[PS4UIDialog alloc]
        initWithTitle:text ? @"Enter a name" : @"Save data"
              message:text ? nil : @"A save file already exists. Do you want to overwrite it?"
              buttons:@[ @PS4_UI_LABEL_OK, @PS4_UI_LABEL_CANCEL ]
           completion:^(NSInteger index, NSString *entered) {
               dialog_answer = (long)index;
               fprintf(stderr, "[preview] dialog answer %ld %s\n", (long)index, entered ? entered.UTF8String : "-");
           }];
    if (text) [dialog addTextField:@"Player" placeholder:@"Name" secure:NO];
    [parent presentViewController:dialog animated:NO completion:nil];
}

static void later(double seconds, dispatch_block_t block) {
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(seconds * NSEC_PER_SEC)), dispatch_get_main_queue(), block);
}

// A stand-in for a UITouch: the controls ask a finger only where it is.
@interface PreviewFinger : NSObject
@property(nonatomic) CGPoint at;
@end
@implementation PreviewFinger
- (CGPoint)locationInView:(UIView *)view {
    (void)view;
    return self.at;
}
@end

// -PreviewPadPress: Cross, the d-pad's left and the right stick pushed down, held through the controls
// view's own touch methods (the simulator takes no scripted touches).
static void press_pad(UIView *game) {
    for (UIView *view in game.subviews) {
        if (![NSStringFromClass(view.class) isEqualToString:@"PS4IosTouchPad"] || view.hidden) continue;
        Ps4TouchPad layout;
        // The controls end above the home indicator; the view's backdrop goes on below them.
        ps4_touch_pad_layout(&layout, (float)view.bounds.size.width,
                             (float)(view.bounds.size.height - game.safeAreaInsets.bottom));
        const Ps4TouchPadItem *i = layout.item;
        const CGPoint points[] = {
            CGPointMake(i[PS4_TP_CROSS].x, i[PS4_TP_CROSS].y),
            CGPointMake(i[PS4_TP_DPAD].x - i[PS4_TP_DPAD].hw * 0.7, i[PS4_TP_DPAD].y),
            CGPointMake(i[PS4_TP_RIGHT_STICK].x, i[PS4_TP_RIGHT_STICK].y)};
        static NSMutableSet *fingers;
        fingers = [NSMutableSet set];
        for (int f = 0; f < 3; f++) {
            PreviewFinger *finger = [PreviewFinger new];
            finger.at = points[f];
            [fingers addObject:finger];
        }
        [view touchesBegan:fingers withEvent:nil];
        for (PreviewFinger *finger in fingers)
            if (CGPointEqualToPoint(finger.at, points[2])) finger.at = CGPointMake(points[2].x, points[2].y + 200);
        [view touchesMoved:fingers withEvent:nil];
        return;
    }
    fprintf(stderr, "[preview] FAIL no on-screen controls to press\n");
}

// Holds A on the virtual controller for a moment.
static void press_a(double at) {
    later(at, ^{ [virtual_controller setValue:1 forButtonElement:GCInputButtonA]; });
    later(at + 0.3, ^{ [virtual_controller setValue:0 forButtonElement:GCInputButtonA]; });
}

// -PreviewDialogCovered: A pressed while another screen covers the dialog (as the settings can) must not
// answer it; A pressed after that screen is gone must. Logs PASS or FAIL.
static void check_covered_dialog(UIViewController *parent) {
    show_dialog(parent, NO);
    later(2, ^{
        UIViewController *cover = [UIViewController new];
        cover.view.backgroundColor = UIColor.darkGrayColor;
        cover.modalPresentationStyle = UIModalPresentationOverFullScreen;
        [parent.presentedViewController presentViewController:cover animated:NO completion:nil];
    });
    press_a(3);
    later(4.5, ^{
        fprintf(stderr, "[preview] %s covered dialog ignores the controller\n", dialog_answer < 0 ? "PASS" : "FAIL");
        [parent.presentedViewController.presentedViewController dismissViewControllerAnimated:NO completion:nil];
    });
    press_a(6);
    later(7.5, ^{
        fprintf(stderr, "[preview] %s uncovered dialog takes the controller's answer\n",
                dialog_answer == 0 && !parent.presentedViewController ? "PASS" : "FAIL");
    });
}

@interface NSObject (PreviewPageCursor) // the settings page's controller cursor, for screenshots
- (void)moveCursor:(NSInteger)step;
- (void)activate;
@end

@interface PreviewGameController : UIViewController
@end
@implementation PreviewGameController
- (void)loadView {
    self.view = [[PreviewGameView alloc] initWithFrame:CGRectZero];
}
- (void)viewDidAppear:(BOOL)animated {
    [super viewDidAppear:animated];
    static BOOL once;
    if (!once) {
        once = YES;
        g_settings.button_icons = argument(@"-PreviewDS4") ? 1 : 0;
        g_settings.touch_controls = argument(@"-PreviewPad") ? 1 : 2;
        ps4_ui_set_button_icons(g_settings.button_icons);
        [self.view setNeedsLayout];
        if (argument(@"-PreviewPadPress"))
            dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 2 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
                press_pad(self.view);
            });
        if (argument(@"-PreviewSetup")) show_setup(self);
        else if (argument(@"-PreviewProblem")) show_problem(self);
        else if (argument(@"-PreviewDialog")) show_dialog(self, NO);
        else if (argument(@"-PreviewDialogCovered")) check_covered_dialog(self);
        else if (argument(@"-PreviewTextDialog")) show_dialog(self, YES);
        else if (!argument(@"-PreviewArea") && !argument(@"-PreviewPad")) ps4_ios_settings_present("preview launch");
        // -PreviewController: the system's on-screen virtual controller, so that the controller prompts and
        // glyphs show in the simulator. -PreviewFocus: the settings open with the cursor on their third row.
        if (argument(@"-PreviewController") || argument(@"-PreviewDialogCovered")) {
            GCVirtualControllerConfiguration *c = [GCVirtualControllerConfiguration new];
            c.elements = [NSSet setWithArray:@[ GCInputButtonA, GCInputButtonB, GCInputDirectionPad,
                                                GCInputLeftShoulder, GCInputRightShoulder ]];
            virtual_controller = [GCVirtualController virtualControllerWithConfiguration:c];
            [virtual_controller connectWithReplyHandler:^(NSError *error) {
                fprintf(stderr, "[preview] virtual controller %s\n", error ? error.localizedDescription.UTF8String : "connected");
            }];
        }
        // -PreviewControls / -PreviewCapture: walk the settings with the cursor to the controls page, or on to
        // the press-to-bind card.
        if (argument(@"-PreviewControls") || argument(@"-PreviewCapture")) {
            const int steps = argument(@"-PreviewCapture") ? 3 : 1;
            static const int moves[] = {11, 2, 1};
            for (int step = 0; step < steps; step++)
                dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (step + 1) * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
                    UINavigationController *nav = (UINavigationController *)self.presentedViewController;
                    if (![nav isKindOfClass:UINavigationController.class]) return;
                    NSObject *page = (NSObject *)nav.topViewController;
                    for (int i = 0; i < moves[step]; i++) [page moveCursor:1];
                    [page activate];
                });
        }
        if (argument(@"-PreviewFocus"))
            dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 2 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
                UINavigationController *nav = (UINavigationController *)self.presentedViewController;
                if (![nav isKindOfClass:UINavigationController.class]) return;
                for (int i = 0; i < 3; i++) [(NSObject *)nav.topViewController moveCursor:1];
            });
        // -PreviewControllerChange: a synthetic controller connect notification while the screen is open
        // (the simulator has no controller of its own); the screen logs it and rebuilds its page.
        if ([NSProcessInfo.processInfo.arguments containsObject:@"-PreviewControllerChange"])
            dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 2 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
                [NSNotificationCenter.defaultCenter postNotificationName:GCControllerDidConnectNotification object:nil];
            });
    }
}
- (UIInterfaceOrientationMask)supportedInterfaceOrientations {
    return argument(@"-PreviewPad") ? UIInterfaceOrientationMaskAll : UIInterfaceOrientationMaskLandscape;
}
- (BOOL)prefersStatusBarHidden { return YES; }
- (BOOL)prefersHomeIndicatorAutoHidden { return YES; }
#if PS4_IOS_HAVE_RESERVED_REGIONS
- (UIVerticalBarBehavior)preferredVerticalBarBehavior API_AVAILABLE(ios(27.1)) {
    return UIVerticalBarBehaviorDisabled; // as the game's view controller (ps4_ios_host.m)
}
#endif
@end

@interface PreviewSceneDelegate : UIResponder <UIWindowSceneDelegate>
@property(nonatomic, strong) UIWindow *window;
@end
@implementation PreviewSceneDelegate
- (void)scene:(UIScene *)scene willConnectToSession:(UISceneSession *)session options:(UISceneConnectionOptions *)options {
    (void)session;
    (void)options;
    self.window = [[UIWindow alloc] initWithWindowScene:(UIWindowScene *)scene];
    self.window.rootViewController = [PreviewGameController new];
    [self.window makeKeyAndVisible];
}
- (void)windowScene:(UIWindowScene *)windowScene didUpdateEffectiveGeometry:(UIWindowSceneGeometry *)previous {
    fprintf(stderr, "[preview] scene geometry %.0fx%.0f pt (was %.0fx%.0f), screen %.0fx%.0f pt\n",
            windowScene.effectiveGeometry.coordinateSpace.bounds.size.width,
            windowScene.effectiveGeometry.coordinateSpace.bounds.size.height, previous.coordinateSpace.bounds.size.width,
            previous.coordinateSpace.bounds.size.height, windowScene.screen.bounds.size.width,
            windowScene.screen.bounds.size.height);
    UIView *view = self.window.rootViewController.view; // as the host: lay out now and again a moment later
    [view setNeedsLayout];
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC / 2), dispatch_get_main_queue(), ^{
        [view setNeedsLayout];
    });
}
@end

@interface PreviewAppDelegate : UIResponder <UIApplicationDelegate>
@end
@implementation PreviewAppDelegate
- (UISceneConfiguration *)application:(UIApplication *)application
    configurationForConnectingSceneSession:(UISceneSession *)session
                                   options:(UISceneConnectionOptions *)options {
    (void)application;
    (void)options;
    UISceneConfiguration *config = [[UISceneConfiguration alloc] initWithName:@"Default" sessionRole:session.role];
    config.delegateClass = PreviewSceneDelegate.class;
    return config;
}
@end

int main(int argc, char *argv[]) {
    @autoreleasepool {
        return UIApplicationMain(argc, argv, nil, NSStringFromClass(PreviewAppDelegate.class));
    }
}
