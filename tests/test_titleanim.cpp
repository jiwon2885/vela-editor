// Title in/out animation tests (T2-TEXTANIM): preset values over time, and rendered
// coverage with the Qt rasterizer (fade, slides, scale, typewriter with partial text).
#include "vela/core/Timeline.h"
#include "vela/media/Render.h"

#include "TitleRenderer.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdint>
#include <string>

using namespace vela;
using Catch::Approx;

namespace {

constexpr Ticks kSec = kTicksPerSecond;

struct Coverage {
    double sum = 0;           // total red channel (white text over black)
    double cx = 0, cy = 0;    // centroid of the coverage
    int minX = 1 << 30, maxX = -1;
};

Coverage coverage(const Image& img) {
    Coverage c;
    for (int y = 0; y < img.height; ++y)
        for (int x = 0; x < img.width; ++x) {
            const double v = img.row(y)[size_t(x) * 4];
            if (v <= 0) continue;
            c.sum += v;
            c.cx += v * x;
            c.cy += v * y;
            if (v > 8) {
                c.minX = std::min(c.minX, x);
                c.maxX = std::max(c.maxX, x);
            }
        }
    if (c.sum > 0) {
        c.cx /= c.sum;
        c.cy /= c.sum;
    }
    return c;
}

struct TitleFixture {
    Project proj;
    Sequence seq;
    FrameRenderer fr;
    ObjectId id = 0;
    explicit TitleFixture(const TitleSettings& t, Ticks duration = 3 * kSec) {
        ensureGuiApplication();
        installTitleRasterizer();
        seq.id = proj.allocateId();
        seq.format = {320, 180, FrameRate(30, 1)};
        Timeline tl(seq, proj.nextId);
        Clip c = tl.makeTitle(t.text, duration);
        c.title = t;
        id = c.id;
        REQUIRE(tl.append(c));
    }
    void set(const TitleSettings& t) {
        Timeline tl(seq, proj.nextId);
        REQUIRE(tl.setTitle(id, t));
    }
    ImagePtr at(Ticks t) { return fr.render(proj, seq, t, 320, 180); }
};

TitleSettings plainTitle(const std::string& text) {
    TitleSettings t;
    t.text = text;
    t.size = 0.2;
    t.y = 0;
    t.shadow = false;
    t.color = 0xFFFFFFFF;
    return t;
}

}  // namespace

