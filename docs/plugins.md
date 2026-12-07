# Video effect plug-ins

Vela loads third-party video effects from shared libraries through a small, stable C ABI. A plug-in
effect behaves like a built-in one: it is listed in the Effects browser and the Inspector's "Add Effect"
menu, its parameters get the usual slider / spin box / keyframe rows, it is saved in projects, and preview,
export, the render queue and the CLI all render it through the same code path.

- Header: `src/media/include/vela/media/PluginApi.h` (C, no dependencies besides `<stdint.h>`).
- Loader: `src/media/include/vela/media/Plugins.h` (`loadPluginsFrom`, `loadPlugin`, `registerPluginEffect`).
- Example: `examples/plugins/invert/invert.c` (built by CMake option `VELA_BUILD_EXAMPLE_PLUGINS`, ON by
  default, into `<build>/example-plugins/`; the tests load it from there).

## Where plug-ins are loaded from

At startup, before any window or renderer exists, Vela loads every library with the platform suffix
(`.dll` on Windows, `.dylib` on macOS, `.so` on Linux) from, in this order:

1. `plugins/` next to the executable (`Vela.exe`, or `Vela.app/Contents/MacOS/` on macOS);
2. `plugins/` in the per-user application data folder
   (Windows `%APPDATA%\Vela\Vela\plugins`, macOS `~/Library/Application Support/Vela/Vela/plugins`).

Files are loaded in name order (so registration order is stable). `vela-cli` loads `plugins/` next to its
executable and every folder listed in the `VELA_PLUGIN_PATH` environment variable (`;`-separated on Windows,
`:` elsewhere) for `export`, `render-frame`, `bench` and `soak`.

Libraries are never unloaded. A library that cannot be loaded, does not export the entry point, reports a
different API version or describes invalid effects is skipped with a message (app: log and status bar;
CLI: stderr). Damaged files fail quietly (no system error dialog).

## The ABI (version 1)

A plug-in exports one C function:

```c
VELA_PLUGIN_EXPORT const VelaPluginInfo* vela_plugin_entry(uint32_t host_api_version);
```

The host calls it once, on the main thread, with `VELA_PLUGIN_API_VERSION`. Return `NULL` if you do not
support that version. The returned `VelaPluginInfo` and everything it points to must stay valid and
unchanged until the process exits (static data is simplest).

```c
typedef struct VelaPluginInfo {
    uint32_t api_version;              /* VELA_PLUGIN_API_VERSION you built against */
    uint32_t struct_size;              /* sizeof(VelaPluginInfo) */
    const char* name;                  /* plug-in name */
    const char* vendor;                /* may be NULL */
    uint32_t effect_count;
    const VelaEffectDesc* effects;
} VelaPluginInfo;

typedef struct VelaEffectDesc {
    uint32_t struct_size;              /* sizeof(VelaEffectDesc) */
    const char* id;                    /* [a-z0-9._-]{1,64}, unique across all plug-ins */
    const char* name;                  /* UI name */
    const char* category;              /* Effects browser category; NULL = "Plug-ins" */
    uint32_t param_count;              /* at most 64 */
    const VelaParamSpec* params;
    VelaApplyFn apply;
    void* user_data;                   /* passed back to apply() */
} VelaEffectDesc;

typedef struct VelaParamSpec {
    const char* name;                  /* [A-Za-z0-9_]{1,64}, the key stored in projects */
    const char* label;                 /* UI label (NULL = name) */
    double min, max, def;              /* min < max, min <= def <= max */
} VelaParamSpec;

typedef int32_t (*VelaApplyFn)(void* user_data, VelaImage* image, const double* values,
                               uint32_t value_count, double clip_time_seconds);

typedef struct VelaImage {
    uint8_t* pixels;                   /* RGBA8, straight alpha, sRGB-encoded, top row first */
    int32_t width, height, stride;     /* stride in bytes (currently width * 4) */
    int32_t has_alpha;                 /* 0: every alpha is 255; set to 1 if you make pixels transparent */
} VelaImage;
```

Each effect is registered as the effect type **`plugin:<id>`** (for example `plugin:example.invert`). That
string is what projects store, so keep ids stable across versions of your plug-in.

### apply()

- Called once per rendered frame of a clip that uses the effect, with the clip's picture at the size being
  rendered (preview resolution, export size, or smaller for scaled clips). Modify `pixels` in place.
- `values[i]` is parameter `i` (in `params` order) evaluated at the frame (keyframes applied) and clamped to
  `[min, max]` by the host. `clip_time_seconds` is the clip-local time.
- Return `0` on success. Any other value makes the host discard your output and show the unmodified
  picture for that frame.
- Do not keep the `pixels` pointer after returning; do not change `width`, `height` or `stride`.
- Do not throw C++ exceptions or call `longjmp` across the ABI.

### Thread safety and determinism (required)

- **apply() may be called concurrently from several threads** (playback, scrubbing, thumbnails, export and
  the render queue each own a renderer), for the same effect and for different effects, at the same time.
  It must be **reentrant**: no unsynchronised mutable global or static state. Read-only static tables are
  fine; per-call scratch memory must be local (or allocated per call).
- apply() must be **deterministic**: the same input picture and values give the same output. Preview and
  export must match, and Vela's own effects are bit-identical whatever the thread count.
- If you parallelise internally, do it so the result does not depend on the number of threads.

## Missing plug-ins

A project that uses `plugin:<id>` on a machine where the plug-in is not installed still opens: the effect
(type and parameter values) is kept and saved unchanged, the picture is rendered **without** it, the app
shows "This project uses effects that are not installed (…)" in the status bar, the Inspector row says
"Plug-in effect … is not installed (rendered without it)", and the renderer prints one warning per missing
type on stderr. Nothing crashes, and installing the plug-in later restores the effect.

## Building the example

```
cmake --preset windows-release            # VELA_BUILD_EXAMPLE_PLUGINS=ON by default
cmake --build --preset windows-release --target vela_plugin_invert
copy <build>\example-plugins\invert.dll <build>\bin\plugins\
```

A plug-in needs only `PluginApi.h`; it does not link against Vela. Any compiler/language that produces a C
ABI shared library works. On Windows, export the entry point (`VELA_PLUGIN_EXPORT` does
`__declspec(dllexport)`); elsewhere it sets default visibility.

## Versioning rules

- `VELA_PLUGIN_API_VERSION` changes only for incompatible changes; the host refuses other versions.
- Within a version, structures only grow at the end; `struct_size` tells the host which fields you filled.
- Licensing: Vela does not restrict plug-in licenses. A plug-in is loaded at run time and is not part of
  Vela's distribution unless bundled; if it is bundled, its license must be compatible with distribution
  (LICENSES.md).
