#pragma once
#include <juce_audio_utils/juce_audio_utils.h>
#include <array>
#include <cmath>

enum Inst { Sitar, Veena, Tabla, Mridangam, Bansuri, Tanpura, Harmonium, Nadaswaram };
constexpr float kTau = 6.2831853f;

inline float t60Gain (float seconds, float rate) { return std::pow (0.001f, 1.0f / juce::jmax (1.0f, seconds * rate)); }

struct SVF // TPT state-variable band-pass
{
    float g = 0, k = 1, a = 0, s1 = 0, s2 = 0;
    void set (float f, float q, float sr) { g = std::tan (juce::MathConstants<float>::pi * juce::jmin (f, sr * 0.45f) / sr); k = 1 / q; a = 1 / (1 + g * (g + k)); }
    float bp (float x) { float v1 = a * (s1 + g * (x - s2)), v2 = s2 + g * v1; s1 = 2 * v1 - s1; s2 = 2 * v2 - s2; return v1 * k; }
};

struct Partial { float ratio = 1, amp = 0, mul = 0, phase = 0; bool bass = false; };

struct Voice
{
    static constexpr int N = 8192; // power of two, 32 KB per voice
    std::array<float, N> line {};
    std::array<Partial, 6> parts {};
    juce::ADSR env;
    juce::Random rnd;
    SVF f1, f2;
    Inst inst = Sitar;
    float sr = 44100, freq = 220, target = 220, vel = 0, last = 0, loop = 0.99f;
    float ph = 0, ph2 = 0, lfo = 0, lp = 0, noise = 0, noiseMul = 0, noiseLp = 0, age = 0, level = 0, bayanF = 65;
    int w = 0, note = -1, numParts = 0;
    bool active = false, held = false, pedalled = false;
    uint64_t order = 0;

    static bool isDrum (Inst i)   { return i == Tabla || i == Mridangam; }
    static bool isString (Inst i) { return i == Sitar || i == Veena || i == Tanpura; }

    void add (float ratio, float amp, float t60, bool bass = false)
    {
        if (numParts < (int) parts.size())
            parts[(size_t) numParts++] = { ratio, amp, t60Gain (t60, sr), 0, bass };
    }
    void hit (float amp, float t60) { noise = amp; noiseMul = t60Gain (t60, sr); }

    void stroke (int key, float sa) // keys: C D E F G A (black keys = white key below)
    {
        static constexpr int map[12] = { 0,0,1,1,2,3,3,4,4,5,5,5 };
        const int s = map[key % 12];
        const float octave = std::pow (2.0f, (float) juce::jlimit (-1, 1, key / 12 - 5));
        freq = target = sa * 2 * octave;
        bayanF = sa * 0.5f * octave;
        if (inst == Tabla)
        {
            if (s == 0 || s == 5) { add (1, .15f, .25f); add (2, .5f, .45f); add (3, .4f, .6f); add (5.02f, .2f, .2f); hit (.35f, .025f); } // Na
            if (s == 1) { add (1, .6f, .7f); add (3.01f, .25f, .5f); add (4.02f, .1f, .2f); hit (.12f, .015f); }                          // Tin
            if (s == 2) { add (1, .9f, 1.6f); add (2.01f, .15f, .5f); hit (.08f, .012f); }                                                // Tun
            if (s == 3) { add (2.3f, .25f, .05f); add (3.9f, .15f, .04f); hit (.8f, .045f); }                                             // Te
            if (s == 4 || s == 5) { add (1, .9f, 1.1f, true); add (1.52f, .2f, .3f, true); hit (.15f, .02f); }                            // Ge, Dha
        }
        else
        {
            if (s == 0) { add (1, .6f, .5f); add (2, .45f, .35f); add (3, .25f, .25f); hit (.45f, .02f); }        // Tha
            if (s == 1) { add (2, .3f, .5f); add (3, .5f, .7f); add (4, .2f, .4f); hit (.3f, .015f); }            // Nam
            if (s == 2) { add (1, .8f, 1.3f); add (2, .35f, .8f); add (3, .12f, .5f); hit (.15f, .012f); }        // Dheem
            if (s == 3) { add (1.6f, .2f, .06f); add (2.7f, .2f, .05f); hit (.75f, .035f); }                      // Ta-Ka
            if (s == 4 || s == 5) { add (1, 1.0f, .65f, true); add (1.6f, .3f, .2f, true); hit (.3f, .03f); }     // Thom
            if (s == 5) { add (2, .4f, .4f); add (3, .35f, .5f); }                                                // Tham
        }
    }

