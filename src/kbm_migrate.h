/*
 * PS5 Control Hub — one-time copy of the settings folder from its PS5 KBM Bridge name.
 *
 * v0.21 keeps its settings in /data/ps5-control-hub instead of /data/ps5-kbm. On the first start
 * (the new folder doesn't exist yet) the old folder's files are copied: config.ini,
 * gta6_vehicles.txt, profiles/<id>.json and anything else at those two levels. Nothing is moved
 * or overwritten, so an older version still finds its own settings. launch.ini is a one-shot hint
 * from a launcher and is not copied.
 */
#pragma once
#include <stddef.h>

/* Returns the files copied (0 = nothing to do: no old folder, or the new one already exists),
 * or -1 if the new folder could not be created. msg gets one line for the log (empty if 0). */
int kbm_migrate_settings(const char *old_dir, const char *new_dir, char *msg, size_t n);

/* v0.28.6: one-time fix of a saved config.ini from the tester's console. Its
 * [profile.stellar_blade] section still had the pre-v0.28.5 mouse map
 * (ataque_rapido=MOUSE1, ataque_fuerte=MOUSE2); built-in profiles changed in
 * v0.28.5 do not override a saved config, so the swapped map stuck forever.
 * If the saved section has exactly that old pair, swap it to the new map
 * (rapido=MOUSE2, fuerte=MOUSE1) in the in-memory text the caller is about
 * to parse, and return 1. Anything else (already fixed, user-customised)
 * is left untouched. The caller saves the config back so it happens once. */
int kbm_fix_stale_stellar_map(char *text);

/* v0.28.9: the PS/home button default moved from LGUI,RGUI (Windows keys)
 * to F2. A saved config.ini still carries key.ps=LGUI,RGUI per profile;
 * rewrite that exact value to key.ps=F2,NONE in the in-memory text and
 * return how many sections changed. Anything customised is untouched.
 * The caller saves the config back so it happens once. */
int kbm_fix_ps_home_f2(char *text);
