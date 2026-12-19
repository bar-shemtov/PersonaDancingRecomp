// SPDX-License-Identifier: GPL-2.0-only
// Linux dialogs for the translated guest. Common error codes and system message
// IDs follow shadPS4 c9018ee, libraries/system and libraries/save_data/dialog.
#include <SDL3/SDL.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "recomp_context.h"
#include "ps4_dialog.h"
// ps4_dialog.h defines the shared types without setting the other headers' guard.
#define ORBIS_COMMON_DIALOG_TYPES_DEFINED
#include "ps4_error_dialog.h"
#include "ps4_savedata_dialog.h"

enum {
    NOT_INITIALIZED = 0x80b80001u, ALREADY_COMMON = 0x80b80002u,
    ALREADY_INITIALIZED = 0x80b80004u, NOT_FINISHED = 0x80b80005u,
    INVALID_STATE = 0x80b80006u, BUSY = 0x80b80008u, NO_MEMORY = 0x80b80009u,
    INVALID_PARAM = 0x80b8000au, NOT_RUNNING = 0x80b8000bu,
    NULL_ARG = 0x80b8000du, UI_ERROR = 0x80b8000eu, UNSUPPORTED = 0x80b8000fu,
};

typedef enum { MESSAGE, SAVE, ERROR_DIALOG } Kind;

// Dialog parameters hold guest addresses, including nested pointers. Translate
// each one through the guest window instead of dereferencing it natively.
static uint8_t *mem_base;

static const void *guest(const void *address) {
    return address ? mem_base + (uintptr_t)address : NULL;
}

typedef struct {
    Kind kind;
    int mode;
    void *user_data; // opaque guest value, never dereferenced
    char text[2048], first[128], second[128];
    bool focus_second, cancel_second, error;
} Prompt;

// The callback owns its prompt until the native dialog returns. Never retain
// guest pointers to text or block a guest status poll on the SDL main thread.
static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
static bool initialized;
static OrbisCommonDialogStatus status[3];
static Prompt *active;
static OrbisMsgDialogResult message_result;
static OrbisSaveDataDialogResult save_result;
static int32_t ui_error;

static bool used(void) {
    return status[MESSAGE] || status[SAVE] || status[ERROR_DIALOG];
}

int32_t sceCommonDialogInitialize(void) {
    pthread_mutex_lock(&mutex);
    int32_t rc = initialized ? ALREADY_COMMON : 0;
    initialized = true;
    pthread_mutex_unlock(&mutex);
    return rc;
}

bool sceCommonDialogIsUsed(void) {
    pthread_mutex_lock(&mutex);
    bool value = used();
    pthread_mutex_unlock(&mutex);
    return value;
}

static int32_t initialize(Kind kind) {
    pthread_mutex_lock(&mutex);
    int32_t rc = 0;
    if (!initialized) rc = NOT_INITIALIZED;
    else if (status[kind]) rc = ALREADY_INITIALIZED;
    else if (used()) rc = BUSY;
    else status[kind] = ORBIS_COMMON_DIALOG_STATUS_INITIALIZED;
    pthread_mutex_unlock(&mutex);
    return rc;
}

static OrbisCommonDialogStatus get_status(Kind kind) {
    pthread_mutex_lock(&mutex);
    OrbisCommonDialogStatus value = status[kind];
    pthread_mutex_unlock(&mutex);
    return value;
}

static int32_t terminate(Kind kind) {
    pthread_mutex_lock(&mutex);
    if (active && active->kind == kind) active = NULL;
    status[kind] = ORBIS_COMMON_DIALOG_STATUS_NONE;
    pthread_mutex_unlock(&mutex);
    return 0;
}