TEST_CASE("title animation presets: values over clip-local time", "[titles]") {
    TitleSettings t = plainTitle("ABCDEFGH");
    t.animInDuration = kSec;
    t.animOutDuration = kSec;
    const Ticks dur = 4 * kSec;

    t.animIn = TextAnimation::Fade;
    CHECK(titleAnimationAt(t, 0, dur).opacity == 0.0);
    CHECK(titleAnimationAt(t, kSec / 4, dur).opacity == Approx(0.25));
    CHECK(titleAnimationAt(t, kSec / 2, dur).opacity == Approx(0.5));
    CHECK(titleAnimationAt(t, kSec, dur).opacity == 1.0);
    CHECK(titleAnimationAt(t, 2 * kSec, dur).opacity == 1.0);

    t.animIn = TextAnimation::SlideUp;
    {
        const auto a = titleAnimationAt(t, 0, dur), b = titleAnimationAt(t, kSec / 2, dur), c = titleAnimationAt(t, kSec, dur);
        CHECK(a.dy == Approx(-0.2));  // starts 0.2 frame heights below
        CHECK(b.dy == Approx(-0.2 * 0.125));  // ease-out: 1 - (1 - 0.5)^3 = 0.875 of the way
        CHECK(c.dy == 0.0);
        CHECK(a.dx == 0.0);
        CHECK(b.opacity == Approx(0.5));
    }
    t.animIn = TextAnimation::SlideLeft;
    CHECK(titleAnimationAt(t, 0, dur).dx == Approx(0.3));
    CHECK(titleAnimationAt(t, kSec, dur).dx == 0.0);
    t.animIn = TextAnimation::Scale;
    CHECK(titleAnimationAt(t, 0, dur).scale == Approx(0.3));
    CHECK(titleAnimationAt(t, kSec / 2, dur).scale == Approx(0.3 + 0.7 * 0.875));
    CHECK(titleAnimationAt(t, kSec, dur).scale == 1.0);

    // Typewriter: floor(p * 8) characters.
    t.animIn = TextAnimation::Typewriter;
    CHECK(titleAnimationAt(t, 0, dur).visibleChars == 0);
    CHECK(titleAnimationAt(t, kSec / 8 - 1, dur).visibleChars == 0);
    CHECK(titleAnimationAt(t, kSec / 8, dur).visibleChars == 1);
    CHECK(titleAnimationAt(t, kSec / 2, dur).visibleChars == 4);
    CHECK(titleAnimationAt(t, kSec * 3 / 4, dur).visibleChars == 6);
    CHECK(titleAnimationAt(t, kSec, dur).visibleChars == -1);  // done: everything
    CHECK(titleAnimationAt(t, 2 * kSec, dur).opacity == 1.0);

    // Out animations count down to the clip end.
    t.animIn = TextAnimation::None;
    t.animOut = TextAnimation::Fade;
    CHECK(titleAnimationAt(t, 2 * kSec, dur).opacity == 1.0);
    CHECK(titleAnimationAt(t, 3 * kSec + kSec / 2, dur).opacity == Approx(0.5));
    t.animOut = TextAnimation::Typewriter;
    CHECK(titleAnimationAt(t, 3 * kSec + kSec / 2, dur).visibleChars == 4);
    t.animOut = TextAnimation::SlideUp;
    CHECK(titleAnimationAt(t, 4 * kSec - kSec / 2, dur).dy > 0);  // leaves upwards

    // Durations longer than the clip are clamped to it; zero duration = no animation.
    t.animOut = TextAnimation::None;
    t.animIn = TextAnimation::Fade;
    t.animInDuration = 10 * kSec;
    CHECK(titleAnimationAt(t, 2 * kSec, dur).opacity == Approx(0.5));
    t.animInDuration = 0;
    CHECK(titleAnimationAt(t, 0, dur).opacity == 1.0);

    // Character counting: code points, line breaks excluded.
    CHECK(titleCharacterCount("ABC") == 3);
    CHECK(titleCharacterCount("A\nB\r\nC") == 3);
    CHECK(titleCharacterCount("\xED\x95\x9C\xEA\xB8\x80 AB") == 5);  // "한글 AB"
}

