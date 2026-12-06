// Local, rule-based natural-language commands (Korean and English). No network, no ML:
// keywords pick the action, numbers with units ("-16", "30초", "1.5배속", "150%", "1s")
// fill in its option. Anything else returns CommandKind::None with a help message.
#pragma once

#include <optional>
#include <string>

namespace vela::ai {

enum class CommandKind {
    None,
    RemoveSilence,      // value: threshold dBFS (optional)
    AddCaptions,        // language: "auto" or a code
    SplitScenes,
    MeasureLoudness,
    NormalizeLoudness,  // value: target LUFS (default -14)
    CreateShort,        // value: seconds (default 30)
    RemoveFillers,      // language: "auto" or a code
    SetSpeed,           // value: factor (1.5 = 150 %)
    FadeIn,             // value: seconds (default 1)
    FadeOut,            // value: seconds (default 1)
};

struct Command {
    CommandKind kind = CommandKind::None;
    std::optional<double> value;
    std::string language = "auto";
    std::string message;  // help text when not understood, or a note about defaults
    bool ok() const { return kind != CommandKind::None; }
};

Command parseCommand(const std::string& utf8);
// Short English description ("Normalize loudness to -16 LUFS").
std::string describeCommand(const Command& c);
// Examples of supported phrases, for the "not understood" message and tooltips.
std::string commandHelp();

}  // namespace vela::ai
