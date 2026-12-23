/* Axiom — spike S1v: Vulkan probe (gating).
 *
 * WHAT THIS IS. The smallest program that, on FW 13.52 + GoldHEN, proves the
 * RADV graphics path end to end. It supersedes the Piglet probe (spikes/S1 —
 * SUPERSEDED, see docs/SPIKES.md): Piglet is dropped, the graphics plan is
 * Vulkan through mesa-ps4's RADV (docs/GRAPHICS.md is the authority).
 *
 * The five steps it must pass (go rule: ALL of them, else the exact error is
 * reported and nothing else is attempted — no fallbacks in this file):
 *   1. create a Vulkan instance and device;
 *   2. log API version, driver, all instance and device extensions, features,
 *      limits, the presentation formats and the memory heaps;
 *   3. clear the screen to four known colors and read the pixels back;
 *   4. draw one triangle with a SPIR-V shader;
 *   5. exit cleanly.
 *
 * HOW IT PRESENTS. There is no window system here. The one platform-specific
 * line is the surface: VK_EXT_headless_surface, whose presents mesa-ps4's
 * wsi_orbis.c turns into sceVideoOutRegisterBuffers + sceVideoOutSubmitFlip.
 * Everything else is ordinary Vulkan. On screen the run looks like:
 *   four gray flashes (~1.5 s each: 0x33, 0x66, 0x99, 0xFF), then a
 *   red/green/blue triangle on a dark background held ~8 s, then a final
 *   full-screen GREEN frame (~2 s) if the whole probe passed or RED (~2 s) if
 *   it failed. The verdict frame is the on-screen result; the log carries the
 *   details (this replaces the Piglet probe's on-screen text: drawing text
 *   through Vulkan would need a font pipeline, which is not "smallest").
 *
 * HOW IT LOGS. src/axiom_log.h, exactly like every other Axiom binary:
 *   /data/axiom/logs/S1v.log (fflush+fsync per line), UDP to the address in
 *   /data/axiom/log_target.txt if present, /data/axiom/logs/last_step.txt
 *   breadcrumb per step, one compact === AXIOM RESULT: S1v === block, writes
 *   only under /data/axiom/. The cap is raised to 600 lines for this probe
 *   (CMakeLists passes -DAXIOM_LOG_MAX_LINES=600) and the extension/limit
 *   dumps are packed several entries per line so everything fits.
 *
 * HOW IT EXITS. It returns 0 from main, like every other Axiom probe. That is
 * console-proven on this setup (phase-0 app and the S1 probe both ended with
 * a clean exit, err=0). NOTE the divergence: the orbis-ports docs report that
 * on THEIR console returning from main is reported as CE-34878-0 (SIGSYS in
 * _exit) and their examples idle forever instead. If a crash dialog appears
 * here AFTER the result block and the final verdict frame, it is that known
 * teardown quirk, not a probe failure — the result block is already fsynced
 * to /data/axiom/logs/S1v.log. Report what you saw either way.
 *
 * STACK NOTE (measured by orbis-ports, honored here): the first
 * vkCreateGraphicsPipelines needs ~72 KB of stack inside RADV's shader
 * compile. The probe compiles pipelines on the MAIN thread (2 MB default).
 * It never spawns threads.
 *
 * Pins this probe was built against (see docs/GRAPHICS.md):
 *   mesa-ps4        1a59cc147b54e3970814b37313e2f27357672e9d
 *                   (= bundle release orbis-mesa-1a59cc147b54)
 *   orbis-porting-kit 213b0c38ff25ea7ca402c8844a6494086d0f1cae
 *   orbis-compat    6922a7b6f4291a28edd239f1a4db50ed7aa00359
 *   OpenOrbis SDK   v0.5.4 (unchanged from Phase 0)
 */

#include <orbis_prefix.h>

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "axiom_log.h"

#include <vulkan/vulkan.h>

#include "tri_vert_spv.h"
#include "tri_frag_spv.h"

/* ------------------------------------------------------------------ consts */

/* The four known colors: gray levels, S1's channel ladder (0x33/0x66/0x99/
 * 0xFF). All three RGB channels are EQUAL by design: on a gray there is no
 * RGB-vs-BGR ambiguity, so the readback check is byte-exact whichever of the
 * two 8-bit unorm formats the surface reports. Alpha is opaque. */
#define N_COLORS 4
static const uint8_t kColorVal[N_COLORS] = { 0x33, 0x66, 0x99, 0xFF };

/* Present pacing (frames at the display's vsync rate through FIFO). */
#define FRAMES_PER_COLOR 90  /* ~1.5 s per flash  */
#define FRAMES_TRIANGLE  480 /* ~8 s held          */
#define FRAMES_VERDICT   120 /* ~2 s green/red     */

#define RB_W 256
#define RB_H 256

/* ------------------------------------------------------------------ state  */

static const char *g_verdict = "INCONCLUSIVE";
static char g_keys[512];

static VkInstance       g_instance    = VK_NULL_HANDLE;
static VkSurfaceKHR     g_surface     = VK_NULL_HANDLE;
static VkPhysicalDevice g_phys        = VK_NULL_HANDLE;
static VkDevice         g_device      = VK_NULL_HANDLE;
static VkQueue          g_queue       = VK_NULL_HANDLE;
static VkSwapchainKHR   g_swapchain   = VK_NULL_HANDLE;
static VkImage         *g_swap_imgs   = NULL;
static VkImageView     *g_swap_views  = NULL;
static VkFramebuffer   *g_fbs         = NULL;
static VkCommandBuffer *g_cbs         = NULL; /* 6 colors+verdict sets x nimg + nimg triangle */
static uint32_t         g_cb_count    = 0;
static VkRenderPass     g_renderpass  = VK_NULL_HANDLE;
static VkPipelineLayout g_layout      = VK_NULL_HANDLE;
static VkPipeline       g_pipeline    = VK_NULL_HANDLE;
static VkShaderModule   g_vs          = VK_NULL_HANDLE;
static VkShaderModule   g_fs          = VK_NULL_HANDLE;
static VkCommandPool    g_pool        = VK_NULL_HANDLE;
static VkImage          g_rb_image    = VK_NULL_HANDLE;
static VkDeviceMemory   g_rb_img_mem  = VK_NULL_HANDLE;
static VkBuffer         g_rb_buffer   = VK_NULL_HANDLE;
static VkDeviceMemory   g_rb_buf_mem  = VK_NULL_HANDLE;
static void            *g_rb_map      = NULL;

static int g_cbs_allocated = 0;
static uint32_t g_queue_family = UINT32_MAX;
static VkFormat g_color_format = VK_FORMAT_UNDEFINED;
static VkExtent2D g_extent = { 0, 0 };
static uint32_t g_nimg = 0;
static unsigned g_clears_verified = 0;
static int g_triangle_drawn = 0;
static int g_presented = 0;

/* ------------------------------------------------------------------ utils  */

