#!/usr/bin/env python3
"""Prints a compact table of `vela-cli bench` JSON results (medians, with min-max spread).

Usage: python scripts/bench_summary.py result.json [other.json ...]
With two files, the second column set is compared to the first (ratio = new / old).
"""
import json
import sys


def rows(d):
    out = {}
    for e in d.get("decode", []):
        if "fps" in e:
            key = "decode %s %s" % ("hw" if e["requestedHardware"] else "sw", "native" if e["width"] == 0 else "%dx%d" % (e["width"], e["height"]))
            out[key] = (e["fps"], "fps")
    for e in d.get("seek", []):
        if "latencyMs" in e:
            out["seek %s (ms)" % ("hw" if e["requestedHardware"] else "sw")] = (e["latencyMs"], "ms")
    render = d.get("render", {})
    for name, per in render.items():
        for e in per:
            out["render %s %dx%d" % (name, e["width"], e["height"])] = (e["fps"], "fps")
    for name, e in d.get("audio", {}).items():
        if "realtimeFactor" in e:
            out["audio %s (x realtime)" % name] = (e["realtimeFactor"], "x")
    for e in d.get("export", []):
        out["export %s" % e["encoder"]] = (e["fps"], "fps")
    return out


def fmt(s):
    return "%8.1f [%6.1f-%6.1f]" % (s["median"], s["min"], s["max"])


def main():
    data = [json.load(open(p, encoding="utf-8")) for p in sys.argv[1:]]
    tables = [rows(d) for d in data]
    keys = list(tables[0].keys())
    for t in tables[1:]:
        keys += [k for k in t if k not in keys]
    for k in keys:
        line = "%-40s" % k
        base = None
        for t in tables:
            if k in t:
                s, unit = t[k]
                line += "  " + fmt(s)
                if base is None:
                    base = s["median"]
                elif base:
                    line += "  x%.2f" % (s["median"] / base)
            else:
                line += "  %26s" % "-"
        print(line)


if __name__ == "__main__":
    main()
