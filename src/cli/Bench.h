// vela-cli measurement commands (procedures and results: PERFORMANCE.md).
#pragma once

#include <string>
#include <vector>

namespace vela::cli {

// bench <media|project.vela> [--frames N] [--runs R] [--only decode,seek,render,audio,export]
//       [--encoders a,b] [--sizes full,preview] [--json out.json]
int cmdBench(const std::vector<std::string>& args);
// bench-timeline [--clips N] [--runs R] [--save out.vela --media file] [--json out.json]
int cmdBenchTimeline(const std::vector<std::string>& args);
// soak <project.vela> [--minutes M] [--sample S] [--no-export] [--json out.json]
int cmdSoak(const std::vector<std::string>& args);

}  // namespace vela::cli
