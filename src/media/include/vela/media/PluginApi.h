/* Vela video effect plug-in API (stable C ABI). See docs/plugins.md.
 *
 * A plug-in is a shared library (.dll / .dylib / .so) placed in a "plugins" folder next to
 * the Vela executable or in the per-user application data folder. It exports one function:
 *
 *     const VelaPluginInfo* vela_plugin_entry(uint32_t host_api_version);
 *
 * The host calls it once at startup (on the main thread) with VELA_PLUGIN_API_VERSION and
 * keeps the library loaded until the process exits. The returned structure and everything
 * it points to (strings, parameter and effect arrays) must stay valid and unchanged for
 * that whole time (static data is the simplest way). Return NULL if the host's version is
 * not supported.
 *
 * Each effect becomes the effect type "plugin:<id>" in projects, the Effects browser and the
 * Inspector, like a built-in. Parameters are animatable doubles in [min, max].
 *
 * Threading: apply() may be called concurrently from several threads (preview, export,
 * thumbnails, render queue), for the same or different effects. It must be reentrant: no
 * unsynchronised global state. It must be deterministic (same input and values = same
 * output), because preview and export must match.
 *
 * Images are 8-bit RGBA, straight (non-premultiplied) alpha, sRGB-encoded, rows top to
 * bottom, `stride` bytes per row (currently always width * 4).
 *
 * This header is C (C89-compatible declarations) so plug-ins can be written in C, C++,
 * Rust, ... It never changes incompatibly within one API version; new fields are only
 * appended, and `struct_size` tells the host which fields a plug-in filled in.
 */
#ifndef VELA_MEDIA_PLUGIN_API_H
#define VELA_MEDIA_PLUGIN_API_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VELA_PLUGIN_API_VERSION 1u

#if defined(_WIN32)
#define VELA_PLUGIN_EXPORT __declspec(dllexport)
#else
#define VELA_PLUGIN_EXPORT __attribute__((visibility("default")))
#endif

/* One numeric parameter. `name` is the key stored in projects ([a-z0-9_]), `label` the UI
 * text. Requires min < max and min <= def <= max. */
typedef struct VelaParamSpec {
    const char* name;
    const char* label;
    double min;
    double max;
    double def;
} VelaParamSpec;

/* The picture handed to apply(). The plug-in modifies `pixels` in place. It may set
 * `has_alpha` to 1 when it makes pixels transparent; when it is 0 on input every alpha
 * value is 255. */
typedef struct VelaImage {
    uint8_t* pixels;
    int32_t width;
    int32_t height;
    int32_t stride;
    int32_t has_alpha;
} VelaImage;

/* Applies the effect. `values` holds `value_count` parameter values in the order of
 * `params`, already evaluated at the frame time and clamped to their range.
 * `clip_time_seconds` is the clip-local time (for time-based looks; most effects ignore
 * it). Return 0 on success; on any other value the host discards the output and shows the
 * unmodified picture. */
typedef int32_t (*VelaApplyFn)(void* user_data, VelaImage* image, const double* values, uint32_t value_count,
                               double clip_time_seconds);

typedef struct VelaEffectDesc {
    uint32_t struct_size;    /* sizeof(VelaEffectDesc) as compiled by the plug-in */
    const char* id;          /* unique among all plug-ins: [a-z0-9._-], at most 64 chars */
    const char* name;        /* UI name */
    const char* category;    /* Effects browser category, e.g. "Stylize" (NULL = "Plug-ins") */
    uint32_t param_count;
    const VelaParamSpec* params;
    VelaApplyFn apply;
    void* user_data;         /* passed back to apply() unchanged */
} VelaEffectDesc;

typedef struct VelaPluginInfo {
    uint32_t api_version;    /* VELA_PLUGIN_API_VERSION the plug-in was built against */
    uint32_t struct_size;    /* sizeof(VelaPluginInfo) as compiled by the plug-in */
    const char* name;        /* human-readable plug-in name */
    const char* vendor;      /* may be NULL */
    uint32_t effect_count;
    const VelaEffectDesc* effects;
} VelaPluginInfo;

typedef const VelaPluginInfo* (*VelaPluginEntryFn)(uint32_t host_api_version);

#define VELA_PLUGIN_ENTRY_NAME "vela_plugin_entry"

#ifdef __cplusplus
}
#endif

#endif /* VELA_MEDIA_PLUGIN_API_H */