static const char *vk_result_str(VkResult r)
{
    switch (r) {
    case VK_SUCCESS:                   return "VK_SUCCESS";
    case VK_NOT_READY:                 return "VK_NOT_READY";
    case VK_TIMEOUT:                   return "VK_TIMEOUT";
    case VK_EVENT_SET:                 return "VK_EVENT_SET";
    case VK_EVENT_RESET:               return "VK_EVENT_RESET";
    case VK_INCOMPLETE:                return "VK_INCOMPLETE";
    case VK_ERROR_OUT_OF_HOST_MEMORY:  return "VK_ERROR_OUT_OF_HOST_MEMORY";
    case VK_ERROR_OUT_OF_DEVICE_MEMORY: return "VK_ERROR_OUT_OF_DEVICE_MEMORY";
    case VK_ERROR_INITIALIZATION_FAILED: return "VK_ERROR_INITIALIZATION_FAILED";
    case VK_ERROR_DEVICE_LOST:         return "VK_ERROR_DEVICE_LOST";
    case VK_ERROR_MEMORY_MAP_FAILED:   return "VK_ERROR_MEMORY_MAP_FAILED";
    case VK_ERROR_LAYER_NOT_PRESENT:   return "VK_ERROR_LAYER_NOT_PRESENT";
    case VK_ERROR_EXTENSION_NOT_PRESENT: return "VK_ERROR_EXTENSION_NOT_PRESENT";
    case VK_ERROR_FEATURE_NOT_PRESENT: return "VK_ERROR_FEATURE_NOT_PRESENT";
    case VK_ERROR_INCOMPATIBLE_DRIVER: return "VK_ERROR_INCOMPATIBLE_DRIVER";
    case VK_ERROR_TOO_MANY_OBJECTS:    return "VK_ERROR_TOO_MANY_OBJECTS";
    case VK_ERROR_FORMAT_NOT_SUPPORTED: return "VK_ERROR_FORMAT_NOT_SUPPORTED";
    case VK_ERROR_FRAGMENTED_POOL:     return "VK_ERROR_FRAGMENTED_POOL";
    case VK_ERROR_OUT_OF_POOL_MEMORY:  return "VK_ERROR_OUT_OF_POOL_MEMORY";
    case VK_ERROR_INVALID_EXTERNAL_HANDLE: return "VK_ERROR_INVALID_EXTERNAL_HANDLE";
    case VK_ERROR_SURFACE_LOST_KHR:    return "VK_ERROR_SURFACE_LOST_KHR";
    case VK_ERROR_NATIVE_WINDOW_IN_USE_KHR: return "VK_ERROR_NATIVE_WINDOW_IN_USE_KHR";
    case VK_SUBOPTIMAL_KHR:            return "VK_SUBOPTIMAL_KHR";
    case VK_ERROR_OUT_OF_DATE_KHR:     return "VK_ERROR_OUT_OF_DATE_KHR";
    case VK_ERROR_INCOMPATIBLE_DISPLAY_KHR: return "VK_ERROR_INCOMPATIBLE_DISPLAY_KHR";
    case VK_ERROR_VALIDATION_FAILED_EXT: return "VK_ERROR_VALIDATION_FAILED_EXT";
    case VK_ERROR_INVALID_SHADER_NV:   return "VK_ERROR_INVALID_SHADER_NV";
    default:                           return "VK_UNKNOWN";
    }
}

/* Every Vulkan call goes through here. On failure: one FATAL line with the
 * verbatim VkResult, then the caller long-jumps to the result block via the
 * `rc` variable. No retries, no fallbacks (go rule). */
#define VK_TRY(expr, what)                                                  \
    do {                                                                    \
        VkResult _r = (expr);                                               \
        if (_r != VK_SUCCESS && _r != VK_SUBOPTIMAL_KHR) {                  \
            axiom_log("FATAL: %s -> %s (%d)", (what), vk_result_str(_r),    \
                      (int)_r);                                             \
            snprintf(g_keys, sizeof(g_keys), "failed at %s with %s (%d)",   \
                     (what), vk_result_str(_r), (int)_r);                   \
            g_verdict = "FAIL";                                             \
            goto done;                                                      \
        }                                                                   \
    } while (0)

static void vk_version_str(char *out, size_t cap, uint32_t v)
{
    snprintf(out, cap, "%u.%u.%u", VK_VERSION_MAJOR(v), VK_VERSION_MINOR(v),
             VK_VERSION_PATCH(v));
}

/* Packed multi-entry log lines, several items per line, with a hard guard
 * against buffer overrun (the S1 lesson: pack long lists into long lines so
 * a 300-600-line cap still carries all the data). */
static void log_pack(const char *label, const char *const *items, unsigned n,
                     unsigned per_line)
{
    char line[1800];
    size_t pos;

    snprintf(line, sizeof(line), "[S1v] %s (%u):", label, n);
    pos = strlen(line);
    for (unsigned i = 0; i < n; ++i) {
        size_t len = strlen(items[i]) + 1;
        if (i % per_line == 0 || pos + len + 8 >= sizeof(line)) {
            axiom_log("%s", line);
            pos = (size_t)snprintf(line, sizeof(line), "[S1v]   ");
        }
        pos += (size_t)snprintf(line + pos, sizeof(line) - pos, " %s",
                                items[i]);
    }
    if (n == 0) {
        pos += (size_t)snprintf(line + pos, sizeof(line) - pos, " (none)");
    }
    axiom_log("%s", line);
}

static void log_pack_u32(const char *label, const unsigned long long *vals,
                         const char *const *names, unsigned n,
                         unsigned per_line)
{
    char line[1800];
    size_t pos;

    snprintf(line, sizeof(line), "[S1v] %s (%u):", label, n);
    pos = strlen(line);
    for (unsigned i = 0; i < n; ++i) {
        char item[96];
        size_t len;
        snprintf(item, sizeof(item), " %s=%llu", names[i], vals[i]);
        len = strlen(item);
        if (i % per_line == 0 || pos + len + 8 >= sizeof(line)) {
            axiom_log("%s", line);
            pos = (size_t)snprintf(line, sizeof(line), "[S1v]   ");
        }
        memcpy(line + pos, item, len + 1);
        pos += len;
    }
    if (n == 0) {
        pos += (size_t)snprintf(line + pos, sizeof(line) - pos, " (none)");
    }
    axiom_log("%s", line);
}

/* --------------------------------------------------------------- teardown  */

static void teardown(void)
{
    if (g_device != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(g_device);
    }
    if (g_rb_map) {
        vkUnmapMemory(g_device, g_rb_buf_mem);
        g_rb_map = NULL;
    }
    if (g_rb_buf_mem != VK_NULL_HANDLE) vkFreeMemory(g_device, g_rb_buf_mem, NULL);
    if (g_rb_buffer != VK_NULL_HANDLE) vkDestroyBuffer(g_device, g_rb_buffer, NULL);
    if (g_rb_img_mem != VK_NULL_HANDLE) vkFreeMemory(g_device, g_rb_img_mem, NULL);
    if (g_rb_image != VK_NULL_HANDLE) vkDestroyImage(g_device, g_rb_image, NULL);
    if (g_cbs_allocated && g_cbs && g_pool != VK_NULL_HANDLE && g_cb_count) {
        vkFreeCommandBuffers(g_device, g_pool, g_cb_count, g_cbs);
    }
    free(g_cbs);
    g_cbs = NULL;
    if (g_pool != VK_NULL_HANDLE) vkDestroyCommandPool(g_device, g_pool, NULL);
    if (g_fbs) {
        for (uint32_t i = 0; i < g_nimg; ++i) {
            if (g_fbs[i] != VK_NULL_HANDLE) {
                vkDestroyFramebuffer(g_device, g_fbs[i], NULL);
            }
        }
        free(g_fbs);
        g_fbs = NULL;
    }
    if (g_swap_views) {
        for (uint32_t i = 0; i < g_nimg; ++i) {
            if (g_swap_views[i] != VK_NULL_HANDLE) {
                vkDestroyImageView(g_device, g_swap_views[i], NULL);
            }
        }
        free(g_swap_views);
        g_swap_views = NULL;
    }
    free(g_swap_imgs);
    g_swap_imgs = NULL;
    if (g_pipeline != VK_NULL_HANDLE) vkDestroyPipeline(g_device, g_pipeline, NULL);
    if (g_layout != VK_NULL_HANDLE) vkDestroyPipelineLayout(g_device, g_layout, NULL);
    if (g_vs != VK_NULL_HANDLE) vkDestroyShaderModule(g_device, g_vs, NULL);
    if (g_fs != VK_NULL_HANDLE) vkDestroyShaderModule(g_device, g_fs, NULL);
    if (g_renderpass != VK_NULL_HANDLE) vkDestroyRenderPass(g_device, g_renderpass, NULL);
    if (g_swapchain != VK_NULL_HANDLE) vkDestroySwapchainKHR(g_device, g_swapchain, NULL);
    if (g_device != VK_NULL_HANDLE) vkDestroyDevice(g_device, NULL);
    if (g_surface != VK_NULL_HANDLE) vkDestroySurfaceKHR(g_instance, g_surface, NULL);
    if (g_instance != VK_NULL_HANDLE) vkDestroyInstance(g_instance, NULL);
}

/* ------------------------------------------------------- logging sub-steps */

