#pragma once
#include <juce_audio_basics/juce_audio_basics.h>
#include <vector>
#include <cmath>

// RBJ biquad, double precision, transposed direct form II, coefficients glide over ~20 ms.
struct Biquad
{
    enum Type { HighPass, LowPass, Bell, LowShelf, HighShelf };
    double c[5] {1,0,0,0,0}, t[5] {1,0,0,0,0}, z1[2] {}, z2[2] {}, glide = 0.001;

    void prepare (double fs) { glide = 1.0 - std::exp (-1.0 / (0.02 * fs)); reset(); }
    void reset() { for (int i = 0; i < 2; ++i) z1[i] = z2[i] = 0; }
    void bypass() { t[0] = 1; t[1] = t[2] = t[3] = t[4] = 0; }

    void set (Type type, double fs, double f, double q, double dB = 0)
    {
        f = juce::jlimit (10.0, fs * 0.45, f);
        const double w = juce::MathConstants<double>::twoPi * f / fs, cs = std::cos (w);
        const double al = std::sin (w) / (2 * q), A = std::pow (10.0, dB / 40.0), s = 2 * std::sqrt (A) * al;
        double b0, b1, b2, a0, a1, a2;
        switch (type)
        {
            case HighPass: b0 = b2 = (1+cs)/2; b1 = -(1+cs); a0 = 1+al; a1 = -2*cs; a2 = 1-al; break;
            case LowPass:  b0 = b2 = (1-cs)/2; b1 = 1-cs;    a0 = 1+al; a1 = -2*cs; a2 = 1-al; break;
            case Bell:     b0 = 1+al*A; b1 = -2*cs; b2 = 1-al*A; a0 = 1+al/A; a1 = -2*cs; a2 = 1-al/A; break;
            case LowShelf:
                b0 = A*((A+1)-(A-1)*cs+s); b1 = 2*A*((A-1)-(A+1)*cs); b2 = A*((A+1)-(A-1)*cs-s);
                a0 = (A+1)+(A-1)*cs+s;     a1 = -2*((A-1)+(A+1)*cs);  a2 = (A+1)+(A-1)*cs-s; break;
            default:
                b0 = A*((A+1)+(A-1)*cs+s); b1 = -2*A*((A-1)+(A+1)*cs); b2 = A*((A+1)+(A-1)*cs-s);
                a0 = (A+1)-(A-1)*cs+s;     a1 = 2*((A-1)-(A+1)*cs);    a2 = (A+1)-(A-1)*cs-s; break;
        }
        t[0] = b0/a0; t[1] = b1/a0; t[2] = b2/a0; t[3] = a1/a0; t[4] = a2/a0;
    }
    void step() { for (int i = 0; i < 5; ++i) c[i] += glide * (t[i] - c[i]); }
    double run (double x, int ch)
    {
        const double y = c[0]*x + z1[ch];
        z1[ch] = c[1]*x - c[3]*y + z2[ch];
        z2[ch] = c[2]*x - c[4]*y;
        return y;
    }
};

// Feed-forward RMS compressor, hard knee, stereo linked, 3 ms lookahead.
struct Compressor
{
    std::vector<double> line[2];
    size_t pos = 0;
    double fs = 48000, power = 0, gr = 0, makeup = 1;

    int prepare (double rate)
    {
        fs = rate;
        const int n = juce::roundToInt (0.003 * fs);
        for (auto& l : line) l.assign ((size_t) n, 0.0);
        pos = 0; power = 0; gr = 0; makeup = 1;
        return n;
    }
    void process (double* x, const double* key, bool on, double thr, double ratio,
                  double attMs, double relMs, double makeupDb)
    {
        const double p = 0.5 * (key[0]*key[0] + key[1]*key[1]);
        power += (1 - std::exp (-1.0 / (0.005 * fs))) * (p - power);
        const double level = 10 * std::log10 (power + 1e-12);
        const double want = on ? juce::jmax (0.0, level - thr) * (1 - 1 / ratio) : 0.0;
        const double ms = want > gr ? attMs : relMs;
        gr += (1 - std::exp (-1000.0 / (ms * fs))) * (want - gr);
        makeup += 0.001 * ((on ? std::pow (10.0, makeupDb / 20) : 1.0) - makeup);
        const double g = std::pow (10.0, -gr / 20) * makeup;
        for (int ch = 0; ch < 2; ++ch)
        {
            const double delayed = line[ch][pos];
            line[ch][pos] = x[ch];
            x[ch] = delayed * g;
        }
        pos = (pos + 1) % line[0].size();
    }
};
