#include <android/log.h>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <sys/mman.h>
#include <unistd.h>

#include "zygisk_next_api.h"

#define LOG_TAG "RemoveHyperOSAudioRateLimitAllowList"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

#define LIB_AUDIOFLINGER_IMPL_ADJUST_OUT_FRAME_COUNT "_ZN7android16AudioFlingerImpl19adjustOutFrameCountEm19audio_stream_type_tmP20audio_output_flags_tRKNS_7content22AttributionSourceStateES2_mm15audio_devices_t"
#define LIB_MI_AUDIO_POLICY_MANAGER_GET_OUTPUT_FOR_DEVICES "_ZN7android20MiAudioPolicyManager19getOutputForDevicesERKNS_12DeviceVectorE15audio_session_tPK18audio_attributes_tPK12audio_configP20audio_output_flags_tPbNS_2spINS_28PreferredMixerAttributesInfoEEEb"
//#define LIB_AAUDIO_INTERNAL_BUILDER_BUILD "_ZN6aaudio18AudioStreamBuilder5buildEPPNS_11AudioStreamE"

static ZygiskNextAPI api_table;

static bool patch_instruction(uint32_t *insn_ptr, uint32_t replacement, const char *desc) {
    if (!insn_ptr) {
        LOGE("%s: null instruction pointer", desc);
        return false;
    }

    uintptr_t page_size = static_cast<uintptr_t>(getpagesize());
    uintptr_t page_start = reinterpret_cast<uintptr_t>(insn_ptr) & ~(page_size - 1);

    if (mprotect(reinterpret_cast<void *>(page_start), page_size,
                 PROT_READ | PROT_WRITE | PROT_EXEC) != 0) {
        LOGE("%s: mprotect RWX failed, errno: %d", desc, errno);
        return false;
    }

    *insn_ptr = replacement;
    __builtin___clear_cache(reinterpret_cast<char *>(insn_ptr),
                            reinterpret_cast<char *>(insn_ptr) + sizeof(uint32_t));

    if (mprotect(reinterpret_cast<void *>(page_start), page_size, PROT_READ | PROT_EXEC) != 0) {
        LOGE("%s: restore RX failed, errno: %d", desc, errno);
        return false;
    }

    return true;
}

static bool patch_libmiaudiopolicymanager(uintptr_t func_addr, size_t func_size) {
    if (!func_addr) {
        LOGE("libmiaudiopolicymanager target address is null");
        return false;
    }

    auto *ptr = reinterpret_cast<uint32_t *>(func_addr);

    for (size_t i = 0; i < func_size / sizeof(uint32_t); i++) {
        // CBNZ W19, label
        if ((ptr[i] & 0xFF00001F) == 0x35000013) {
            uint32_t imm19 = (ptr[i] >> 5U) & 0x7FFFFU;
            uint32_t new_ins = 0x14000000U | imm19; // B label

            if (patch_instruction(&ptr[i], new_ins, "patch_libmiaudiopolicymanager")) {
                LOGI("Patched MiAudioPolicyManager @ +0x%zx -> 0x%08X", i * sizeof(uint32_t),
                     new_ins);
                return true;
            }
            return false;
        }
    }

    LOGE("MiAudioPolicyManager pattern not found within 0x%zx bytes", func_size);
    return false;
}

static bool patch_libaudioflingerimpl(uintptr_t func_addr, size_t func_size) {
    if (!func_addr) {
        LOGE("libaudioflingerimpl target address is null");
        return false;
    }

    auto *ptr = reinterpret_cast<uint32_t *>(func_addr);

    for (size_t i = 0; i < func_size / sizeof(uint32_t); i++) {
        // CBZ W23, label
        if ((ptr[i] & 0xFF00001F) == 0x34000017) {
            uint32_t imm19 = (ptr[i] >> 5U) & 0x7FFFFU;
            uint32_t new_ins = 0x14000000U | imm19; // B label

            if (patch_instruction(&ptr[i], new_ins, "patch_libaudioflingerimpl")) {
                LOGI("Patched AudioFlingerImpl @ +0x%zx -> 0x%08X", i * sizeof(uint32_t), new_ins);
                return true;
            }
            return false;
        }
    }

    LOGE("AudioFlingerImpl pattern not found within 0x%zx bytes", func_size);
    return false;
}

//static bool patch_libaaudio_internal(uintptr_t func_addr, size_t func_size) {
//    if (!func_addr) {
//        LOGE("libaaudio_internal target address is null");
//        return false;
//    }
//
//    auto *ptr = reinterpret_cast<uint32_t *>(func_addr);
//    constexpr uint32_t kNop = 0xD503201FU;
//    constexpr uint32_t kCsetW28Base = 0x1A9F879CU;
//    constexpr uint32_t kMask = 0xFFFF0FFFU;
//
//    for (size_t i = 0; i < func_size / sizeof(uint32_t); i++) {
//        if ((ptr[i] & kMask) == (kCsetW28Base & kMask)) {
//            if (patch_instruction(&ptr[i], kNop, "patch_libaaudio_internal")) {
//                LOGI("Patched AAudio internal @ +0x%zx -> NOP", i * sizeof(uint32_t));
//                return true;
//            }
//            return false;
//        }
//    }
//
//    LOGE("AAudio internal pattern not found within 0x%zx bytes", func_size);
//    return false;
//}