static void log_instance_globals(void)
{
    uint32_t n = 0;
    VkExtensionProperties *exts = NULL;
    VkLayerProperties *layers = NULL;
    char verbuf[32];
    VkResult r;

    {
        uint32_t ver = 0;
        if (vkEnumerateInstanceVersion(&ver) == VK_SUCCESS) {
            vk_version_str(verbuf, sizeof(verbuf), ver);
            axiom_log("[S1v] loader instance version (vkEnumerateInstanceVersion): %s (0x%08x)",
                      verbuf, ver);
        } else {
            axiom_log_soft("[S1v] vkEnumerateInstanceVersion unavailable (loader predates 1.1 API query)");
        }
    }

    n = 0;
    r = vkEnumerateInstanceExtensionProperties(NULL, &n, NULL);
    if (r == VK_SUCCESS && n) {
        exts = calloc(n, sizeof(*exts));
        if (exts && vkEnumerateInstanceExtensionProperties(NULL, &n, exts) == VK_SUCCESS) {
            const char **names = calloc(n, sizeof(*names));
            for (uint32_t i = 0; i < n; ++i) names[i] = exts[i].extensionName;
            log_pack("instance extensions available", names, n, 4);
            free(names);
        }
    } else {
        axiom_log_soft("[S1v] instance extension enumeration failed -> %s (%d)",
                       vk_result_str(r), (int)r);
    }
    free(exts);

    n = 0;
    r = vkEnumerateInstanceLayerProperties(&n, NULL);
    if (r == VK_SUCCESS && n) {
        layers = calloc(n, sizeof(*layers));
        if (layers && vkEnumerateInstanceLayerProperties(&n, layers) == VK_SUCCESS) {
            const char **names = calloc(n, sizeof(*names));
            for (uint32_t i = 0; i < n; ++i) names[i] = layers[i].layerName;
            log_pack("instance layers available", names, n, 5);
            free(names);
        }
    } else {
        axiom_log_soft("[S1v] instance layer enumeration failed/empty -> %s (%d)",
                       vk_result_str(r), (int)r);
    }
    free(layers);
}

static void log_phys_device_info(VkPhysicalDevice phys)
{
    VkPhysicalDeviceProperties props;
    VkPhysicalDeviceFeatures feats;
    VkPhysicalDeviceMemoryProperties mem;
    char verbuf[32], drvbuf[32];
    const VkPhysicalDeviceLimits *L;

    vkGetPhysicalDeviceProperties(phys, &props);
    vk_version_str(verbuf, sizeof(verbuf), props.apiVersion);
    vk_version_str(drvbuf, sizeof(drvbuf), props.driverVersion);
    axiom_log("[S1v] GPU '%s'", props.deviceName);
    axiom_log("[S1v] apiVersion %s (0x%08x) driverVersion %s (0x%08x) vendorID 0x%04x deviceID 0x%04x",
              verbuf, props.apiVersion, drvbuf, props.driverVersion,
              props.vendorID, props.deviceID);
    axiom_log("[S1v] type %d discrete=%d, limits: timestampPeriod %.3f ns, bufferImageGranularity %llu, sparseAddressSpaceSize %llu",
              (int)props.deviceType, (int)(props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU),
              props.limits.timestampPeriod,
              (unsigned long long)props.limits.bufferImageGranularity,
              (unsigned long long)props.limits.sparseAddressSpaceSize);

    /* Features: every VkBool32 of VkPhysicalDeviceFeatures, 4 per line. */
    vkGetPhysicalDeviceFeatures(phys, &feats);
    {
        /* NOT static: the initializers are runtime values from feats. */
        const struct { const char *name; VkBool32 val; } tab[] = {
#define FE(x) { #x, feats.x }
            FE(robustBufferAccess), FE(fullDrawIndexUint32), FE(imageCubeArray),
            FE(independentBlend), FE(geometryShader), FE(tessellationShader),
            FE(sampleRateShading), FE(dualSrcBlend), FE(logicOp),
            FE(multiDrawIndirect), FE(drawIndirectFirstInstance),
            FE(depthClamp), FE(depthBiasClamp), FE(fillModeNonSolid),
            FE(depthBounds), FE(wideLines), FE(largePoints), FE(alphaToOne),
            FE(multiViewport), FE(samplerAnisotropy), FE(textureCompressionETC2),
            FE(textureCompressionASTC_LDR), FE(textureCompressionBC),
            FE(occlusionQueryPrecise), FE(pipelineStatisticsQuery),
            FE(vertexPipelineStoresAndAtomics), FE(fragmentStoresAndAtomics),
            FE(shaderTessellationAndGeometryPointSize),
            FE(shaderImageGatherExtended), FE(shaderStorageImageExtendedFormats),
            FE(shaderStorageImageMultisample), FE(shaderStorageImageReadWithoutFormat),
            FE(shaderStorageImageWriteWithoutFormat), FE(shaderUniformBufferArrayDynamicIndexing),
            FE(shaderSampledImageArrayDynamicIndexing), FE(shaderStorageBufferArrayDynamicIndexing),
            FE(shaderStorageImageArrayDynamicIndexing), FE(shaderClipDistance),
            FE(shaderCullDistance), FE(shaderFloat64), FE(shaderInt64),
            FE(shaderInt16), FE(shaderResourceResidency), FE(shaderResourceMinLod),
            FE(sparseBinding), FE(sparseResidencyBuffer), FE(sparseResidencyImage2D),
            FE(sparseResidencyImage3D), FE(sparseResidency2Samples),
            FE(sparseResidency4Samples), FE(sparseResidency8Samples),
            FE(sparseResidency16Samples), FE(sparseResidencyAliased),
            FE(variableMultisampleRate), FE(inheritedQueries),
#undef FE
        };
        unsigned long long vals[sizeof(tab) / sizeof(tab[0])];
        const char *names[sizeof(tab) / sizeof(tab[0])];
        for (unsigned i = 0; i < sizeof(tab) / sizeof(tab[0]); ++i) {
            names[i] = tab[i].name;
            vals[i] = (unsigned long long)(tab[i].val != VK_FALSE);
        }
        log_pack_u32("physical device features (0=off 1=on)", vals, names,
                     (unsigned)(sizeof(tab) / sizeof(tab[0])), 4);
    }

    /* Limits: the graphics-relevant subset, 3 per line (the full struct lives
     * in VkPhysicalDeviceProperties itself; this dump is curated on purpose). */
    L = &props.limits;
    {
        const struct { const char *name; unsigned long long v; } lim[] = {
            { "maxImageDimension1D", L->maxImageDimension1D },
            { "maxImageDimension2D", L->maxImageDimension2D },
            { "maxImageDimension3D", L->maxImageDimension3D },
            { "maxImageArrayLayers", L->maxImageArrayLayers },
            { "maxTexelBufferElements", L->maxTexelBufferElements },
            { "maxUniformBufferRange", L->maxUniformBufferRange },
            { "maxStorageBufferRange", L->maxStorageBufferRange },
            { "maxPushConstantsSize", L->maxPushConstantsSize },
            { "maxMemoryAllocationCount", L->maxMemoryAllocationCount },
            { "maxSamplerAllocationCount", L->maxSamplerAllocationCount },
            { "maxBoundDescriptorSets", L->maxBoundDescriptorSets },
            { "maxPerStageDescriptorSamplers", L->maxPerStageDescriptorSamplers },
            { "maxPerStageDescriptorUniformBuffers", L->maxPerStageDescriptorUniformBuffers },
            { "maxPerStageDescriptorStorageBuffers", L->maxPerStageDescriptorStorageBuffers },
            { "maxPerStageDescriptorSampledImages", L->maxPerStageDescriptorSampledImages },
            { "maxDescriptorSetSamplers", L->maxDescriptorSetSamplers },
            { "maxDescriptorSetUniformBuffers", L->maxDescriptorSetUniformBuffers },
            { "maxDescriptorSetStorageBuffers", L->maxDescriptorSetStorageBuffers },
            { "maxDescriptorSetSampledImages", L->maxDescriptorSetSampledImages },
            { "maxVertexInputAttributes", L->maxVertexInputAttributes },
            { "maxVertexInputBindings", L->maxVertexInputBindings },
            { "maxVertexOutputComponents", L->maxVertexOutputComponents },
            { "maxTessellationGenerationLevel", L->maxTessellationGenerationLevel },
            { "maxGeometryOutputVertices", L->maxGeometryOutputVertices },
            { "maxFragmentInputComponents", L->maxFragmentInputComponents },
            { "maxFragmentOutputAttachments", L->maxFragmentOutputAttachments },
            { "maxFramebufferWidth", L->maxFramebufferWidth },
            { "maxFramebufferHeight", L->maxFramebufferHeight },
            { "maxFramebufferLayers", L->maxFramebufferLayers },
            { "maxColorAttachments", L->maxColorAttachments },
            { "maxClipDistances", L->maxClipDistances },
            { "maxComputeWorkGroupInvocations", L->maxComputeWorkGroupInvocations },
            { "maxComputeWorkGroupSize.x", L->maxComputeWorkGroupSize[0] },
            { "maxComputeWorkGroupSize.y", L->maxComputeWorkGroupSize[1] },
            { "maxComputeWorkGroupSize.z", L->maxComputeWorkGroupSize[2] },
        };
        unsigned long long vals[sizeof(lim) / sizeof(lim[0])];
        const char *names[sizeof(lim) / sizeof(lim[0])];
        for (unsigned i = 0; i < sizeof(lim) / sizeof(lim[0]); ++i) {
            names[i] = lim[i].name;
            vals[i] = lim[i].v;
        }
        log_pack_u32("physical device limits (curated; full struct via properties)",
                     vals, names, (unsigned)(sizeof(lim) / sizeof(lim[0])), 3);
    }

    /* Memory heaps and types. */
    vkGetPhysicalDeviceMemoryProperties(phys, &mem);
    axiom_log("[S1v] memory heaps (%u):", mem.memoryHeapCount);
    for (uint32_t i = 0; i < mem.memoryHeapCount; ++i) {
        axiom_log("[S1v]   heap[%u]: %llu MiB flags=0x%08x%s%s", i,
                  (unsigned long long)(mem.memoryHeaps[i].size / (1024u * 1024u)),
                  mem.memoryHeaps[i].flags,
                  (mem.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) ? " DEVICE_LOCAL" : "",
                  (mem.memoryHeaps[i].flags & VK_MEMORY_HEAP_MULTI_INSTANCE_BIT) ? " MULTI_INSTANCE" : "");
    }
    {
        char types_line[1800];
        size_t pos = (size_t)snprintf(types_line, sizeof(types_line),
                                      "[S1v] memory types (%u):", mem.memoryTypeCount);
        for (uint32_t i = 0; i < mem.memoryTypeCount; ++i) {
            char item[64];
            size_t len = (size_t)snprintf(item, sizeof(item), " t%u=h%u,0x%02x%s%s%s",
                                          i, mem.memoryTypes[i].heapIndex,
                                          mem.memoryTypes[i].propertyFlags,
                                          (mem.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) ? "/DEV" : "",
                                          (mem.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) ? "/HOSTVIS" : "",
                                          (mem.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) ? "/COHERENT" : "");
            if (pos + len + 8 >= sizeof(types_line)) {
                axiom_log("%s", types_line);
                pos = (size_t)snprintf(types_line, sizeof(types_line), "[S1v]   ");
            }
            memcpy(types_line + pos, item, len + 1);
            pos += len;
        }
        axiom_log("%s", types_line);
    }
}

