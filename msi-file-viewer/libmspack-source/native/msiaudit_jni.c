#include <jni.h>
#include <android/log.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <stdarg.h>
#include "mspack.h"

#define TAG "MsiAuditNative"
#define MAX_ALLOC_BYTES (64LL * 1024 * 1024)
#define ERR_NOT_FOUND (-1001)
#define ERR_CANCELLED (-1002)
#define ERR_ARGS (-1003)
#define ERR_ALLOC_CAP (-1004)

static volatile int g_cancel = 0;

typedef struct {
    struct mspack_file base;
    int is_out;
    int64_t pos;
} CabFile;

typedef struct {
    struct mspack_system sys;
    int src_fd;
    const int64_t *ext_off;
    const int64_t *ext_len;
    int n_ext;
    int64_t total;
    int out_fd;
    int64_t written;
    int64_t cancel_after;
    int alloc_failed;
} CabCtx;

static long long g_alloc_bytes = 0;
static void *cap_alloc(size_t bytes) {
    if (bytes > MAX_ALLOC_BYTES) return NULL;
    long long cur = __atomic_add_fetch(&g_alloc_bytes, (long long)bytes, __ATOMIC_RELAXED);
    if (cur > MAX_ALLOC_BYTES) { __atomic_sub_fetch(&g_alloc_bytes, (long long)bytes, __ATOMIC_RELAXED); return NULL; }
    size_t *p = (size_t *)malloc(bytes + 16);
    if (!p) { __atomic_sub_fetch(&g_alloc_bytes, (long long)bytes, __ATOMIC_RELAXED); return NULL; }
    p[0] = bytes;
    return (void *)(p + 2);
}
static void cap_free(void *ptr) {
    if (!ptr) return;
    size_t *p = ((size_t *)ptr) - 2;
    __atomic_sub_fetch(&g_alloc_bytes, (long long)p[0], __ATOMIC_RELAXED);
    free(p);
}

static int read_at(CabCtx *c, int64_t pos, uint8_t *buf, int len) {
    int done = 0;
    if (pos < 0) return -1;
    if (pos >= c->total) return 0;
    if ((int64_t)len > c->total - pos) len = (int)(c->total - pos);
    while (done < len) {
        int64_t want = pos;
        int idx = -1;
        int64_t ext_start = 0;
        for (int i = 0; i < c->n_ext; i++) {
            if (want >= ext_start && want < ext_start + c->ext_len[i]) { idx = i; break; }
            ext_start += c->ext_len[i];
        }
        if (idx < 0) return -1;
        int64_t within = want - ext_start;
        int64_t avail = c->ext_len[idx] - within;
        int take = (avail < (len - done)) ? (int)avail : (len - done);
        ssize_t n = pread(c->src_fd, buf + done, take, c->ext_off[idx] + within);
        if (n <= 0) return -1;
        done += (int)n;
        pos += n;
    }
    return done;
}

/* We need the CabCtx pointer associated with each CabFile. Keep a back-pointer by embedding it in a bigger struct. */
typedef struct {
    CabFile f;
    CabCtx *ctx;
    int owned_fd;
} CabFileEx;

static void sys_close(struct mspack_file *file) {
    CabFileEx *fx = (CabFileEx *)file;
    if (fx->owned_fd >= 0) { close(fx->owned_fd); fx->owned_fd = -1; }
    free(file);
}
static int sys_read2(struct mspack_file *file, void *buffer, int bytes) {
    CabFileEx *fx = (CabFileEx *)file;
    if (fx->f.is_out) return -1;
    if (g_cancel) return -1;
    int n = read_at(fx->ctx, fx->f.pos, (uint8_t *)buffer, bytes);
    if (n < 0) return -1;
    fx->f.pos += n;
    return n;
}
static int sys_write2(struct mspack_file *file, void *buffer, int bytes) {
    CabFileEx *fx = (CabFileEx *)file;
    CabCtx *c = fx->ctx;
    if (g_cancel) return -1;
    if (c->cancel_after > 0 && c->written + bytes > c->cancel_after) return -1;
    int fd = fx->owned_fd >= 0 ? fx->owned_fd : c->out_fd;
    int off = 0;
    while (off < bytes) {
        ssize_t n = write(fd, (uint8_t *)buffer + off, bytes - off);
        if (n < 0) { if (errno == EINTR) continue; return -1; }
        off += (int)n;
    }
    c->written += bytes;
    return bytes;
}
static int sys_seek2(struct mspack_file *file, off_t offset, int mode) {
    CabFileEx *fx = (CabFileEx *)file;
    if (fx->f.is_out) return -1;
    CabCtx *c = fx->ctx;
    int64_t np;
    if (mode == MSPACK_SYS_SEEK_START) np = offset;
    else if (mode == MSPACK_SYS_SEEK_CUR) np = fx->f.pos + offset;
    else if (mode == MSPACK_SYS_SEEK_END) np = c->total + offset;
    else return -1;
    if (np < 0 || np > c->total) return -1;
    fx->f.pos = np;
    return 0;
}
static off_t sys_tell2(struct mspack_file *file) {
    CabFileEx *fx = (CabFileEx *)file;
    return (off_t)fx->f.pos;
}
static void sys_message(struct mspack_file *file, const char *format, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, format);
    vsnprintf(buf, sizeof(buf), format, ap);
    va_end(ap);
    __android_log_print(ANDROID_LOG_WARN, TAG, "%s", buf);
}
static void *sys_alloc(struct mspack_system *self, size_t bytes) {
    (void)self;
    return cap_alloc(bytes);
}
static void sys_free(void *ptr) { cap_free(ptr); }
static void sys_copy(void *src, void *dest, size_t bytes) { memcpy(dest, src, bytes); }

