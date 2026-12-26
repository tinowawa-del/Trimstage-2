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
    double fs = 48000, inG = 1, outG = 1, vuPow[2] {};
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

        for (int i = 0; i < n; ++i)
        {
            for (auto& b : f) b.step();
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
    const juce::String getName() const override { return "TrimStage"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}
};

struct Panel : juce::Component, juce::Timer
{
    using APVTS = juce::AudioProcessorValueTreeState;
    static constexpr int W = 920, H = 660;
    Processor& p;
    juce::OwnedArray<juce::Component> items;
    juce::OwnedArray<juce::Label> labels;
    std::vector<std::unique_ptr<APVTS::SliderAttachment>> sliders;
    std::vector<std::unique_ptr<APVTS::ButtonAttachment>> buttons;
    juce::ComboBox shapeBox;
    std::unique_ptr<APVTS::ComboBoxAttachment> shapeLink;
    juce::TextButton measure { "Measure" }, engage { "Engage" }, reset { "Reset peak" }, abc[3];
    int blink = 0;

    Panel (Processor& proc) : p (proc)
    {
        int y[8]; std::fill (y, y + 8, 110);
        for (auto& s : specs)
        {
            const int x = s.col * 115 + 5;
            if (s.toggle)
            {
                auto* b = new juce::ToggleButton (s.label);
                items.add (b); addAndMakeVisible (b);
                b->setBounds (x + 8, y[s.col], 100, 22); y[s.col] += 24;
                buttons.push_back (std::make_unique<APVTS::ButtonAttachment> (p.state, s.id, *b));
                continue;
            }
            auto* l = labels.add (new juce::Label ({}, s.label));
            l->setJustificationType (juce::Justification::centred);
            addAndMakeVisible (l); l->setBounds (x, y[s.col], 105, 16);
            auto* k = new juce::Slider (juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::TextBoxBelow);
            items.add (k); addAndMakeVisible (k);
            k->setTextBoxStyle (juce::Slider::TextBoxBelow, false, 70, 16);
            k->setBounds (x, y[s.col] + 15, 105, 62); y[s.col] += 79;
            sliders.push_back (std::make_unique<APVTS::SliderAttachment> (p.state, s.id, *k));
        }
        shapeBox.addItemList (shapes, 1);
        addAndMakeVisible (shapeBox); shapeBox.setBounds (6 * 115 + 8, y[6] + 8, 100, 26);
        shapeLink = std::make_unique<APVTS::ComboBoxAttachment> (p.state, "shape", shapeBox);

        for (auto* b : { &measure, &engage, &reset }) addAndMakeVisible (b);
        measure.setBounds (10, H - 36, 90, 28);
        engage.setBounds (106, H - 36, 90, 28);
        reset.setBounds (202, H - 36, 90, 28);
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
        setSize (W, H);
        startTimerHz (30);
    }
    void timerCallback() override
    {
        ++blink;
        measure.setButtonText (p.measureLeft > 0 ? (blink / 8 % 2 ? "Listening" : "") : "Measure");
        engage.setEnabled (p.measured > 0);
        for (int i = 0; i < 3; ++i) abc[i].setToggleState (p.slot == i, juce::dontSendNotification);
        repaint();
    }
    void meter (juce::Graphics& g, juce::Rectangle<float> r, float db, const juce::String& name)
    {
        g.setColour (juce::Colour (0xfff1e9d2)); g.fillRoundedRectangle (r, 6);
        g.setColour (juce::Colours::black);
        g.drawText (name, r.withTrimmedTop (r.getHeight() - 20), juce::Justification::centred);
        const float vu = juce::jlimit (-20.0f, 3.0f, db - p.v (vuRef));
        const float angle = juce::jmap (vu, -20.0f, 3.0f, -0.9f, 0.9f);
        const float cx = r.getCentreX(), cy = r.getBottom() - 18, len = r.getHeight() - 28;
        g.drawLine (cx, cy, cx + len * std::sin (angle), cy - len * std::cos (angle), 2.0f);
        g.drawText ("-20", r.reduced (8), juce::Justification::centredLeft);
        g.drawText ("+3", r.reduced (8), juce::Justification::centredRight);
    }
    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colour (0xff1f3a44));
        meter (g, { 10, 8, 220, 90 }, p.vuIn, "INPUT VU");
        meter (g, { W - 230, 8, 220, 90 }, p.vuOut, "OUTPUT VU");
        g.setColour (juce::Colours::white);
        g.setFont (juce::FontOptions (30.0f));
        g.drawText ("TrimStage", 240, 14, W - 480, 40, juce::Justification::centred);
        g.setFont (juce::FontOptions (15.0f));
        const auto info = "GR 1: " + juce::String (p.gr1.load(), 1) + " dB     GR 2: " + juce::String (p.gr2.load(), 1)
                        + " dB     Peak: " + juce::String (juce::Decibels::gainToDecibels (p.peak.load()), 1) + " dBFS";
        g.drawText (info, 240, 60, W - 480, 24, juce::Justification::centred);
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
