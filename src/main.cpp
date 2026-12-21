// Axiom - Phase 0 bring-up binary.
//
// Logs to stdout and exits cleanly so CI has something to build and the
// console has something to run. No runtime functionality yet: the loader,
// shims, graphics and Android framework layers land in later phases.
//
// UDP logging is intentionally not wired up in Phase 0. Orbis network
// initialization (sceNet) is unverified so far; when networking lands
// (Phase 5), logging will fan out to UDP as well. Until then this explicit
// note is the trap for the missing feature, per the project spec.

#include <cstdio>

int main(void)
{
    // Unbuffered stdout so log lines survive even if the process is killed
    // shortly after startup on the console.
    setvbuf(stdout, nullptr, _IONBF, 0);

    std::printf("axiom: phase 0 bring-up binary\n");
    std::printf("axiom: built with the OpenOrbis PS4 toolchain\n");
    std::printf("axiom: exiting cleanly\n");

    return 0;
}
