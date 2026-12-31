#include <juce_audio_utils/juce_audio_utils.h>
#include <BinaryData.h>
using namespace juce;

static const StringArray keys {"C","C#","D","D#","E","F","F#","G","G#","A","A#","B"};
static const StringArray scales {"MAJOR","MINOR","CHROMATIC"};

static AudioProcessorValueTreeState::ParameterLayout layout()
{
    return { std::make_unique<AudioParameterChoice>(ParameterID{"key",1},"Key",keys,0),
             std::make_unique<AudioParameterChoice>(ParameterID{"scale",1},"Scale",scales,0),
             std::make_unique<AudioParameterFloat>(ParameterID{"speed",1},"Retune Speed",0.0f,100.0f,75.0f),
             std::make_unique<AudioParameterFloat>(ParameterID{"amount",1},"Amount",0.0f,100.0f,100.0f),
             std::make_unique<AudioParameterBool>(ParameterID{"correct",1},"Correct",true),
             std::make_unique<AudioParameterBool>(ParameterID{"monitor",1},"Monitor",true) };
}

class Tuner : public AudioProcessor
{
public:
    AudioProcessorValueTreeState state {*this, nullptr, "state", layout()};
    std::atomic<int> note {-1};   // nota objetivo detectada (MIDI), -1 = sin voz

    Tuner() : AudioProcessor(BusesProperties().withInput("In", AudioChannelSet::stereo())
                                              .withOutput("Out", AudioChannelSet::stereo())) {}

    void prepareToPlay(double rate, int) override
    {
        sr = rate;
        frame.assign((size_t) (rate * 0.045), 0.0f);
        diff.assign(frame.size() / 2, 0.0f);
        for (auto& d : delay) d.assign((size_t) (rate * 0.1), 0.0f);
        fill = write = 0; phase = 0; shift = target = 0;
    }
    void releaseResources() override {}
    bool isBusesLayoutSupported(const BusesLayout& l) const override
    {
        auto out = l.getMainOutputChannelSet();
        return out == l.getMainInputChannelSet() && (out == AudioChannelSet::mono() || out == AudioChannelSet::stereo());
    }

    void processBlock(AudioBuffer<float>& buf, MidiBuffer&) override
    {
        ScopedNoDenormals noDenormals;
        const int ch = jmin(2, buf.getNumChannels()), size = (int) delay[0].size();
        const float window = (float) (sr * 0.03);
        const float speed = value("speed") / 100.0f;
        const float glide = 1.0f - std::exp(-1.0f / (float) (sr * (0.002 + 0.2 * (1.0 - speed))));

        for (int i = 0; i < buf.getNumSamples(); ++i)
        {
            frame[(size_t) fill++] = buf.getSample(0, i);
            if (fill == (int) frame.size()) { analyse(); fill = 0; }

            shift += glide * (target - shift);
            const float ratio = std::pow(2.0f, shift / 12.0f);
            phase += (1.0f - ratio) / window;
            phase -= std::floor(phase);

            for (int c = 0; c < ch; ++c)
            {
                delay[c][(size_t) write] = buf.getSample(c, i);
                float out = 0;
                for (int t = 0; t < 2; ++t)   // dos lecturas cruzadas
                {
                    float p = std::fmod(phase + 0.5f * (float) t, 1.0f);
                    float pos = (float) write - p * window + (float) size;
                    int a = (int) pos; float f = pos - (float) a;
                    float s = delay[c][(size_t) (a % size)] * (1 - f) + delay[c][(size_t) ((a + 1) % size)] * f;
                    float g = std::sin(MathConstants<float>::pi * p);
                    out += s * g * g;
                }
                buf.setSample(c, i, value("monitor") > 0.5f ? out : 0.0f);
            }
            write = (write + 1) % size;
        }
    }

    AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const String getName() const override { return "Vocal Tuner Pro"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0.1; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const String getProgramName(int) override { return {}; }
    void changeProgramName(int, const String&) override {}
    void getStateInformation(MemoryBlock& m) override { if (auto x = state.copyState().createXml()) copyXmlToBinary(*x, m); }
    void setStateInformation(const void* d, int n) override { if (auto x = getXmlFromBinary(d, n)) state.replaceState(ValueTree::fromXml(*x)); }

    float value(const char* id) const { return state.getRawParameterValue(id)->load(); }

private:
    // Deteccion de tono (metodo YIN)
    void analyse()
    {
        const int half = (int) diff.size();
        const int lo = (int) (sr / 1000.0), hi = jmin(half - 1, (int) (sr / 80.0));
        float energy = 0, sum = 0; int best = -1;
        for (float s : frame) energy += s * s;
        if (energy / (float) frame.size() > 1.0e-4f)
        {
            for (int tau = 1; tau <= hi; ++tau)
            {
                float d = 0;
                for (int i = 0; i < half; ++i) { float x = frame[(size_t) i] - frame[(size_t) (i + tau)]; d += x * x; }
                sum += d;
                diff[(size_t) tau] = sum > 0 ? d * (float) tau / sum : 1.0f;
            }
            for (int tau = lo; tau < hi; ++tau)
                if (diff[(size_t) tau] < 0.15f)
                {
                    while (tau + 1 < hi && diff[(size_t) tau + 1] < diff[(size_t) tau]) ++tau;
                    best = tau; break;
                }
        }
        if (best < 1) { note = -1; target = 0; return; }

        float a = diff[(size_t) best - 1], b = diff[(size_t) best], c = diff[(size_t) best + 1], den = a - 2 * b + c;
        float period = (float) best + (den != 0 ? 0.5f * (a - c) / den : 0.0f);
        float midi = 69.0f + 12.0f * std::log2((float) sr / period / 440.0f);

        const int scale = (int) value("scale"), key = (int) value("key");
        const int mask = scale == 0 ? 0xAB5 : scale == 1 ? 0x5AD : 0xFFF;
        int nearest = roundToInt(midi); float dist = 100;
        for (int n = (int) midi - 2; n <= (int) midi + 3; ++n)
            if ((mask >> ((n - key + 120) % 12)) & 1)
                if (std::abs((float) n - midi) < dist) { dist = std::abs((float) n - midi); nearest = n; }
        note = nearest;
        target = value("correct") > 0.5f ? ((float) nearest - midi) * value("amount") / 100.0f : 0.0f;
    }

    double sr = 44100;
    std::vector<float> frame, diff, delay[2];
    int fill = 0, write = 0;
    float phase = 0, shift = 0, target = 0;
};

// La interfaz ES la imagen original. Solo se dibuja encima cuando algo cambia.
class Editor : public AudioProcessorEditor, private Timer
{
public:
    explicit Editor(Tuner& t) : AudioProcessorEditor(t), tuner(t),
        image(ImageCache::getFromMemory(BinaryData::ui_png, BinaryData::ui_pngSize))
    {
        setResizable(true, true);
        setResizeLimits(887, 665, 1773, 1330);
        getConstrainer()->setFixedAspectRatio(1773.0 / 1330.0);
        setSize(1152, 864);
        startTimerHz(20);
    }

