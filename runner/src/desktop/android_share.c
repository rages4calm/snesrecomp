/* Hands a finished file to the player: a copy in Downloads (Android 10 and
 * later, no permission needed) and the system's share sheet. Written against
 * the Java API through JNI, so a port needs nothing in its Java or manifest. */
#include <jni.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "sdl_compat.h"
#include "snes_osd.h"

static bool failed(JNIEnv *e) {
  if (!(*e)->ExceptionCheck(e)) return false;
  (*e)->ExceptionDescribe(e);
  (*e)->ExceptionClear(e);
  return true;
}
/* Calls returning an object; NULL when anything went wrong. */
static jobject call(JNIEnv *e, jobject on, const char *name, const char *sig, const jvalue *args) {
  if (!on) return NULL;
  jclass c = (*e)->GetObjectClass(e, on);
  jmethodID m = (*e)->GetMethodID(e, c, name, sig);
  jobject r = m ? (*e)->CallObjectMethodA(e, on, m, args) : NULL;
  return failed(e) ? NULL : r;
}
static jobject call_static(JNIEnv *e, const char *cls, const char *name, const char *sig,
                           const jvalue *args) {
  jclass c = (*e)->FindClass(e, cls);
  jmethodID m = c ? (*e)->GetStaticMethodID(e, c, name, sig) : NULL;
  jobject r = m ? (*e)->CallStaticObjectMethodA(e, c, m, args) : NULL;
  return failed(e) ? NULL : r;
}
static jobject make(JNIEnv *e, const char *cls, const char *sig, const jvalue *args) {
  jclass c = (*e)->FindClass(e, cls);
  jmethodID m = c ? (*e)->GetMethodID(e, c, "<init>", sig) : NULL;
  jobject r = m ? (*e)->NewObjectA(e, c, m, args) : NULL;
  return failed(e) ? NULL : r;
}
static jobject text(JNIEnv *e, const char *t) { return (*e)->NewStringUTF(e, t); }

static bool copy_to(JNIEnv *e, jobject resolver, jobject uri, const char *path) {
  jobject pfd = call(e, resolver, "openFileDescriptor",
                     "(Landroid/net/Uri;Ljava/lang/String;)Landroid/os/ParcelFileDescriptor;",
                     (jvalue[]){{.l = uri}, {.l = text(e, "w")}});
  if (!pfd) return false;
  jmethodID detach = (*e)->GetMethodID(e, (*e)->GetObjectClass(e, pfd), "detachFd", "()I");
  const int fd = detach ? (*e)->CallIntMethod(e, pfd, detach) : -1;
  if (failed(e) || fd < 0) return false;
  FILE *in = fopen(path, "rb");
  bool ok = in != NULL;
  char buf[16384];
  for (size_t n; ok && (n = fread(buf, 1, sizeof(buf), in)) > 0;)
    for (size_t at = 0; ok && at < n;) {
      const ssize_t w = write(fd, buf + at, n - at);
      if (w <= 0) ok = false;
      else at += (size_t)w;
    }
  if (in) { ok = ok && !ferror(in); fclose(in); }
  return close(fd) == 0 && ok;
}

static bool share(JNIEnv *e, jobject activity, const char *path) {
  const char *name = strrchr(path, '/');
  name = name ? name + 1 : path;
  jobject resolver = call(e, activity, "getContentResolver", "()Landroid/content/ContentResolver;", NULL);
  jobject values = make(e, "android/content/ContentValues", "()V", NULL);
  jobject downloads = call_static(e, "android/net/Uri", "parse", "(Ljava/lang/String;)Landroid/net/Uri;",
                                  (jvalue[]){{.l = text(e, "content://media/external/downloads")}});
  if (!resolver || !values || !downloads) return false;
  jmethodID put = (*e)->GetMethodID(e, (*e)->GetObjectClass(e, values), "put",
                                    "(Ljava/lang/String;Ljava/lang/String;)V");
  if (failed(e) || !put) return false;
  (*e)->CallVoidMethod(e, values, put, text(e, "_display_name"), text(e, name));
  (*e)->CallVoidMethod(e, values, put, text(e, "mime_type"), text(e, "application/zip"));
  if (failed(e)) return false;
  jobject uri = call(e, resolver, "insert",
                     "(Landroid/net/Uri;Landroid/content/ContentValues;)Landroid/net/Uri;",
                     (jvalue[]){{.l = downloads}, {.l = values}});
  if (!uri || !copy_to(e, resolver, uri, path)) return false;

  jobject send = make(e, "android/content/Intent", "(Ljava/lang/String;)V",
                      (jvalue[]){{.l = text(e, "android.intent.action.SEND")}});
  (void)call(e, send, "setType", "(Ljava/lang/String;)Landroid/content/Intent;",
             (jvalue[]){{.l = text(e, "application/zip")}});
  (void)call(e, send, "putExtra", "(Ljava/lang/String;Landroid/os/Parcelable;)Landroid/content/Intent;",
             (jvalue[]){{.l = text(e, "android.intent.extra.STREAM")}, {.l = uri}});
  (void)call(e, send, "addFlags", "(I)Landroid/content/Intent;",
             (jvalue[]){{.i = 1}});   /* FLAG_GRANT_READ_URI_PERMISSION */
  jobject chooser = send ? call_static(e, "android/content/Intent", "createChooser",
      "(Landroid/content/Intent;Ljava/lang/CharSequence;)Landroid/content/Intent;",
      (jvalue[]){{.l = send}, {.l = text(e, "Send the report")}}) : NULL;
  jmethodID start = chooser ? (*e)->GetMethodID(e, (*e)->GetObjectClass(e, activity), "startActivity",
                                               "(Landroid/content/Intent;)V") : NULL;
  if (start) (*e)->CallVoidMethod(e, activity, start, chooser);
  (void)failed(e);   /* the copy in Downloads is there either way */
  return true;
}

void snesrecomp_android_share(const char *path) {
#if SNESRECOMP_SDL3
  JNIEnv *e = (JNIEnv *)SDL_GetAndroidJNIEnv();
  jobject activity = (jobject)SDL_GetAndroidActivity();
  const int sdk = SDL_GetAndroidSDKVersion();
#else
  JNIEnv *e = (JNIEnv *)SDL_AndroidGetJNIEnv();
  jobject activity = (jobject)SDL_AndroidGetActivity();
  const int sdk = SDL_GetAndroidSDKVersion();
#endif
  if (!e || !activity) return;
  bool ok = false;
  if (sdk >= 29 && (*e)->PushLocalFrame(e, 48) == 0) {
    ok = share(e, activity, path);
    (void)failed(e);
    (*e)->PopLocalFrame(e, NULL);
  }
  (*e)->DeleteLocalRef(e, activity);
  snes_osd_push(ok ? "The report is in Downloads" : "The report stays in the game's own folder", 5000);
}
