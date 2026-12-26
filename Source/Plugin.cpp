#include <juce_audio_utils/juce_audio_utils.h>
#include <array>
#include "Dsp.h"

// id, label, column, min, max, default, skew centre (0 = linear), is toggle
#define PARAMS(X) \
 X(inGain,"Input dB",0,-24,24,0,0,0) X(inHpOn,"HP on",0,0,1,0,0,1) X(inHp,"HP Hz",0,20,1000,80,120,0) \
 X(inLpOn,"LP on",0,0,1,0,0,1) X(inLp,"LP Hz",0,1000,20000,18000,6000,0) \
 X(scHp,"SC HP Hz",0,20,1000,20,120,0) X(scLp,"SC LP Hz",0,1000,20000,20000,6000,0) \
 X(c1On,"Comp 1",1,0,1,0,0,1) X(c1Sc,"Use SC",1,0,1,0,0,1) X(c1Auto,"Auto A/R",1,0,1,0,0,1) \
 X(c1Thr,"Thresh dB",1,-60,0,-18,0,0) X(c1Ratio,"Ratio",1,1,20,2,4,0) X(c1Att,"Attack ms",1,0.02f,40,10,5,0) \
 X(c1Rel,"Release ms",1,2,5000,150,200,0) X(c1Make,"Makeup dB",1,0,24,0,0,0) \
 X(c2On,"Comp 2",2,0,1,0,0,1) X(c2Sc,"Use SC",2,0,1,0,0,1) X(c2Auto,"Auto A/R",2,0,1,0,0,1) \
 X(c2Thr,"Thresh dB",2,-60,0,-12,0,0) X(c2Ratio,"Ratio",2,1,20,4,4,0) X(c2Att,"Attack ms",2,0.02f,40,3,5,0) \
 X(c2Rel,"Release ms",2,2,5000,80,200,0) X(c2Make,"Makeup dB",2,0,24,0,0,0) \
 X(loOn,"Low EQ",3,0,1,1,0,1) X(loBell,"Bell",3,0,1,0,0,1) X(loF,"Low Hz",3,20,400,100,100,0) \
 X(loG,"Low dB",3,-12,12,0,0,0) X(loQ,"Low Q",3,0.3f,5,0.7f,1,0) \
 X(midOn,"Mid EQ",4,0,1,1,0,1) X(midF,"Mid Hz",4,200,7000,1000,1200,0) \
 X(midG,"Mid dB",4,-12,12,0,0,0) X(midQ,"Mid Q",4,0.3f,5,1,1,0) \
 X(hiOn,"High EQ",5,0,1,1,0,1) X(hiBell,"Bell",5,0,1,0,0,1) X(hiF,"High Hz",5,1500,16000,8000,5000,0) \
 X(hiG,"High dB",5,-12,12,0,0,0) X(hiQ,"High Q",5,0.3f,5,0.7f,1,0) \
 X(shOn,"Shaper",6,0,1,0,0,1) X(shAmt,"Amount",6,0,1,0.5f,0,0) \
 X(satOn,"Saturation",6,0,1,0,0,1) X(satDrive,"Drive dB",6,0,24,6,0,0) X(satMix,"Wet %",6,0,100,30,0,0) \
 X(outGain,"Output dB",7,-24,24,0,0,0) X(outHpOn,"HP on",7,0,1,0,0,1) X(outHp,"HP Hz",7,20,1000,40,120,0) \
 X(outLpOn,"LP on",7,0,1,0,0,1) X(outLp,"LP Hz",7,1000,20000,18000,6000,0) \
 X(target,"Target dBFS",7,-24,0,-6,0,0) X(vuRef,"0 VU = dBFS",7,-24,-10,-18,0,0)

#define AS_ENUM(id,...) id,
enum Id { PARAMS(AS_ENUM) numParams };
struct Spec { const char* id; const char* label; int col; float lo, hi, def, mid; int toggle; };
#define AS_SPEC(id,label,col,lo,hi,def,mid,tog) { #id, label, col, (float)(lo), (float)(hi), (float)(def), (float)(mid), tog },
static const Spec specs[] = { PARAMS(AS_SPEC) };

static const juce::StringArray shapes { "Warmth", "Round", "Sweep", "Air" };

