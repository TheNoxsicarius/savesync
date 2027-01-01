#include <jni.h>
#include <stdio.h>
#include "savesync.h"

typedef struct { JNIEnv *env; jobject hooks; } ctx;

static ss_action on_conflict(void *user, const char *key, ss_manifest *local, ss_manifest *hub) {
    ctx *c = user;
    char msg[256];
    snprintf(msg, sizeof msg, "%s\nThis device: %zu file(s)\nHub: v%u, %zu file(s), from %s",
             key, local->n, (unsigned)hub->version, hub->n, hub->device);
    jclass k = (*c->env)->GetObjectClass(c->env, c->hooks);
    jmethodID m = (*c->env)->GetMethodID(c->env, k, "conflict", "(Ljava/lang/String;)I");
    return (ss_action)(*c->env)->CallIntMethod(c->env, c->hooks, m, (*c->env)->NewStringUTF(c->env, msg));
}

static int after_pull(void *user, const char *work) {
    ctx *c = user;
    (void)work;
    jclass k = (*c->env)->GetObjectClass(c->env, c->hooks);
    jmethodID m = (*c->env)->GetMethodID(c->env, k, "writeBack", "()Z");
    return (*c->env)->CallBooleanMethod(c->env, c->hooks, m) ? SS_OK : SS_ERR_IO;
}

/* args: host, port, token, device, key, work dir, state dir */
JNIEXPORT jstring JNICALL Java_dev_savesync_android_Syncer_nativeSync(
        JNIEnv *env, jclass cls, jobjectArray args, jobject hooks) {
    const char *a[7];
    jstring s[7];
    char out[192];
    (void)cls;
    for (int i = 0; i < 7; i++) {
        s[i] = (*env)->GetObjectArrayElement(env, args, i);
        a[i] = (*env)->GetStringUTFChars(env, s[i], NULL);
    }
    ss_http_cfg http = {0};
    snprintf(http.host, sizeof http.host, "%s", a[0]);
    snprintf(http.port, sizeof http.port, "%s", a[1]);
    snprintf(http.token, sizeof http.token, "%s", a[2]);
    ss_transport t = ss_http_transport(&http);
    ctx c = {env, hooks};
    ss_config cfg = {0};
    cfg.device = a[3];
    cfg.keep_backups = 3;
    cfg.user = &c;
    cfg.on_conflict = on_conflict;
    cfg.after_pull = after_pull;
    ss_result r;
    int rc = ss_sync_title(&t, &cfg, a[4], a[5], a[6], &r);
    if (rc != SS_OK) snprintf(out, sizeof out, "%s", ss_strerror(rc));
    else snprintf(out, sizeof out, "OK, v%u, %zu up, %zu down", (unsigned)r.version, r.files_up, r.files_down);
    for (int i = 0; i < 7; i++) (*env)->ReleaseStringUTFChars(env, s[i], a[i]);
    return (*env)->NewStringUTF(env, out);
}
