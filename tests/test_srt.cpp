#include "vela/interchange/Srt.h"

#include <catch2/catch_test_macros.hpp>

using namespace vela;

namespace {
Ticks ms(int64_t v) { return v * (kTicksPerSecond / 1000); }
}  // namespace

TEST_CASE("SRT parse handles BOM, CRLF, dots, multi-line text and missing indices") {
    std::string srt =
        "\xEF\xBB\xBF" "1\r\n00:00:01,000 --> 00:00:02,500\r\nHello\r\nworld\r\n\r\n"
        "00:00:03.250 --> 00:00:04.000\r\n안녕하세요\r\n";
    std::vector<Cue> cues;
    std::string err;
    REQUIRE(parseSrt(srt, cues, &err));
    REQUIRE(cues.size() == 2);
    CHECK(cues[0] == Cue{ms(1000), ms(2500), "Hello\nworld"});
    CHECK(cues[1] == Cue{ms(3250), ms(4000), "안녕하세요"});
}

TEST_CASE("SRT write/parse round trip and errors") {
    std::vector<Cue> cues{{ms(0), ms(1200), "One"}, {ms(3661500), ms(3661700), "Two\nlines"}};
    std::string text = writeSrt(cues);
    CHECK(text.find("00:00:00,000 --> 00:00:01,200") != std::string::npos);
    std::vector<Cue> back;
    REQUIRE(parseSrt(text, back));
    CHECK(back == cues);
    std::string err;
    CHECK_FALSE(parseSrt("1\n00:00:01,000 --> nonsense\nx\n", back, &err));
    CHECK_FALSE(err.empty());
    CHECK_FALSE(parseSrt("just some text", back, &err));
    CHECK(parseSrt("", back));  // empty file = no subtitles, not an error
    CHECK(back.empty());
}

TEST_CASE("captions become title clips on one lane and can be read back") {
    Project p;
    Sequence s;
    s.format.frameRate = FrameRate(30, 1);
    Timeline tl(s, p.nextId);
    Asset a;
    a.id = p.allocateId();
    a.info.hasVideo = true;
    a.info.duration = 20 * kTicksPerSecond;
    REQUIRE(tl.append(tl.makeMediaClip(a, 0, 10 * kTicksPerSecond)));
    std::vector<Cue> cues{{ms(1000), ms(2000), "First"}, {ms(2000), ms(3500), "Second"}, {ms(5000), ms(6000), "Third"}};
    std::vector<ObjectId> ids;
    REQUIRE(addCaptions(tl, cues, 3, defaultCaptionStyle(), &ids));
    CHECK(ids.size() == 3);
    for (ObjectId id : ids) CHECK(tl.find(id)->lane == 3);  // adjacent captions do not overlap
    auto back = captionsFromSequence(s);
    CHECK(back == cues);
    CHECK(tl.validate().empty());
}