static void finish(Prompt *prompt, int button, int32_t error) {
    bool cancel = button < 1 || (button == 2 && prompt->cancel_second);
    int result = cancel ? ORBIS_COMMON_DIALOG_RESULT_USER_CANCELED : ORBIS_COMMON_DIALOG_RESULT_OK;
    if (cancel) button = 0;
    if (prompt->kind == MESSAGE) {
        message_result = (OrbisMsgDialogResult){.mode = prompt->mode, .result = result, .buttonId = button};
    } else if (prompt->kind == SAVE) {
        save_result = (OrbisSaveDataDialogResult){.mode = prompt->mode, .result = result,
                                                .buttonId = button, .userData = prompt->user_data};
    }
    ui_error = error;
    status[prompt->kind] = ORBIS_COMMON_DIALOG_STATUS_FINISHED;
    active = NULL;
}

static void SDLCALL show(void *arg) {
    Prompt *prompt = arg;
    pthread_mutex_lock(&mutex);
    bool pending = active == prompt;
    pthread_mutex_unlock(&mutex);
    if (pending) {
        SDL_MessageBoxButtonData buttons[] = {
            {prompt->focus_second ? 0 : SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, prompt->first},
            {prompt->focus_second ? SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT : 0, 2, prompt->second}
        };
        if (prompt->cancel_second) buttons[1].flags |= SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT;
        SDL_MessageBoxData box = {
            .flags = prompt->error ? SDL_MESSAGEBOX_ERROR : SDL_MESSAGEBOX_INFORMATION,
            .window = SDL_GetKeyboardFocus(),
            .title = prompt->kind == SAVE ? "Save data" : prompt->error ? "Game error" : "Message",
            .message = prompt->text, .numbuttons = prompt->second[0] ? 2 : 1, .buttons = buttons
        };
        int button = -1;
        bool ok = SDL_ShowMessageBox(&box, &button);
        if (!ok) fprintf(stderr, "[dialog] SDL_ShowMessageBox failed: %s\n", SDL_GetError());
        pthread_mutex_lock(&mutex);
        if (active == prompt) finish(prompt, ok ? button : -1, ok ? 0 : UI_ERROR);
        pthread_mutex_unlock(&mutex);
    }
    free(prompt);
}

static int32_t open_prompt(const Prompt *source) {
    Prompt *prompt = malloc(sizeof(*prompt));
    if (!prompt) return NO_MEMORY;
    *prompt = *source;
    pthread_mutex_lock(&mutex);
    Kind kind = source->kind;
    if (status[kind] != ORBIS_COMMON_DIALOG_STATUS_INITIALIZED &&
        status[kind] != ORBIS_COMMON_DIALOG_STATUS_FINISHED) {
        pthread_mutex_unlock(&mutex);
        free(prompt);
        return INVALID_STATE;
    }
    status[kind] = ORBIS_COMMON_DIALOG_STATUS_RUNNING;
    active = prompt;
    pthread_mutex_unlock(&mutex);
    fprintf(stderr, "[dialog] kind=%d mode=%d awaiting input\n", kind, source->mode);
    if (SDL_RunOnMainThread(show, prompt, false)) return 0;
    fprintf(stderr, "[dialog] SDL dispatch failed: %s\n", SDL_GetError());
    pthread_mutex_lock(&mutex);
    if (active == prompt) finish(prompt, -1, UI_ERROR);
    pthread_mutex_unlock(&mutex);
    free(prompt);
    return UI_ERROR;
}

int32_t sceMsgDialogClose(void) {
    pthread_mutex_lock(&mutex);
    int32_t rc = NOT_RUNNING;
    if (active && active->kind == MESSAGE) {
        finish(active, -1, 0);
        rc = 0;
    }
    pthread_mutex_unlock(&mutex);
    return rc;
}

static int32_t unsupported(const char *what, unsigned value) {
    fprintf(stderr, "[dialog] unsupported %s %u\n", what, value);
    return UNSUPPORTED;
}

static bool copy_text(char *out, size_t capacity, const char *src) {
    if (!src) return false;
    size_t len = strnlen(src, capacity);
    if (len == capacity) return false;
    memcpy(out, src, len + 1);
    return true;
}

