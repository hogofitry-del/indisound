#include "Engine.h"
using APVTS = juce::AudioProcessorValueTreeState;
static const juce::StringArray kInst { "Sitar", "Veena", "Tabla", "Mridangam", "Bansuri", "Tanpura", "Harmonium", "Nadaswaram / Shehnai" };
static const juce::StringArray kRoot { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };

static APVTS::ParameterLayout layout()
{
    APVTS::ParameterLayout l;
    auto f = [&l] (const char* id, const char* name, float lo, float hi, float def, float skew = 1.f)
    { l.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { id, 1 }, name, juce::NormalisableRange<float> (lo, hi, 0.f, skew), def)); };
    l.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "inst", 1 }, "Instrument", kInst, 0));
    l.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "root", 1 }, "Root", kRoot, 0));
    l.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { "drone", 1 }, "Drone", false));
    f ("a", "Attack", .001f, 2, .005f, .4f); f ("d", "Decay", .01f, 3, .3f, .5f); f ("s", "Sustain", 0, 1, 1);
    f ("r", "Release", .01f, 4, .4f, .5f);   f ("glide", "Slide", 0, 1, .08f, .5f); f ("bend", "Bend Range", 1, 12, 2);
    f ("rev", "Reverb", 0, 1, .2f);          f ("vol", "Volume", 0, 1.5f, .8f);
    return l;
}

class IndiSound : public juce::AudioProcessor
{
public:
    APVTS state { *this, nullptr, "IndiSound", layout() };
    juce::MidiKeyboardState keys;
    std::atomic<float> meter { 0 };

    IndiSound() : AudioProcessor (BusesProperties().withOutput ("Out", juce::AudioChannelSet::stereo(), true)) {}
    float p (const char* id) const { return state.getRawParameterValue (id)->load(); }

    void prepareToPlay (double rate, int) override
    {
        sr = (float) rate; reverb.setSampleRate (rate); reverb.reset();
        reset();
        for (auto& s : symp) s.fill (0);
    }
    void reset() override { for (auto& v : voices) v.active = false; for (auto& v : drones) v.active = false; droneTimer = 0; droneStep = 0; }
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& b) const override { return b.getMainOutputChannelSet() == juce::AudioChannelSet::stereo(); }

    void processBlock (juce::AudioBuffer<float>& buf, juce::MidiBuffer& midi) override
    {
        juce::ScopedNoDenormals noDenormals;
        const int n = buf.getNumSamples();
        buf.clear();
        keys.processNextMidiBuffer (midi, 0, n, true);

        const auto inst = (Inst) (int) p ("inst");
        const int root = (int) p ("root");
        if (inst != lastInst) { reset(); lastInst = inst; }
        if (root != lastRoot) { lastRoot = root; tuneSympathetic (root); }

        auto* out = buf.getWritePointer (0);
        int pos = 0;
        for (const auto m : midi) // sample-accurate MIDI
        {
            const int at = juce::jlimit (pos, n, m.samplePosition);
            render (out, pos, at, inst); pos = at;
            handle (m.getMessage(), inst);
        }
        render (out, pos, n, inst);

        buf.copyFrom (1, 0, buf, 0, 0, n);
        juce::Reverb::Parameters rp;
        rp.roomSize = .7f; rp.damping = .4f; rp.width = 1;
        rp.wetLevel = p ("rev") * .4f; rp.dryLevel = .5f; // juce::Reverb scales dry by 2
        reverb.setParameters (rp);
        reverb.processStereo (out, buf.getWritePointer (1), n);

        const float vol = p ("vol");
        buf.applyGainRamp (0, n, lastVol, vol); lastVol = vol;
        for (int c = 0; c < 2; ++c)
        {
            auto* d = buf.getWritePointer (c);
            for (int i = 0; i < n; ++i) d[i] = std::tanh (d[i]);
        }
        meter = juce::jmax (buf.getMagnitude (0, n), meter.load() * .85f);
        midi.clear();
    }

    void getStateInformation (juce::MemoryBlock& mb) override { if (auto xml = state.copyState().createXml()) copyXmlToBinary (*xml, mb); }
    void setStateInformation (const void* data, int size) override
    {
        if (auto xml = getXmlFromBinary (data, size))
            if (xml->hasTagName (state.state.getType())) state.replaceState (juce::ValueTree::fromXml (*xml));
    }

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return "IndiSound"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 7; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