static struct mspack_file *sys_open2(struct mspack_system *self, const char *filename, int mode) {
    CabCtx *c = (CabCtx *)self;
    CabFileEx *fx = (CabFileEx *)calloc(1, sizeof(CabFileEx));
    if (!fx) return NULL;
    fx->f.is_out = (mode != MSPACK_SYS_OPEN_READ);
    fx->f.pos = 0;
    fx->ctx = c;
    fx->owned_fd = -1;
    if (fx->f.is_out) {
        if (!filename) { free(fx); return NULL; }
        int ofd = open(filename, O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (ofd < 0) { free(fx); return NULL; }
        fx->owned_fd = ofd;
    }
    return (struct mspack_file *)fx;
}

JNIEXPORT void JNICALL Java_com_coobbi_msifileviewer_core_NativeCab_nativeResetCancel(JNIEnv *env, jclass cls) {
    (void)env; (void)cls; g_cancel = 0;
}
JNIEXPORT void JNICALL Java_com_coobbi_msifileviewer_core_NativeCab_nativeRequestCancel(JNIEnv *env, jclass cls) {
    (void)env; (void)cls; g_cancel = 1;
}

JNIEXPORT jintArray JNICALL Java_com_coobbi_msifileviewer_core_NativeCab_nativeExtractBatch(
        JNIEnv *env, jclass cls, jint srcFd, jlongArray jOff, jlongArray jLen,
        jobjectArray jNames, jobjectArray jOutPaths, jint cancelAfterBytes) {
    (void)cls;
    jsize nExt = (*env)->GetArrayLength(env, jOff);
    jsize nNames = (*env)->GetArrayLength(env, jNames);
    jintArray result = (*env)->NewIntArray(env, nNames);
    if (!result) return NULL;
    jlong *off = (*env)->GetLongArrayElements(env, jOff, NULL);
    jlong *len = (*env)->GetLongArrayElements(env, jLen, NULL);
    if (!off || !len) {
        if (off) (*env)->ReleaseLongArrayElements(env, jOff, off, JNI_ABORT);
        if (len) (*env)->ReleaseLongArrayElements(env, jLen, len, JNI_ABORT);
        close(srcFd);
        return result;
    }
    int64_t total = 0;
    for (int i = 0; i < nExt; i++) total += len[i];
    CabCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.src_fd = srcFd;
    ctx.ext_off = off;
    ctx.ext_len = len;
    ctx.n_ext = nExt;
    ctx.total = total;
    ctx.cancel_after = cancelAfterBytes;
    ctx.sys.open = sys_open2;
    ctx.sys.close = sys_close;
    ctx.sys.read = sys_read2;
    ctx.sys.write = sys_write2;
    ctx.sys.seek = sys_seek2;
    ctx.sys.tell = sys_tell2;
    ctx.sys.message = sys_message;
    ctx.sys.alloc = sys_alloc;
    ctx.sys.free = sys_free;
    ctx.sys.copy = sys_copy;
    ctx.sys.null_ptr = NULL;

    g_cancel = 0;
    int *res = (int *)calloc((size_t)(nNames > 0 ? nNames : 1), sizeof(int));
    struct mscab_decompressor *cabd = mspack_create_cab_decompressor(&ctx.sys);
    if (!cabd) {
        for (int i = 0; i < nNames; i++) res[i] = MSPACK_ERR_NOMEMORY;
    } else {
        struct mscabd_cabinet *cab = cabd->open(cabd, "cab");
        if (!cab) {
            int err = cabd->last_error(cabd);
            for (int i = 0; i < nNames; i++) res[i] = err ? -err : MSPACK_ERR_READ;
        } else {
            for (int i = 0; i < nNames; i++) {
                if (g_cancel) { res[i] = ERR_CANCELLED; continue; }
                jstring js = (jstring)(*env)->GetObjectArrayElement(env, jNames, i);
                const char *name = js ? (*env)->GetStringUTFChars(env, js, NULL) : NULL;
                struct mscabd_file *f = NULL;
                for (struct mscabd_file *it = cab->files; it; it = it->next) {
                    if (name && !strcmp(it->filename, name)) { f = it; break; }
                }
                if (!f) {
                    res[i] = ERR_NOT_FOUND;
                } else {
                    jstring jp = (jstring)(*env)->GetObjectArrayElement(env, jOutPaths, i);
                    const char *outPath = jp ? (*env)->GetStringUTFChars(env, jp, NULL) : NULL;
                    ctx.out_fd = -1;
                    ctx.written = 0;
                    if (!outPath) {
                        res[i] = ERR_ARGS;
                    } else {
                        int e = cabd->extract(cabd, f, outPath);
                        if (g_cancel) res[i] = ERR_CANCELLED;
                        else if (e) res[i] = -e;
                        else res[i] = (int)ctx.written;
                    }
                    if (outPath) (*env)->ReleaseStringUTFChars(env, jp, outPath);
                    if (jp) (*env)->DeleteLocalRef(env, jp);
                }
                if (name) (*env)->ReleaseStringUTFChars(env, js, name);
                if (js) (*env)->DeleteLocalRef(env, js);
            }
            cabd->close(cabd, cab);
        }
        mspack_destroy_cab_decompressor(cabd);
    }
    (*env)->SetIntArrayRegion(env, result, 0, nNames, res);
    free(res);
    (*env)->ReleaseLongArrayElements(env, jOff, off, JNI_ABORT);
    (*env)->ReleaseLongArrayElements(env, jLen, len, JNI_ABORT);
    close(srcFd);
    return result;
}
