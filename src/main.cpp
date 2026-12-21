// Axiom - Phase 0 bring-up binary.
//
// Logs through the shared header src/axiom_log.h (project logging rules,
// HANDOFF.md 2026-12-21): file /data/axiom/logs/app.log (flush + fsync per
// line), UDP to the address in /data/axiom/log_target.txt if that file
// exists, /data/axiom/logs/last_step.txt updated per step, and ONE compact
// === AXIOM RESULT === block at the end. All channels fail soft; only
// /data/axiom/ is written.
//
// No runtime functionality yet: the loader, shims, graphics and Android
// framework layers land in later phases.
//
// This binary exists so a console run answers three questions:
//   1. Does a minimal OpenOrbis pkg install and run at all on this firmware?
//   2. Does returning from main() exit cleanly under GoldHEN?
//   3. If it crashes, WHERE: /data/axiom/logs/last_step.txt holds the last
//      step reached (phase-0 first attempt crashed on boot with no logging;
//      the retrofit makes the crash point visible on the next run).
//
// Note: unlike the old phase-0 note, UDP is no longer "not wired up" — the
// shared header arms UDP only when /data/axiom/log_target.txt exists, and
// socket()/sendto() failures are logged and non-fatal (sceNet init remains
// unverified; see SPIKES archive on samples/networking).

#include "axiom_log.h"

int main(void)
{
    axiom_log_init("app"); // prints the FTP log path first (logging rule 1)

    axiom_log_step("1 BOOT");
    axiom_log("axiom: phase 0 bring-up binary");
    axiom_log("axiom: built with the OpenOrbis PS4 toolchain");

    axiom_log_step("2 CLEAN EXIT");
    axiom_log("axiom: exiting cleanly (return 0 from main)");

    axiom_log_result("PASS", "phase 0 bring-up reached the end of main; "
                     "clean-exit question answered by the console run",
                     nullptr);
    axiom_log_shutdown();
    return 0;
}