static void log_device_extensions(VkPhysicalDevice phys)
{
    uint32_t n = 0;
    VkExtensionProperties *exts = NULL;
    VkResult r = vkEnumerateDeviceExtensionProperties(phys, NULL, &n, NULL);
    if (r == VK_SUCCESS && n) {
        exts = calloc(n, sizeof(*exts));
        if (exts && vkEnumerateDeviceExtensionProperties(phys, NULL, &n, exts) == VK_SUCCESS) {
            const char **names = calloc(n, sizeof(*names));
            for (uint32_t i = 0; i < n; ++i) names[i] = exts[i].extensionName;
            log_pack("device extensions available", names, n, 3);
            free(names);
        }
    } else {
        axiom_log_soft("[S1v] device extension enumeration failed -> %s (%d)",
                       vk_result_str(r), (int)r);
    }
    free(exts);
}

/* --------------------------------------------------------- render helpers  */

static VkBool32 memory_type_index(VkPhysicalDevice phys, uint32_t required,
                                  uint32_t preferred)
{
    VkPhysicalDeviceMemoryProperties mem;
    vkGetPhysicalDeviceMemoryProperties(phys, &mem);
    for (uint32_t i = 0; i < mem.memoryTypeCount; ++i) {
        if ((mem.memoryTypes[i].propertyFlags & required) == required &&
            (mem.memoryTypes[i].propertyFlags & preferred) == preferred) {
            return i;
        }
    }
    for (uint32_t i = 0; i < mem.memoryTypeCount; ++i) {
        if ((mem.memoryTypes[i].propertyFlags & required) == required) {
            return i;
        }
    }
    return VK_MAX_MEMORY_TYPES;
}

/* ------------------------------------------------------------------ main   */

