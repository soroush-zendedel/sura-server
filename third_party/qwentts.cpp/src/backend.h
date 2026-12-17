#pragma once
// backend.h: GGML backend initialization
//
// All modules use the same pattern: load all backends, pick best GPU,
// keep CPU as fallback. Each backend_init call returns a fresh backend
// pair with its own device context and memory pool, so independent
// qt_contexts never share allocator state and can run concurrently.
// Sharing within one pipeline (talker, predictor, codec) is done by
// passing the same BackendPair to each module.

#include "ggml-backend.h"
#include "qt-error.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <set>
#include <string>
#include <thread>
#include <utility>

#if defined(__linux__)
#    include <sched.h>
#    include <unistd.h>
#endif

struct BackendPair {
    ggml_backend_t backend;
    ggml_backend_t cpu_backend;
    bool           has_gpu;
};

// CPU quota is a scheduling budget, while affinity determines placement.
// Prefer one worker per distinct physical core in the process's allowed CPU
// set, then cap it by any visible cgroup CPU quota.
#if defined(__linux__)
static int backend_cpu_quota_threads(void) {
    {
        std::ifstream cpu_max("/sys/fs/cgroup/cpu.max");
        std::string quota_text;
        long long period = 0;
        if (cpu_max >> quota_text >> period && period > 0 && quota_text != "max") {
            try {
                const long long quota = std::stoll(quota_text);
                if (quota > 0) {
                    return (int) std::max(1LL, (quota + period - 1) / period);
                }
            } catch (...) {
                // Fall through to the cgroup v1 paths or no quota cap.
            }
        }
    }
    {
        std::ifstream quota_file("/sys/fs/cgroup/cpu/cpu.cfs_quota_us");
        std::ifstream period_file("/sys/fs/cgroup/cpu/cpu.cfs_period_us");
        long long quota = 0;
        long long period = 0;
        if (quota_file >> quota && period_file >> period && quota > 0 && period > 0) {
            return (int) std::max(1LL, (quota + period - 1) / period);
        }
    }
    return 0;
}

static int backend_cpu_physical_cores(void) {
    cpu_set_t allowed;
    CPU_ZERO(&allowed);
    if (sched_getaffinity(0, sizeof(allowed), &allowed) != 0) {
        return 0;
    }

    std::set<std::pair<int, int>> physical_cores;
    int allowed_count = 0;
    bool topology_complete = true;
    for (int cpu = 0; cpu < CPU_SETSIZE; ++cpu) {
        if (!CPU_ISSET(cpu, &allowed)) {
            continue;
        }
        ++allowed_count;
        const std::string base = "/sys/devices/system/cpu/cpu" + std::to_string(cpu) + "/topology/";
        std::ifstream package_file(base + "physical_package_id");
        std::ifstream core_file(base + "core_id");
        int package_id = 0;
        int core_id = 0;
        if (!(package_file >> package_id) || !(core_file >> core_id)) {
            topology_complete = false;
            break;
        }
        physical_cores.emplace(package_id, core_id);
    }
    if (allowed_count == 0 || !topology_complete || physical_cores.empty()) {
        return 0;
    }
    return (int) physical_cores.size();
}
#endif

static int backend_cpu_n_threads(int requested_threads) {
    if (requested_threads > 0) {
        return requested_threads;
    }

    int n = 0;
#if defined(__linux__)
    n = backend_cpu_physical_cores();
    const int quota_threads = backend_cpu_quota_threads();
    if (n > 0 && quota_threads > 0 && quota_threads < n) {
        n = quota_threads;
    }
#endif
    if (n <= 0) {
        // Portable fallback when physical topology is unavailable.
        n = (int) std::thread::hardware_concurrency() / 2;
    }
    return n > 0 ? n : 1;
}

// Standalone CPU backend via Registry API (DL-safe, no ggml-cpu.h needed).
// Sets thread count via proc address since ggml_backend_cpu_device_init_backend
// ignores its params string and always defaults to GGML_DEFAULT_N_THREADS (4).
// Returns NULL on failure.
static ggml_backend_t cpu_backend_new(int n_threads) {
    ggml_backend_dev_t cpu_dev = ggml_backend_dev_by_type(GGML_BACKEND_DEVICE_TYPE_CPU);
    ggml_backend_t     cpu     = NULL;
    if (cpu_dev) {
        cpu = ggml_backend_dev_init(cpu_dev, NULL);
    }
    if (!cpu) {
        cpu = ggml_backend_init_by_type(GGML_BACKEND_DEVICE_TYPE_CPU, NULL);
    }
    if (!cpu) {
        return NULL;
    }

    ggml_backend_dev_t dev = ggml_backend_get_device(cpu);
    ggml_backend_reg_t reg = dev ? ggml_backend_dev_backend_reg(dev) : NULL;
    if (reg) {
        auto set_fn =
            (ggml_backend_set_n_threads_t) ggml_backend_reg_get_proc_address(reg, "ggml_backend_set_n_threads");
        if (set_fn) {
            set_fn(cpu, n_threads);
        }
    }
    return cpu;
}

