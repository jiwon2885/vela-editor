/* Example Vela video effect plug-in: "Invert" (effect type "plugin:example.invert").
 *
 * Inverts R, G and B with an animatable amount (0 = unchanged, 1 = negative) and leaves
 * alpha alone. Pure C, no global mutable state: apply() is reentrant, so the host may call
 * it from several threads at once. See docs/plugins.md.
 */
#include "vela/media/PluginApi.h"

#include <stddef.h>

static const VelaParamSpec kParams[] = {
    {"amount", "Amount", 0.0, 1.0, 1.0},
};

static int32_t invertApply(void* user_data, VelaImage* image, const double* values, uint32_t value_count,
                           double clip_time_seconds) {
    (void)user_data;
    (void)clip_time_seconds;
    if (!image || !image->pixels || image->width <= 0 || image->height <= 0 || image->stride < image->width * 4) return 1;
    {
        const double amount = value_count > 0 ? values[0] : 1.0;
        /* Integer weight so the result is exact and identical on every platform. */
        const int k = (int)(amount * 256.0 + 0.5);
        int32_t y;
        for (y = 0; y < image->height; ++y) {
            uint8_t* p = image->pixels + (size_t)y * (size_t)image->stride;
            int32_t x;
            for (x = 0; x < image->width; ++x, p += 4) {
                int c;
                for (c = 0; c < 3; ++c) {
                    const int v = p[c];
                    p[c] = (uint8_t)((v * (256 - k) + (255 - v) * k + 128) >> 8);
                }
            }
        }
    }
    return 0;
}

static const VelaEffectDesc kEffects[] = {
    {sizeof(VelaEffectDesc), "example.invert", "Invert (example plug-in)", "Stylize", 1, kParams, invertApply, NULL},
};

static const VelaPluginInfo kInfo = {
    VELA_PLUGIN_API_VERSION, sizeof(VelaPluginInfo), "Vela example: Invert", "Vela", 1, kEffects,
};

VELA_PLUGIN_EXPORT const VelaPluginInfo* vela_plugin_entry(uint32_t host_api_version) {
    return host_api_version == VELA_PLUGIN_API_VERSION ? &kInfo : NULL;
}