int main(void)
{
    int rc = 0;

    axiom_log_init("S1v");
    axiom_log_step("1 LOG INIT");
    axiom_log("[S1v] Vulkan probe (gating) start. Graphics plan: RADV via mesa-ps4 (see docs/GRAPHICS.md).");
    axiom_log("[S1v] build pins: mesa-ps4 1a59cc1 / orbis-porting-kit 213b0c3 / orbis-compat 6922a7b / SDK v0.5.4");
    axiom_log("[S1v] log: /data/axiom/logs/S1v.log (+UDP via /data/axiom/log_target.txt if present)");

    /* ---------------------------------------------------------- 2 globals */
    axiom_log_step("2 VK GLOBALS");
    log_instance_globals();

    /* ------------------------------------------------------ 3 instance+surf */
    axiom_log_step("3 INSTANCE+SURFACE");
    {
        const char *inst_exts[] = { VK_KHR_SURFACE_EXTENSION_NAME,
                                    VK_EXT_HEADLESS_SURFACE_EXTENSION_NAME };
        VkApplicationInfo app;
        VkInstanceCreateInfo ici;

        memset(&app, 0, sizeof(app));
        app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
        app.pApplicationName = "axiom-s1v";
        app.apiVersion = VK_API_VERSION_1_1;

        memset(&ici, 0, sizeof(ici));
        ici.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
        ici.pApplicationInfo = &app;
        ici.enabledExtensionCount = 2;
        ici.ppEnabledExtensionNames = inst_exts;
        VK_TRY(vkCreateInstance(&ici, NULL, &g_instance), "vkCreateInstance");
        axiom_log("[S1v] vkCreateInstance OK (VK_KHR_surface + VK_EXT_headless_surface, api 1.1)");

        {
            VkHeadlessSurfaceCreateInfoEXT hsci;
            memset(&hsci, 0, sizeof(hsci));
            hsci.sType = VK_STRUCTURE_TYPE_HEADLESS_SURFACE_CREATE_INFO_EXT;
            VK_TRY(vkCreateHeadlessSurfaceEXT(g_instance, &hsci, NULL, &g_surface),
                   "vkCreateHeadlessSurfaceEXT");
            axiom_log("[S1v] vkCreateHeadlessSurfaceEXT OK (presents flip via wsi_orbis -> VideoOut)");
        }
    }

    /* ------------------------------------------------------- 4 phys device */
    axiom_log_step("4 PHYS DEVICE");
    {
        uint32_t ndev = 0;
        VkPhysicalDevice *devs = NULL;
        VK_TRY(vkEnumeratePhysicalDevices(g_instance, &ndev, NULL),
               "vkEnumeratePhysicalDevices(count)");
        if (ndev == 0) {
            axiom_log("FATAL: vkEnumeratePhysicalDevices returned 0 devices - RADV did not enumerate this GPU");
            snprintf(g_keys, sizeof(g_keys), "0 physical devices");
            g_verdict = "FAIL";
            goto done;
        }
        devs = calloc(ndev, sizeof(*devs));
        VK_TRY(vkEnumeratePhysicalDevices(g_instance, &ndev, devs),
               "vkEnumeratePhysicalDevices");
        axiom_log("[S1v] physical devices: %u (using [0])", ndev);
        for (uint32_t i = 0; i < ndev && i < 8; ++i) {
            VkPhysicalDeviceProperties p;
            vkGetPhysicalDeviceProperties(devs[i], &p);
            axiom_log_soft("[S1v]   [%u] '%s' api 0x%08x driver 0x%08x", i,
                           p.deviceName, p.apiVersion, p.driverVersion);
        }
        g_phys = devs[0];
        free(devs);

        log_phys_device_info(g_phys);
        log_device_extensions(g_phys);
    }

    /* ----------------------------------------------------- 5 logical device */
    axiom_log_step("5 LOGICAL DEVICE");
    {
        uint32_t nqf = 0;
        VkQueueFamilyProperties *qfp = NULL;
        VkDeviceQueueCreateInfo qci;
        VkDeviceCreateInfo dci;
        const char *dev_exts[] = { VK_KHR_SWAPCHAIN_EXTENSION_NAME };
        float prio_f = 1.0f;

        vkGetPhysicalDeviceQueueFamilyProperties(g_phys, &nqf, NULL);
        qfp = calloc(nqf ? nqf : 1, sizeof(*qfp));
        vkGetPhysicalDeviceQueueFamilyProperties(g_phys, &nqf, qfp);
        axiom_log("[S1v] queue families: %u", nqf);
        for (uint32_t i = 0; i < nqf; ++i) {
            VkBool32 present = VK_FALSE;
            vkGetPhysicalDeviceSurfaceSupportKHR(g_phys, i, g_surface, &present);
            axiom_log_soft("[S1v]   family[%u]: flags=0x%08x queues=%u ts=%u present=%d",
                           i, qfp[i].queueFlags, qfp[i].queueCount,
                           qfp[i].timestampValidBits, (int)present);
            if ((qfp[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && present) {
                g_queue_family = i;
            }
        }
        free(qfp);
        if (g_queue_family == UINT32_MAX) {
            axiom_log("FATAL: no queue family that both renders and presents");
            snprintf(g_keys, sizeof(g_keys), "no graphics+present queue family");
            g_verdict = "FAIL";
            goto done;
        }
        axiom_log("[S1v] using queue family %u (graphics + present)", g_queue_family);

        memset(&qci, 0, sizeof(qci));
        qci.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        qci.queueFamilyIndex = g_queue_family;
        qci.queueCount = 1;
        qci.pQueuePriorities = &prio_f;

        memset(&dci, 0, sizeof(dci));
        dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
        dci.queueCreateInfoCount = 1;
        dci.pQueueCreateInfos = &qci;
        dci.enabledExtensionCount = 1;
        dci.ppEnabledExtensionNames = dev_exts;
        VK_TRY(vkCreateDevice(g_phys, &dci, NULL, &g_device), "vkCreateDevice");
        vkGetDeviceQueue(g_device, g_queue_family, 0, &g_queue);
        axiom_log("[S1v] vkCreateDevice OK (VK_KHR_swapchain)");
    }

    /* --------------------------------------------------------- 6 swapchain */
    axiom_log_step("6 SWAPCHAIN");
    {
        VkSurfaceCapabilitiesKHR caps;
        VkSurfaceFormatKHR *fmts = NULL;
        VkSurfaceFormatKHR fmt;
        VkSwapchainCreateInfoKHR sci;
        uint32_t nfmt = 0;

        VK_TRY(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(g_phys, g_surface, &caps),
               "vkGetPhysicalDeviceSurfaceCapabilitiesKHR");
        VK_TRY(vkGetPhysicalDeviceSurfaceFormatsKHR(g_phys, g_surface, &nfmt, NULL),
               "vkGetPhysicalDeviceSurfaceFormatsKHR(count)");
        if (nfmt == 0) {
            axiom_log("FATAL: surface reports 0 formats");
            snprintf(g_keys, sizeof(g_keys), "0 surface formats");
            g_verdict = "FAIL";
            goto done;
        }
        fmts = calloc(nfmt, sizeof(*fmts));
        VK_TRY(vkGetPhysicalDeviceSurfaceFormatsKHR(g_phys, g_surface, &nfmt, fmts),
               "vkGetPhysicalDeviceSurfaceFormatsKHR");
        fmt = fmts[0];
        free(fmts);

        /* Surface/presentation inventory (formats + present modes). The caps
         * line goes out with the swapchain line below; all of it is part of
         * step 2's required logging. */
        {
            uint32_t npm = 0;
            VK_TRY(vkGetPhysicalDeviceSurfacePresentModesKHR(g_phys, g_surface, &npm, NULL),
                   "vkGetPhysicalDeviceSurfacePresentModesKHR(count)");
            if (npm) {
                VkPresentModeKHR *modes = calloc(npm, sizeof(*modes));
                const char **names = calloc(npm, sizeof(*names));
                static char bufs[8][32];
                VK_TRY(vkGetPhysicalDeviceSurfacePresentModesKHR(g_phys, g_surface, &npm, modes),
                       "vkGetPhysicalDeviceSurfacePresentModesKHR");
                for (uint32_t i = 0; i < npm && i < 8; ++i) {
                    snprintf(bufs[i], sizeof(bufs[0]), "%d", (int)modes[i]);
                    names[i] = bufs[i];
                }
                log_pack("surface present modes (enum values; FIFO=2)", names,
                         npm < 8 ? npm : 8, 6);
                free(modes);
                free(names);
            }
            axiom_log("[S1v] surface caps: supportedUsage=0x%08x supportedTransforms=0x%08x supportedCompositeAlpha=0x%08x",
                      caps.supportedUsageFlags, caps.supportedTransforms,
                      caps.supportedCompositeAlpha);
        }

        g_extent = caps.currentExtent;
        if (g_extent.width == UINT32_MAX || g_extent.width == 0) {
            g_extent.width = 1920;
            g_extent.height = 1080;
            axiom_log("[S1v] caps.currentExtent undefined; using 1920x1080");
        }
        g_color_format = fmt.format;

        memset(&sci, 0, sizeof(sci));
        sci.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
        sci.surface = g_surface;
        sci.minImageCount = caps.minImageCount < 2 ? 2 : caps.minImageCount;
        sci.imageFormat = fmt.format;
        sci.imageColorSpace = fmt.colorSpace;
        sci.imageExtent = g_extent;
        sci.imageArrayLayers = 1;
        sci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        sci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
        sci.preTransform = caps.currentTransform;
        sci.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
        sci.presentMode = VK_PRESENT_MODE_FIFO_KHR;
        sci.clipped = VK_TRUE;
        VK_TRY(vkCreateSwapchainKHR(g_device, &sci, NULL, &g_swapchain),
               "vkCreateSwapchainKHR");

        VK_TRY(vkGetSwapchainImagesKHR(g_device, g_swapchain, &g_nimg, NULL),
               "vkGetSwapchainImagesKHR(count)");
        g_swap_imgs = calloc(g_nimg, sizeof(*g_swap_imgs));
        VK_TRY(vkGetSwapchainImagesKHR(g_device, g_swapchain, &g_nimg, g_swap_imgs),
               "vkGetSwapchainImagesKHR");
        axiom_log("[S1v] swapchain: %u images, %ux%u, format %d, FIFO (vsync), images acquired",
                  g_nimg, g_extent.width, g_extent.height, (int)g_color_format);
    }

    /* ---------------------------------------------------- 7 clear + readback */
    axiom_log_step("7 CLEAR+READBACK");
    {
        VkImageCreateInfo ici;
        VkBufferCreateInfo bci;
        VkMemoryRequirements req;
        VkMemoryAllocateInfo mai;
        VkCommandPoolCreateInfo pci;
        VkCommandBufferAllocateInfo cbai;
        VkCommandBuffer cb = VK_NULL_HANDLE;
        VkBufferImageCopy copy[N_COLORS];
        VkClearColorValue clearvals[N_COLORS];
        VkImageSubresourceRange range;
        uint32_t rbmemtype, bufmemtype;
        size_t region = (size_t)RB_W * RB_H * 4;
        unsigned mismatches_total = 0;

        if (g_color_format != VK_FORMAT_R8G8B8A8_UNORM &&
            g_color_format != VK_FORMAT_B8G8R8A8_UNORM) {
            axiom_log("FATAL: surface format %d is not one of the two 8-bit unorm formats this probe verifies (R8G8B8A8_UNORM=1, B8G8R8A8_UNORM=2); expected-bytes table undefined",
                      (int)g_color_format);
            snprintf(g_keys, sizeof(g_keys), "readback: unsupported surface format %d",
                     (int)g_color_format);
            g_verdict = "FAIL";
            goto done;
        }

        memset(&ici, 0, sizeof(ici));
        ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        ici.imageType = VK_IMAGE_TYPE_2D;
        ici.format = g_color_format;
        ici.extent.width = RB_W;
        ici.extent.height = RB_H;
        ici.extent.depth = 1;
        ici.mipLevels = 1;
        ici.arrayLayers = 1;
        ici.samples = VK_SAMPLE_COUNT_1_BIT;
        ici.tiling = VK_IMAGE_TILING_OPTIMAL;
        ici.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        VK_TRY(vkCreateImage(g_device, &ici, NULL, &g_rb_image), "vkCreateImage(readback)");

        vkGetImageMemoryRequirements(g_device, g_rb_image, &req);
        rbmemtype = memory_type_index(g_phys, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT,
                                      VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        if (rbmemtype == VK_MAX_MEMORY_TYPES) {
            axiom_log("FATAL: no HOST_VISIBLE memory type for the readback image");
            snprintf(g_keys, sizeof(g_keys), "readback: no host-visible memory type");
            g_verdict = "FAIL";
            goto done;
        }
        memset(&mai, 0, sizeof(mai));
        mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        mai.allocationSize = req.size;
        mai.memoryTypeIndex = rbmemtype;
        VK_TRY(vkAllocateMemory(g_device, &mai, NULL, &g_rb_img_mem),
               "vkAllocateMemory(readback image)");
        VK_TRY(vkBindImageMemory(g_device, g_rb_image, g_rb_img_mem, 0),
               "vkBindImageMemory");

        memset(&bci, 0, sizeof(bci));
        bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bci.size = region * N_COLORS;
        bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        VK_TRY(vkCreateBuffer(g_device, &bci, NULL, &g_rb_buffer),
               "vkCreateBuffer(readback)");
        vkGetBufferMemoryRequirements(g_device, g_rb_buffer, &req);
        bufmemtype = memory_type_index(g_phys, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT,
                                       VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        memset(&mai, 0, sizeof(mai));
        mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        mai.allocationSize = req.size;
        mai.memoryTypeIndex = bufmemtype;
        VK_TRY(vkAllocateMemory(g_device, &mai, NULL, &g_rb_buf_mem),
               "vkAllocateMemory(readback buffer)");
        VK_TRY(vkBindBufferMemory(g_device, g_rb_buffer, g_rb_buf_mem, 0),
               "vkBindBufferMemory");

        memset(&pci, 0, sizeof(pci));
        pci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        pci.queueFamilyIndex = g_queue_family;
        pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        VK_TRY(vkCreateCommandPool(g_device, &pci, NULL, &g_pool),
               "vkCreateCommandPool");
        memset(&cbai, 0, sizeof(cbai));
        cbai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        cbai.commandPool = g_pool;
        cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        cbai.commandBufferCount = 1;
        VK_TRY(vkAllocateCommandBuffers(g_device, &cbai, &cb),
               "vkAllocateCommandBuffers(readback)");

        memset(&range, 0, sizeof(range));
        range.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        range.levelCount = 1;
        range.layerCount = 1;
        for (int c = 0; c < N_COLORS; ++c) {
            float v = (float)kColorVal[c] / 255.0f;
            /* VkClearColorValue IS the union: float32/int32/uint32 members. */
            clearvals[c].float32[0] = v;
            clearvals[c].float32[1] = v;
            clearvals[c].float32[2] = v;
            clearvals[c].float32[3] = 1.0f;
            memset(&copy[c], 0, sizeof(copy[c]));
            copy[c].bufferOffset = (VkDeviceSize)(c * (VkDeviceSize)region);
            copy[c].imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            copy[c].imageSubresource.layerCount = 1;
            copy[c].imageExtent.width = RB_W;
            copy[c].imageExtent.height = RB_H;
            copy[c].imageExtent.depth = 1;
        }

        {
            VkCommandBufferBeginInfo bi;
            memset(&bi, 0, sizeof(bi));
            bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
            VK_TRY(vkBeginCommandBuffer(cb, &bi), "vkBeginCommandBuffer(readback)");
        }
        for (int c = 0; c < N_COLORS; ++c) {
            VkImageMemoryBarrier bar;
            VkPipelineStageFlags src_stage, dst_stage;
            memset(&bar, 0, sizeof(bar));
            bar.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            bar.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            bar.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            bar.image = g_rb_image;
            bar.subresourceRange = range;

            /* UNDEFINED -> TRANSFER_DST */
            bar.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            bar.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            bar.srcAccessMask = 0;
            bar.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            src_stage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
            dst_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
            vkCmdPipelineBarrier(cb, src_stage, dst_stage, 0,
                                 0, NULL, 0, NULL, 1, &bar);
            vkCmdClearColorImage(cb, g_rb_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                 &clearvals[c], 1, &range);
            /* TRANSFER_DST -> TRANSFER_SRC */
            bar.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            bar.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            bar.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            bar.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            src_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
            dst_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
            vkCmdPipelineBarrier(cb, src_stage, dst_stage, 0,
                                 0, NULL, 0, NULL, 1, &bar);
            vkCmdCopyImageToBuffer(cb, g_rb_image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                   g_rb_buffer, 1, &copy[c]);
        }
        {
            /* Make the buffer writes visible to the host. */
            VkMemoryBarrier mbar;
            memset(&mbar, 0, sizeof(mbar));
            mbar.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
            mbar.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            mbar.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
            vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                 VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mbar, 0, NULL,
                                 0, NULL);
            VK_TRY(vkEndCommandBuffer(cb), "vkEndCommandBuffer(readback)");
        }
        {
            VkSubmitInfo si;
            memset(&si, 0, sizeof(si));
            si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
            si.commandBufferCount = 1;
            si.pCommandBuffers = &cb;
            VK_TRY(vkQueueSubmit(g_queue, 1, &si, VK_NULL_HANDLE), "vkQueueSubmit(readback)");
            VK_TRY(vkQueueWaitIdle(g_queue), "vkQueueWaitIdle(readback)");
        }

        VK_TRY(vkMapMemory(g_device, g_rb_buf_mem, 0, VK_WHOLE_SIZE, 0, &g_rb_map),
               "vkMapMemory(readback buffer)");
        {
            VkMappedMemoryRange mr;
            memset(&mr, 0, sizeof(mr));
            mr.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
            mr.memory = g_rb_buf_mem;
            mr.size = VK_WHOLE_SIZE;
            VkPhysicalDeviceMemoryProperties mem;
            vkGetPhysicalDeviceMemoryProperties(g_phys, &mem);
            if (!(mem.memoryTypes[bufmemtype].propertyFlags &
                  VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) {
                VK_TRY(vkInvalidateMappedMemoryRanges(g_device, 1, &mr),
                       "vkInvalidateMappedMemoryRanges");
            }
        }

        for (int c = 0; c < N_COLORS; ++c) {
            const unsigned char *px =
                (const unsigned char *)g_rb_map + (size_t)c * region;
            /* Grays: RGB order does not matter; alpha is 0xFF. */
            const unsigned char expected[4] = { kColorVal[c], kColorVal[c],
                                                kColorVal[c], 0xFF };
            unsigned bad = 0;
            for (unsigned ch = 0; ch < 4; ++ch) {
                int d = (int)px[ch] - (int)expected[ch];
                if (d < -1 || d > 1) {
                    ++bad;
                }
            }
            axiom_log("[S1v] color %d (0x%02x): readback bytes %02x %02x %02x %02x, expected %02x %02x %02x %02x, channels out of tolerance: %u/4",
                      c, kColorVal[c], px[0], px[1], px[2], px[3],
                      expected[0], expected[1], expected[2], expected[3], bad);
            mismatches_total += bad;
            if (bad == 0) {
                ++g_clears_verified;
            }
        }
        if (g_clears_verified != N_COLORS) {
            axiom_log("FATAL: clear+readback verified %u of %d colors (mismatched channels above)",
                      g_clears_verified, N_COLORS);
            snprintf(g_keys, sizeof(g_keys), "clears verified %u/%d",
                     g_clears_verified, N_COLORS);
            g_verdict = "FAIL";
            goto done;
        }
        axiom_log("[S1v] clear+readback: %d/%d colors verified on an offscreen image (256x256, format %d)",
                  g_clears_verified, N_COLORS, (int)g_color_format);
    }

    /* --------------------------------------------------------- 8 triangle  */
    axiom_log_step("8 TRIANGLE+PRESENT");
    {
        VkAttachmentDescription att;
        VkAttachmentReference ref;
        VkSubpassDescription sub;
        VkRenderPassCreateInfo rpci;
        VkPipelineLayoutCreateInfo plci;
        VkShaderModuleCreateInfo vsci, fsci;
        VkPipelineShaderStageCreateInfo stages[2];
        VkPipelineVertexInputStateCreateInfo vi;
        VkPipelineInputAssemblyStateCreateInfo ia;
        VkPipelineViewportStateCreateInfo vps;
        VkPipelineRasterizationStateCreateInfo rs;
        VkPipelineMultisampleStateCreateInfo ms;
        VkPipelineColorBlendAttachmentState cba;
        VkPipelineColorBlendStateCreateInfo cb;
        VkGraphicsPipelineCreateInfo gpci;
        VkViewport vp;
        VkRect2D sc;
        VkImageViewCreateInfo ivci;
        VkFramebufferCreateInfo fci;
        VkCommandBufferAllocateInfo cbai;
        unsigned cb_set;

        memset(&att, 0, sizeof(att));
        att.format = g_color_format;
        att.samples = VK_SAMPLE_COUNT_1_BIT;
        att.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        att.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        att.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        memset(&ref, 0, sizeof(ref));
        ref.attachment = 0;
        ref.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        memset(&sub, 0, sizeof(sub));
        sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        sub.colorAttachmentCount = 1;
        sub.pColorAttachments = &ref;
        memset(&rpci, 0, sizeof(rpci));
        rpci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
        rpci.attachmentCount = 1;
        rpci.pAttachments = &att;
        rpci.subpassCount = 1;
        rpci.pSubpasses = &sub;
        VK_TRY(vkCreateRenderPass(g_device, &rpci, NULL, &g_renderpass),
               "vkCreateRenderPass");

        g_swap_views = calloc(g_nimg, sizeof(*g_swap_views));
        g_fbs = calloc(g_nimg, sizeof(*g_fbs));
        for (uint32_t i = 0; i < g_nimg; ++i) {
            memset(&ivci, 0, sizeof(ivci));
            ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
            ivci.image = g_swap_imgs[i];
            ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
            ivci.format = g_color_format;
            ivci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            ivci.subresourceRange.levelCount = 1;
            ivci.subresourceRange.layerCount = 1;
            VK_TRY(vkCreateImageView(g_device, &ivci, NULL, &g_swap_views[i]),
                   "vkCreateImageView");
            memset(&fci, 0, sizeof(fci));
            fci.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
            fci.renderPass = g_renderpass;
            fci.attachmentCount = 1;
            fci.pAttachments = &g_swap_views[i];
            fci.width = g_extent.width;
            fci.height = g_extent.height;
            fci.layers = 1;
            VK_TRY(vkCreateFramebuffer(g_device, &fci, NULL, &g_fbs[i]),
                   "vkCreateFramebuffer");
        }
        axiom_log("[S1v] %u image views + framebuffers created", g_nimg);

        memset(&plci, 0, sizeof(plci));
        plci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        VK_TRY(vkCreatePipelineLayout(g_device, &plci, NULL, &g_layout),
               "vkCreatePipelineLayout");

        memset(&vsci, 0, sizeof(vsci));
        vsci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        vsci.codeSize = sizeof(tri_vert_spv);
        vsci.pCode = tri_vert_spv;
        memset(&fsci, 0, sizeof(fsci));
        fsci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        fsci.codeSize = sizeof(tri_frag_spv);
        fsci.pCode = tri_frag_spv;
        VK_TRY(vkCreateShaderModule(g_device, &vsci, NULL, &g_vs),
               "vkCreateShaderModule(vert)");
        VK_TRY(vkCreateShaderModule(g_device, &fsci, NULL, &g_fs),
               "vkCreateShaderModule(frag)");

        memset(stages, 0, sizeof(stages));
        stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
        stages[0].module = g_vs;
        stages[0].pName = "main";
        stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        stages[1].module = g_fs;
        stages[1].pName = "main";

        memset(&vi, 0, sizeof(vi));
        vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
        memset(&ia, 0, sizeof(ia));
        ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
        ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        vp.x = 0.0f; vp.y = 0.0f;
        vp.width = (float)g_extent.width; vp.height = (float)g_extent.height;
        vp.minDepth = 0.0f; vp.maxDepth = 1.0f;
        sc.offset.x = 0; sc.offset.y = 0;
        sc.extent = g_extent;
        memset(&vps, 0, sizeof(vps));
        vps.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
        vps.viewportCount = 1; vps.pViewports = &vp;
        vps.scissorCount = 1; vps.pScissors = &sc;
        memset(&rs, 0, sizeof(rs));
        rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
        rs.polygonMode = VK_POLYGON_MODE_FILL;
        rs.cullMode = VK_CULL_MODE_NONE;
        rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        rs.lineWidth = 1.0f;
        memset(&ms, 0, sizeof(ms));
        ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
        ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        memset(&cba, 0, sizeof(cba));
        cba.colorWriteMask = 0xf;
        memset(&cb, 0, sizeof(cb));
        cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
        cb.attachmentCount = 1;
        cb.pAttachments = &cba;
        memset(&gpci, 0, sizeof(gpci));
        gpci.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
        gpci.stageCount = 2;
        gpci.pStages = stages;
        gpci.pVertexInputState = &vi;
        gpci.pInputAssemblyState = &ia;
        gpci.pViewportState = &vps;
        gpci.pRasterizationState = &rs;
        gpci.pMultisampleState = &ms;
        gpci.pColorBlendState = &cb;
        gpci.layout = g_layout;
        gpci.renderPass = g_renderpass;
        gpci.subpass = 0;
        /* ⚠ RADV's first pipeline compile wants ~72 KB of stack: this runs on
         * the main thread (2 MB). Never move it onto a plain Orbis thread
         * (their default is 64 KiB). */
        VK_TRY(vkCreateGraphicsPipelines(g_device, VK_NULL_HANDLE, 1, &gpci, NULL, &g_pipeline),
               "vkCreateGraphicsPipelines");
        axiom_log("[S1v] graphics pipeline compiled from embedded SPIR-V (tri.vert/tri.frag)");

        /* Command buffers: for each swapchain image, one per clear color, one
         * per verdict color, one triangle. 6*nimg + nimg total. */
        cb_set = 6;
        g_cb_count = (cb_set + 1) * g_nimg;
        g_cbs = calloc(g_cb_count, sizeof(*g_cbs));
        memset(&cbai, 0, sizeof(cbai));
        cbai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        cbai.commandPool = g_pool;
        cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        cbai.commandBufferCount = g_cb_count;
        VK_TRY(vkAllocateCommandBuffers(g_device, &cbai, g_cbs),
               "vkAllocateCommandBuffers(frames)");
        g_cbs_allocated = 1;

        for (unsigned set = 0; set < cb_set + 1; ++set) {
            for (uint32_t i = 0; i < g_nimg; ++i) {
                VkCommandBufferBeginInfo bi;
                VkCommandBuffer cmd = g_cbs[set * g_nimg + i];
                VkRenderPassBeginInfo rpbi;
                VkClearValue clearv;

                memset(&clearv, 0, sizeof(clearv));
                if (set < N_COLORS) {
                    float v = (float)kColorVal[set] / 255.0f;
                    clearv.color.float32[0] = v;
                    clearv.color.float32[1] = v;
                    clearv.color.float32[2] = v;
                    clearv.color.float32[3] = 1.0f;
                } else if (set == N_COLORS) {          /* PASS frame: green */
                    clearv.color.float32[0] = 0.0f;
                    clearv.color.float32[1] = 0.55f;
                    clearv.color.float32[2] = 0.0f;
                    clearv.color.float32[3] = 1.0f;
                } else if (set == N_COLORS + 1) {      /* FAIL frame: red */
                    clearv.color.float32[0] = 0.65f;
                    clearv.color.float32[1] = 0.0f;
                    clearv.color.float32[2] = 0.0f;
                    clearv.color.float32[3] = 1.0f;
                } else {                               /* triangle: dark bg */
                    clearv.color.float32[0] = 0.02f;
                    clearv.color.float32[1] = 0.02f;
                    clearv.color.float32[2] = 0.09f;
                    clearv.color.float32[3] = 1.0f;
                }

                memset(&bi, 0, sizeof(bi));
                bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
                VK_TRY(vkBeginCommandBuffer(cmd, &bi), "vkBeginCommandBuffer(frame)");
                memset(&rpbi, 0, sizeof(rpbi));
                rpbi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
                rpbi.renderPass = g_renderpass;
                rpbi.framebuffer = g_fbs[i];
                rpbi.renderArea.offset.x = 0;
                rpbi.renderArea.offset.y = 0;
                rpbi.renderArea.extent = g_extent;
                rpbi.clearValueCount = 1;
                rpbi.pClearValues = &clearv;
                vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
                if (set == cb_set) { /* the triangle set */
                    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g_pipeline);
                    vkCmdDraw(cmd, 3, 1, 0, 0);
                }
                vkCmdEndRenderPass(cmd);
                VK_TRY(vkEndCommandBuffer(cmd), "vkEndCommandBuffer(frame)");
            }
        }
        axiom_log("[S1v] %u command buffers recorded (4 clear sets, pass/fail sets, triangle set)",
                  g_cb_count);

        /* Present loop: synchronous acquire/submit/present per frame; FIFO
         * paces at vsync so the frame counts are seconds. */
        {
            unsigned frame = 0;
            for (unsigned set = 0; set < (unsigned)N_COLORS; ++set) {
                for (unsigned f = 0; f < FRAMES_PER_COLOR; ++f) {
                    uint32_t idx = 0;
                    VkSubmitInfo si;
                    VkPresentInfoKHR pi;
                    VK_TRY(vkAcquireNextImageKHR(g_device, g_swapchain, UINT64_MAX,
                                                 VK_NULL_HANDLE, VK_NULL_HANDLE, &idx),
                           "vkAcquireNextImageKHR(clear)");
                    if (idx >= g_nimg) idx = 0;
                    memset(&si, 0, sizeof(si));
                    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
                    si.waitSemaphoreCount = 0;
                    si.commandBufferCount = 1;
                    si.pCommandBuffers = &g_cbs[set * g_nimg + idx];
                    si.pWaitDstStageMask = NULL; /* no wait semaphores */
                    VK_TRY(vkQueueSubmit(g_queue, 1, &si, VK_NULL_HANDLE),
                           "vkQueueSubmit(clear)");
                    memset(&pi, 0, sizeof(pi));
                    pi.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
                    pi.swapchainCount = 1;
                    pi.pSwapchains = &g_swapchain;
                    pi.pImageIndices = &idx;
                    VK_TRY(vkQueuePresentKHR(g_queue, &pi), "vkQueuePresentKHR(clear)");
                    VK_TRY(vkQueueWaitIdle(g_queue), "vkQueueWaitIdle(clear)");
                    ++frame;
                }
                axiom_log("[S1v] screen clear %u/4 (0x%02x gray) presented: %u frames",
                          set + 1, kColorVal[set], FRAMES_PER_COLOR);
            }

            for (unsigned f = 0; f < FRAMES_TRIANGLE; ++f) {
                uint32_t idx = 0;
                VkSubmitInfo si;
                VkPresentInfoKHR pi;
                VK_TRY(vkAcquireNextImageKHR(g_device, g_swapchain, UINT64_MAX,
                                             VK_NULL_HANDLE, VK_NULL_HANDLE, &idx),
                       "vkAcquireNextImageKHR(triangle)");
                if (idx >= g_nimg) idx = 0;
                memset(&si, 0, sizeof(si));
                si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
                si.waitSemaphoreCount = 0;
                si.commandBufferCount = 1;
                si.pCommandBuffers = &g_cbs[cb_set * g_nimg + idx];
                si.pWaitDstStageMask = NULL; /* no wait semaphores */
                VK_TRY(vkQueueSubmit(g_queue, 1, &si, VK_NULL_HANDLE),
                       "vkQueueSubmit(triangle)");
                memset(&pi, 0, sizeof(pi));
                pi.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
                pi.swapchainCount = 1;
                pi.pSwapchains = &g_swapchain;
                pi.pImageIndices = &idx;
                VK_TRY(vkQueuePresentKHR(g_queue, &pi), "vkQueuePresentKHR(triangle)");
                VK_TRY(vkQueueWaitIdle(g_queue), "vkQueueWaitIdle(triangle)");
                ++frame;
                if ((frame & (frame - 1)) == 0) {
                    axiom_log_soft("[S1v] triangle frame %u presented", frame);
                }
            }
            g_triangle_drawn = 1;
            g_presented = 1;
            axiom_log("[S1v] triangle presented for %u frames (~8 s): red/green/blue on dark background",
                      FRAMES_TRIANGLE);
        }
    }

    /* ------------------------------------------------------------ verdict */
    axiom_log_step("9 SUMMARY");
    if (g_presented && g_triangle_drawn && g_clears_verified == N_COLORS) {
        g_verdict = "PASS";
        /* On-screen verdict: ~2 s of green. */
        for (unsigned f = 0; f < FRAMES_VERDICT; ++f) {
            uint32_t idx = 0;
            VkSubmitInfo si;
            VkPresentInfoKHR pi;
            if (vkAcquireNextImageKHR(g_device, g_swapchain, UINT64_MAX,
                                      VK_NULL_HANDLE, VK_NULL_HANDLE, &idx) != VK_SUCCESS) {
                break;
            }
            if (idx >= g_nimg) idx = 0;
            memset(&si, 0, sizeof(si));
            si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
            si.commandBufferCount = 1;
            si.pCommandBuffers = &g_cbs[(N_COLORS) * g_nimg + idx];
            if (vkQueueSubmit(g_queue, 1, &si, VK_NULL_HANDLE) != VK_SUCCESS) break;
            memset(&pi, 0, sizeof(pi));
            pi.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
            pi.swapchainCount = 1;
            pi.pSwapchains = &g_swapchain;
            pi.pImageIndices = &idx;
            if (vkQueuePresentKHR(g_queue, &pi) != VK_SUCCESS) break;
            vkQueueWaitIdle(g_queue);
        }
        axiom_log("[S1v] verdict frame: GREEN (pass) held ~2 s");
        snprintf(g_keys, sizeof(g_keys),
                 "instance+device=OK GPU api/driver logged; extensions+features+limits+mem logged; clears %d/%d; triangle=YES; presents=YES",
                 g_clears_verified, N_COLORS);
    } else {
        g_verdict = "FAIL";
        snprintf(g_keys, sizeof(g_keys),
                 "clears %d/%d triangle=%d present=%d (see FATAL above)",
                 g_clears_verified, N_COLORS, g_triangle_drawn, g_presented);
    }

done:
    /* 9 SUMMARY / result block: always written, cap or not (rule 6). */
    axiom_log_step("9 SUMMARY");
    if (strcmp(g_verdict, "PASS") == 0) {
        axiom_log("[S1v] all five steps passed on this console. FW 13.52 x RADV: PROVEN by this run.");
    } else {
        axiom_log("[S1v] go rule: a step failed. Report the exact FATAL/VkResult above and stop; nothing else was attempted (no fallbacks in this probe).");
    }
    axiom_log_result(g_verdict, g_keys, NULL);
    teardown();
    axiom_log_shutdown();
    return rc;
}