private:
    std::array<Voice, 8> voices; // playable
    std::array<Voice, 4> drones; // tanpura strings
    std::array<std::array<float, 2048>, 11> symp {};
    std::array<int, 11> sympLen {};
    int sympPos = 0, droneStep = 0, droneTimer = 0, lastRoot = -1;
    Inst lastInst = Sitar;
    juce::Reverb reverb;
    float sr = 44100, bendPos = 0, wheel = 0, lastHz = 0, lastVol = .8f;
    bool pedal = false;
    uint64_t counter = 0;

    static float hz (float midi) { return 440 * std::pow (2.f, (midi - 69) / 12); }
    juce::ADSR::Parameters adsr() const { return { p ("a"), p ("d"), p ("s"), p ("r") }; }

    void tuneSympathetic (int root)
    {
        static constexpr int scale[11] = { 0, 2, 4, 5, 7, 9, 11, 12, 14, 16, 19 };
        for (int i = 0; i < 11; ++i)
            sympLen[(size_t) i] = juce::jlimit (8, 2047, (int) (sr / hz ((float) (60 + root + scale[i]))));
    }

    void handle (const juce::MidiMessage& m, Inst inst)
    {
        if (m.isPitchWheel()) bendPos = (float) (m.getPitchWheelValue() - 8192) / 8192;
        else if (m.isController() && m.getControllerNumber() == 1) wheel = (float) m.getControllerValue() / 127;
        else if (m.isController() && m.getControllerNumber() == 64)
        {
            pedal = m.getControllerValue() >= 64;
            if (! pedal) for (auto& v : voices) if (v.pedalled) { v.pedalled = false; v.release(); }
        }
        else if (m.isAllNotesOff() || m.isAllSoundOff()) { for (auto& v : voices) v.active = false; }
        else if (m.isNoteOn()) noteOn (inst, m.getNoteNumber(), m.getFloatVelocity());
        else if (m.isNoteOff())
            for (auto& v : voices)
                if (v.active && v.held && v.note == m.getNoteNumber()) { if (pedal) v.pedalled = true; else v.release(); }
    }

    void noteOn (Inst inst, int note, float vel)
    {
        const float f = hz ((float) note), glide = p ("glide");
        const bool mono = glide > .01f && (inst == Sitar || inst == Veena || inst == Bansuri || inst == Nadaswaram);
        if (mono)
            for (auto& v : voices)
                if (v.active && v.held) // legato meend: retarget, no new pluck
                { v.note = note; v.target = f; lastHz = f; return; }

        Voice* pick = nullptr;
        for (auto& v : voices) if (! v.active) { pick = &v; break; }
        if (pick == nullptr)
            for (auto& v : voices)
                if (pick == nullptr || (! v.held && pick->held) || (v.held == pick->held && v.order < pick->order)) pick = &v;

        pick->start (inst, note, vel, f, mono ? lastHz : 0, hz ((float) (48 + lastRoot)), sr, adsr());
        pick->order = ++counter; lastHz = f;
    }

    void render (float* out, int from, int to, Inst inst)
    {
        const float bend = std::pow (2.f, bendPos * std::round (p ("bend")) / 12);
        const float g = p ("glide");
        const float glide = g <= .001f ? 1.f : 1 - std::exp (-1 / (g * .25f * sr));
        const bool drone = inst == Tanpura || p ("drone") > .5f;

        for (int s = from; s < to; ++s)
        {
            if (drone && --droneTimer <= 0) // Pa, Sa, Sa, low Sa
            {
                static constexpr int seq[4] = { -5, 0, 0, -12 };
                const float f = hz ((float) (48 + lastRoot + seq[droneStep])) * (droneStep == 2 ? 1.002f : 1.f);
                drones[(size_t) droneStep].start (Tanpura, 0, .6f, f, 0, f, sr, { .02f, .1f, 1, 1.5f });
                droneTimer = (int) (sr * (droneStep == 3 ? 1.6f : .9f));
                droneStep = (droneStep + 1) % 4;
            }
            float mix = 0, strings = 0;
            for (auto& v : voices)
                if (v.active) { const float x = v.next (bend, glide, wheel); mix += x; if (v.inst == Sitar) strings += x; }
            for (auto& v : drones)
                if (v.active) { if (! drone && v.held) v.release(); mix += v.next (1, 1, 0) * .6f; }

            if (inst == Sitar) // sympathetic (tarab) strings
            {
                float ring = 0;
                for (size_t i = 0; i < symp.size(); ++i)
                {
                    const float y = symp[i][(size_t) ((sympPos - sympLen[i]) & 2047)];
                    symp[i][(size_t) sympPos] = y * .996f + strings * .012f;
                    ring += y;
                }
                sympPos = (sympPos + 1) & 2047;
                mix += ring * .12f;
            }
            out[s] = mix * .45f;
        }
    }
};

