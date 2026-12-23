#!/usr/bin/env python3
"""Generate the Bionic ABI facts used by the Axiom shim layer.

The guest is an Android x86_64 binary, so every structure it passes to libc
has Bionic's layout, and every constant is Bionic's value.  The host is
Orbis (FreeBSD/musl), so the shims must translate.  This script derives the
guest side from the Android NDK headers and writes a C header with:

  * AX_SIZEOF_<type> / AX_OFF_<type>_<field> for the structures we convert,
  * AX_<MACRO> for the libc constants we translate (errno, O_*, MAP_*, ...).

It is meant to run on a development machine or in CI with an NDK installed:

    python3 tools/gen_abi.py --ndk $ANDROID_NDK_HOME --api 33 \
        --out src/shims/bionic_abi_gen.h

The checked-in header was generated this way; never edit it by hand.  If no
NDK is available, any Bionic sysroot works:

    python3 tools/gen_abi.py --include /path/to/usr/include \
        --target x86_64-linux-android33 --out src/shims/bionic_abi_gen.h
"""
import argparse
import os
import re
import subprocess
import sys
import tempfile

# ---------------------------------------------------------------------------
# Structures whose layout the shims depend on.
# Format: name -> (C type expression, [field names to record offsets for])
# ---------------------------------------------------------------------------
TYPES = {
    "stat": ("struct stat", [
        "st_dev", "st_ino", "st_nlink", "st_mode", "st_uid", "st_gid",
        "st_rdev", "st_size", "st_blksize", "st_blocks",
        "st_atime", "st_mtime", "st_ctime",
    ]),
    "dirent": ("struct dirent", ["d_ino", "d_name", "d_type"]),
    "sockaddr": ("struct sockaddr", []),
    "sockaddr_in": ("struct sockaddr_in", []),
    "sockaddr_in6": ("struct sockaddr_in6", []),
    "sockaddr_storage": ("struct sockaddr_storage", []),
    "addrinfo": ("struct addrinfo", ["ai_addr", "ai_canonname", "ai_next"]),
    "timeval": ("struct timeval", []),
    "timespec": ("struct timespec", []),
    "fd_set": ("fd_set", []),
    "pollfd": ("struct pollfd", []),
    "epoll_event": ("struct epoll_event", []),
    "sigaction": ("struct sigaction", ["sa_handler", "sa_mask", "sa_flags", "sa_restorer"]),
    "sigset": ("sigset_t", []),
    "sched_param": ("struct sched_param", ["sched_priority"]),
    "rlimit": ("struct rlimit", []),
    "utimbuf": ("struct utimbuf", []),
    "timezone": ("struct timezone", []),
    "tm": ("struct tm", ["tm_gmtoff"]),
    "jmp_buf": ("jmp_buf", []),
    "sigjmp_buf": ("sigjmp_buf", []),
    "stack_t": ("stack_t", ["ss_sp", "ss_flags", "ss_size"]),
    "statvfs": ("struct statvfs", [
        "f_bsize", "f_frsize", "f_blocks", "f_bfree", "f_bavail", "f_files",
        "f_ffree", "f_favail", "f_fsid", "f_flag", "f_namemax",
    ]),
    "sysinfo": ("struct sysinfo", [
        "uptime", "loads", "totalram", "freeram", "sharedram", "bufferram",
        "totalswap", "freeswap", "procs", "mem_unit",
    ]),
    "pthread_mutex_t": ("pthread_mutex_t", []),
    "pthread_cond_t": ("pthread_cond_t", []),
    "pthread_rwlock_t": ("pthread_rwlock_t", []),
    "pthread_attr_t": ("pthread_attr_t", []),
    "pthread_mutexattr_t": ("pthread_mutexattr_t", []),
    "pthread_condattr_t": ("pthread_condattr_t", []),
    "pthread_rwlockattr_t": ("pthread_rwlockattr_t", []),
    "sem_t": ("sem_t", []),
    "FILE": ("struct __sFILE", ["_flags"]),
}

TYPES_INCLUDES = """
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <semaphore.h>
#include <setjmp.h>
#include <signal.h>
#include <sched.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/sysinfo.h>
#include <sys/time.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>
#include <utime.h>
#include <bits/struct_file.h>
"""

