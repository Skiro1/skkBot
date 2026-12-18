#include "format/ast/ast_wasm.hpp"

#include "logger/logger.hpp"
#include "wasm_export.h"

#include <cstdlib>
#include <cstring>
#include <mutex>
#include <vector>

extern "C" const unsigned char skk_ast_wasm[];
extern "C" const unsigned int skk_ast_wasm_len;

namespace skk::ast::wasm {
namespace {

std::mutex s_wasmMutex;

enum Tag : uint8_t {
    TagUndefined = 0,
    TagWindow = 1,
    TagError = 2,
    TagClick = 3,
};

std::vector<uint32_t> g_handles;
std::vector<uint8_t> g_tags;

wasm_module_inst_t g_instance = nullptr;
wasm_exec_env_t g_env = nullptr;

uint32_t addHandle(uint8_t tag, uint32_t value) {
    g_handles.push_back(value);
    g_tags.push_back(tag);
    return static_cast<uint32_t>(g_handles.size() - 1);
}

void nop(wasm_exec_env_t, wasm_val_t*) {}
void cloneRef(wasm_exec_env_t, wasm_val_t* args) { args[0].of.i32 = args[0].of.i32; }
void getTime(wasm_exec_env_t, wasm_val_t* args) { args[0].of.f64 = 0.0; }

void clickNew(wasm_exec_env_t, wasm_val_t* args) {
    args[0].of.i32 = static_cast<int32_t>(addHandle(
        TagClick, static_cast<uint32_t>(args[0].of.i32)));
}
void makeUndefined(wasm_exec_env_t, wasm_val_t* args) {
    args[0].of.i32 = static_cast<int32_t>(addHandle(TagUndefined, 0));
}
void makeWindow(wasm_exec_env_t, wasm_val_t* args) {
    args[0].of.i32 = static_cast<int32_t>(addHandle(TagWindow, 0));
}
void makeError(wasm_exec_env_t, wasm_val_t* args) {
    args[0].of.i32 = static_cast<int32_t>(addHandle(TagError, 0));
}
void isUndefined(wasm_exec_env_t, wasm_val_t* args) {
    auto idx = static_cast<uint32_t>(args[0].of.i32);
    args[0].of.i32 = (idx < g_tags.size() && g_tags[idx] == TagUndefined) ? 1 : 0;
}
void isWindow(wasm_exec_env_t, wasm_val_t* args) {
    auto idx = static_cast<uint32_t>(args[0].of.i32);
    args[0].of.i32 = (idx < g_tags.size() && g_tags[idx] == TagWindow) ? 1 : 0;
}
void report(wasm_exec_env_t, wasm_val_t* args) {
    auto* mem = static_cast<uint8_t*>(wasm_runtime_addr_app_to_native(g_instance, 0));
    if (!mem || !args[0].of.i32 || !args[1].of.i32) return;
    skkbot2::log::info("[AST/wasm] {}", std::string(
        reinterpret_cast<char*>(mem + args[0].of.i32),
        static_cast<size_t>(args[1].of.i32)));
}

NativeSymbol g_symbols[] = {
    {"__wbindgen_object_drop_ref", nop, "(i)", nullptr},
    {"__wbg_click_new", clickNew, "(i)i", nullptr},
    {"__wbg_log_5d2f2656ef4f052f", report, "(ii)", nullptr},
    {"__wbg_error_2704ae79e4c75ea3", report, "(ii)", nullptr},
    {"__wbg_stack_658279fe44541cf6", nop, "(ii)", nullptr},
    {"__wbg_error_f851667af71bcfc6", report, "(ii)", nullptr},
    {"__wbg_newnoargs_e258087cd0daa0ea", makeError, "(ii)i", nullptr},
    {"__wbg_call_27c0f87801dedf93", makeError, "(ii)i", nullptr},
    {"__wbindgen_throw", nop, "(ii)", nullptr},
    {"__wbg_instanceof_Window_f401953a2cf86220", isWindow, "(i)i", nullptr},
    {"__wbg_document_5100775d18896c16", makeUndefined, "(i)i", nullptr},
    {"__wbg_body_edb1908d3ceff3a1", makeUndefined, "(i)i", nullptr},
    {"__wbg_new_abda76e883ba8a5f", makeError, "()i", nullptr},
    {"__wbg_new0_7d84e5b2cd9fdc73", makeError, "()i", nullptr},
    {"__wbg_self_ce0dbfc45cf2f5be", makeWindow, "()i", nullptr},
    {"__wbg_window_c6fb939a7f436783", makeWindow, "()i", nullptr},
    {"__wbg_globalThis_d1e6af4856ba331b", makeUndefined, "()i", nullptr},
    {"__wbg_global_207b558942527489", makeUndefined, "()i", nullptr},
    {"__wbg_getTime_2bc4375165f02d15", getTime, "(i)F", nullptr},
    {"__wbindgen_is_undefined", isUndefined, "(i)i", nullptr},
    {"__wbindgen_object_clone_ref", cloneRef, "(i)i", nullptr},
};

constexpr uint32_t kSymbolCount = sizeof(g_symbols) / sizeof(g_symbols[0]);
constexpr size_t kPoolSize = 16 * 1024 * 1024;

wasm_val_t i32(int32_t v) {
    wasm_val_t x;
    std::memset(&x, 0, sizeof(x));
    x.kind = WASM_I32;
    x.of.i32 = v;
    return x;
}

wasm_val_t resI32() {
    wasm_val_t x;
    std::memset(&x, 0, sizeof(x));
    x.kind = WASM_I32;
    return x;
}

wasm_val_t resF32() {
    wasm_val_t x;
    std::memset(&x, 0, sizeof(x));
    x.kind = WASM_F32;
    return x;
}

wasm_val_t resF64() {
    wasm_val_t x;
    std::memset(&x, 0, sizeof(x));
    x.kind = WASM_F64;
    return x;
}

wasm_function_inst_t lookup(const char* name) {
    return wasm_runtime_lookup_function(g_instance, name);
}

bool callA(const char* name, uint32_t numResults, wasm_val_t* results,
           uint32_t numArgs, wasm_val_t* args, std::string& outReason,
           const char* failMsg) {
    auto* fn = lookup(name);
    if (!fn) {
        outReason = std::string("wasm: function not found: ") + name;
        return false;
    }
    if (!wasm_runtime_call_wasm_a(g_env, fn, numResults, results, numArgs, args)) {
        const char* ex = wasm_runtime_get_exception(g_instance);
        if (ex && *ex) outReason = std::string(failMsg) + " (" + ex + ")";
        else outReason = failMsg;
        return false;
    }
    return true;
}

bool startRuntime(std::string& reason) {
    RuntimeInitArgs init;
    std::memset(&init, 0, sizeof(init));
    init.mem_alloc_type = Alloc_With_Pool;
    init.mem_alloc_option.pool.heap_buf = std::malloc(kPoolSize);
    init.mem_alloc_option.pool.heap_size = kPoolSize;
    if (!init.mem_alloc_option.pool.heap_buf) {
        reason = "не удалось выделить пул для wasm";
        return false;
    }
    if (!wasm_runtime_full_init(&init)) {
        reason = "wasm-рантайм не инициализировался";
        return false;
    }
    if (!wasm_runtime_register_natives("wbg", g_symbols, kSymbolCount)) {
        reason = "не удалось зарегистрировать импорты wbg";
        return false;
    }

    char err[256] = {0};
    static std::vector<uint8_t> moduleCopy;
    moduleCopy.assign(skk_ast_wasm, skk_ast_wasm + skk_ast_wasm_len);
    wasm_module_t mod =
        wasm_runtime_load(moduleCopy.data(), skk_ast_wasm_len, err, sizeof(err));
    if (!mod) {
        reason = std::string("wasm не загрузился: ") + err;
        return false;
    }
    g_instance = wasm_runtime_instantiate(mod, 64 * 1024, 64 * 1024, err, sizeof(err));
    if (!g_instance) {
        reason = std::string("wasm не инстанцировался: ") + err;
        return false;
    }
    g_env = wasm_runtime_create_exec_env(g_instance, 64 * 1024);
    if (!g_env) {
        reason = "не удалось создать окружение исполнения wasm";
        return false;
    }

    if (!wasm_runtime_call_wasm_a(g_env, lookup("__wbindgen_start"), 0, nullptr, 0, nullptr)) {
        reason = "wasm не прошёл инициализацию";
        return false;
    }

    skkbot2::log::info("[AST/wasm] конвертер Astral загружен");
    return true;
}

bool ensureRuntime(std::string& reason) {
    if (g_instance && g_env) return true;
    static std::once_flag once;
    std::call_once(once, [&] { startRuntime(reason); });
    return g_instance != nullptr && g_env != nullptr;
}

}

bool convert(std::span<const uint8_t> data, Output& out, std::string& outReason) {
    std::lock_guard<std::mutex> lock(s_wasmMutex);
    std::string reason;
    if (!ensureRuntime(reason)) {
        outReason = reason.empty() ? "wasm runtime not initialized" : reason;
        return false;
    }

    const auto n = static_cast<int32_t>(data.size());

    wasm_val_t newStack = resI32();
    wasm_val_t reserveSlot = i32(-16);
    if (!callA("__wbindgen_add_to_stack_pointer", 1, &newStack, 1, &reserveSlot, outReason,
               "wasm: failed to reserve result slot")) {
        return false;
    }
    const auto retptr = static_cast<uint32_t>(newStack.of.i32);

    auto restoreStack = [&]() {
        wasm_val_t giveBackResult = resI32();
        wasm_val_t giveBack = i32(16);
        std::string tmp;
        callA("__wbindgen_add_to_stack_pointer", 1, &giveBackResult, 1, &giveBack, tmp,
              "wasm: failed to restore stack pointer");
    };

    wasm_val_t mallocArgs[2] = {i32(n), i32(1)};
    wasm_val_t dataPtr = resI32();
    if (!callA("__wbindgen_malloc", 1, &dataPtr, 2, mallocArgs, outReason,
               "wasm: malloc for input failed")) {
        restoreStack();
        return false;
    }

    auto* mem = static_cast<uint8_t*>(wasm_runtime_addr_app_to_native(g_instance, 0));
    if (!mem) { outReason = "wasm: memory export unavailable"; restoreStack(); return false; }
    std::memcpy(mem + dataPtr.of.i32, data.data(), data.size());

    wasm_val_t converter = resI32();
    if (!callA("converter_new", 1, &converter, 0, nullptr, outReason,
               "wasm: converter_new failed")) {
        restoreStack();
        return false;
    }

    wasm_val_t loadArgs[5] = {
        i32(static_cast<int32_t>(retptr)), i32(converter.of.i32), i32(dataPtr.of.i32),
        i32(n), i32(kFormatAstV9),
    };
    if (!callA("converter_load", 0, nullptr, 5, loadArgs, outReason,
               "wasm: converter_load failed")) {
        restoreStack();
        return false;
    }

    mem = static_cast<uint8_t*>(wasm_runtime_addr_app_to_native(g_instance, 0));
    if (!mem) { outReason = "wasm: memory export unavailable after load"; restoreStack(); return false; }
    const auto* slot = reinterpret_cast<const uint32_t*>(mem + retptr);
    const bool failed = slot[1] != 0;

    wasm_val_t count = resI32();
    std::string countErr;
    const bool counted = callA("converter_length", 1, &count, 1, &converter, countErr,
                               "wasm: converter_length failed");

    wasm_val_t tps = resF32();
    std::string tpsErr;
    wasm_runtime_call_wasm_a(g_env, lookup("converter_get_fps"), 1, &tps, 1, &converter);

    if (!failed && counted) {
        if (count.of.i32 < 0 || count.of.i32 > 10'000'000) {
            outReason = "wasm: invalid click count: " + std::to_string(count.of.i32);
            restoreStack();
            return false;
        }
        out.tps = static_cast<double>(tps.of.f32);
        out.clicks.clear();
        out.clicks.reserve(static_cast<size_t>(count.of.i32));
        for (int32_t i = 0; i < count.of.i32; ++i) {
            wasm_val_t clickArgs[2] = {i32(converter.of.i32), i32(i)};
            wasm_val_t click = resI32();
            if (!callA("converter_click_at", 1, &click, 2, clickArgs, outReason,
                       "wasm: converter_click_at failed")) {
                restoreStack();
                return false;
            }
            wasm_val_t frame = resI32();
            wasm_val_t p1 = resI32();
            wasm_val_t p2 = resI32();
            std::string tmp;
            callA("__wbg_get_click_frame", 1, &frame, 1, &click, tmp, "wasm: get_click_frame failed");
            callA("__wbg_get_click_p1", 1, &p1, 1, &click, tmp, "wasm: get_click_p1 failed");
            callA("__wbg_get_click_p2", 1, &p2, 1, &click, tmp, "wasm: get_click_p2 failed");
            out.clicks.push_back(Click{static_cast<uint32_t>(frame.of.i32),
                                       static_cast<Kind>(p1.of.i32),
                                       static_cast<Kind>(p2.of.i32)});
        }
    }

    restoreStack();

    if (failed) {
        outReason = "wasm: converter rejected the file";
        return false;
    }
    if (!counted) {
        outReason = countErr.empty() ? "wasm: converter_length failed" : countErr;
        return false;
    }
    return true;
}

bool saveAs(std::span<const uint8_t> data, uint32_t formatId,
            std::vector<uint8_t>& out, std::string& outReason) {
    std::lock_guard<std::mutex> lock(s_wasmMutex);
    out.clear();
    std::string reason;
    if (!ensureRuntime(reason)) {
        outReason = reason.empty() ? "wasm runtime not initialized" : reason;
        return false;
    }

    const auto n = static_cast<int32_t>(data.size());

    wasm_val_t newStack = resI32();
    wasm_val_t reserveSlot = i32(-16);
    if (!callA("__wbindgen_add_to_stack_pointer", 1, &newStack, 1, &reserveSlot, outReason,
               "wasm: failed to reserve result slot")) {
        return false;
    }
    const auto loadSlot = static_cast<uint32_t>(newStack.of.i32);
    auto restore16 = [&]() {
        wasm_val_t giveBackResult = resI32();
        wasm_val_t giveBack = i32(16);
        std::string tmp;
        callA("__wbindgen_add_to_stack_pointer", 1, &giveBackResult, 1, &giveBack, tmp,
              "wasm: failed to restore stack pointer");
    };

    wasm_val_t mallocArgs[2] = {i32(n), i32(1)};
    wasm_val_t dataPtr = resI32();
    if (!callA("__wbindgen_malloc", 1, &dataPtr, 2, mallocArgs, outReason,
               "wasm: malloc for input failed")) {
        restore16();
        return false;
    }
    auto* mem = static_cast<uint8_t*>(wasm_runtime_addr_app_to_native(g_instance, 0));
    if (!mem) { outReason = "wasm: memory export unavailable"; restore16(); return false; }
    std::memcpy(mem + dataPtr.of.i32, data.data(), data.size());

    wasm_val_t converter = resI32();
    if (!callA("converter_new", 1, &converter, 0, nullptr, outReason,
               "wasm: converter_new failed")) {
        restore16();
        return false;
    }

    wasm_val_t loadArgs[5] = {
        i32(static_cast<int32_t>(loadSlot)), i32(converter.of.i32), i32(dataPtr.of.i32),
        i32(n), i32(kFormatAstV9),
    };
    if (!callA("converter_load", 0, nullptr, 5, loadArgs, outReason,
               "wasm: converter_load failed")) {
        restore16();
        return false;
    }
    mem = static_cast<uint8_t*>(wasm_runtime_addr_app_to_native(g_instance, 0));
    if (!mem) { outReason = "wasm: memory export unavailable after load"; restore16(); return false; }
    if (reinterpret_cast<const uint32_t*>(mem + loadSlot)[1] != 0) {
        outReason = "wasm: converter rejected the file";
        restore16();
        return false;
    }

    newStack = resI32();
    if (!callA("__wbindgen_add_to_stack_pointer", 1, &newStack, 1, &reserveSlot, outReason,
               "wasm: failed to reserve save result slot")) {
        restore16();
        return false;
    }
    const auto saveSlot = static_cast<uint32_t>(newStack.of.i32);

    wasm_val_t saveArgs[3] = {
        i32(static_cast<int32_t>(saveSlot)), i32(converter.of.i32), i32(static_cast<int32_t>(formatId)),
    };
    if (!callA("converter_save", 0, nullptr, 3, saveArgs, outReason,
               "wasm: converter_save failed")) {
        restore16();
        restore16();
        return false;
    }

    mem = static_cast<uint8_t*>(wasm_runtime_addr_app_to_native(g_instance, 0));
    if (!mem) { outReason = "wasm: memory export unavailable after save"; restore16(); restore16(); return false; }
    uint32_t ptr = 0, len = 0;
    std::memcpy(&ptr, mem + saveSlot, 4);
    std::memcpy(&len, mem + saveSlot + 4, 4);
    if (ptr == 0 || len == 0 || len > 64u * 1024u * 1024u) {
        outReason = "wasm: converter_save returned empty/invalid result";
        restore16(); restore16();
        return false;
    }
    out.resize(len);
    mem = static_cast<uint8_t*>(wasm_runtime_addr_app_to_native(g_instance, 0));
    if (!mem) { outReason = "wasm: memory export unavailable before copy"; restore16(); restore16(); return false; }
    std::memcpy(out.data(), mem + ptr, len);

    restore16();
    restore16();
    return true;
}
}
