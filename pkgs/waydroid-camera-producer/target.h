// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Jean Lucas <jean@4ray.co>
#pragma once
#include <pipewire/pipewire.h>
#include <spa/utils/string.h>
#include <cstdint>
#include <cstring>

// Controls deliberately require an object serial, not a reusable node id or
// friendly name. Resolve the stable configured sensor name once per stream,
// through the same user's PipeWire core, and fail on ambiguity or timeout.
inline uint64_t camera_serial(const char* name) {
    struct Lookup {
        const char* name;
        pw_thread_loop* loop;
        uint64_t serial = 0;
        int sequence = -1;
        bool done = false, failed = false;
    } lookup{name, pw_thread_loop_new("camera-target", nullptr)};
    if (!lookup.loop) return 0;
    auto* context = pw_context_new(pw_thread_loop_get_loop(lookup.loop), nullptr, 0);
    auto* core = context ? pw_context_connect(context, nullptr, 0) : nullptr;
    if (!core) {
        if (context) pw_context_destroy(context);
        pw_thread_loop_destroy(lookup.loop); return 0;
    }
    auto* registry = pw_core_get_registry(core, PW_VERSION_REGISTRY, 0);
    if (!registry) {
        pw_core_disconnect(core); pw_context_destroy(context);
        pw_thread_loop_destroy(lookup.loop); return 0;
    }
    spa_hook registry_hook{}, core_hook{};
    pw_registry_events events{}; events.version = PW_VERSION_REGISTRY_EVENTS;
    events.global = [](void* data, uint32_t, uint32_t, const char* type, uint32_t, const spa_dict* props) {
        auto& result = *static_cast<Lookup*>(data);
        if (!props || strcmp(type, PW_TYPE_INTERFACE_Node) ||
            !spa_streq(spa_dict_lookup(props, PW_KEY_NODE_NAME), result.name) ||
            !spa_streq(spa_dict_lookup(props, PW_KEY_MEDIA_CLASS), "Video/Source")) return;
        uint64_t serial = 0;
        const char* text = spa_dict_lookup(props, PW_KEY_OBJECT_SERIAL);
        if (!text || !spa_atou64(text, &serial, 10) || !serial || result.serial) result.failed = true;
        else result.serial = serial;
    };
    pw_core_events core_events{}; core_events.version = PW_VERSION_CORE_EVENTS;
    core_events.done = [](void* data, uint32_t id, int sequence) {
        auto& result = *static_cast<Lookup*>(data);
        if (id == PW_ID_CORE && sequence == result.sequence) {
            result.done = true; pw_thread_loop_signal(result.loop, false);
        }
    };
    core_events.error = [](void* data, uint32_t, int, int, const char*) {
        auto& result = *static_cast<Lookup*>(data);
        result.failed = true; pw_thread_loop_signal(result.loop, false);
    };
    pw_registry_add_listener(registry, &registry_hook, &events, &lookup);
    pw_core_add_listener(core, &core_hook, &core_events, &lookup);
    const int started = pw_thread_loop_start(lookup.loop);
    if (started < 0) {
        spa_hook_remove(&registry_hook); spa_hook_remove(&core_hook);
        pw_proxy_destroy(reinterpret_cast<pw_proxy*>(registry));
        pw_core_disconnect(core); pw_context_destroy(context);
        pw_thread_loop_destroy(lookup.loop); return 0;
    }
    pw_thread_loop_lock(lookup.loop);
    lookup.sequence = pw_core_sync(core, PW_ID_CORE, 0);
    timespec deadline{};
    if (lookup.sequence < 0 || pw_thread_loop_get_time(lookup.loop, &deadline, 3 * SPA_NSEC_PER_SEC) < 0)
        lookup.failed = true;
    while (!lookup.done && !lookup.failed) {
        if (pw_thread_loop_timed_wait_full(lookup.loop, &deadline) != 0) {
            lookup.failed = true; break;
        }
    }
    spa_hook_remove(&registry_hook); spa_hook_remove(&core_hook);
    pw_proxy_destroy(reinterpret_cast<pw_proxy*>(registry));
    pw_core_disconnect(core);
    pw_thread_loop_unlock(lookup.loop); pw_thread_loop_stop(lookup.loop);
    pw_context_destroy(context); pw_thread_loop_destroy(lookup.loop);
    return lookup.done && !lookup.failed ? lookup.serial : 0;
}