    void start (Inst i, int midi, float velocity, float hz, float glideFrom, float sa, float sampleRate, juce::ADSR::Parameters p)
    {
        inst = i; note = midi; vel = velocity; sr = sampleRate;
        target = hz; freq = glideFrom > 0 ? glideFrom : hz;
        active = held = true; pedalled = false;
        last = ph = ph2 = lfo = lp = noise = noiseLp = age = 0; level = 1; numParts = 0;
        f1 = {}; f2 = {};
        env.setSampleRate (sr); env.setParameters (p); env.reset(); env.noteOn();

        if (isDrum (inst)) { stroke (midi, sa); f1.set (inst == Tabla ? 3200.f : 2200.f, .8f, sr); }
        else if (isString (inst))
        {
            line.fill (0); w = 0;
            const int len = juce::jlimit (8, N - 4, (int) (sr / freq));
            const int pick = juce::jmax (1, len / (inst == Veena ? 4 : 9));
            const float soft = inst == Veena ? .7f : (inst == Tanpura ? .45f : .2f);
            std::array<float, N> burst; float s = 0;
            for (int n = 0; n < len; ++n) { s += (1 - soft) * (rnd.nextFloat() * 2 - 1 - s); burst[(size_t) n] = s; }
            for (int n = 0; n < len; ++n) // pick-position comb, written "one period ago"
                line[(size_t) ((N - len + n) & (N - 1))] = vel * .7f * (burst[(size_t) n] - burst[(size_t) ((n + pick) % len)]);
            loop = t60Gain (inst == Tanpura ? 7.f : (inst == Veena ? 3.5f : 4.5f), freq);
            f1.set (inst == Veena ? 220.f : 1800.f, 2.5f, sr); f2.set (inst == Veena ? 480.f : 3400.f, 3.f, sr);
        }
        else if (inst == Bansuri)    f1.set (freq * 2, 8, sr);
        else if (inst == Nadaswaram) { f1.set (1150, 4, sr); f2.set (2700, 5, sr); }
    }

    void release() { held = false; if (! isDrum (inst)) env.noteOff(); }

    static float blep (float t, float dt)
    {
        if (t < dt)     { t /= dt; return t + t - t * t - 1; }
        if (t > 1 - dt) { t = (t - 1) / dt; return t * t + t + t + 1; }
        return 0;
    }
    float saw (float& p, float hz) { float dt = juce::jmin (.45f, hz / sr); p += dt; p -= std::floor (p); return 2 * p - 1 - blep (p, dt); }

    float next (float bend, float glide, float wheel)
    {
        freq += (target - freq) * glide;
        const float e = env.getNextSample();
        age += 1 / sr;
        float f = freq * bend, out = 0;

        if (inst == Bansuri || inst == Nadaswaram)
        {
            lfo += 5.5f / sr; lfo -= std::floor (lfo);
            const float depth = juce::jlimit (0.f, 1.f, (age - .35f) * 2) * .006f + wheel * .02f;
            f *= 1 + depth * std::sin (kTau * lfo);
        }

        if (isDrum (inst))
        {
            float peak = 0;
            for (int i = 0; i < numParts; ++i)
            {
                auto& p = parts[(size_t) i];
                const float hz = p.bass ? bayanF * bend * (1 - .3f * std::exp (-age / .07f)) : f;
                p.phase += hz * p.ratio / sr; p.phase -= std::floor (p.phase);
                out += p.amp * std::sin (kTau * p.phase);
                p.amp *= p.mul; peak = juce::jmax (peak, p.amp);
            }
            out += noise * f1.bp (rnd.nextFloat() * 2 - 1) * 2;
            noise *= noiseMul;
            out *= vel * .8f;
            if (juce::jmax (peak, noise) < .001f) active = false;
        }
        else if (isString (inst))
        {
            const float damp = inst == Veena ? .5f : .2f;
            float d = sr / juce::jmax (20.f, f) - damp;
            if (inst != Veena) d -= juce::jmax (0.f, last) * (inst == Sitar ? 3.5f : 1.5f); // jawari: bridge contact shortens the string
            d = juce::jlimit (2.f, (float) N - 3, d);
            const float rp = (float) w - d + N;
            const int i0 = (int) rp; const float fr = rp - (float) i0;
            const float y = line[(size_t) (i0 & (N - 1))] * (1 - fr) + line[(size_t) ((i0 + 1) & (N - 1))] * fr;
            line[(size_t) w] = (y * (1 - damp) + last * damp) * loop;
            last = y; w = (w + 1) & (N - 1);
            const float body = f1.bp (y) + f2.bp (y);
            out = inst == Veena ? y * .6f + body * .9f : y * .8f + body * .35f;
            level = juce::jmax (std::abs (y), level * .9995f);
            if (level < .0003f) active = false;
        }
        else if (inst == Bansuri)
        {
            ph += f / sr; ph -= std::floor (ph);
            const float a = kTau * ph;
            const float breath = f1.bp (rnd.nextFloat() * 2 - 1);
            out = (std::sin (a) + .18f * std::sin (2 * a) + .07f * std::sin (3 * a) + breath * (.5f + 1.5f * std::exp (-age / .06f))) * .45f * vel;
        }
        else if (inst == Harmonium)
        {
            const float raw = saw (ph, f * .997f) + saw (ph2, f * 1.004f) + (std::fmod (ph * 2, 1.f) < .3f ? .35f : -.15f);
            lp += juce::jmin (1.f, kTau * (1800 + 2500 * wheel) / sr) * (raw - lp);
            out = lp * (.22f + .16f * wheel) * (.5f + .5f * vel);
        }
        else // Nadaswaram / Shehnai: narrow pulse (difference of saws) into formants
        {
            const float a = saw (ph, f);
            float shifted = ph + .18f; shifted -= std::floor (shifted);
            const float pulse = a - (2 * shifted - 1 - blep (shifted, juce::jmin (.45f, f / sr)));
            out = (f1.bp (pulse) * 1.1f + f2.bp (pulse) * .8f + pulse * .08f) * .6f * vel;
        }
        if (! env.isActive()) active = false;
        return out * e;
    }
};