int32_t sceMsgDialogOpen(const OrbisMsgDialogParam *param) {
    if (!param) return NULL_ARG;
    Prompt prompt = {.kind = MESSAGE, .mode = param->mode, .first = "OK"};
    if (param->mode == ORBIS_MSG_DIALOG_MODE_SYSTEM_MSG) {
        if (!param->sysMsgParam) return NULL_ARG;
        uint32_t type;
        memcpy(&type, guest(param->sysMsgParam), sizeof(type));
        const char *text;
        switch (type) {
        case 0: text = "No products are available."; break;
        case 1: text = "Account restrictions prevent chat."; break;
        case 2: text = "Account restrictions prevent access to user-generated content."; break;
        case 4: text = "No camera is connected."; break;
        case 5: text = "Your profile picture and name will not be shared."; break;
        default: return unsupported("system message", type);
        }
        strcpy(prompt.text, text);
    } else if (param->mode == ORBIS_MSG_DIALOG_MODE_USER_MSG) {
        const OrbisMsgDialogUserMessageParam *user = guest(param->userMsgParam);
        if (!user || !copy_text(prompt.text, sizeof(prompt.text), guest(user->msg))) return INVALID_PARAM;
        switch (user->buttonType) {
        case ORBIS_MSG_DIALOG_BUTTON_TYPE_OK: break;
        case ORBIS_MSG_DIALOG_BUTTON_TYPE_YESNO:
        case ORBIS_MSG_DIALOG_BUTTON_TYPE_YESNO_FOCUS_NO:
            strcpy(prompt.first, "Yes");
            strcpy(prompt.second, "No");
            prompt.focus_second = user->buttonType == ORBIS_MSG_DIALOG_BUTTON_TYPE_YESNO_FOCUS_NO;
            break;
        case ORBIS_MSG_DIALOG_BUTTON_TYPE_OK_CANCEL:
        case ORBIS_MSG_DIALOG_BUTTON_TYPE_OK_CANCEL_FOCUS_CANCEL:
            strcpy(prompt.second, "Cancel");
            prompt.cancel_second = true;
            prompt.focus_second = user->buttonType == ORBIS_MSG_DIALOG_BUTTON_TYPE_OK_CANCEL_FOCUS_CANCEL;
            break;
        case ORBIS_MSG_DIALOG_BUTTON_TYPE_2BUTTONS: {
            const OrbisMsgDialogButtonsParam *labels = guest(user->buttonsParam);
            if (!labels ||
                !copy_text(prompt.first, sizeof(prompt.first), guest(labels->msg1)) ||
                !copy_text(prompt.second, sizeof(prompt.second), guest(labels->msg2)) ||
                !prompt.first[0] || !prompt.second[0]) return INVALID_PARAM;
            break;
        }
        default: return unsupported("button type", user->buttonType);
        }
    } else return unsupported("message mode", param->mode);
    return open_prompt(&prompt);
}

int32_t sceErrorDialogOpen(const OrbisErrorDialogParam *param) {
    if (!param) return NULL_ARG;
    Prompt prompt = {.kind = ERROR_DIALOG, .error = true, .first = "OK"};
    snprintf(prompt.text, sizeof(prompt.text), "Game error 0x%08x", (unsigned)param->errorCode);
    fprintf(stderr, "[dialog] %s\n", prompt.text);
    return open_prompt(&prompt);
}

int32_t sceSaveDataDialogOpen(const OrbisSaveDataDialogParam *param) {
    if (!param) return NULL_ARG;
    if (param->mode != ORBIS_SAVE_DATA_DIALOG_MODE_SYSTEM_MSG) return unsupported("save mode", param->mode);
    if (!param->sysMsgParam) return NULL_ARG;
    uint32_t type;
    memcpy(&type, guest(param->sysMsgParam), sizeof(type));
    Prompt prompt = {.kind = SAVE, .mode = param->mode, .first = "OK", .user_data = param->userData};
    switch (type) {
    case 1: strcpy(prompt.text, "No saved data was found."); break;
    case 2:
    case 3:
        if (type == 3) strcpy(prompt.text, "Overwrite existing saved data?");
        else if (param->dispType == 1) strcpy(prompt.text, "Save your progress?");
        else if (param->dispType == 2) strcpy(prompt.text, "Load this saved data?");
        else if (param->dispType == 3) strcpy(prompt.text, "Delete this saved data?");
        else return unsupported("save operation", param->dispType);
        strcpy(prompt.first, "Yes");
        strcpy(prompt.second, "No");
        prompt.focus_second = true;
        break;
    case 4:
    case 8: strcpy(prompt.text, "There is not enough space for saved data."); break;
    case 6: strcpy(prompt.text, "The saved data is corrupted."); break;
    case 7: strcpy(prompt.text, "The save data operation is complete."); break;
    default: return unsupported("save system message", type);
    }
    return open_prompt(&prompt);
}