// Initialize backends: load all available (CUDA, Metal, Vulkan...),
// pick the best one, keep CPU as fallback.
// label: log prefix, e.g. "DiT", "VAE", "LM"
// Each call returns a fresh backend pair with its own memory pool.
// Returns a BackendPair with .backend == NULL when initialisation fails;
// the caller must check this before passing it to any pipeline_*_load.
// Collapse exact consecutive duplicate ggml log lines and report the total
// count when the run ends (tames the CUDA graph capture "reused" flood).
static void qt_ggml_log(enum ggml_log_level level, const char * text, void * user_data) {
    (void) level;
    (void) user_data;
    static char last[256] = { 0 };
    static int  count     = 0;

    if (count > 0 && strcmp(text, last) == 0) {
        count++;
        return;
    }

    if (count > 1) {
        fprintf(stderr, "[Dedup] Previous line repeated %d times total\n", count);
    }

    fputs(text, stderr);
    strncpy(last, text, sizeof(last) - 1);
    last[sizeof(last) - 1] = 0;
    count                  = 1;
    fflush(stderr);
}

static BackendPair backend_init(const char * label, int requested_cpu_threads) {
    // Magic static: log callback install and dynamic backend loading
    // happen exactly once, safe under concurrent qt_init calls.
    static const bool loaded = [] {
        ggml_log_set(qt_ggml_log, nullptr);
        ggml_backend_load_all();
        return true;
    }();
    (void) loaded;

    BackendPair bp = {};

    // GGML_BACKEND env var: force a specific device instead of auto-best.
    // Device names: CUDA0, Vulkan0, CPU, BLAS (see ggml_backend_dev_name).
    const char * force_backend = std::getenv("GGML_BACKEND");
    if (force_backend) {
        bp.backend = ggml_backend_init_by_name(force_backend, nullptr);
        if (!bp.backend) {
            // Assemble the device list inline so the log callback gets one
            // self-contained line instead of three. The available list can
            // grow with each backend that registers, so a std::string here
            // keeps the formatting allocation-free for the common case.
            std::string msg = "[Load] GGML_BACKEND=";
            msg += force_backend;
            msg += " not found. Available:";
            for (size_t i = 0; i < ggml_backend_dev_count(); i++) {
                msg += ' ';
                msg += ggml_backend_dev_name(ggml_backend_dev_get(i));
            }
            qt_log(QT_LOG_ERROR, "%s", msg.c_str());
            return BackendPair{};
        }
    } else {
        bp.backend = ggml_backend_init_best();
    }
    if (!bp.backend) {
        qt_log(QT_LOG_ERROR, "[Load] no backend available");
        return BackendPair{};
    }
    bool best_is_cpu = (strcmp(ggml_backend_name(bp.backend), "CPU") == 0);
    ggml_backend_dev_t selected_dev = ggml_backend_get_device(bp.backend);
    bool selected_is_gpu = selected_dev &&
                           ggml_backend_dev_type(selected_dev) == GGML_BACKEND_DEVICE_TYPE_GPU;
    int  n_threads   = backend_cpu_n_threads(requested_cpu_threads);
    if (best_is_cpu) {
        ggml_backend_free(bp.backend);
        bp.backend     = cpu_backend_new(n_threads);
        bp.cpu_backend = bp.backend;
    } else {
        bp.cpu_backend = cpu_backend_new(n_threads);
    }
    if (!bp.cpu_backend) {
        qt_log(QT_LOG_ERROR, "[Load] failed to init CPU backend");
        if (bp.backend && bp.backend != bp.cpu_backend) {
            ggml_backend_free(bp.backend);
        }
        return BackendPair{};
    }
    // CPU BLAS is a distinct (ACCEL-class) backend, not a GPU. Configure its
    // worker count through the backend registry when it provides the setter.
    if (!best_is_cpu && selected_dev) {
        ggml_backend_reg_t reg = ggml_backend_dev_backend_reg(selected_dev);
        if (reg) {
            auto set_fn = (ggml_backend_set_n_threads_t) ggml_backend_reg_get_proc_address(
                reg, "ggml_backend_set_n_threads");
            if (set_fn) {
                set_fn(bp.backend, n_threads);
            }
        }
    }
    bp.has_gpu = selected_is_gpu;
    qt_log(QT_LOG_INFO, "[Load] %s backend: %s (CPU threads: %d)", label, ggml_backend_name(bp.backend), n_threads);
    return bp;
}

// Free a backend pair returned by backend_init.
static void backend_release(ggml_backend_t backend, ggml_backend_t cpu_backend) {
    if (backend && backend != cpu_backend) {
        ggml_backend_free(backend);
    }
    if (cpu_backend) {
        ggml_backend_free(cpu_backend);
    }
}

// Create a scheduler from a backend pair.
// max_nodes: graph size hint (4096 for small models, 8192 for large)
// When a GPU is present, use its host buffer type for the CPU backend so
// pinned memory can reduce transfers. CPU BLAS shares host memory with CPU,
// and the scheduler sends unsupported operations to the CPU backend.
static ggml_backend_sched_t backend_sched_new(BackendPair bp, int max_nodes) {
    ggml_backend_t             backends[2] = { bp.backend, bp.cpu_backend };
    ggml_backend_buffer_type_t bufts[2]    = { NULL, NULL };
    int                        n           = (bp.backend == bp.cpu_backend) ? 1 : 2;

    bufts[0] = ggml_backend_get_default_buffer_type(bp.backend);
    if (n == 2) {
        ggml_backend_dev_t         gpu_dev   = ggml_backend_get_device(bp.backend);
        ggml_backend_buffer_type_t host_buft = gpu_dev ? ggml_backend_dev_host_buffer_type(gpu_dev) : NULL;
        bufts[1] = host_buft ? host_buft : ggml_backend_get_default_buffer_type(bp.cpu_backend);
    }

    ggml_backend_sched_t sched = ggml_backend_sched_new(backends, bufts, n, max_nodes, false, true);
    if (!sched) {
        qt_log(QT_LOG_ERROR, "[Load] failed to create scheduler");
        return nullptr;
    }
    return sched;
}