# ---------------------------------------------------------------------------
# Constant groups: (label, header includes, regexes for macro names)
# ---------------------------------------------------------------------------
GROUPS = [
    ("errno", "#include <errno.h>\n", [r"^E[A-Z][A-Z0-9_]*$"]),
    ("fcntl", "#include <fcntl.h>\n", [r"^O_[A-Z0-9_]+$", r"^F_[A-Z0-9_]+$", r"^AT_[A-Z0-9_]+$"]),
    ("mman", "#include <sys/mman.h>\n", [
        r"^MAP_[A-Z0-9_]+$", r"^PROT_[A-Z0-9_]+$", r"^MADV_[A-Z0-9_]+$",
        r"^MS_[A-Z0-9_]+$", r"^MREMAP_[A-Z0-9_]+$", r"^MCL_[A-Z0-9_]+$",
    ]),
    ("signal", "#include <signal.h>\n", [r"^SIG[A-Z0-9_]+$", r"^SA_[A-Z0-9_]+$"]),
    ("time", "#include <time.h>\n", [r"^CLOCK_[A-Z0-9_]+$", r"^TIMER_[A-Z0-9_]+$"]),
    ("unistd", "#include <unistd.h>\n", [r"^_SC_[A-Z0-9_]+$", r"^_PC_[A-Z0-9_]+$"]),
    ("socket", "#include <sys/socket.h>\n#include <netinet/in.h>\n#include <netinet/tcp.h>\n", [
        r"^AF_[A-Z0-9_]+$", r"^PF_[A-Z0-9_]+$", r"^SOCK_[A-Z0-9_]+$",
        r"^SOL_[A-Z0-9_]+$", r"^SO_[A-Z0-9_]+$", r"^MSG_[A-Z0-9_]+$",
        r"^SHUT_[A-Z0-9_]+$", r"^IPPROTO_[A-Z0-9_]+$", r"^TCP_[A-Z0-9_]+$",
        r"^IP_[A-Z0-9_]+$",
    ]),
    ("netdb", "#include <netdb.h>\n", [r"^AI_[A-Z0-9_]+$", r"^EAI_[A-Z0-9_]+$", r"^NI_[A-Z0-9_]+$"]),
    ("poll", "#include <poll.h>\n#include <sys/epoll.h>\n", [r"^POLL[A-Z0-9_]+$", r"^EPOLL[A-Z0-9_]+$"]),
    ("eventfd", "#include <sys/eventfd.h>\n#include <sys/timerfd.h>\n", [
        r"^EFD_[A-Z0-9_]+$", r"^TFD_[A-Z0-9_]+$", r"^TFD_TIMER_[A-Z0-9_]+$",
    ]),
    ("pthread", "#include <pthread.h>\n#include <semaphore.h>\n", [
        r"^PTHREAD_[A-Z0-9_]+$", r"^SEM_[A-Z0-9_]+$",
    ]),
    ("dlfcn", "#include <dlfcn.h>\n", [r"^RTLD_[A-Z0-9_]+$"]),
    ("stat", "#include <sys/stat.h>\n", [r"^S_I[A-Z0-9_]+$", r"^UTIME_[A-Z0-9_]+$"]),
    ("ioctl", "#include <sys/ioctl.h>\n#include <termios.h>\n", [
        r"^(FION|TIOC|TC|SIOC)[A-Z0-9_]+$",
    ]),
    ("prctl", "#include <sys/prctl.h>\n", [r"^PR_[A-Z0-9_]+$"]),
    ("resource", "#include <sys/resource.h>\n", [r"^RLIMIT_[A-Z0-9_]+$", r"^PRIO_[A-Z0-9_]+$"]),
    ("sched", "#include <sched.h>\n", [r"^SCHED_[A-Z0-9_]+$", r"^CPU_[A-Z0-9_]+$"]),
    ("auxv", "#include <sys/auxv.h>\n", [r"^AT_[A-Z0-9_]+$"]),
    ("wait", "#include <sys/wait.h>\n", [r"^W[A-Z0-9_]+$"]),
]


def run(cmd, **kw):
    return subprocess.run(cmd, check=True, capture_output=True, text=True, **kw)


def write(path, text):
    parent = os.path.dirname(os.path.abspath(path))
    os.makedirs(parent, exist_ok=True)
    with open(path, "w") as f:
        f.write(text)