TEST_CASE("title animations render: fade and slide coverage over time", "[titles]") {
    TitleSettings t = plainTitle("VELA");
    TitleFixture f(t);
    const Coverage full = coverage(*f.at(kSec));
    REQUIRE(full.sum > 1000);

    t.animIn = TextAnimation::Fade;
    t.animInDuration = kSec;
    f.set(t);
    CHECK(coverage(*f.at(0)).sum == 0);
    const double half = coverage(*f.at(kSec / 2)).sum / full.sum;
    CHECK(half == Approx(0.5).margin(0.03));
    CHECK(coverage(*f.at(kSec / 4)).sum < coverage(*f.at(kSec / 2)).sum);
    CHECK(f.at(kSec)->pixels == f.at(2 * kSec)->pixels);
    t.animIn = TextAnimation::None;
    f.set(t);
    const ImagePtr staticFrame = f.at(kSec);
    t.animIn = TextAnimation::Fade;
    f.set(t);
    CHECK(f.at(kSec)->pixels == staticFrame->pixels);  // after the animation: exactly static

    // Slide Up: the text rises into place (image y grows downwards).
    t.animIn = TextAnimation::SlideUp;
    f.set(t);
    const Coverage s1 = coverage(*f.at(kSec / 5)), s2 = coverage(*f.at(kSec / 2)), s3 = coverage(*f.at(kSec));
    CHECK(s1.cy > s2.cy + 2);
    CHECK(s2.cy > s3.cy);
    CHECK(s3.cy == Approx(full.cy).margin(0.01));
    CHECK(s1.cx == Approx(full.cx).margin(1.0));

    // Slide Left: comes in from the right.
    t.animIn = TextAnimation::SlideLeft;
    f.set(t);
    const Coverage l1 = coverage(*f.at(kSec / 5)), l2 = coverage(*f.at(kSec));
    CHECK(l1.cx > l2.cx + 10);
    CHECK(l2.cx == Approx(full.cx).margin(0.01));

    // Scale: grows about the anchor.
    t.animIn = TextAnimation::Scale;
    f.set(t);
    const Coverage k1 = coverage(*f.at(kSec / 10)), k2 = coverage(*f.at(kSec));
    CHECK(k1.maxX - k1.minX < (k2.maxX - k2.minX) * 0.8);
    CHECK(k1.cx == Approx(k2.cx).margin(3.0));

    // Fade out at the end of the 3 s clip.
    t.animIn = TextAnimation::None;
    t.animOut = TextAnimation::Fade;
    t.animOutDuration = kSec;
    f.set(t);
    CHECK(coverage(*f.at(2 * kSec + kSec / 2)).sum / full.sum == Approx(0.5).margin(0.03));
    CHECK(coverage(*f.at(2 * kSec)).sum == Approx(full.sum));
}

TEST_CASE("typewriter titles reveal characters in place, deterministically", "[titles]") {
    TitleSettings t = plainTitle("ABCDEFGH");
    t.size = 0.15;
    TitleFixture f(t);
    const ImagePtr fullImg = f.at(2 * kSec);
    const Coverage full = coverage(*fullImg);
    REQUIRE(full.sum > 1000);
    t.animIn = TextAnimation::Typewriter;
    t.animInDuration = kSec;
    f.set(t);
    CHECK(coverage(*f.at(0)).sum == 0);  // no character yet
    double prev = 0;
    for (int k = 1; k <= 8; ++k) {
        const Ticks at = kSec * k / 8;
        INFO("characters " << k);
        CHECK(titleAnimationAt(t, at, 3 * kSec).visibleChars == (k < 8 ? k : -1));
        const ImagePtr img = f.at(at);
        const Coverage c = coverage(*img);
        CHECK(c.sum > prev);
        prev = c.sum;
        // Revealed characters stay where they are in the full title (left part only).
        const int64_t lit = [&] {
            int64_t n = 0;
            for (size_t i = 0; i < img->pixels.size(); i += 4)
                if (img->pixels[i] > 128 && fullImg->pixels[i] < 32) ++n;
            return n;
        }();
        CHECK(lit == 0);
    }
    // Half revealed: only the left part of the title. ("ABCD" is wider than "EFGH" in
    // proportional fonts, so the exact middle depends on the platform font; require the
    // right quarter to stay empty.)
    const Coverage half = coverage(*f.at(kSec / 2));
    CHECK(half.maxX < full.minX + (full.maxX - full.minX) * 3 / 4);
    CHECK(half.minX == full.minX);
    // Same frame twice: bit-identical (title cache and rasterizer are deterministic).
    FrameRenderer other;
    CHECK(other.render(f.proj, f.seq, kSec * 3 / 8, 320, 180)->pixels == f.at(kSec * 3 / 8)->pixels);
    // Multi-line text: the count runs across lines.
    t.text = "AB\nCD";
    f.set(t);
    CHECK(titleAnimationAt(t, kSec / 2, 3 * kSec).visibleChars == 2);
    const Coverage firstLine = coverage(*f.at(kSec / 2));
    const Coverage all = coverage(*f.at(kSec));
    CHECK(firstLine.cy < all.cy);  // only the upper line is visible
}
