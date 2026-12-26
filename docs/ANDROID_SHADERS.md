# Picture filters on Android

The GLSL presets in `runner/assets/shaders` (CRT Soft, LCD Grid, Sharp, Warm
Composite, HQ2x/3x/4x, xBRZ) also run on Android, on OpenGL ES 3.

**Status:** all eight run on a Windows PC through ANGLE (OpenGL ES 3.0) and match
the desktop OpenGL picture except at its outermost edge: OpenGL ES 3.0 cannot
clamp to a border colour, so the edge pixel is repeated. The Android build
compiles and links for arm64 and x86_64. All eight presets ran correctly
on two real phones with a test picture ([Testing](#testing)); no game has been
tried on a phone yet.

## What the player gets

- No filter chosen: SDL draws the picture exactly as before.
- A filter chosen, in the settings menu or in `config.ini`: the host makes an
  OpenGL ES 3 context on the same window and draws through it.
- The device cannot run it: the plain picture stays, with a message on screen.
- Going back to NONE draws the plain picture through the same context; the next
  start uses SDL again.

RetroArch `.slangp` presets need desktop OpenGL and are not listed on Android.

## Adding it to a port

1. Set `.shader_supported = 1` in the `SnesDesktopHostGame`. A port that turns
   it off for Android has to stop doing that.
2. Put `assets/shaders/` (with `_passes/`, `_lut/` and `_licenses/`) in the
   game's data folder, the one `SNESRECOMP_DATA_DIR` names. Presets are read as
   ordinary files, not from inside the APK, so extract them at first start.
   `tools/build_android.py` leaves `assets/shaders/` out when it packs content.
3. Nothing else: `SNESRECOMP_GLES3_SHADERS` is ON for Android builds and links
   `GLESv3`. `-DSNESRECOMP_GLES3_SHADERS=OFF` builds without it.

A port may keep its own copy of `stb_image`: the engine's is private to its file.

To choose one in `config.ini`:

```ini
[Graphics]
Shader = assets/shaders/crt-soft.glslp
```

## Testing

A small test app drew a 1024x896 test picture through each preset on two real
phones (Firebase Test Lab, 2026-12-23). On both, every preset drew without a GL
error, and the filter survived leaving the app and coming back, turning the
phone, and a simulated lost context. Time per frame, picture only:

| Preset | Pixel 5 (Adreno 620, Android 11) | Galaxy A16 (Mali-G57 MC2, Android 15) |
|---|---|---|
| none | 1.0 ms | 3.5 ms |
| crt-soft | 1.3 ms | 3.9 ms |
| lcd-grid | 1.2 ms | 4.0 ms |
| warm-composite | 1.7 ms | 4.4 ms |
| sharp | 2.1 ms | 5.0 ms |
| HQ2x | 1.8 ms | 5.6 ms |
| HQ3x | 2.2 ms | 5.2 ms |
| HQ4x | 2.8 ms | 7.7 ms |
| xBRZ | 6.6 ms | 12.0 ms |

A 60 fps frame is 16.7 ms, so xBRZ leaves the game under 5 ms on a phone like
the A16. In a port, still try changing filters during play, and speed with HQ4x
and xBRZ.

On a PC, `tests/host/gles_present_test.c` runs every preset on ANGLE and saves
the pictures. A whole game can be built with the phone's presenters by passing
`-DSNESRECOMP_GLES3_SHADERS=ON`, `SNESRECOMP_GLES3_INCLUDE_DIR` (a folder with
`GLES3/gl3.h`) and `SNESRECOMP_GLES3_LIBRARY` (an import library for
`libGLESv2.dll`). Run it with `SDL_OPENGL_ES_DRIVER=1`,
`SDL_VIDEO_FORCE_EGL=1` and `Renderer = opengles2`.
