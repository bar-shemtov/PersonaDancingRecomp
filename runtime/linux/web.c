// SPDX-License-Identifier: GPL-2.0-only
// ps4_web on Linux (core/ps4_web.h), with the system's libcurl. It is opened when it is first needed, so that the game
// starts without it. The numbers are libcurl's ABI (curl/curl.h), which never change.
#include "ps4_web.h"

#include <dlfcn.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

enum { WRITEDATA = 10001, URL = 10002, POSTFIELDS = 10015, USERAGENT = 10018, HTTPHEADER = 10023, HEADERDATA = 10029,
       CUSTOMREQUEST = 10036, NOSIGNAL = 99, CONNECTTIMEOUT = 78, TIMEOUT = 13, WRITEFUNCTION = 20011,
       HEADERFUNCTION = 20079, POSTFIELDSIZE_LARGE = 30120, RESPONSE_CODE = 0x200002 };

typedef size_t (*Sink)(char *, size_t, size_t, void *);
static struct {
    void *(*init)(void);
    int (*setopt)(void *, int, ...);
    int (*perform)(void *);
    int (*getinfo)(void *, int, ...);
    void (*cleanup)(void *);
    const char *(*strerror)(int);
    void *(*append)(void *, const char *);
    void (*free_all)(void *);
} curl;
static int g_there;

static void open_curl(void) {
    static const char *const names[] = {"libcurl.so.4", "libcurl-gnutls.so.4"};
    void *library = NULL;
    for (int i = 0; i < 2 && !library; i++) library = dlopen(names[i], RTLD_NOW | RTLD_LOCAL);
    if (!library) return;
    int (*global)(long) = NULL;
    const struct { void *to; const char *name; } all[] = {
        {&global, "curl_global_init"}, {&curl.init, "curl_easy_init"}, {&curl.setopt, "curl_easy_setopt"},
        {&curl.perform, "curl_easy_perform"}, {&curl.getinfo, "curl_easy_getinfo"}, {&curl.cleanup, "curl_easy_cleanup"},
        {&curl.strerror, "curl_easy_strerror"}, {&curl.append, "curl_slist_append"}, {&curl.free_all, "curl_slist_free_all"}};
    for (size_t i = 0; i < sizeof all / sizeof all[0]; i++) {
        void *symbol = dlsym(library, all[i].name);
        if (!symbol) return;
        memcpy(all[i].to, &symbol, sizeof symbol);
    }
    g_there = !global(3); // CURL_GLOBAL_ALL
}

typedef struct { Ps4WebReply *reply; size_t most; } Answer;

static size_t on_body(char *data, size_t one, size_t count, void *user) {
    Answer *a = user;
    const size_t size = one * count;
    if (size > a->most - a->reply->size) return 0;
    uint8_t *grown = realloc(a->reply->body, a->reply->size + size + 1);
    if (!grown) return 0;
    memcpy(grown + a->reply->size, data, size);
    a->reply->body = grown, a->reply->size += size, grown[a->reply->size] = 0;
    return size;
}

static size_t on_header(char *data, size_t one, size_t count, void *user) {
    Answer *a = user;
    char line[128];
    const size_t size = one * count, kept = size < sizeof line - 1 ? size : sizeof line - 1;
    memcpy(line, data, kept), line[kept] = 0;
    if (!strncasecmp(line, "X-Version:", 10)) a->reply->version = atoll(line + 10);
    if (!strncasecmp(line, "X-Time:", 7)) a->reply->time = atoll(line + 7);
    return size;
}

int ps4_web(const Ps4WebRequest *r, Ps4WebReply *reply) {
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    memset(reply, 0, sizeof *reply);
    pthread_once(&once, open_curl);
    void *handle = g_there ? curl.init() : NULL;
    if (!handle) {
        snprintf(reply->error, sizeof reply->error, "cross-save needs libcurl, which this system does not have");
        return -1;
    }
    Answer answer = {reply, r->most};
    char line[512];
    void *headers = NULL;
    if (r->authorization) snprintf(line, sizeof line, "Authorization: %s", r->authorization), headers = curl.append(headers, line);
    if (r->after >= 0) snprintf(line, sizeof line, "X-After-Version: %lld", r->after), headers = curl.append(headers, line);
    if (r->body) headers = curl.append(headers, "Content-Type: application/octet-stream");
    headers = curl.append(headers, "Expect:");
    curl.setopt(handle, URL, r->url);
    curl.setopt(handle, USERAGENT, "PersonaDancing cross-save");
    curl.setopt(handle, HTTPHEADER, headers);
    curl.setopt(handle, NOSIGNAL, 1L);
    curl.setopt(handle, CONNECTTIMEOUT, 20L);
    curl.setopt(handle, TIMEOUT, 120L);
    if (r->body) {
        curl.setopt(handle, POSTFIELDSIZE_LARGE, (long long)r->size);
        curl.setopt(handle, POSTFIELDS, r->body);
    }
    curl.setopt(handle, CUSTOMREQUEST, r->method);
    curl.setopt(handle, WRITEFUNCTION, (Sink)on_body);
    curl.setopt(handle, WRITEDATA, &answer);
    curl.setopt(handle, HEADERFUNCTION, (Sink)on_header);
    curl.setopt(handle, HEADERDATA, &answer);
    const int rc = curl.perform(handle);
    long status = 0;
    curl.getinfo(handle, RESPONSE_CODE, &status);
    curl.cleanup(handle);
    curl.free_all(headers);
    if (!rc && !reply->body) reply->body = calloc(1, 1);
    if (rc || !reply->body) {
        snprintf(reply->error, sizeof reply->error, "%s", rc ? curl.strerror(rc) : "no memory");
        free(reply->body), reply->body = NULL, reply->size = 0;
        return -1;
    }
    reply->status = (int)status;
    return 0;
}