struct Look : juce::LookAndFeel_V4
{
    Look()
    {
        setColour (juce::Slider::rotarySliderFillColourId, juce::Colour (0xffffb000));
        setColour (juce::Slider::rotarySliderOutlineColourId, juce::Colour (0xff333340));
        setColour (juce::Slider::thumbColourId, juce::Colours::white);
        setColour (juce::ComboBox::backgroundColourId, juce::Colour (0xff1d1d26));
        setColour (juce::ComboBox::outlineColourId, juce::Colour (0xffffb000));
    }
};

class Editor : public juce::AudioProcessorEditor, private juce::Timer
{
    static constexpr int K = 8;
    IndiSound& proc;
    Look look;
    juce::ComboBox inst, root;
    juce::ToggleButton drone { "Tanpura drone" };
    std::array<juce::Slider, K> knobs;
    std::array<juce::Label, K> names;
    juce::MidiKeyboardComponent keyboard;
    std::unique_ptr<APVTS::ComboBoxAttachment> ia, ra;
    std::unique_ptr<APVTS::ButtonAttachment> da;
    std::array<std::unique_ptr<APVTS::SliderAttachment>, K> ka;
    float shown = 0;

public:
    explicit Editor (IndiSound& pr) : AudioProcessorEditor (pr), proc (pr),
        keyboard (pr.keys, juce::MidiKeyboardComponent::horizontalKeyboard)
    {
        setLookAndFeel (&look);
        inst.addItemList (kInst, 1); root.addItemList (kRoot, 1);
        for (auto* c : std::initializer_list<juce::Component*> { &inst, &root, &drone, &keyboard }) addAndMakeVisible (c);
        ia = std::make_unique<APVTS::ComboBoxAttachment> (proc.state, "inst", inst);
        ra = std::make_unique<APVTS::ComboBoxAttachment> (proc.state, "root", root);
        da = std::make_unique<APVTS::ButtonAttachment> (proc.state, "drone", drone);
        const char* ids[K] = { "a", "d", "s", "r", "glide", "bend", "rev", "vol" };
        const char* text[K] = { "Attack", "Decay", "Sustain", "Release", "Slide", "Bend", "Reverb", "Volume" };
        for (int i = 0; i < K; ++i)
        {
            auto& k = knobs[(size_t) i];
            k.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
            k.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 62, 16);
            names[(size_t) i].setText (text[i], juce::dontSendNotification);
            names[(size_t) i].setJustificationType (juce::Justification::centred);
            addAndMakeVisible (k); addAndMakeVisible (names[(size_t) i]);
            ka[(size_t) i] = std::make_unique<APVTS::SliderAttachment> (proc.state, ids[i], k);
            k.setNumDecimalPlacesToDisplay (i == 5 ? 0 : 2);
        }
        setSize (640, 330);
        startTimerHz (24);
    }
    ~Editor() override { setLookAndFeel (nullptr); }

    void timerCallback() override { shown = proc.meter.load(); repaint (480, 10, 150, 40); }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colour (0xff111118));
        g.setColour (juce::Colour (0xffffb000));
        g.setFont (juce::Font (juce::FontOptions (26.f, juce::Font::bold)));
        g.drawText ("IndiSound", 16, 8, 200, 36, juce::Justification::centredLeft);
        g.setColour (juce::Colour (0xff333340));
        g.fillRoundedRectangle (484, 22, 140, 10, 4);
        g.setColour (shown > .9f ? juce::Colours::red : juce::Colours::limegreen);
        g.fillRoundedRectangle (484, 22, 140 * juce::jlimit (0.f, 1.f, shown), 10, 4);
    }
    void resized() override
    {
        inst.setBounds (16, 56, 250, 30); root.setBounds (280, 56, 80, 30); drone.setBounds (380, 56, 160, 30);
        for (int i = 0; i < K; ++i)
        {
            names[(size_t) i].setBounds (8 + i * 78, 100, 78, 20);
            knobs[(size_t) i].setBounds (8 + i * 78, 120, 78, 90);
        }
        keyboard.setBounds (8, 230, getWidth() - 16, 90);
    }
};

juce::AudioProcessorEditor* IndiSound::createEditor() { return new Editor (*this); }
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new IndiSound(); }
