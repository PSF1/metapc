/*
 * MetaPC - wasmtime smoke test
 *
 * Checks that the wasmtime C API works on a platform before plugins are
 * built on it. Everything a plugin would need is exercised:
 *   - compiling a module at run time (Cranelift JIT), as a CPU core that
 *     generates code per guest block would do;
 *   - a module calling a host function (the bridge API);
 *   - the host writing linear memory that the module reads (guest RAM);
 *   - the speed of a compiled loop and the cost of compiling small modules.
 *
 * Exit code 0 when every check passes.
 *
 * MetaPC is licensed under GPL v2.0, see COPYING.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wasm.h>
#include <wasmtime.h>

static int failures;

static double now_s(void) {
        struct timespec ts;
        timespec_get(&ts, TIME_UTC);
        return ts.tv_sec + ts.tv_nsec / 1e9;
}

static void check(int ok, const char *what) {
        printf("%s: %s\n", ok ? "PASS" : "FAIL", what);
        if (!ok)
                failures++;
}

static void die(const char *what, wasmtime_error_t *error, wasm_trap_t *trap) {
        wasm_byte_vec_t msg;
        if (error) {
                wasmtime_error_message(error, &msg);
                wasmtime_error_delete(error);
        } else {
                wasm_trap_message(trap, &msg);
                wasm_trap_delete(trap);
        }
        fprintf(stderr, "FAIL: %s: %.*s\n", what, (int)msg.size, msg.data);
        wasm_byte_vec_delete(&msg);
        exit(1);
}

static wasmtime_module_t *compile_wat(wasm_engine_t *engine, const char *wat) {
        wasm_byte_vec_t wasm;
        wasmtime_error_t *error = wasmtime_wat2wasm(wat, strlen(wat), &wasm);
        if (error)
                die("wat2wasm", error, NULL);
        wasmtime_module_t *module = NULL;
        error = wasmtime_module_new(engine, (const uint8_t *)wasm.data, wasm.size, &module);
        wasm_byte_vec_delete(&wasm);
        if (error)
                die("module_new", error, NULL);
        return module;
}

static int host_calls;

/* env.host_add(a, b) = a + b, counted. */
static wasm_trap_t *host_add(void *env, wasmtime_caller_t *caller, const wasmtime_val_t *args, size_t nargs,
                             wasmtime_val_t *results, size_t nresults) {
        (void)env;
        (void)caller;
        (void)nargs;
        (void)nresults;
        host_calls++;
        results[0].kind = WASMTIME_I32;
        results[0].of.i32 = args[0].of.i32 + args[1].of.i32;
        return NULL;
}

static const char *main_wat =
        "(module\n"
        "  (import \"env\" \"host_add\" (func $host_add (param i32 i32) (result i32)))\n"
        "  (memory (export \"ram\") 16)\n"
        "  (func (export \"call_host\") (param i32 i32) (result i32)\n"
        "    (call $host_add (local.get 0) (local.get 1)))\n"
        "  ;; Sum of the first n bytes of memory.\n"
        "  (func (export \"mem_sum\") (param $n i32) (result i32)\n"
        "    (local $i i32) (local $s i32)\n"
        "    (block $done (loop $next\n"
        "      (br_if $done (i32.ge_u (local.get $i) (local.get $n)))\n"
        "      (local.set $s (i32.add (local.get $s) (i32.load8_u (local.get $i))))\n"
        "      (local.set $i (i32.add (local.get $i) (i32.const 1)))\n"
        "      (br $next)))\n"
        "    (local.get $s))\n"
        "  ;; n steps of a 64-bit LCG, to time compiled code.\n"
        "  (func (export \"lcg\") (param $n i64) (result i64)\n"
        "    (local $x i64)\n"
        "    (local.set $x (i64.const 1))\n"
        "    (block $done (loop $next\n"
        "      (br_if $done (i64.eqz (local.get $n)))\n"
        "      (local.set $x (i64.add (i64.mul (local.get $x) (i64.const 6364136223846793005))\n"
        "                             (i64.const 1442695040888963407)))\n"
        "      (local.set $n (i64.sub (local.get $n) (i64.const 1)))\n"
        "      (br $next)))\n"
        "    (local.get $x)))\n";

static wasmtime_func_t get_func(wasmtime_context_t *ctx, wasmtime_instance_t *inst, const char *name) {
        wasmtime_extern_t item;
        if (!wasmtime_instance_export_get(ctx, inst, name, strlen(name), &item) || item.kind != WASMTIME_EXTERN_FUNC) {
                fprintf(stderr, "FAIL: export %s missing\n", name);
                exit(1);
        }
        return item.of.func;
}

static wasmtime_val_t call1(wasmtime_context_t *ctx, wasmtime_func_t *f, wasmtime_val_t *args, size_t nargs,
                            const char *what) {
        wasmtime_val_t result;
        wasm_trap_t *trap = NULL;
        wasmtime_error_t *error = wasmtime_func_call(ctx, f, args, nargs, &result, 1, &trap);
        if (error || trap)
                die(what, error, trap);
        return result;
}