static juce::AudioProcessorValueTreeState::ParameterLayout makeLayout()
{
    juce::AudioProcessorValueTreeState::ParameterLayout layout;
    for (auto& s : specs)
    {
        const juce::ParameterID pid { s.id, 1 };
        if (s.toggle) { layout.add (std::make_unique<juce::AudioParameterBool> (pid, s.label, s.def > 0.5f)); continue; }
        juce::NormalisableRange<float> range (s.lo, s.hi, 0.01f);
        if (s.mid != 0) range.setSkewForCentre (s.mid);
        layout.add (std::make_unique<juce::AudioParameterFloat> (pid, s.label, range, s.def));
    }
    layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "shape", 1 }, "Shape", shapes, 0));
    return layout;
}

struct Processor : juce::AudioProcessor
{
    juce::AudioProcessorValueTreeState state { *this, nullptr, "TrimStage", makeLayout() };
    std::array<std::atomic<float>*, numParams> raw {};
    std::atomic<float>* shape = nullptr;
    enum { InHp, InLp, ScHp, ScLp, ScHp2, ScLp2, Lo, Mid, Hi, S1, S2, S3, OutHp, OutLp, numFilters };
    Biquad f[numFilters];
    Compressor comp[2];
    double satNow = 0, fs = 48000, inG = 1, outG = 1, vuPow[2] {};
    std::atomic<float> vuIn { -100 }, vuOut { -100 }, gr1 { 0 }, gr2 { 0 }, peak { 0 }, measured { 0 };
    std::atomic<int> measureLeft { 0 };
    std::atomic<bool> startMeasure { false };
    float measurePeak = 0;
    juce::ValueTree slots[3];
    int slot = 0;

    Processor() : AudioProcessor (BusesProperties().withInput ("In", juce::AudioChannelSet::stereo())
                                                   .withOutput ("Out", juce::AudioChannelSet::stereo()))
    {
        for (int i = 0; i < numParams; ++i) raw[(size_t) i] = state.getRawParameterValue (specs[i].id);
        shape = state.getRawParameterValue ("shape");
    }
    float v (int i) const { return raw[(size_t) i]->load(); }

    bool isBusesLayoutSupported (const BusesLayout& l) const override
    {
        const auto in = l.getMainInputChannelSet();
        return in == l.getMainOutputChannelSet()
            && (in == juce::AudioChannelSet::mono() || in == juce::AudioChannelSet::stereo());
    }
    void prepareToPlay (double rate, int) override
    {
        fs = rate;
        for (auto& b : f) b.prepare (fs);
        const int n = comp[0].prepare (fs); comp[1].prepare (fs);
        setLatencySamples (2 * n);
        update();
        for (auto& b : f) std::copy (b.t, b.t + 5, b.c);
    }
    void releaseResources() override {}

    void update()
    {
        auto pass = [&] (int i, bool on, Biquad::Type type, float hz)
        { if (on) f[i].set (type, fs, hz, 0.7071); else f[i].bypass(); };
        pass (InHp, v(inHpOn) > 0.5f, Biquad::HighPass, v(inHp));
        pass (InLp, v(inLpOn) > 0.5f, Biquad::LowPass, v(inLp));
        pass (ScHp, v(scHp) > 20.5f, Biquad::HighPass, v(scHp));
        pass (ScLp, v(scLp) < 19999.f, Biquad::LowPass, v(scLp));
        f[ScHp2].set (Biquad::HighPass, fs, v(scHp), 0.7071); if (v(scHp) <= 20.5f) f[ScHp2].bypass();
        f[ScLp2].set (Biquad::LowPass, fs, v(scLp), 0.7071); if (v(scLp) >= 19999.f) f[ScLp2].bypass();
        pass (OutHp, v(outHpOn) > 0.5f, Biquad::HighPass, v(outHp));
        pass (OutLp, v(outLpOn) > 0.5f, Biquad::LowPass, v(outLp));

        auto eq = [&] (int i, bool on, Biquad::Type type, int hz, int q, int g)
        { if (on) f[i].set (type, fs, v(hz), v(q), v(g)); else f[i].bypass(); };
        eq (Lo, v(loOn) > 0.5f, v(loBell) > 0.5f ? Biquad::Bell : Biquad::LowShelf, loF, loQ, loG);
        eq (Mid, v(midOn) > 0.5f, Biquad::Bell, midF, midQ, midG);
        eq (Hi, v(hiOn) > 0.5f, v(hiBell) > 0.5f ? Biquad::Bell : Biquad::HighShelf, hiF, hiQ, hiG);

        f[S1].bypass(); f[S2].bypass(); f[S3].bypass();
        if (v(shOn) < 0.5f) return;
        const double a = v(shAmt);
        switch ((int) shape->load())
        {
            case 0: f[S1].set (Biquad::HighPass, fs, 15 + 30 * a, 0.7071);
                    f[S2].set (Biquad::Bell, fs, 180, 0.8, 3.5 * a); break;
            case 1: f[S1].set (Biquad::LowShelf, fs, 90, 0.7, 3 * a);
                    f[S2].set (Biquad::Bell, fs, 450, 0.8, -1.5 * a);
                    f[S3].set (Biquad::HighShelf, fs, 8000, 0.7, 2.5 * a); break;
            case 2:
            {
                const double hz = 100 * std::pow (4.0, 1 - std::abs (2 * a - 1));
                const double upper = juce::jlimit (0.0, 1.0, (a - 0.5) * 4);
                f[S1].set (Biquad::Bell, fs, hz, 1 + 2 * upper, -2 - 2 * upper); break;
            }
            default: f[S1].set (Biquad::HighShelf, fs, 10000, 0.7, 4 * a); break;
        }
    }

