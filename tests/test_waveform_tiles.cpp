// The clips' waveform tiles: peaks and RMS in two shades (the peak range faint, ±RMS solid), smooth edges (the top
// and bottom pixel of a column get their fractional coverage), and old peaks without RMS drawn in one shade.
#include <cmath>
#include <memory>

#include "audio/dsp.h"
#include "check.h"
#include "config.h"
#include "core/util.h"
#include "gfx/image.h"
#include "model/model.h"
#include "ui/waveform_cache.h"

constexpr int SR = 48000;

// a clip of a sine at `amp` for `seconds`, then as long again of silence
ClipPtr sineThenSilence(double amp, double seconds) {
    auto a = std::make_shared<AudioBuffer>();
    int n = (int)(seconds * SR);
    a->samples.assign((size_t)n * 4, 0.0f);
    for (int i = 0; i < n; ++i) a->samples[i * 2] = a->samples[i * 2 + 1] = (float)(amp * std::sin(2 * M_PI * 220 * i / SR));
    return makeAudioClip("Sine", a, SR, SR);
}

// the mask's value at (column, row)
int at(const waveform_cache::Mask& m, int width, int c, int r) { return m[(size_t)r * width + c]; }

int main() {
    auto clip = sineThenSilence(0.8, 1.0);
    // the peaks keep each block's RMS beside its min and max: a sine's is its amplitude / √2
    CHECK(clip->peaks && clip->peaks->rms.size() == clip->peaks->size());
    double squares = 0;  // (over many blocks: a block holds a cycle and a bit)
    for (int b = 0; b < 150; ++b) squares += clip->peaks->rms[b] * clip->peaks->rms[b];
    CHECK_NEAR(std::sqrt(squares / 150), 0.8 / std::sqrt(2.0), 0.01);
    CHECK_NEAR(clip->peaks->rms[clip->peaks->size() - 3], 0.0, 1e-6);  // (the silence)

    const int W = 200, H = 60;  // 100 px a second: the sine on columns 0…99, silence after
    waveform_cache::Mask m = waveform_cache::renderAudioTile(*clip, 0, W, H, 100, SR);
    int solid = 0, faint = 0, edge = 0;
    for (int r = 0; r < H; ++r) {
        int v = at(m, W, 50, r);
        if (v == 255) solid++;
        else if (v == waveform_cache::PEAK_SHADE) faint++;
        else if (v > 0) edge++;
    }
    CHECK(solid > 10);  // ±RMS: about 0.57 of the height of ±0.8
    CHECK(faint > 4);   // the peaks outside it
    CHECK(edge <= 4);   // fractional pixels only at the peaks' and the RMS's top and bottom
    CHECK(at(m, W, 50, H / 2) == 255);
    CHECK(at(m, W, 50, 1) == 0);  // (the margin)
    // silence: a crisp line one pixel high
    int lit = 0;
    for (int r = 0; r < H; ++r) lit += at(m, W, 150, r) ? 1 : 0;
    CHECK(lit == 1);

    // zoomed in (24 samples a column): the wave is a line, solid where it is off the middle (never only the faint shade)
    waveform_cache::Mask near = waveform_cache::renderAudioTile(*clip, 0, W, H, 2000, SR);
    bool everyColumnSolid = true;
    for (int c = 0; c < W; ++c) {
        int most = 0;
        for (int r = 0; r < H; ++r) most = std::max(most, at(near, W, c, r));
        everyColumnSolid &= most >= 128;
    }
    CHECK(everyColumnSolid);

    // old peaks without RMS: one shade, as before (smooth edges kept)
    auto old = std::make_shared<Peaks>(*clip->peaks);
    old->rms.clear();
    clip->peaks = old;
    waveform_cache::Mask plain = waveform_cache::renderAudioTile(*clip, 0, W, H, 100, SR);
    faint = 0;
    for (int r = 0; r < H; ++r) faint += at(plain, W, 50, r) == waveform_cache::PEAK_SHADE ? 1 : 0;
    CHECK(faint == 0 && at(plain, W, 50, H / 2) == 255);

    // the tile's image: the colour at the mask's coverage (premultiplied), transparent elsewhere
    waveform_cache::TileCache cache;
    const Image& img = cache.tile(*clip, 0, W, H, 100, SR, Color(255, 255, 255));
    CHECK(img.colorAt(50, H / 2).a == 255 && img.colorAt(50, 1).a == 0);
    clip->peaks = std::make_shared<Peaks>(*dsp::waveformPeaks(*clip->data, config::PEAK_BLOCK));
    const Image& two = cache.tile(*clip, 0, W, H, 100, SR, Color(255, 255, 255));
    bool faintPixel = false;
    for (int r = 0; r < H; ++r) faintPixel |= two.colorAt(50, r).a == waveform_cache::PEAK_SHADE;
    CHECK(faintPixel);
    util::makeDirs("build/ui-samples/waveform");
    savePng("build/ui-samples/waveform/tile.png", two);
    TEST_MAIN_END();
}
