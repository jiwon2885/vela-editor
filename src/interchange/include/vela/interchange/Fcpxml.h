// FCPXML interchange (Final Cut Pro XML), based on Apple's public FCPXML 1.10 DTD and
// documentation (docs/research/fcp-behavior.md §11). Compatibility with Final Cut Pro
// itself is UNVERIFIED until round-tripped through the real application.
//
// Mapping (exact): FCPXML times are rational seconds; Vela ticks convert losslessly.
// Anchored (connected) items use the same convention in both models: `offset` is in
// the parent's local time (`start` based), so positions map 1:1.
#pragma once

#include "vela/core/Model.h"

#include <string>
#include <vector>

namespace vela {

struct FcpxmlResult {
    bool ok = false;
    std::string error;
    std::vector<std::string> warnings;  // features that could not be represented
};

// Writes the sequence (and the assets it uses) as an FCPXML 1.10 document.
FcpxmlResult exportFcpxml(const Project& project, const Sequence& seq, std::string& xmlOut);
FcpxmlResult exportFcpxmlFile(const Project& project, const Sequence& seq, const std::string& utf8Path);

// Reads the first project/sequence of an FCPXML document (versions 1.8-1.15 accepted,
// unknown elements are skipped with a warning). Creates a new Project; asset media
// info comes from the XML (callers may re-probe the files to refresh it).
FcpxmlResult importFcpxml(const std::string& xml, Project& out);
FcpxmlResult importFcpxmlFile(const std::string& utf8Path, Project& out);

// "1001/30000s" / "5s" / "0s" <-> ticks (exact for all standard rates).
std::string fcpTime(Ticks t);
bool parseFcpTime(const std::string& s, Ticks& out);

}  // namespace vela