    void processBlock (juce::AudioBuffer<float>& buf, juce::MidiBuffer&) override
    {
        juce::ScopedNoDenormals noDenormals;
        update();
        if (startMeasure.exchange (false)) { measurePeak = 0; measureLeft = (int) (8 * fs); }
        const int chans = juce::jmin (2, buf.getNumChannels()), n = buf.getNumSamples();
        const double inT = juce::Decibels::decibelsToGain ((double) v(inGain));
        const double outT = juce::Decibels::decibelsToGain ((double) v(outGain));
        const double vuK = 1 - std::exp (-1.0 / (0.065 * fs));
        float blockPeak = 0;
        const double drive = std::pow (10.0, v(satDrive) / 20.0);
        const double wet = v(satOn) > 0.5f ? v(satMix) / 100.0 : 0.0;

        for (int i = 0; i < n; ++i)
        {
            for (auto& b : f) b.step();
            satNow += 0.002 * (wet - satNow);
            inG += 0.002 * (inT - inG); outG += 0.002 * (outT - outG);
            double x[2], key[2];
            for (int ch = 0; ch < 2; ++ch)
            {
                x[ch] = buf.getSample (juce::jmin (ch, chans - 1), i) * inG;
                x[ch] = f[InLp].run (f[InHp].run (x[ch], ch), ch);
            }
            vuPow[0] += vuK * (0.5 * (x[0]*x[0] + x[1]*x[1]) - vuPow[0]);

            for (int c = 0; c < 2; ++c)
            {
                const int o = c == 0 ? c1On : c2On;   // both blocks share the same parameter order
                for (int ch = 0; ch < 2; ++ch)
                {
                    const double filtered = f[c == 0 ? ScLp : ScLp2].run (f[c == 0 ? ScHp : ScHp2].run (x[ch], ch), ch);
                    // same SC settings for both, separate filter state, keyed from each stage's input
                    key[ch] = v(o + 1) > 0.5f ? filtered : x[ch];
                }
                const bool autoAR = v(o + 2) > 0.5f;
                comp[c].process (x, key, v(o) > 0.5f, v(o + 3), v(o + 4),
                                 autoAR ? 8.0 : v(o + 5), autoAR ? 160.0 : v(o + 6), v(o + 7));
            }

            for (int ch = 0; ch < 2; ++ch)
            {
                const double d = x[ch];
                double y = d + (f[Lo].run (d, ch) - d) + (f[Mid].run (d, ch) - d) + (f[Hi].run (d, ch) - d);
                y = f[S3].run (f[S2].run (f[S1].run (y, ch), ch), ch);
                y += satNow * (std::tanh (drive * y) / drive - y);
                y = f[OutLp].run (f[OutHp].run (y, ch), ch);
                if (measureLeft > 0) measurePeak = juce::jmax (measurePeak, (float) std::abs (y));
                x[ch] = y * outG;
                blockPeak = juce::jmax (blockPeak, (float) std::abs (x[ch]));
                if (ch < chans) buf.setSample (ch, i, (float) x[ch]);
            }
            vuPow[1] += vuK * (0.5 * (x[0]*x[0] + x[1]*x[1]) - vuPow[1]);
            if (measureLeft > 0 && --measureLeft == 0) measured = measurePeak;
        }
        vuIn = (float) (10 * std::log10 (vuPow[0] + 1e-12));
        vuOut = (float) (10 * std::log10 (vuPow[1] + 1e-12));
        gr1 = (float) comp[0].gr; gr2 = (float) comp[1].gr;
        peak = juce::jmax (peak.load(), blockPeak);
    }