def parse_ir_sizes(ir):
    """Return {probe_name: integer} from global [N x i8] declarations."""
    out = {}
    for line in ir.splitlines():
        m = re.match(r"@([A-Za-z0-9_]+) = .*global \[(\d+) x i8\]", line)
        if m:
            out[m.group(1)] = int(m.group(2))
    return out


def compile_ir(clang, target, include, src, tmp):
    cpath = os.path.join(tmp, "probe.c")
    write(cpath, src)
    cmd = [clang, f"--target={target}", "-S", "-emit-llvm", "-O0", cpath, "-o", "-"]
    for inc in include:
        cmd.insert(1, f"-isystem{inc}")
    cmd.insert(1, "-Wno-everything")
    return run(cmd).stdout


def gen_types(clang, target, include, tmp):
    lines = [TYPES_INCLUDES]
    for name, (ctype, fields) in TYPES.items():
        lines.append(f"char probe_size_{name}[sizeof({ctype})];\n")
        for f in fields:
            lines.append(f"char probe_off_{name}_{f}[offsetof({ctype}, {f})];\n")
    ir = compile_ir(clang, target, include, "".join(lines), tmp)
    vals = parse_ir_sizes(ir)
    out = []
    for name, (ctype, fields) in TYPES.items():
        out.append((f"AX_SIZEOF_{name.upper()}", vals[f"probe_size_{name}"]))
        for f in fields:
            out.append((f"AX_OFF_{name.upper()}_{f.upper()}", vals[f"probe_off_{name}_{f}"]))
    return out


def macro_names(clang, target, include, tmp):
    """Collect candidate integer macro names per group using -dM."""
    result = []
    for label, inc, patterns in GROUPS:
        src = inc
        cmd = [clang, f"--target={target}", "-E", "-dM", "-x", "c", "-", "-o", "-"]
        for i in include:
            cmd.insert(1, f"-isystem{i}")
        cmd.insert(1, "-Wno-everything")
        p = subprocess.run(cmd, input=src, capture_output=True, text=True)
        names = set()
        for line in p.stdout.splitlines():
            m = re.match(r"#define (\w+)\b(.*)", line)
            if not m:
                continue
            name, body = m.group(1), m.group(2)
            if body.strip().startswith("(") and name + "(" in line:
                continue  # function-like
            if any(re.match(pat, name) for pat in patterns):
                names.add(name)
        result.append((label, inc, sorted(names)))
    return result


