#!/usr/bin/env bash
# Runs the app's --bench-playback for several projects/qualities, N runs each, and prints the
# median of the key numbers per configuration (PERFORMANCE.md, "Playback").
#
# usage: scripts/bench_playback.sh <Vela.exe> <out-dir> <seconds> <runs> <project.vela:quality>...
# example: scripts/bench_playback.sh /e/dev/vela-build/windows-release/bin/Vela.exe out 20 3 \
#            E:/dev/vela-bench/p_1080.vela:full E:/dev/vela-bench/p_2160.vela:half
# Uses the real desktop (QT_QPA_PLATFORM is cleared) and the default audio device.
# Extra app options via BENCH_EXTRA, e.g. BENCH_EXTRA=--maximized (used for PERFORMANCE.md).
set -euo pipefail
exe=$1; out=$2; secs=$3; runs=$4; shift 4
mkdir -p "$out"
for cfg in "$@"; do
    proj=${cfg%:*}; q=${cfg##*:}
    name=$(basename "$proj" .vela)_$q
    for ((i = 1; i <= runs; ++i)); do
        env -u QT_QPA_PLATFORM "$exe" --bench-playback "$proj" --seconds "$secs" --quality "$q" \
            --bench-out "$out/pb_${name}_$i.json" ${BENCH_EXTRA:-} > /dev/null 2>&1 || true
    done
    python - "$out" "$name" "$runs" <<'PY'
import json, statistics, sys
out, name, runs = sys.argv[1], sys.argv[2], int(sys.argv[3])
rows = [json.load(open(f"{out}/pb_{name}_{i}.json")) for i in range(1, runs + 1)]
keys = ["effectiveFps", "droppedFrames", "longFrameIntervals", "avgFrameIntervalMs", "maxFrameIntervalMs",
        "avgRenderMs", "maxRenderMs", "cpuPercentOfOneCore", "timelinePaints"]
med = {k: statistics.median(r.get(k, 0) for r in rows) for k in keys}
rng = {k: (min(r.get(k, 0) for r in rows), max(r.get(k, 0) for r in rows)) for k in keys}
rss = statistics.median(r["process"]["rssMB"] for r in rows)
print(name, "viewer", rows[0].get("viewerPixels"), "audioClock", rows[0].get("audioClock"))
for k in keys:
    print("   %-22s median %8.1f   range %8.1f - %8.1f" % (k, med[k], rng[k][0], rng[k][1]))
print("   %-22s median %8.1f" % ("rssMB at end", rss))
PY
done