    void selectSlot (int next)
    {
        slots[slot] = state.copyState();
        if (slots[next].isValid()) state.replaceState (slots[next].createCopy());
        slot = next;
    }
    void getStateInformation (juce::MemoryBlock& d) override
    { if (auto xml = state.copyState().createXml()) copyXmlToBinary (*xml, d); }
    void setStateInformation (const void* d, int size) override
    { if (auto xml = getXmlFromBinary (d, size)) state.replaceState (juce::ValueTree::fromXml (*xml)); }

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return "ONIT TRIMSTAGE"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}
};

struct Source { const char* name; float hp, lp, thr, ratio, att, rel; int c2; float loF, loG, midF, midG, hiF, hiG, drive, mix, sc; int loBell; };
static const Source sources[] = {
 //                    hp     lp   thr  rat att  rel c2 loF  loG  midF  midG   hiF  hiG drv mix  sc bell
 { "Kick / bass drum", 30, 14000, -16, 4,   15, 100, 0,  60,  3,   350, -4,  4000,  3,  6, 30,  20, 1 },
 { "Snare",            80, 18000, -16, 4,    8, 120, 1, 200,  2,   500, -3,  6000,  3,  8, 30,  20, 1 },
 { "Hi-hat",          300, 20000, -14, 2,   10,  80, 0, 300,  0,   900, -2, 10000,  2,  0,  0,  20, 0 },
 { "High tom",        100, 14000, -16, 3,   12, 150, 0, 200,  2,   600, -3,  5000,  3,  4, 20,  20, 1 },
 { "Medium tom",       80, 12000, -16, 3,   15, 180, 0, 140,  2,   500, -3,  4500,  3,  4, 20,  20, 1 },
 { "Floor tom",        50, 10000, -16, 3,   20, 220, 0,  90,  3,   400, -3,  4000,  2,  4, 20,  20, 1 },
 { "Drum overheads",  150, 20000, -16, 2,   25, 200, 0, 200,  0,   500, -2, 10000,  2,  3, 15, 120, 0 },
 { "Vocal - male",     80, 18000, -18, 3,    8, 120, 1, 120,  0,   350, -2,  5000,  2,  4, 20,  90, 0 },
 { "Vocal - female",  110, 19000, -18, 3,    6, 120, 1, 200,  0,   500, -2,  7000,  2,  3, 15, 120, 0 },
 { "Vocal - kid",     150, 18000, -18, 2.5f, 6, 120, 1, 250,  0,   900, -2,  7000,  1,  2, 10, 150, 0 },
 { "Bass",             35,  9000, -18, 4,   20, 150, 1,  80,  2,   300, -2,  2500,  1,  8, 35,  20, 0 },
 { "Acoustic guitar",  90, 18000, -16, 2.5f,15, 150, 0, 150, -2,   400, -2,  8000,  2,  2, 10, 100, 0 },
 { "Electric guitar",  90, 10000, -16, 2,   20, 120, 0, 150,  0,   400, -2,  3000,  2,  4, 20,  20, 0 },
 { "Piano",            40, 20000, -16, 2,   25, 250, 0, 120,  0,   350, -2,  8000,  1,  0,  0,  80, 0 },
 { "Violin",          180, 18000, -16, 2,   25, 200, 0, 300,  1,  2800, -2,  9000,  1,  2, 10,  20, 0 },
 { "Accordion",       100, 14000, -16, 2.5f,20, 180, 0, 200,  0,  1200, -2,  6000,  1,  2, 10,  20, 0 },
 { "Alto sax",        140, 16000, -18, 3,   12, 150, 0, 300,  1,  2500, -2,  7000,  1,  4, 20,  20, 0 },
 { "Tenor sax",       100, 15000, -18, 3,   12, 150, 0, 220,  1,  1800, -2,  6000,  1,  4, 20,  20, 0 },
 { "Brass",           120, 16000, -16, 3,    8, 150, 1, 250,  0,  2500, -2,  8000,  1,  3, 15,  20, 0 },
 { "Winds",           150, 18000, -16, 2,   20, 180, 0, 300,  0,  1000, -1,  8000,  2,  1, 10,  20, 0 },
 { "Synth",            30, 20000, -14, 2,   15, 150, 0, 100,  0,   400, -1,  9000,  1,  6, 25,  80, 0 },
 { "Lap steel - vintage electric",   100,  7500, -18, 3,   18, 250, 0, 180,  1,   800,  1,  3000, -3, 10, 35,  20, 0 },
 { "Lap steel - modern electric",     80, 14000, -18, 3,   15, 280, 0, 150,  0,   500, -2,  3200, -2,  5, 20,  20, 0 },
 { "Lap slide - vintage acoustic",   100, 11000, -17, 2.5f,18, 220, 0, 200,  1,  1800, -2,  5000, -1,  6, 25, 100, 0 },
 { "Lap slide - modern acoustic",     80, 19000, -16, 2.5f,15, 200, 0, 180, -2,  2200, -2, 10000,  2,  2, 10,  90, 0 },
 { "Trombone",                        70, 14000, -17, 3,   15, 160, 1, 180,  1,  1200, -2,  6000,  1,  3, 15,  20, 0 },
 { "Trumpet",                        150, 17000, -17, 3,    8, 140, 1, 300,  0,  2800, -3,  8000,  1,  3, 15,  20, 0 }
};

