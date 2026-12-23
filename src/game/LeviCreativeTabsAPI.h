#ifndef LEVI_CREATIVE_TABS_API_H
#define LEVI_CREATIVE_TABS_API_H

#include <stdint.h>

#if defined(__GNUC__) || defined(__clang__)
#define LCT_EXPORT __attribute__((visibility("default")))
#else
#define LCT_EXPORT
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define LCT_ABI_VERSION 1u

typedef uint64_t LCT_Provider;
typedef int32_t LCT_Status;

enum {
    LCT_OK = 0,
    LCT_INVALID = 1,
    LCT_CONFLICT = 2,
    LCT_NOT_FOUND = 3,
    LCT_UNAVAILABLE = 4,
    LCT_LIMIT = 5,
    LCT_INTERNAL = 6
};

enum {
    LCT_CAP_REGISTRY = 1u << 0,
    LCT_CAP_ENGINE = 1u << 1,
    LCT_CAP_JSON_UI = 1u << 2,
    LCT_CAP_ITEM_TAGS = 1u << 3,
    LCT_CAP_AUX_SELECTORS = 1u << 4
};

typedef struct LCT_StringList {
    const char *const *values;
    uint32_t count;
} LCT_StringList;

typedef struct LCT_TabV1 {
    uint32_t struct_size;
    const char *id;
    const char *title_key;
    const char *fallback_title;
    const char *icon_texture;
    int32_t priority;
    LCT_StringList include_items;
    LCT_StringList include_namespaces;
    LCT_StringList include_tags;
    LCT_StringList exclude_items;

    const char *icon_item;
} LCT_TabV1;

#define LCT_TAB_V1_INIT {(uint32_t)sizeof(LCT_TabV1), 0, 0, 0, 0, 0, {0, 0}, {0, 0}, {0, 0}, {0, 0}, 0}

typedef struct LCT_TabInfoV1 {
    uint32_t struct_size;
    char id[132];
    char title[260];
    char owner[132];
    int32_t priority;
    uint32_t page;
    uint32_t slot;
} LCT_TabInfoV1;

typedef struct LCT_ApiV1 {
    uint32_t struct_size;
    uint32_t abi_version;

    LCT_Status (*create_provider)(const char *owner_name, LCT_Provider *out_provider);

    LCT_Status (*destroy_provider)(LCT_Provider provider);

    LCT_Status (*upsert_tab)(LCT_Provider provider, const LCT_TabV1 *tab);
    LCT_Status (*remove_tab)(LCT_Provider provider, const char *id);
    LCT_Status (*remove_provider_tabs)(LCT_Provider provider);

    uint64_t (*registry_generation)(void);

    uint32_t (*tab_count)(void);
    LCT_Status (*get_tab_info)(uint32_t index, LCT_TabInfoV1 *out_info);
    uint32_t (*capabilities)(void);
} LCT_ApiV1;

LCT_EXPORT const LCT_ApiV1 *LCT_GetAPI(uint32_t requested_abi);

#ifdef __cplusplus
}
#endif

#if defined(__ANDROID__) && !defined(LCT_NO_LOADER_HELPER)
#include <dlfcn.h>
static inline const LCT_ApiV1 *LCT_LoadApi(void) {
    typedef const LCT_ApiV1 *(*GetApiFn)(uint32_t);
    void *handle = dlopen("libLeviCreativeTabs.so", RTLD_NOW | RTLD_NOLOAD);
    GetApiFn fn = 0;
    if (handle) {
        fn = (GetApiFn)dlsym(handle, "LCT_GetAPI");
    }
    if (!fn) {
        fn = (GetApiFn)dlsym(RTLD_DEFAULT, "LCT_GetAPI");
    }
    const LCT_ApiV1 *api = fn ? fn(LCT_ABI_VERSION) : 0;
    if (handle) {
        dlclose(handle);
    }
    return api;
}
#endif

#endif