#define DIALOG_API(name, kind) \
    int32_t name##Initialize(void) { return initialize(kind); } \
    int32_t name##Terminate(void) { return terminate(kind); } \
    OrbisCommonDialogStatus name##GetStatus(void) { return get_status(kind); } \
    OrbisCommonDialogStatus name##UpdateStatus(void) { return get_status(kind); }

DIALOG_API(sceMsgDialog, MESSAGE)
DIALOG_API(sceErrorDialog, ERROR_DIALOG)
DIALOG_API(sceSaveDataDialog, SAVE)

#define DIALOG_RESULT(name, kind, value) \
    int32_t sce##name##GetResult(Orbis##name##Result *out) { \
        if (!out) return NULL_ARG; \
        pthread_mutex_lock(&mutex); \
        int32_t rc = status[kind] == ORBIS_COMMON_DIALOG_STATUS_FINISHED ? ui_error : NOT_FINISHED; \
        if (!rc) memcpy(out, &value, sizeof(value)); \
        pthread_mutex_unlock(&mutex); \
        return rc; \
    }

DIALOG_RESULT(MsgDialog, MESSAGE, message_result)
DIALOG_RESULT(SaveDataDialog, SAVE, save_result)

// Guest ABI. Pointer arguments arrive as guest addresses in the SysV registers.
// Progress-bar calls stay unimplemented so a reached call stops with a diagnostic.
#define SHIM_VOID(name) \
    void shim_##name(GuestContext *ctx) { ctx->rax = (uint64_t)(int64_t)name(); SHIM_RETURN(); }
#define SHIM_PTR(name, type) \
    void shim_##name(GuestContext *ctx) { \
        mem_base = ctx->mem_base; \
        ctx->rax = (uint64_t)(int64_t)name((type *)guest((const void *)ctx->rdi)); \
        SHIM_RETURN(); \
    }

SHIM_VOID(sceCommonDialogInitialize)
SHIM_VOID(sceMsgDialogInitialize)
SHIM_VOID(sceMsgDialogUpdateStatus)
SHIM_VOID(sceMsgDialogGetStatus)
SHIM_VOID(sceMsgDialogClose)
SHIM_VOID(sceMsgDialogTerminate)
SHIM_VOID(sceErrorDialogInitialize)
SHIM_VOID(sceErrorDialogUpdateStatus)
SHIM_VOID(sceErrorDialogGetStatus)
SHIM_VOID(sceErrorDialogTerminate)
SHIM_VOID(sceSaveDataDialogInitialize)
SHIM_VOID(sceSaveDataDialogUpdateStatus)
SHIM_VOID(sceSaveDataDialogGetStatus)
SHIM_VOID(sceSaveDataDialogTerminate)
SHIM_PTR(sceMsgDialogOpen, const OrbisMsgDialogParam)
SHIM_PTR(sceMsgDialogGetResult, OrbisMsgDialogResult)
SHIM_PTR(sceErrorDialogOpen, const OrbisErrorDialogParam)
SHIM_PTR(sceSaveDataDialogOpen, const OrbisSaveDataDialogParam)
SHIM_PTR(sceSaveDataDialogGetResult, OrbisSaveDataDialogResult)

void shim_sceCommonDialogIsUsed(GuestContext *ctx) {
    ctx->rax = sceCommonDialogIsUsed() ? 1 : 0;
    SHIM_RETURN();
}
