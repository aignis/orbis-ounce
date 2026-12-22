from pathlib import Path
import os, subprocess, sys, json
root = Path(sys.argv[1]).resolve()
cache = root / "combined-ten-boots-cache-v2"
cache.mkdir(exist_ok=False)
binfile = root / "native/dirty-scanner-regressions"
# Use the real Bink replay, whose shutdown persists VkPipelineCache.
binfile = root / "native/bink-multiframe-replay"
cap = root / "bink-caps/flip_001.me1cap"
results = []
for n in range(1, 11):
    run = root / f"combined-cache-v2-boot-{n}"
    run.mkdir()
    (run / "xdg").mkdir()
    env = dict(os.environ, ME1_T8_CACHE_DIR=str(cache), T8_TEST_HORIZON_RENAME="1", SDL_AUDIO_DRIVER="dummy", SDL_VIDEODRIVER="x11", LP_NUM_THREADS="1", XDG_DATA_HOME=str(run / "xdg"))
    cmd = ["xvfb-run", "-a", "-e", str(run / "xvfb.log"), "-s", "-screen 0 1280x720x24 -extension GLX", str(binfile), str(cap), "0x55c20000"]
    p = subprocess.run(cmd, cwd=run, env=env, capture_output=True, text=True, timeout=180)
    out = p.stdout + p.stderr
    (run / "run.log").write_text(out)
    assert p.returncode == 0 and "T8B_BINK_DONE frames=1" in out and "T8B_ERROR" not in out, (n, p.returncode, out[-1000:])
    if n > 1: assert "T8_TEST_RENAME_EEXIST" in out, (n, "no EEXIST")
    results.append({"boot":n,"exit":p.returncode,"eexist":out.count("T8_TEST_RENAME_EEXIST")})
    print("BOOT", n, results[-1], flush=True)
(root / "combined-cache-boots.json").write_text(json.dumps(results, indent=2))