def gen_constants(clang, target, include, tmp, groups):
    """Evaluate macros at compile time by encoding |value|+1 in an array size.

    Non-integer macros (initializers, string constants, function pointers)
    make clang emit no IR for the whole batch, so a failing batch is split in
    half recursively: only the few bad names cost extra compiles.
    """
    names = sorted({n for _, _, group in groups for n in group})
    includes = sorted({inc for _, inc, _ in groups})
    values = {}

    def compile_batch(sub):
        src = ["#include <stdint.h>\n"] + includes
        for name in sub:
            src.append(
                f"char probe_abs_{name}[((long)({name}) < 0 ? -(long)({name}) : (long)({name})) + 1];\n"
                f"char probe_sign_{name}[((long)({name}) < 0) ? 1 : 2];\n"
            )
        cpath = os.path.join(tmp, "consts.c")
        write(cpath, "".join(src))
        cmd = [clang, f"--target={target}", "-S", "-emit-llvm", "-O0",
               "-Wno-everything", cpath, "-o", "-"]
        for i in include:
            cmd.insert(1, f"-isystem{i}")
        p = subprocess.run(cmd, capture_output=True, text=True)
        return parse_ir_sizes(p.stdout)

    def rec(sub):
        vals = compile_batch(sub)
        ok = all(f"probe_abs_{n}" in vals and f"probe_sign_{n}" in vals for n in sub)
        if ok:
            for n in sub:
                v = vals[f"probe_abs_{n}"] - 1
                values[n] = -v if vals[f"probe_sign_{n}"] == 1 else v
            return
        if len(sub) == 1:
            return  # not an integer constant: leave it out
        mid = len(sub) // 2
        rec(sub[:mid])
        rec(sub[mid:])

    if names:
        rec(names)
    return [(f"AX_{n}", values[n]) for n in sorted(values)]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--ndk", help="Android NDK root (uses sysroot/usr/include)")
    ap.add_argument("--include", action="append", default=[], help="Bionic include directory (repeatable)")
    ap.add_argument("--target", default=None, help="Clang target triple, e.g. x86_64-linux-android33")
    ap.add_argument("--api", type=int, default=33, help="Android API level for the target triple")
    ap.add_argument("--clang", default="clang")
    ap.add_argument("--out", required=True)
    args = ap.parse_args()

    include = list(args.include)
    if args.ndk:
        include.insert(0, os.path.join(args.ndk, "sysroot", "usr", "include"))
    if not include:
        sys.exit("need --ndk or --include")
    target = args.target
    if not target:
        target = f"x86_64-linux-android{args.api}"

    with tempfile.TemporaryDirectory() as tmp:
        type_vals = gen_types(args.clang, target, include, tmp)
        groups = macro_names(args.clang, target, include, tmp)
        # C enums have no macro definition, so list the few we translate.
        groups.append(("pthread_enums", "#include <pthread.h>\n", [
            "PTHREAD_MUTEX_NORMAL", "PTHREAD_MUTEX_RECURSIVE",
            "PTHREAD_MUTEX_ERRORCHECK",
        ]))
        const_vals = gen_constants(args.clang, target, include, tmp, groups)

    out = []
    out.append("// Generated by tools/gen_abi.py - DO NOT EDIT.\n")
    out.append(f"// clang target: {target}\n")
    out.append(f"// include: {', '.join(include)}\n")
    out.append("#ifndef AXIOM_BIONIC_ABI_GEN_H\n#define AXIOM_BIONIC_ABI_GEN_H\n\n")
    out.append("// ---- structure layout ----\n")
    for name, val in type_vals:
        out.append(f"#define {name} {val}\n")
    out.append("\n// ---- constants ----\n")
    for name, val in const_vals:
        out.append(f"#define {name} {val}\n")

    # X-macro lists for name-based translation tables (errno, signals).  The
    # C++ side expands them with the *host* macro of the same name, so the
    # table adapts to the host's numbering automatically.
    errno_deny = {"EDEADLOCK", "ELAST", "ENOTSUP", "EWOULDBLOCK"}
    const_names = {k[3:] for k, _ in const_vals}
    errno_group = next((g for g in groups if g[0] == "errno"), ("", "", []))[2]
    errno_names = sorted(n for n in errno_group
                         if n in const_names and n not in errno_deny)
    out.append("\n// ---- name lists ----\n")
    out.append("#define AX_ERRNO_NAMES(X) \\\n")
    for i, n in enumerate(errno_names):
        out.append(f"    X({n[1:]})" + (" \\\n" if i + 1 < len(errno_names) else "\n"))
    sig_group = next((g for g in groups if g[0] == "signal"), ("", "", []))[2]
    sig_names = sorted({n[3:] for n in sig_group
                        if n.startswith("SIG") and "_" not in n and not n.startswith("SIGRT")
                        and n in const_names})
    out.append("#define AX_SIGNAL_NAMES(X) \\\n")
    for i, n in enumerate(sig_names):
        out.append(f"    X({n})" + (" \\\n" if i + 1 < len(sig_names) else "\n"))
    out.append("\n#endif  // AXIOM_BIONIC_ABI_GEN_H\n")
    write(args.out, "".join(out))

    # Guarded mapping tables: the host may not define every Bionic errno or
    # signal name, so each entry is wrapped in #ifdef and the C++ side just
    # includes the file inside an array initializer.
    outdir = os.path.dirname(os.path.abspath(args.out))
    errno_map = []
    for n in errno_names:
        short = n[1:]
        errno_map.append(f"#ifdef E{short}\n    {{E{short}, AX_E{short}}},\n#endif\n")
    write(os.path.join(outdir, "errno_map.inc"),
          "// Generated by tools/gen_abi.py - DO NOT EDIT.\n" + "".join(errno_map))
    signal_map = []
    for n in sig_names:
        signal_map.append(f"#ifdef SIG{n}\n    {{SIG{n}, AX_SIG{n}}},\n#endif\n")
    write(os.path.join(outdir, "signal_map.inc"),
          "// Generated by tools/gen_abi.py - DO NOT EDIT.\n" + "".join(signal_map))
    print(f"wrote {args.out}: {len(type_vals)} layout facts, {len(const_vals)} constants")
    print(f"wrote {outdir}/errno_map.inc and signal_map.inc")


if __name__ == "__main__":
    main()