    void paint(Graphics& g) override
    {
        g.addTransform(AffineTransform::scale((float) getWidth() / 1773.0f, (float) getHeight() / 1330.0f));
        g.drawImage(image, Rectangle<float>(0, 0, 1773, 1330));

        const int key = (int) tuner.value("key"), scale = (int) tuner.value("scale");
        if (key != 0 || scale != 0)
        {
            box(g, {132, 300, 270, 40}, keys[key] + " " + scales[scale], 24, Colour(0xff151c2e), Colours::white, Justification::centredLeft);
            box(g, {132, 418, 270, 40}, scales[scale], 24, Colour(0xff151c2e), Colours::white, Justification::centredLeft);
        }
        percent(g, "speed", 75, {150, 585, 90, 38});
        percent(g, "amount", 100, {334, 585, 90, 38});

        if (tuner.value("correct") < 0.5f) box(g, {1240, 1178, 130, 28}, "CORRECT OFF", 18, Colour(0xff151c2e), Colours::orange);
        if (tuner.value("monitor") < 0.5f) box(g, {1100, 1178, 120, 28}, "MUTED", 18, Colour(0xff151c2e), Colours::orange);

        const int n = tuner.note;
        if (n >= 0)
        {
            const String name = keys[n % 12] + String(n / 12 - 1);
            const Colour dark(0xff0c111f), green(0xff8df57a);
            box(g, {1060, 742, 166, 80}, name, 88, dark, green);
            box(g, {1488, 397, 130, 28}, name, 25, Colour(0xff161d30), green, Justification::centredLeft);
        }
    }

    void mouseDown(const MouseEvent& e) override
    {
        const auto p = toImage(e.position);
        knob = nullptr;
        if (Rectangle<int>(121, 294, 331, 53).contains(p)) menu("key", keys);
        else if (Rectangle<int>(121, 411, 331, 54).contains(p)) menu("scale", scales);
        else if (Rectangle<int>(120, 527, 150, 150).contains(p)) knob = "speed";
        else if (Rectangle<int>(304, 527, 150, 150).contains(p)) knob = "amount";
        else if (Rectangle<int>(1112, 1081, 90, 120).contains(p)) toggle("monitor");
        else if (Rectangle<int>(1248, 1081, 114, 120).contains(p)) toggle("correct");
        if (knob != nullptr) { start = tuner.value(knob); tuner.state.getParameter(knob)->beginChangeGesture(); }
    }
    void mouseDrag(const MouseEvent& e) override
    {
        if (knob != nullptr) set(knob, jlimit(0.0f, 100.0f, start - (float) e.getDistanceFromDragStartY() * 0.5f));
    }
    void mouseUp(const MouseEvent&) override
    {
        if (knob != nullptr) tuner.state.getParameter(knob)->endChangeGesture();
        knob = nullptr;
    }

private:
    Point<int> toImage(Point<float> p) const { return { roundToInt(p.x * 1773.0f / (float) getWidth()), roundToInt(p.y * 1330.0f / (float) getHeight()) }; }

    void set(const char* id, float v)
    {
        auto* p = tuner.state.getParameter(id);
        p->setValueNotifyingHost(p->convertTo0to1(v));
    }
    void toggle(const char* id) { set(id, tuner.value(id) > 0.5f ? 0.0f : 1.0f); }
    void menu(const char* id, const StringArray& items)
    {
        PopupMenu m;
        for (int i = 0; i < items.size(); ++i) m.addItem(i + 1, items[i], true, i == (int) tuner.value(id));
        Component::SafePointer<Editor> safe(this);
        m.showMenuAsync(PopupMenu::Options().withTargetComponent(this).withMousePosition(),
                        [safe, id](int r) { if (safe != nullptr && r > 0) safe->set(id, (float) (r - 1)); });
    }
    static void box(Graphics& g, Rectangle<int> r, const String& text, float size, Colour back, Colour fore,
                    Justification j = Justification::centred)
    {
        g.setColour(back); g.fillRect(r);
        g.setColour(fore); g.setFont(Font(FontOptions(size, Font::bold)));
        g.drawText(text, r, j);
    }
    void percent(Graphics& g, const char* id, int original, Rectangle<int> r)
    {
        const int v = roundToInt(tuner.value(id));
        if (v != original) box(g, r, String(v) + "%", 28, Colour(0xff151d31), Colours::white);
    }
    void timerCallback() override { repaint(); }

    Tuner& tuner;
    Image image;
    const char* knob = nullptr;
    float start = 0;
};

AudioProcessorEditor* Tuner::createEditor() { return new Editor(*this); }
AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new Tuner(); }
