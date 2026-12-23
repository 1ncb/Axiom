// Axiom S3 guest probe - built as an Android x86_64 shared object with the
// NDK, statically linked against the NDK's libc++ (the same shape as
// libroblox.so: S4 found no libc++_shared.so in its DT_NEEDED list).
//
// The Orbis host (spike_s3.cpp) loads this .so with a minimal ELF loader and
// runs the exported functions on Orbis threads. Everything the guest needs
// from the outside world is an undefined symbol resolved by the host shims -
// this file is the list of what an NDK-built library actually asks for.
//
// Keep this file free of std:: types and stdio: every extra libc++/bionic
// dependency becomes another host shim, and the point is to test the runtime
// mechanics, not the standard library surface.

#include <errno.h>
#include <pthread.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

// ---------------------------------------------------------------- internals
namespace {

// A plain C++ exception type (no std::exception inheritance) - throwing and
// catching it exercises allocation, .eh_frame unwinding and the personality
// routine without dragging in RTTI comparisons against libstdc++ types.
struct ProbeError {
    int code;
};

// volatile: otherwise the constructor's store is constant-folded and the
// .init_array entry disappears, making the constructor check vacuous.
volatile int g_ctor_value = 0;

struct CtorProbe {
    CtorProbe() { g_ctor_value = 0x53433354; }  // "S3CT"
};
CtorProbe g_ctor_probe;  // dynamic init -> .init_array

thread_local int tls_counter = 0;
thread_local int tls_obj_magic = 0;

int g_tls_dtor_total = 0;

struct TlsProbe {
    int magic;
    TlsProbe() : magic(0x714C5301) {}
    ~TlsProbe() { __atomic_add_fetch(&g_tls_dtor_total, 1, __ATOMIC_SEQ_CST); }
};
thread_local TlsProbe tls_probe;

pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
pthread_cond_t g_cv = PTHREAD_COND_INITIALIZER;
int g_counter = 0;
int g_turn = 0;
int g_pingpong_done = 0;

}  // namespace

// ----------------------------------------------------------------- exports
extern "C" {

// Bumped when the host/guest contract changes; the host logs it.
int axiom_s3_abi_version(void) { return 1; }

// Value written by the .init_array constructor (0x53433354 = "S3CT").
int axiom_s3_ctor_value(void) { return g_ctor_value; }

// Per-thread TLS: returns the calling thread's counter after adding delta.
// Each thread starts at 0, so equal deltas from different threads must not
// accumulate together.
int axiom_s3_tls_bump(int delta) {
    tls_counter += delta;
    // odr-use tls_probe: without it the thread_local object with the
    // destructor is dropped, no destructor is registered, and the
    // destructor counts can never be nonzero.
    tls_obj_magic += delta + tls_probe.magic;
    return tls_counter * 1000 + (tls_obj_magic & 0xFF);
}

// Number of thread_local destructors that have run process-wide.
int axiom_s3_tls_dtors(void) {
    return __atomic_load_n(&g_tls_dtor_total, __ATOMIC_SEQ_CST);
}

// Reads %fs:0x28 (the stack canary slot both bionic and musl use) and forces
// a stack-protected frame. out_fs receives the raw slot value.
uint64_t axiom_s3_canary(uint64_t *out_fs) {
    uint64_t fs = 0;
    __asm__ __volatile__("movq %%fs:0x28, %0" : "=r"(fs));
    if (out_fs) {
        *out_fs = fs;
    }
    volatile unsigned char buf[96];
    for (int i = 0; i < 96; ++i) {
        buf[i] = (unsigned char)(i + (int)fs);
    }
    return fs ^ (uint64_t)buf[17];
}

// Locks/unlocks the static mutex n times; returns the first error (0 = ok).
int axiom_s3_mutex_add(int n) {
    int first = 0;
    for (int i = 0; i < n; ++i) {
        int r = pthread_mutex_lock(&g_mu);
        if (r && !first) first = r;
        ++g_counter;
        r = pthread_mutex_unlock(&g_mu);
        if (r && !first) first = r;
    }
    return first;
}

int axiom_s3_counter(void) { return g_counter; }

// Condvar ping-pong between two threads (id 0 and 1). Each waits until it is
// its turn, flips the turn, broadcasts. A 2 s timed wait keeps a broken condvar
// from hanging the console. Returns 0 on success, negative on timeout, or the
// first pthread error.
int axiom_s3_pingpong(int id, int rounds) {
    for (int i = 0; i < rounds; ++i) {
        int r = pthread_mutex_lock(&g_mu);
        if (r) return r;
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_sec += 2;
        while (g_turn != id) {
            r = pthread_cond_timedwait(&g_cv, &g_mu, &ts);
            if (r == ETIMEDOUT) {
                pthread_mutex_unlock(&g_mu);
                return -1000 - i;
            }
            if (r) {
                pthread_mutex_unlock(&g_mu);
                return r;
            }
        }
        g_turn = 1 - id;
        ++g_pingpong_done;
        pthread_cond_broadcast(&g_cv);
        pthread_mutex_unlock(&g_mu);
    }
    return 0;
}

int axiom_s3_pingpong_done(void) { return g_pingpong_done; }

// Throws and catches; returns code*2 on the catch path. Any unwinding failure
// terminates the process (the host's last_step breadcrumb shows where).
int axiom_s3_throw_catch(int code) {
    try {
        if (code > 0) {
            throw ProbeError{code};
        }
        return -1;
    } catch (const ProbeError &e) {
        return e.code * 2;
    } catch (...) {
        return -2;
    }
}

}  // extern "C"