static void *(*orig_do_dlopen)(const char *name, int flags, const void *extinfo,
                               const void *caller_addr) = nullptr;

static void *do_dlopen_addr = nullptr;

static void *
my_do_dlopen(const char *name, int flags, const void *extinfo, const void *caller_addr) {
    void *library_handle = orig_do_dlopen(name, flags, extinfo, caller_addr);

    static std::atomic<bool> patched_audioflinger{false};
    static std::atomic<bool> patched_policy{false};
    //static std::atomic<bool> patched_aaudio{false};
    size_t size = 0;

    if (!name) {
        return library_handle;
    }

    if (!patched_audioflinger.load() && strstr(name, "libaudioflingerimpl.so")) {
        LOGI("target library: %s loaded", name);
        auto resolver = api_table.newSymbolResolver(name, nullptr);
        if (resolver) {
            auto addr = api_table.symbolLookup(resolver,
                                               LIB_AUDIOFLINGER_IMPL_ADJUST_OUT_FRAME_COUNT, false,
                                               &size);
            LOGI("%s addr: %p, size: %zd", LIB_AUDIOFLINGER_IMPL_ADJUST_OUT_FRAME_COUNT, addr,
                 size);
            patched_audioflinger.store(
                    patch_libaudioflingerimpl(reinterpret_cast<uintptr_t>(addr), size));
            api_table.freeSymbolResolver(resolver);
        } else {
            LOGE("AudioFlingerImpl resolver create failed");
        }
    }

    if (!patched_policy.load() && strstr(name, "libmiaudiopolicymanager.so")) {
        LOGI("target library: %s loaded", name);
        auto resolver = api_table.newSymbolResolver(name, nullptr);
        if (resolver) {
            auto addr = api_table.symbolLookup(resolver,
                                               LIB_MI_AUDIO_POLICY_MANAGER_GET_OUTPUT_FOR_DEVICES,
                                               false, &size);
            LOGI("%s addr: %p, size: %zd", LIB_MI_AUDIO_POLICY_MANAGER_GET_OUTPUT_FOR_DEVICES, addr,
                 size);
            patched_policy.store(
                    patch_libmiaudiopolicymanager(reinterpret_cast<uintptr_t>(addr), size));
            api_table.freeSymbolResolver(resolver);
        } else {
            LOGE("MiAudioPolicyManager resolver create failed");
        }
    }

//    if (!patched_aaudio.load() && strstr(name, "libaaudio_internal.so")) {
//        LOGI("target library: %s loaded", name);
//        auto resolver = api_table.newSymbolResolver(name, nullptr);
//        if (resolver) {
//            auto addr = api_table.symbolLookup(resolver, LIB_AAUDIO_INTERNAL_BUILDER_BUILD, false, &size);
//            LOGI("%s addr: %p, size: %zd", LIB_AAUDIO_INTERNAL_BUILDER_BUILD, addr, size);
//            patched_aaudio.store(patch_libaaudio_internal(reinterpret_cast<uintptr_t>(addr), size));
//            api_table.freeSymbolResolver(resolver);
//        } else {
//            LOGE("AAudio resolver create failed");
//        }
//    }

    if (patched_audioflinger.load() && patched_policy.load() && do_dlopen_addr) {
        if (api_table.inlineUnhook(do_dlopen_addr) == ZN_SUCCESS) {
            LOGI("Inline hook unhook do_dlopen success");
        } else {
            LOGE("Inline hook unhook do_dlopen failed");
        }
    }

    return library_handle;
}

void onModuleLoaded(void *self_handle, const struct ZygiskNextAPI *api) {
    (void) self_handle;
    memcpy(&api_table, api, sizeof(struct ZygiskNextAPI));
    LOGI("module loaded");

    auto linker_resolver = api->newSymbolResolver("linker64", nullptr);
    if (!linker_resolver) {
        LOGE("Failed to create linker resolver");
        return;
    }

    do_dlopen_addr = api->symbolLookup(linker_resolver,
                                       "__dl__Z9do_dlopenPKciPK17android_dlextinfoPKv", false,
                                       nullptr);
    if (!do_dlopen_addr) {
        LOGE("Failed to find do_dlopen");
        api->freeSymbolResolver(linker_resolver);
        return;
    }

    if (api->inlineHook(do_dlopen_addr, reinterpret_cast<void *>(my_do_dlopen),
                        reinterpret_cast<void **>(&orig_do_dlopen)) == ZN_SUCCESS) {
        LOGI("inlineHook(do_dlopen) success");
    } else {
        LOGE("inlineHook(do_dlopen) failed");
    }

    api->freeSymbolResolver(linker_resolver);
}

__attribute__((visibility("default"), unused))
struct ZygiskNextModule zn_module = {
        .target_api_version = ZYGISK_NEXT_API_VERSION_1,
        .onModuleLoaded = onModuleLoaded,
};
