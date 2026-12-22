#ifndef ORBIS_OUNCE_CONFIG_H
#define ORBIS_OUNCE_CONFIG_H

/* Single source of truth for game-scoped SD paths in orbis-ounce.
 * Override via compiler flags (e.g. -DO2O_DATA_ROOT='"sdmc:/mygame/"')
 * when building a different PS4 title. */
#ifndef O2O_DATA_ROOT
#ifdef LIFT_PROFILE_ME2
#define O2O_DATA_ROOT "sdmc:/me2/"
#else
#define O2O_DATA_ROOT "sdmc:/me1/"
#endif
#endif

#ifndef O2O_DATA_ROOT_LEN
#define O2O_DATA_ROOT_LEN (sizeof(O2O_DATA_ROOT) - 1u)
#endif

#ifndef O2O_HOST_ROOT
#ifdef LIFT_PROFILE_ME2
#define O2O_HOST_ROOT O2O_DATA_ROOT "ME2/"
#else
#define O2O_HOST_ROOT O2O_DATA_ROOT "ME1/"
#endif
#endif

#ifndef O2O_HOST_ROOT_NO_SLASH
#ifdef LIFT_PROFILE_ME2
#define O2O_HOST_ROOT_NO_SLASH O2O_DATA_ROOT "ME2"
#else
#define O2O_HOST_ROOT_NO_SLASH O2O_DATA_ROOT "ME1"
#endif
#endif

#ifndef O2O_RUNS_DIR
#define O2O_RUNS_DIR O2O_DATA_ROOT "runs"
#endif

#ifndef O2O_RUNS_PREFIX
#define O2O_RUNS_PREFIX O2O_DATA_ROOT "runs/"
#endif

#ifndef O2O_CACHE_DIR
#define O2O_CACHE_DIR O2O_DATA_ROOT "t8-cache"
#endif

#ifndef O2O_CACHE_PREFIX
#define O2O_CACHE_PREFIX O2O_DATA_ROOT "t8-cache/"
#endif

#endif /* ORBIS_OUNCE_CONFIG_H */
