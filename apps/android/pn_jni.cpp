/* SPDX-License-Identifier: GPL-3.0-or-later */
/* JNI bridge between the Kotlin UI and the pn-hybrid native runtime.
 *
 * One shared library carries:
 *   - the dispatcher + reference fallback interpreter (pnrt/pn_interp)
 *   - the recompiled blocks of the user's project (generated/pn_blocks.s)
 *   - the Vulkan GS surface (gs_vulkan.c) with the upscaler/MSAA chain
 *
 * Threading model: the EE runs on a dedicated native thread; the renderer
 * runs on the UI/render thread. The EE thread never touches Vulkan.
 */
#include <jni.h>
#include <android/log.h>
#include <android/native_window.h>
#include <android/native_window_jni.h>

#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <unistd.h>

#include <atomic>   /* std::atomic_int: stdatomic.h alone is not portable
                       across NDK libc++ configurations */

#include "gs_vulkan.h"
#include "pnrt/pn_disc.h"
#include "pnrt/pnrt.h"

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "pnhybrid", __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "pnhybrid", __VA_ARGS__)

static pthread_t g_ee_thread;
static std::atomic_int g_ee_run(0);
static pn_ee_state* g_state = 0;
static uint8_t* g_ram = 0;       /* 16-byte aligned, 32 MB */
static uint8_t* g_scratch = 0;

/* the installed disc image: mmap'd from the app's files dir, kept mapped
 * for the lifetime of the process (the fallback core reads it at will). */
static uint8_t* g_disc_map = 0;
static uint64_t g_disc_map_len = 0;

/* --- EE execution thread ------------------------------------------------- */
static void* ee_thread_main(void*) {
  pnrt_set_fallback(g_state, pnrt_interp_fallback, "interp");
  uint32_t entry = (uint32_t)pn_entry;
  if (entry == 0) {
    LOGI("no EE program embedded (placeholder project): EE thread idle");
    return 0;
  }
  pnrt_load_image(g_state);
  pnrt_set_entry(g_state, entry);
  int rc = pnrt_run(g_state, 0x40000000ull);
  LOGI("EE halted: exit=0x%x mailbox=0x%x native_blocks=%u fallback_blocks=%u",
       rc, pnrt_get_mailbox(g_state),
       pnrt_get_native_blocks(g_state), pnrt_get_fallback_blocks(g_state));
  return 0;
}

static void ensure_started() {
  if (g_ee_run.load()) return;
  if (!g_state) {
    g_ram = (uint8_t*)aligned_alloc(16, PNRT_RAM_SIZE);
    g_scratch = (uint8_t*)calloc(1, PNRT_SCRATCH_SIZE);
    g_state = (pn_ee_state*)calloc(1, sizeof(pn_ee_state));
    pnrt_init(g_state, g_ram, g_scratch);
  }
  g_ee_run.store(1);
  pthread_create(&g_ee_thread, 0, ee_thread_main, 0);
}

/* --- JNI surface ---------------------------------------------------------- */
extern "C" {

JNIEXPORT jboolean JNICALL
Java_com_pnhybrid_app_HybridBridge_nativeInstallDisc(JNIEnv* env, jobject,
                                                   jstring jpath) {
  const char* path = env->GetStringUTFChars(jpath, nullptr);
  if (!path) return JNI_FALSE;
  int fd = open(path, O_RDONLY);
  if (fd < 0) {
    LOGE("disc: cannot open %s", path);
    env->ReleaseStringUTFChars(jpath, path);
    return JNI_FALSE;
  }
  off_t len = lseek(fd, 0, SEEK_END);
  env->ReleaseStringUTFChars(jpath, path);
  if (len < 17ll * 2048) {
    LOGE("disc: image too small (%lld bytes)", (long long)len);
    close(fd);
    return JNI_FALSE;
  }
  void* m = mmap(nullptr, (size_t)len, PROT_READ, MAP_PRIVATE, fd, 0);
  close(fd);
  if (m == MAP_FAILED) {
    LOGE("disc: mmap failed (%lld bytes)", (long long)len);
    return JNI_FALSE;
  }
  if (pnrt_install_disc((const uint8_t*)m, (uint64_t)len) != PN_DISC_OK) {
    LOGE("disc: not a valid ISO9660 image");
    munmap(m, (size_t)len);
    return JNI_FALSE;
  }
  g_disc_map = (uint8_t*)m;
  g_disc_map_len = (uint64_t)len;
  const pn_disc* d = pnrt_disc_get();
  char boot[128] = {0};
  int brc = pn_disc_boot((pn_disc*)d, boot, sizeof boot);
  LOGI("disc installed: volume='%s' units=%llu boot=%s (rc=%d)",
       d->volume_id, (unsigned long long)d->units, boot, brc);
  return JNI_TRUE;
}

JNIEXPORT jboolean JNICALL
Java_com_pnhybrid_app_HybridBridge_nativeInit(JNIEnv*, jobject) {
  ensure_started();
  return JNI_TRUE;
}

JNIEXPORT void JNICALL
Java_com_pnhybrid_app_HybridBridge_nativeSetSurface(JNIEnv* env, jobject,
                                                    jobject surface) {
  ANativeWindow* win = ANativeWindow_fromSurface(env, surface);
  if (!win) { LOGE("no ANativeWindow"); return; }
  int ok = gsvk_init(win);
  if (ok != 0) LOGE("gsvk_init failed: %d", ok);
  ANativeWindow_release(win);
}

JNIEXPORT void JNICALL
Java_com_pnhybrid_app_HybridBridge_nativeRenderFrame(JNIEnv*, jobject) {
  gsvk_render_frame();
}

JNIEXPORT void JNICALL
Java_com_pnhybrid_app_HybridBridge_nativeSurfaceDestroyed(JNIEnv*, jobject) {
  gsvk_destroy();
}

JNIEXPORT void JNICALL
Java_com_pnhybrid_app_HybridBridge_nativeSetRenderScale(JNIEnv*, jobject,
                                                        jint scale) {
  gsvk_set_scale(scale);       /* 1..4: internal GS resolution multiplier */
}

JNIEXPORT void JNICALL
Java_com_pnhybrid_app_HybridBridge_nativeSetMSAA(JNIEnv*, jobject, jint msaa) {
  gsvk_set_msaa(msaa);         /* 1, 2 or 4 samples */
}

JNIEXPORT void JNICALL
Java_com_pnhybrid_app_HybridBridge_nativeInput(JNIEnv*, jobject, jint pad,
                                               jfloat lx, jfloat ly,
                                               jfloat rx, jfloat ry) {
  (void)pad; (void)lx; (void)ly; (void)rx; (void)ry;
  /* routed to the IOP controller emulation module; with the Play! adapter
     enabled this feeds its PAD handler (see docs/ADAPTERS.md). v1 stub. */
}

JNIEXPORT jintArray JNICALL
Java_com_pnhybrid_app_HybridBridge_nativeStats(JNIEnv* env, jobject) {
  jint arr[5];
  arr[0] = g_state ? (jint)pnrt_get_native_blocks(g_state) : 0;
  arr[1] = g_state ? (jint)pnrt_get_fallback_blocks(g_state) : 0;
  arr[2] = g_state ? (jint)g_state->cycles : 0;
  arr[3] = g_state ? (jint)pnrt_get_exit(g_state) : 0;
  arr[4] = g_state ? (jint)pnrt_get_mailbox(g_state) : 0;
  jintArray out = env->NewIntArray(5);
  env->SetIntArrayRegion(out, 0, 5, arr);
  return out;
}

}  /* extern "C" */