int main(void) {
        wasm_engine_t *engine = wasm_engine_new();
        wasmtime_store_t *store = wasmtime_store_new(engine, NULL, NULL);
        wasmtime_context_t *ctx = wasmtime_store_context(store);
        wasmtime_linker_t *linker = wasmtime_linker_new(engine);

        wasm_valtype_t *params[2] = {wasm_valtype_new(WASM_I32), wasm_valtype_new(WASM_I32)};
        wasm_valtype_t *res[1] = {wasm_valtype_new(WASM_I32)};
        wasm_valtype_vec_t pvec, rvec;
        wasm_valtype_vec_new(&pvec, 2, params);
        wasm_valtype_vec_new(&rvec, 1, res);
        wasm_functype_t *ty = wasm_functype_new(&pvec, &rvec);
        wasmtime_error_t *error = wasmtime_linker_define_func(linker, "env", 3, "host_add", 8, ty, host_add, NULL, NULL);
        wasm_functype_delete(ty);
        if (error)
                die("define host_add", error, NULL);

        double t0 = now_s();
        wasmtime_module_t *module = compile_wat(engine, main_wat);
        double t_compile = now_s() - t0;

        wasmtime_instance_t inst;
        wasm_trap_t *trap = NULL;
        error = wasmtime_linker_instantiate(linker, ctx, module, &inst, &trap);
        if (error || trap)
                die("instantiate", error, trap);
        check(1, "compile and instantiate a module at run time");
        printf("      main module compiled in %.2f ms\n", t_compile * 1e3);

        /* Host function called from compiled code. */
        wasmtime_func_t f_host = get_func(ctx, &inst, "call_host");
        wasmtime_val_t args[2];
        args[0].kind = WASMTIME_I32;
        args[0].of.i32 = 40;
        args[1].kind = WASMTIME_I32;
        args[1].of.i32 = 2;
        wasmtime_val_t r = call1(ctx, &f_host, args, 2, "call_host");
        check(r.of.i32 == 42 && host_calls == 1, "module calls a host function");

        /* Host writes linear memory, module reads it. */
        wasmtime_extern_t ram;
        if (!wasmtime_instance_export_get(ctx, &inst, "ram", 3, &ram) || ram.kind != WASMTIME_EXTERN_MEMORY) {
                fprintf(stderr, "FAIL: export ram missing\n");
                return 1;
        }
        uint8_t *mem = wasmtime_memory_data(ctx, &ram.of.memory);
        size_t mem_size = wasmtime_memory_data_size(ctx, &ram.of.memory);
        int expected = 0;
        for (int i = 0; i < 65536; i++) {
                mem[i] = (uint8_t)(i * 7);
                expected += (uint8_t)(i * 7);
        }
        wasmtime_func_t f_sum = get_func(ctx, &inst, "mem_sum");
        args[0].of.i32 = 65536;
        r = call1(ctx, &f_sum, args, 1, "mem_sum");
        check(mem_size == 16 * 65536 && r.of.i32 == expected, "module reads memory written by the host");

        /* Speed of compiled code against the same loop in C. */
        const int64_t n = 200000000;
        wasmtime_func_t f_lcg = get_func(ctx, &inst, "lcg");
        args[0].kind = WASMTIME_I64;
        args[0].of.i64 = n;
        t0 = now_s();
        r = call1(ctx, &f_lcg, args, 1, "lcg");
        double t_wasm = now_s() - t0;
        volatile int64_t vn = n;
        uint64_t x = 1;
        t0 = now_s();
        for (int64_t i = vn; i; i--)
                x = x * 6364136223846793005ull + 1442695040888963407ull;
        double t_c = now_s() - t0;
        check((uint64_t)r.of.i64 == x, "compiled loop gives the same result as C");
        printf("      %lld LCG steps: wasm %.3f s (%.2f ns/step), C %.3f s, wasm/C %.2f\n", (long long)n, t_wasm,
               t_wasm / n * 1e9, t_c, t_wasm / t_c);

        /* Cost of compiling many small modules, as a dynarec would. */
        const int blocks = 200;
        char wat[512];
        t0 = now_s();
        for (int i = 0; i < blocks; i++) {
                snprintf(wat, sizeof(wat),
                         "(module (func (export \"b\") (param i32) (result i32)"
                         " (i32.add (i32.mul (local.get 0) (i32.const %d)) (i32.const %d))))",
                         i + 3, i);
                wasmtime_module_t *m = compile_wat(engine, wat);
                wasmtime_instance_t bi;
                error = wasmtime_linker_instantiate(linker, ctx, m, &bi, &trap);
                if (error || trap)
                        die("instantiate block", error, trap);
                wasmtime_func_t fb = get_func(ctx, &bi, "b");
                args[0].kind = WASMTIME_I32;
                args[0].of.i32 = 10;
                r = call1(ctx, &fb, args, 1, "block");
                if (r.of.i32 != 10 * (i + 3) + i) {
                        check(0, "generated block gives the right result");
                        break;
                }
                wasmtime_module_delete(m);
        }
        double t_blocks = now_s() - t0;
        check(failures == 0, "200 generated modules compile and run");
        printf("      %.3f ms per generated module (wat2wasm + compile + instantiate + call)\n",
               t_blocks / blocks * 1e3);

        wasmtime_module_delete(module);
        wasmtime_linker_delete(linker);
        wasmtime_store_delete(store);
        wasm_engine_delete(engine);

        printf("%s\n", failures ? "SMOKE TEST FAILED" : "SMOKE TEST PASSED");
        return failures ? 1 : 0;
}
