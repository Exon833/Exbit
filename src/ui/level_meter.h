// Peak meter with one horizontal bar per output channel in use (top to bottom: lowest output
// first), level_meter.py.
//
// Used on every track row (its output pair), group row (its tracks' outputs) and the master row
// (every output a track plays on). A bar is never thicker than a tenth of the meter's width;
// the bars sit in the middle of the meter's height.
//
// Each bar keeps its peak for HOLD_S (a thin line), then lets it fall. At the meter's right end, the
// loudest peak since Play as a number (dBFS); it turns red, and stays red, once the sound went over
// full scale (CLIP_DB: the master warns from -0.1 dB) until it is clicked or Play is pressed again
// (resetPeaks).
//
// Inside each bar, a thin RMS bar (a third of its thickness, in the held peak's colours): the average level, over
// about RMS_S (pushRms: the mean squares Metering::takePeaks gives), where the bar itself is the peak.
//
// Styled as LevelMeter (default.css): a box around it all (the bars and number inside its border and padding);
// ::track behind each bar (a box: the bar inside its border and padding); ::bar and ::peak (the held peak's line,
// and its width) :ok, :warn and :hot for the three ranges; ::number (the loudest since Play: background-color, color,
// font-family, font-weight; its size follows the meter's height) and ::number:clipped; ::tick the scale's lines
// (TICKS_DB) and, on the master (setScaleLabels), their dB under the bars. :root's --meter-gap: px between the bars.
#pragma once
#include <string>
#include <utility>
#include <vector>

#include "ui/panel_style.h"
#include "ui/toolkit/widget.h"

namespace level_meter {
constexpr double WARN_DB = -12, HOT_DB = -0.1;  // bar turns yellow, then red, above these
constexpr double MAX_BAR_FRACTION = 0.1;        // of the meter's width: the thickest a bar may be
constexpr int GAP = 1;                          // px between bars
constexpr double HOLD_S = 1.5;                  // a peak is held this long before it falls
constexpr int NUMBER_W = 30;                    // px at the right end for the peak since Play (when the meter is
constexpr int NUMBER_MIN_W = 90;                // at least NUMBER_MIN_W wide)
constexpr double CLIP_DB = 0.0;                 // a track's sound over this is clipping (the master's: MASTER_CLIP_DB)
constexpr double MASTER_CLIP_DB = -0.1;
constexpr double RMS_S = 0.3;                   // the RMS bar's averaging time (s)
extern double testNow;                          // tests: the clock (seconds) when >= 0; else the monotonic clock
double now();
// where a level sits along the bars: -60 dB (MIN_DB) -> 0, -24 dB -> 0.35, -12 dB -> 0.55, 0 dB -> 1 (straight between:
// more room for the top 12 dB, as a PPM's semi-logarithmic scale); over 0 dB the top part's slope goes on
double dbPosition(double db);
double dbFraction(double db);                   // dbPosition kept to 0…1
double dbAtPosition(double position);           // dbPosition's inverse (MIN_DB at 0 and under)
const std::vector<double> TICKS_DB = {-24, -12, -6, -3};  // the scale's ticks on the track (::tick)
std::string outputLabel(const std::vector<int>& channels);  // {4, 5} -> "outputs 5 and 6", {0} -> "output 1"
// a group's tracks together: per channel the loudest of their peaks (empty: none of them played)
std::vector<float> loudest(const std::vector<const std::vector<float>*>& peaks);
}  // namespace level_meter

class LevelMeter : public ui::Widget {
public:
    explicit LevelMeter(int channels = 2, double clipDb = level_meter::CLIP_DB);
    void setChannels(int channels);                     // the open device has this many outputs
    void showChannels(const std::vector<int>& indexes); // bars for these outputs (0-based) only; none exist: output 1
    // new peaks (one per output of the device; null = silence): bars fall back slowly instead of jumping
    void push(const std::vector<float>* peaks);
    void push(const std::vector<float>& peaks) { push(&peaks); }
    // the mean squares since the last push (one per output of the device; null = silence), averaged over RMS_S
    void pushRms(const std::vector<float>* meanSquares);
    const std::vector<double>& rms() const { return rms_; }  // each bar's RMS level (gain)
    std::vector<std::pair<int, int>> barRects() const;  // (y, thickness) of each bar
    // go on from `old` (the meter this one replaces, its row rebuilt): its loudest peak, clip light and bars
    void takeOver(const LevelMeter& old);
    void resetPeaks();                                  // Play was pressed (or the meter clicked): start again
    int barsW() const;                                  // px of the meter the bars take (the rest: the number)
    // where a bar's level is drawn (inside ::track's border and padding), in its own coordinates: -60 dB at the left
    // edge, 0 dB at the right (MeterFader puts its handle on the same scale)
    Rect barsArea() const;
    void setNumberShown(bool on);                       // the loudest peak's number at the right end (default: on)
    void setScaleLabels(bool on);                       // the ticks' dB under the bars when tall enough (the master's)
    int labelRowH() const;                              // px the labels' row takes now (0: none)
    const std::vector<double>& held() const { return held_; }
    double loudest() const { return loudest_; }        // the loudest peak since Play (gain)
    bool clipped() const { return clipped_; }           // it went over its clip level since Play (or the last click)
    bool mousePress(ui::MouseEvent& e) override;
    const std::vector<int>& shown() const { return shown_; }
    const std::vector<double>& levels() const { return levels_; }
    int channels() const { return channels_; }
    void paint(Painter& p) override;
    void paintUpright(Painter& p);  // (taller than wide: a column per output, lit from the bottom)
    Point sizeHint() const override { return Point(0, 4); }
    Point minimumSizeHint() const override { return Point(0, 4); }

private:
    int channels_ = 2;
    std::vector<int> shown_, wanted_{0, 1};  // wanted: outputs asked for, kept while a device lacks some
    std::vector<double> levels_;
    std::vector<double> power_, rms_;  // the averaged mean square, and its root
    double rmsAt_ = -1;                // (clock s) the last pushRms; -1: none yet
    std::vector<double> held_, heldAt_;  // each bar's held peak, and since when (clock s)
    double clipGain_ = 1.0;
    double loudest_ = 0.0;
    bool clipped_ = false;
    bool numberShown_ = true;
    bool scaleLabels_ = false;
    void showTooltip();
    // what it is drawn with, from the stylesheets (kept: meters repaint at frame rate)
    struct Look {
        // (boxes: style::box)
        const css::Style *self = nullptr, *track = nullptr, *number = nullptr, *clipped = nullptr;
        ui::style::Insets inset;       // its own border and padding (the bars and number inside them)
        ui::style::Insets trackInset;  // ::track's (each bar inside them)
        bool selfShows = false;   // (its own box draws anything)
        Color bar[3], peak[3], rms[3], numberText, clippedText;  // [ok, warn, hot]
        Color tick, tickLabel;    // ::tick: the scale's lines (3:1 on the track), and its labels' text
        int tickW = 1;
        Font tickFont;
        const css::Style* barStyle[3] = {nullptr, nullptr, nullptr};   // (more than a colour: drawn as boxes)
        const css::Style* peakStyle[3] = {nullptr, nullptr, nullptr};
        const css::Style* rmsStyle[3] = {nullptr, nullptr, nullptr};  // (over the bar)
        int peakW = 2, gap = level_meter::GAP;
        Font font, clippedFont;
    };
    const Look& look() const;
    Rect inner() const;  // inside its own border and padding: the bars' and the number's room
    mutable panel_style::Parts parts_{*this};
    mutable Look look_;
};