static const juce::Colour accents[] { juce::Colour (0xff3ddcc8), juce::Colour (0xffff7a70), juce::Colour (0xffb18cff), juce::Colour (0xffffc14d) };


static const juce::Colour bg (0xff14161c), card (0xff1e222b), accent (0xffff7a59), ink (0xffeef0f4), muted (0xff8b93a5);

struct Look : juce::LookAndFeel_V4
{
    Look()
    {
        setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
        setColour (juce::Slider::textBoxTextColourId, ink);
        setColour (juce::Label::textColourId, ink);
        setColour (juce::ToggleButton::tickColourId, accent);
        setColour (juce::TextButton::buttonColourId, card.brighter (0.1f));
        setColour (juce::TextButton::buttonOnColourId, accent);
        setColour (juce::ComboBox::backgroundColourId, card);
        setColour (juce::ComboBox::outlineColourId, accent);
        setColour (juce::PopupMenu::backgroundColourId, card);
        setColour (juce::PopupMenu::highlightedBackgroundColourId, accent);
    }
    void drawButtonText (juce::Graphics& g, juce::TextButton& b, bool, bool) override
    {
        g.setColour (ink); g.setFont (juce::FontOptions (15.0f));
        g.drawFittedText (b.getButtonText(), b.getLocalBounds().reduced (4), juce::Justification::centred, 12);
    }
    void drawRotarySlider (juce::Graphics& g, int x, int y, int w, int h, float pos, float a0, float a1, juce::Slider& slider) override
    {
        const auto r = juce::Rectangle<int> (x, y, w, h).toFloat().reduced (4);
        const float rad = juce::jmin (r.getWidth(), r.getHeight()) / 2, cx = r.getCentreX(), cy = r.getCentreY();
        const float a = a0 + pos * (a1 - a0), thick = juce::jmax (3.0f, rad * 0.14f);
        auto arc = [&] (float end, juce::Colour c)
        {
            juce::Path path;
            path.addCentredArc (cx, cy, rad - thick, rad - thick, 0, a0, end, true);
            g.setColour (c);
            if (c != juce::Colour (0xff353b48))
            {
                g.setColour (c.withAlpha (0.2f));
                g.strokePath (path, juce::PathStrokeType (thick * 2.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
                g.setColour (c);
            }
            g.strokePath (path, juce::PathStrokeType (thick, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        };
        arc (a1, juce::Colour (0xff353b48));
        arc (a, slider.findColour (juce::Slider::rotarySliderFillColourId));
        const float body = rad - thick * 2.0f;
        g.setGradientFill ({ juce::Colour (0xff454c5c), cx, cy - body, juce::Colour (0xff1b1f27), cx, cy + body, false });
        g.fillEllipse (cx - body, cy - body, body * 2, body * 2);
        g.setColour (ink);
        g.drawLine (cx + std::sin (a) * body * 0.45f, cy - std::cos (a) * body * 0.45f,
                    cx + std::sin (a) * body * 0.9f, cy - std::cos (a) * body * 0.9f, 2.5f);
    }
};

struct Panel : juce::Component, juce::Timer
{
    using APVTS = juce::AudioProcessorValueTreeState;
    static constexpr int W = 920, H = 700;
    Processor& p;
    Look look;
    juce::Component simple, adv;
    juce::OwnedArray<juce::Component> items;
    std::vector<std::unique_ptr<APVTS::SliderAttachment>> sliders;
    std::vector<std::unique_ptr<APVTS::ButtonAttachment>> buttons;
    juce::ComboBox shapeBox, sourceBox;
    std::unique_ptr<APVTS::ComboBoxAttachment> shapeLink;
    juce::TextButton measure { "Measure" }, engage { "Engage" }, reset { "Reset peak" }, mode { "Advanced" }, about { "About" }, abc[3];
    juce::TextButton credits;
    int blink = 0;

    static int sectionOf (int col) { const int m[] { 0, 1, 1, 0, 0, 0, 2, 3 }; return m[col]; }
    void knob (juce::Component& parent, int id, const char* text, int x, int y, int w, int h)
    {
        auto* l = new juce::Label ({}, text);
        items.add (l); parent.addAndMakeVisible (l);
        l->setJustificationType (juce::Justification::centred);
        l->setBounds (x, y, w, 16);
        auto* k = new juce::Slider (juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::TextBoxBelow);
        items.add (k); parent.addAndMakeVisible (k);
        k->setTextBoxStyle (juce::Slider::TextBoxBelow, false, 70, 16);
        k->setBounds (x, y + 15, w, h);
        const int section = &parent == &simple ? juce::jlimit (0, 3, (x - 10) / 230) : sectionOf (specs[id].col);
        k->setColour (juce::Slider::rotarySliderFillColourId, accents[section]);
        sliders.push_back (std::make_unique<APVTS::SliderAttachment> (p.state, specs[id].id, *k));
    }
    void toggle (juce::Component& parent, int id, const char* text, int x, int y)
    {
        auto* b = new juce::ToggleButton (text);
        items.add (b); parent.addAndMakeVisible (b);
        b->setBounds (x, y, 105, 22);
        buttons.push_back (std::make_unique<APVTS::ButtonAttachment> (p.state, specs[id].id, *b));
    }
    void applySource (int index)
    {
        auto set = [this] (int id, float value)
        {
            auto* q = p.state.getParameter (specs[id].id);
            q->beginChangeGesture(); q->setValueNotifyingHost (q->convertTo0to1 (value)); q->endChangeGesture();
        };
        const auto& s = sources[index];
        for (int i = 0; i < numParams; ++i)
            if (i != inGain && i != outGain && i != target && i != vuRef) set (i, specs[i].def);
        set (inHpOn, 1); set (inHp, s.hp); set (inLpOn, 1); set (inLp, s.lp);
        set (c1On, 1); set (c1Thr, s.thr); set (c1Ratio, s.ratio); set (c1Att, s.att); set (c1Rel, s.rel); set (c1Make, 2);
        set (c2On, (float) s.c2); set (c2Thr, -8); set (c2Ratio, 6); set (c2Att, 1); set (c2Rel, 80);
        set (scHp, s.sc); set (c1Sc, s.sc > 20 ? 1.f : 0.f); set (c2Sc, s.sc > 20 ? 1.f : 0.f);
        set (loBell, (float) s.loBell); set (loF, s.loF); set (loG, s.loG);
        set (midF, s.midF); set (midG, s.midG); set (hiF, s.hiF); set (hiG, s.hiG);
        set (satOn, s.mix > 0 ? 1.f : 0.f); set (satDrive, s.drive); set (satMix, s.mix);
        p.state.state.setProperty ("source", index + 1, nullptr);
    }

    Panel (Processor& proc) : p (proc)
    {
        setLookAndFeel (&look);
        for (auto* c : { &simple, &adv }) { addChildComponent (c); c->setBounds (0, 0, W, H); c->setInterceptsMouseClicks (false, true); }
        simple.setVisible (true);

        auto group = [this] (const char* title, std::initializer_list<int> list)
        {
            sourceBox.addSectionHeading (title);
            for (int i : list) sourceBox.addItem (sources[i].name, i + 1);
        };
        group ("DRUMS", { 0, 1, 2, 3, 4, 5, 6 });
        group ("VOCALS", { 7, 8, 9 });
        group ("STRINGS AND KEYS", { 10, 11, 12, 13, 14, 15 });
        group ("LAP STEEL", { 21, 22, 23, 24 });
        group ("HORNS AND WINDS", { 16, 17, 18, 25, 26, 19 });
        group ("SYNTH", { 20 });
        sourceBox.setTextWhenNothingSelected ("Choose your source...");
        simple.addAndMakeVisible (sourceBox); sourceBox.setBounds (300, 124, 320, 36);
        sourceBox.onChange = [this] { if (sourceBox.getSelectedId() > 0) applySource (sourceBox.getSelectedId() - 1); };

        knob (simple, inGain, "Input dB", 45, 230, 150, 150);
        toggle (simple, inHpOn, "Low cut", 68, 425);
        knob (simple, inHp, "Low cut Hz", 45, 455, 150, 150);
        toggle (simple, c1On, "Compressor", 298, 230);
        knob (simple, c1Thr, "Threshold dB", 255, 300, 190, 210);
        toggle (simple, satOn, "Saturation", 528, 200);
        knob (simple, satDrive, "Drive dB", 505, 230, 150, 150);
        knob (simple, satMix, "Wet blend %", 505, 430, 150, 150);
        knob (simple, outGain, "Output dB", 715, 300, 190, 210);

        int y[8]; std::fill (y, y + 8, 120);
        shapeBox.addItemList (shapes, 1);
        for (int i = 0; i < numParams; ++i)
        {
            const auto& s = specs[i];
            const int x = s.col * 115 + 5;
            if (s.toggle) { toggle (adv, i, s.label, x + 8, y[s.col]); y[s.col] += 24; }
            else          { knob (adv, i, s.label, x, y[s.col], 105, 62); y[s.col] += 79; }
            if (i == shAmt) { adv.addAndMakeVisible (shapeBox); shapeBox.setBounds (x + 3, y[s.col], 100, 26); y[s.col] += 36; }
        }
        shapeLink = std::make_unique<APVTS::ComboBoxAttachment> (p.state, "shape", shapeBox);

        for (auto* b : { &measure, &engage, &reset, &mode, &about }) addAndMakeVisible (b);
        measure.setBounds (10, H - 36, 90, 28);
        engage.setBounds (106, H - 36, 90, 28);
        reset.setBounds (202, H - 36, 90, 28);
        mode.setBounds (W / 2 - 80, H - 36, 160, 28);
        about.setBounds (W - 220, H - 36, 80, 28);
        mode.onClick = [this]
        {
            const bool showAdv = ! adv.isVisible();
            adv.setVisible (showAdv); simple.setVisible (! showAdv);
            mode.setButtonText (showAdv ? "Simple" : "Advanced");
            repaint();
        };
        measure.onClick = [this] { p.measured = 0; p.startMeasure = true; };
        engage.onClick = [this]
        {
            const float m = p.measured;
            if (m <= 0) return;
            auto* out = p.state.getParameter ("outGain");
            const float db = p.v (target) - juce::Decibels::gainToDecibels (m);
            out->beginChangeGesture();
            out->setValueNotifyingHost (out->convertTo0to1 (juce::jlimit (-24.0f, 24.0f, db)));
            out->endChangeGesture();
        };
        reset.onClick = [this] { p.peak = 0; };
        for (int i = 0; i < 3; ++i)
        {
            abc[i].setButtonText (juce::String::charToString ((juce::juce_wchar) ('A' + i)));
            addAndMakeVisible (abc[i]); abc[i].setBounds (W - 130 + i * 40, H - 36, 36, 28);
            abc[i].onClick = [this, i] { p.selectSlot (i); };
        }
        credits.setButtonText ("ONIT TRIMSTAGE  v1.1.0\n\nCreated by Tinowawa\n\nInspired by GAINstage\nby BOLLINGER.CO (bollinger.co)\n\nBuilt with JUCE and AI assistance\n\nClick to close");
        addChildComponent (credits); credits.setBounds (260, 190, 400, 300);
        about.onClick = [this] { credits.setVisible (true); credits.toFront (false); };
        credits.onClick = [this] { credits.setVisible (false); };
        setSize (W, H);
        startTimerHz (30);
    }
    ~Panel() override { setLookAndFeel (nullptr); }

    void timerCallback() override
    {
        ++blink;
        measure.setButtonText (p.measureLeft > 0 ? (blink / 8 % 2 ? "Listening" : "") : "Measure");
        engage.setEnabled (p.measured > 0);
        sourceBox.setSelectedId ((int) p.state.state.getProperty ("source", 0), juce::dontSendNotification);
        for (int i = 0; i < 3; ++i) abc[i].setToggleState (p.slot == i, juce::dontSendNotification);
        repaint();
    }
    void meter (juce::Graphics& g, juce::Rectangle<float> r, float db, const juce::String& name)
    {
        g.setGradientFill ({ juce::Colour (0xfffff4d6), r.getCentreX(), r.getY(), juce::Colour (0xffe3c992), r.getCentreX(), r.getBottom(), false });
        g.fillRoundedRectangle (r, 10);
        const float cx = r.getCentreX(), cy = r.getBottom() + 4, len = r.getHeight() - 14;
        auto point = [&] (float vu, float radius)
        {
            const float a = juce::jmap (vu, -20.0f, 3.0f, -0.85f, 0.85f);
            return juce::Point<float> (cx + radius * std::sin (a), cy - radius * std::cos (a));
        };
        for (int t = -20; t <= 3; ++t)
        {
            g.setColour (t >= 0 ? juce::Colour (0xffc0392b) : juce::Colour (0xff4a3f2a));
            g.drawLine ({ point ((float) t, len - (t % 5 == 0 ? 9.0f : 5.0f)), point ((float) t, len) }, t % 5 == 0 ? 2.0f : 1.0f);
        }
        g.setColour (juce::Colour (0xff4a3f2a)); g.setFont (juce::FontOptions (12.0f, juce::Font::bold));
        g.drawText (name, r.withTrimmedTop (r.getHeight() - 36).withHeight (18), juce::Justification::centred);
        g.setColour (juce::Colour (0xff1b1b1b));
        g.drawLine ({ { cx, cy - 8 }, point (juce::jlimit (-20.0f, 3.0f, db - p.v (vuRef)), len - 2) }, 2.0f);
        g.fillEllipse (cx - 8, r.getBottom() - 12, 16, 10);
    }
    void panelCard (juce::Graphics& g, juce::Rectangle<float> r, juce::Colour c)
    {
        juce::Path shape; shape.addRoundedRectangle (r, 14);
        juce::DropShadow (juce::Colours::black.withAlpha (0.55f), 14, { 0, 5 }).drawForPath (g, shape);
        g.setGradientFill ({ card.interpolatedWith (c, 0.16f), r.getX(), r.getY(), card.darker (0.25f), r.getX(), r.getBottom(), false });
        g.fillPath (shape);
        g.setColour (c.withAlpha (0.35f)); g.strokePath (shape, juce::PathStrokeType (1.0f));
        g.setColour (c); g.fillRoundedRectangle (r.getCentreX() - 22, r.getY(), 44, 3, 1.5f);
    }
    void paint (juce::Graphics& g) override
    {
        g.setGradientFill ({ juce::Colour (0xff232a3d), 0, 0, juce::Colour (0xff0c0e13), 0, (float) H, false });
        g.fillAll();
        meter (g, { 10, 8, 220, 94 }, p.vuIn, "INPUT VU");
        meter (g, { W - 230, 8, 220, 94 }, p.vuOut, "OUTPUT VU");
        g.setFont (juce::FontOptions (32.0f, juce::Font::bold));
        g.setGradientFill ({ accents[0], 270, 0, accents[2], W - 270.0f, 0, false });
        g.drawText ("ONIT TRIMSTAGE", 240, 14, W - 480, 40, juce::Justification::centred);
        g.setFont (juce::FontOptions (14.0f)); g.setColour (muted);
        g.drawText ("GR 1: " + juce::String (p.gr1.load(), 1) + " dB    GR 2: " + juce::String (p.gr2.load(), 1)
                    + " dB    Peak: " + juce::String (juce::Decibels::gainToDecibels (p.peak.load()), 1) + " dBFS",
                    240, 60, W - 480, 24, juce::Justification::centred);
        if (! simple.isVisible())
        {
            for (int i = 0; i < 8; ++i)
                panelCard (g, { i * 115 + 4.0f, 112, 108, 546 }, accents[sectionOf (i)]);
            return;
        }
        const char* titles[] = { "INPUT", "COMPRESS", "SATURATE", "OUTPUT" };
        for (int i = 0; i < 4; ++i)
        {
            const juce::Rectangle<float> r (10.0f + i * 230, 172, 210, 478);
            panelCard (g, r, accents[i]);
            g.setColour (accents[i]); g.setFont (juce::FontOptions (16.0f, juce::Font::bold));
            g.drawText (titles[i], r.withTrimmedTop (6).withHeight (24), juce::Justification::centred);
        }
    }
};

struct Editor : juce::AudioProcessorEditor
{
    Panel panel;
    Editor (Processor& p) : AudioProcessorEditor (p), panel (p)
    {
        addAndMakeVisible (panel);
        setResizable (true, true);
        setResizeLimits (Panel::W * 3 / 4, Panel::H * 3 / 4, Panel::W * 2, Panel::H * 2);
        getConstrainer()->setFixedAspectRatio ((double) Panel::W / Panel::H);
        setSize (Panel::W, Panel::H);
    }
    void resized() override { panel.setTransform (juce::AffineTransform::scale ((float) getWidth() / Panel::W)); }
};

juce::AudioProcessorEditor* Processor::createEditor() { return new Editor (*this); }
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new Processor(); }
