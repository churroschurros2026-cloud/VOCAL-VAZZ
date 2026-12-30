#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_dsp/juce_dsp.h>
using namespace juce;

struct Def { const char* id; const char* name; int tab; float lo, hi, def; const char* choices; };
static const Def defs[] = {
 {"key","Key",0,0,11,0,"C,C#,D,D#,E,F,F#,G,G#,A,A#,B"},
 {"scale","Scale",0,0,4,0,"Major,Minor,Chromatic,Harmonic Minor,Melodic Minor"},
 {"retune","Retune Speed",0,0,100,60,nullptr}, {"tuneamt","Correction",0,0,100,100,nullptr},
 {"ref","Reference Hz",0,415,466,440,nullptr},
 {"hpf","High Pass",1,20,500,80,nullptr}, {"lpf","Low Pass",1,2000,20000,20000,nullptr},
 {"gate","Noise Gate",1,0,1,0,"Off,On"}, {"gthr","Gate Thresh",1,-80,0,-50,nullptr},
 {"gatt","Gate Attack",1,0.1f,100,2,nullptr}, {"grel","Gate Release",1,10,1000,150,nullptr},
 {"hum","Hum Removal",1,0,2,0,"Off,50 Hz,60 Hz"},
 {"body","Body",2,0,100,0,nullptr}, {"warm","Warmth",2,0,100,0,nullptr},
 {"pres","Presence",2,0,100,0,nullptr}, {"air","Air",2,0,100,0,nullptr},
 {"thr","Threshold",3,-60,0,-18,nullptr}, {"ratio","Ratio",3,1,20,3,nullptr},
 {"att","Attack",3,0.1f,200,10,nullptr}, {"rel","Release",3,5,2000,120,nullptr},
 {"makeup","Makeup dB",3,0,24,0,nullptr},
 {"rmix","Reverb Mix",4,0,100,15,nullptr}, {"size","Size / Decay",4,0,100,50,nullptr},
 {"damp","Damping",4,0,100,50,nullptr}, {"dtime","Delay ms",4,20,1500,300,nullptr},
 {"dfb","Feedback",4,0,90,25,nullptr}, {"dmix","Delay Mix",4,0,100,0,nullptr},
 {"duck","Ducking",4,0,100,30,nullptr},
 {"drive","Saturation",5,0,100,0,nullptr}, {"smix","Sat Mix",5,0,100,100,nullptr},
 {"in","Input dB",-1,-24,24,0,nullptr}, {"out","Output dB",-1,-24,24,0,nullptr},
 {"mix","Dry/Wet",-1,0,100,100,nullptr}, {"width","Width",-1,0,200,100,nullptr},
 {"bypass","Bypass",-1,0,1,0,"Off,On"}
};

static AudioProcessorValueTreeState::ParameterLayout layout() {
  AudioProcessorValueTreeState::ParameterLayout l;
  for (auto& d : defs) {
    if (d.choices) l.add(std::make_unique<AudioParameterChoice>(ParameterID{d.id,1}, d.name,
                      StringArray::fromTokens(d.choices, ",", ""), (int)d.def));
    else l.add(std::make_unique<AudioParameterFloat>(ParameterID{d.id,1}, d.name,
                      NormalisableRange<float>(d.lo, d.hi, 0.1f), d.def));
  }
  return l;
}

// Afinador: detector YIN (mono, decimado) + desplazador de dos cabezales
struct Tuner {
  static constexpr int N = 512, MAXT = 200, LEN = N + MAXT, BUF = 32768;
  float hist[LEN] {}, frame[LEN] {}, diff[MAXT] {}, ring[2][BUF] {};
  double sr = 44100; int dec = 4, dc = 0, hp = 0, since = 0, w = 0, win = 1323;
  float lp = 0, target = 1, ratio = 1, phase = 0.5f;
  std::atomic<float> note { -1 }, cents { 0 };

  void prepare(double s) {
    sr = s; dec = jmax(1, roundToInt(s / 12000)); win = (int)(s * 0.03);
    zeromem(hist, sizeof hist); zeromem(ring, sizeof ring);
    dc = hp = since = w = 0; lp = 0; target = ratio = 1; phase = 0.5f;
  }
  void analyse(int key, int scale, float ref, float amt) {
    for (int i = 0; i < LEN; ++i) frame[i] = hist[(hp + i) % LEN];
    float sum = 0; int best = -1;
    diff[0] = 1;
    for (int t = 1; t < MAXT; ++t) {
      float d = 0;
      for (int i = 0; i < N; ++i) { float x = frame[i] - frame[i + t]; d += x * x; }
      sum += d; diff[t] = sum > 0 ? d * t / sum : 1;
    }
    for (int t = 10; t < MAXT - 1; ++t)
      if (diff[t] < 0.15f && diff[t] <= diff[t + 1]) { best = t; break; }
    if (best < 0) { target = 1; note = -1; return; }
    float a = diff[best - 1], b = diff[best], c = diff[best + 1], den = a - 2 * b + c;
    float tau = best + (std::abs(den) > 1e-9f ? 0.5f * (a - c) / den : 0.0f);
    float midi = 69 + 12 * std::log2((float)(sr / dec) / tau / ref);
    static const int masks[] = { 0xAB5, 0x5AD, 0xFFF, 0x9AD, 0xAAD };
    int nearest = 0; float dist = 99;
    for (int n = (int)midi - 3; n <= (int)midi + 3; ++n)
      if ((masks[scale] >> ((n - key + 120) % 12)) & 1)
        if (std::abs(midi - n) < dist) { dist = std::abs(midi - n); nearest = n; }
    note = (float)nearest; cents = (midi - nearest) * 100;
    target = std::pow(2.0f, (nearest - midi) * amt / 12.0f);
  }
  float read(int ch, float delay) const {
    float pos = w - delay - 1; if (pos < 0) pos += BUF;
    int i = (int)pos; float f = pos - i;
    return ring[ch][i % BUF] * (1 - f) + ring[ch][(i + 1) % BUF] * f;
  }
  void process(AudioBuffer<float>& b, int key, int scale, float speed, float ref, float amt) {
    const float smooth = 1 - std::exp(-1.0f / (float)(sr * (0.002 + (100 - speed) * 0.002)));
    for (int s = 0; s < b.getNumSamples(); ++s) {
      float mono = 0.5f * (b.getSample(0, s) + b.getSample(1, s));
      lp += 0.35f * (mono - lp);
      if (++dc >= dec) { dc = 0; hist[hp] = lp; hp = (hp + 1) % LEN;
        if (++since >= 256) { since = 0; analyse(key, scale, ref, amt); } }
      ratio += smooth * (target - ratio);
      if (std::abs(ratio - 1) < 0.001f) phase += (0.5f - phase) * 0.001f;
      else { phase += (1 - ratio) / win; phase -= std::floor(phase); }
      float p2 = phase + 0.5f; p2 -= std::floor(p2);
      float g = std::sin(MathConstants<float>::pi * phase); g *= g;
      for (int ch = 0; ch < 2; ++ch) {
        ring[ch][w] = b.getSample(ch, s);
        b.setSample(ch, s, g * read(ch, phase * win) + (1 - g) * read(ch, p2 * win));
      }
      w = (w + 1) % BUF;
    }
  }
};

struct VocalVazz : AudioProcessor {
  AudioProcessorValueTreeState state;
  Tuner tuner;
  using Filter = dsp::ProcessorDuplicator<dsp::IIR::Filter<float>, dsp::IIR::Coefficients<float>>;
  Filter f[7];
  dsp::NoiseGate<float> gate; dsp::Compressor<float> comp; Reverb reverb;
  dsp::DelayLine<float> delay { 384001 };
  dsp::DryWetMixer<float> mixer { 8192 };
  AudioBuffer<float> wet;
  float env = 0, lim = 1, dsmooth = 0;
  static constexpr int SCOPE = 1024;
  std::atomic<float> scope[SCOPE] {}, inPeak { 0 }, outPeak { 0 };
  int scopePos = 0, maxBlock = 512;

  VocalVazz() : AudioProcessor(BusesProperties().withInput("In", AudioChannelSet::stereo())
                  .withOutput("Out", AudioChannelSet::stereo())), state(*this, nullptr, "VV", layout()) {}
  float v(const char* id) const { return state.getRawParameterValue(id)->load(); }

  void updateFilters() {
    using C = dsp::IIR::ArrayCoefficients<float>;
    const double sr = getSampleRate();
    auto db = [](float x) { return Decibels::decibelsToGain(x); };
    const int hum = (int)v("hum");
    *f[0].state = C::makeHighPass(sr, v("hpf"));
    *f[1].state = C::makeLowPass(sr, jmin(v("lpf"), (float)sr * 0.45f));
    *f[2].state = C::makePeakFilter(sr, hum == 2 ? 60.0f : 50.0f, 8.0f, db(hum ? -30.0f : 0.0f));
    *f[3].state = C::makePeakFilter(sr, 180.0f, 0.8f, db(v("body") * 0.06f));
    *f[4].state = C::makeLowShelf(sr, 320.0f, 0.7f, db(v("warm") * 0.06f));
    *f[5].state = C::makePeakFilter(sr, 4000.0f, 0.9f, db(v("pres") * 0.07f));
    *f[6].state = C::makeHighShelf(sr, 11000.0f, 0.7f, db(v("air") * 0.09f));
  }
  void prepareToPlay(double sr, int block) override {
    maxBlock = block;
    dsp::ProcessSpec spec { sr, (uint32)block, 2 };
    updateFilters();
    for (auto& x : f) x.prepare(spec);
    gate.prepare(spec); comp.prepare(spec); delay.prepare(spec); mixer.prepare(spec);
    reverb.setSampleRate(sr); reverb.reset();
    wet.setSize(2, block); tuner.prepare(sr);
    mixer.setWetLatency((float)(tuner.win / 2)); setLatencySamples(tuner.win / 2);
    env = 0; lim = 1; dsmooth = v("dtime") * 0.001f * (float)sr;
  }
  void releaseResources() override {}
  bool isBusesLayoutSupported(const BusesLayout& l) const override {
    return l.getMainInputChannelSet() == AudioChannelSet::stereo()
        && l.getMainOutputChannelSet() == AudioChannelSet::stereo();
  }
  void processBlock(AudioBuffer<float>& buffer, MidiBuffer&) override {
    ScopedNoDenormals nd;
    for (int start = 0; start < buffer.getNumSamples(); start += maxBlock) {
      AudioBuffer<float> part(buffer.getArrayOfWritePointers(), 2, start,
                              jmin(maxBlock, buffer.getNumSamples() - start));
      render(part);
    }
  }
  void render(AudioBuffer<float>& b) {
    const int n = b.getNumSamples(); const float sr = (float)getSampleRate();
    dsp::AudioBlock<float> block(b); dsp::ProcessContextReplacing<float> ctx(block);
    mixer.setWetMixProportion(v("bypass") > 0.5f ? 0.0f : v("mix") * 0.01f);
    mixer.pushDrySamples(block);
    b.applyGain(Decibels::decibelsToGain(v("in")));
    inPeak = b.getMagnitude(0, n);
    updateFilters();
    for (int i = 0; i < 3; ++i) f[i].process(ctx);
    gate.setThreshold(v("gthr")); gate.setRatio(4); gate.setAttack(v("gatt")); gate.setRelease(v("grel"));
    if (v("gate") > 0.5f) gate.process(ctx);
    tuner.process(b, (int)v("key"), (int)v("scale"), v("retune"), v("ref"), v("tuneamt") * 0.01f);
    for (int i = 3; i < 7; ++i) f[i].process(ctx);
    comp.setThreshold(v("thr")); comp.setRatio(v("ratio")); comp.setAttack(v("att")); comp.setRelease(v("rel"));
    comp.process(ctx);
    b.applyGain(Decibels::decibelsToGain(v("makeup")));

    const float drive = 1 + v("drive") * 0.08f, smix = v("drive") > 0 ? v("smix") * 0.01f : 0.0f;
    for (int ch = 0; ch < 2; ++ch) { auto* d = b.getWritePointer(ch);
      for (int i = 0; i < n; ++i) d[i] += smix * (std::tanh(d[i] * drive) / std::tanh(drive) * 0.8f - d[i]); }

    for (int ch = 0; ch < 2; ++ch) wet.copyFrom(ch, 0, b, ch, 0, n);
    Reverb::Parameters rp; rp.roomSize = v("size") * 0.01f; rp.damping = v("damp") * 0.01f;
    rp.wetLevel = v("rmix") * 0.006f; rp.dryLevel = 0; rp.width = 1;
    reverb.setParameters(rp);
    reverb.processStereo(wet.getWritePointer(0), wet.getWritePointer(1), n);

    const float time = v("dtime") * 0.001f * sr, fb = v("dfb") * 0.01f, dm = v("dmix") * 0.01f;
    const float duck = v("duck") * 0.01f, rel = std::exp(-1.0f / (0.25f * sr));
    const float width = v("width") * 0.01f, out = Decibels::decibelsToGain(v("out"));
    const float limRel = 1 - std::exp(-1.0f / (0.08f * sr));
    for (int i = 0; i < n; ++i) {
      env = jmax(std::abs(b.getSample(0, i)), std::abs(b.getSample(1, i)), env * rel);
      const float dg = 1 - duck * jmin(1.0f, env * 4);
      dsmooth += 0.0005f * (time - dsmooth);
      float y[2];
      for (int ch = 0; ch < 2; ++ch) {
        const float x = b.getSample(ch, i), e = delay.popSample(ch, dsmooth);
        delay.pushSample(ch, x + e * fb);
        y[ch] = x + (wet.getSample(ch, i) + e * dm) * dg;
      }
      const float mid = 0.5f * (y[0] + y[1]), side = 0.5f * (y[0] - y[1]) * width;
      y[0] = (mid + side) * out; y[1] = (mid - side) * out;
      const float peak = jmax(std::abs(y[0]), std::abs(y[1]));
      lim = jmin(lim + (1 - lim) * limRel, peak > 0.891f ? 0.891f / peak : 1.0f);
      b.setSample(0, i, y[0] * lim); b.setSample(1, i, y[1] * lim);
    }
    mixer.mixWetSamples(block);
    outPeak = b.getMagnitude(0, n);
    for (int i = 0; i < n; ++i) { scope[scopePos] = b.getSample(0, i); scopePos = (scopePos + 1) % SCOPE; }
  }
  AudioProcessorParameter* getBypassParameter() const override { return state.getParameter("bypass"); }
  const String getName() const override { return "VOCAL VAZZ"; }
  bool acceptsMidi() const override { return false; }
  bool producesMidi() const override { return false; }
  double getTailLengthSeconds() const override { return 10; }
  int getNumPrograms() override { return 1; }
  int getCurrentProgram() override { return 0; }
  void setCurrentProgram(int) override {}
  const String getProgramName(int) override { return {}; }
  void changeProgramName(int, const String&) override {}
  void getStateInformation(MemoryBlock& m) override { if (auto x = state.copyState().createXml()) copyXmlToBinary(*x, m); }
  void setStateInformation(const void* d, int s) override {
    if (auto x = getXmlFromBinary(d, s)) state.replaceState(ValueTree::fromXml(*x));
  }
  bool hasEditor() const override { return true; }
  AudioProcessorEditor* createEditor() override;
};

struct Editor : AudioProcessorEditor, private Timer {
  VocalVazz& p; int tab = 0;
  LookAndFeel_V4 look;
  OwnedArray<Component> controls; OwnedArray<Label> labels;
  OwnedArray<AudioProcessorValueTreeState::SliderAttachment> sa;
  OwnedArray<AudioProcessorValueTreeState::ComboBoxAttachment> ca;
  TextButton tabs[6];
  dsp::FFT fft { 10 }; float data[2048] {}, bars[40] {};
  const Colour pink { 0xffff2fb3 }, light { 0xffff8fd8 }, dark { 0xff14000f };

  Editor(VocalVazz& proc) : AudioProcessorEditor(proc), p(proc) {
    look.setColour(Slider::rotarySliderFillColourId, pink);
    look.setColour(Slider::thumbColourId, Colours::white);
    look.setColour(Slider::textBoxTextColourId, dark);
    look.setColour(Slider::textBoxOutlineColourId, Colours::transparentBlack);
    look.setColour(ComboBox::backgroundColourId, dark);
    look.setColour(TextButton::buttonColourId, light);
    look.setColour(TextButton::buttonOnColourId, pink);
    look.setColour(TextButton::textColourOffId, dark);
    setLookAndFeel(&look);
    const char* names[] = { "TUNE", "CLEANUP", "TONE", "DYNAMICS", "SPACE", "FX" };
    for (int i = 0; i < 6; ++i) {
      tabs[i].setButtonText(names[i]); tabs[i].setClickingTogglesState(true);
      tabs[i].setRadioGroupId(1); addAndMakeVisible(tabs[i]);
      tabs[i].onClick = [this, i] { tab = i; resized(); repaint(); };
    }
    tabs[0].setToggleState(true, dontSendNotification);
    for (auto& d : defs) {
      if (d.choices) {
        auto* c = new ComboBox(); c->addItemList(StringArray::fromTokens(d.choices, ",", ""), 1);
        controls.add(c); ca.add(new AudioProcessorValueTreeState::ComboBoxAttachment(p.state, d.id, *c));
      } else {
        auto* s = new Slider(Slider::RotaryHorizontalVerticalDrag, Slider::TextBoxBelow);
        controls.add(s); sa.add(new AudioProcessorValueTreeState::SliderAttachment(p.state, d.id, *s));
      }
      addChildComponent(controls.getLast());
      auto* l = labels.add(new Label({}, d.name));
      l->setJustificationType(Justification::centred); l->setColour(Label::textColourId, dark);
      addChildComponent(l);
    }
    setResizable(true, true); setResizeLimits(800, 600, 1600, 1200); setSize(960, 720);
    startTimerHz(30);
  }
  ~Editor() override { setLookAndFeel(nullptr); }

  void resized() override {
    const int W = getWidth(), H = getHeight();
    for (int i = 0; i < 6; ++i) tabs[i].setBounds(20 + i * (W - 40) / 6, H * 42 / 100, (W - 40) / 6 - 6, 40);
    int module = 0, master = 0;
    for (int i = 0; i < controls.size(); ++i) {
      const bool isMaster = defs[i].tab < 0, show = isMaster || defs[i].tab == tab;
      controls[i]->setVisible(show); labels[i]->setVisible(show);
      if (!show) continue;
      const int cw = (W - 40) / (isMaster ? 5 : 4), ch = H * (isMaster ? 14 : 18) / 100;
      const int k = isMaster ? master++ : module++;
      const int x = 20 + (isMaster ? k : k % 4) * cw;
      const int y = isMaster ? H - ch - 6 : H * 49 / 100 + (k / 4) * ch;
      labels[i]->setBounds(x, y, cw, 18);
      if (defs[i].choices) controls[i]->setBounds(x + 12, y + 26, cw - 24, 30);
      else controls[i]->setBounds(x, y + 18, cw, ch - 20);
    }
  }
  void timerCallback() override {
    zeromem(data, sizeof data);
    for (int i = 0; i < 1024; ++i)
      data[i] = p.scope[i].load() * (0.5f - 0.5f * std::cos(MathConstants<float>::twoPi * i / 1023));
    fft.performFrequencyOnlyForwardTransform(data);
    for (int i = 0; i < 40; ++i) {
      const int bin = (int)std::pow(500.0f, (i + 1) / 40.0f);
      const float db = Decibels::gainToDecibels(data[bin] / 256.0f, -80.0f);
      bars[i] = jmax(bars[i] * 0.85f, jlimit(0.0f, 1.0f, (db + 80) / 80));
    }
    repaint();
  }
  void paint(Graphics& g) override {
    const int W = getWidth(), H = getHeight();
    g.setGradientFill(ColourGradient(light, 0, 0, pink, 0, (float)H, false)); g.fillAll();
    Rectangle<float> screen(W * 0.25f, 16, W * 0.72f, H * 0.38f);
    g.setColour(dark); g.fillRoundedRectangle(screen, 18);
    auto in = screen.reduced(14); g.setColour(pink);
    for (int i = 0; i < 40; ++i) {
      const float h = bars[i] * in.getHeight();
      for (float y = 0; y < h; y += 7)
        g.fillRect(in.getX() + i * in.getWidth() / 40, in.getBottom() - y - 5, in.getWidth() / 40 - 3, 5.0f);
    }
    g.setColour(Colours::white); g.setFont(FontOptions(W * 0.04f, Font::bold));
    g.drawFittedText("VOCAL\nVAZZ", 10, 20, W / 4 - 20, H / 5, Justification::centred, 2);
    const float n = p.tuner.note.load();
    if (tab == 0 && n >= 0) {
      g.setFont(FontOptions(22.0f, Font::bold)); g.setColour(dark);
      g.drawText(MidiMessage::getMidiNoteName((int)n, true, true, 4) + "  "
                 + String(roundToInt(p.tuner.cents.load())) + " cents",
                 20, H / 4 + 20, W / 4 - 30, 30, Justification::centred);
    }
    const float level[] = { p.inPeak.load(), p.outPeak.load() };
    for (int i = 0; i < 2; ++i) {
      const float y = H * 0.33f + i * 18;
      g.setColour(dark); g.fillRect(20.0f, y, W * 0.2f, 10.0f);
      g.setColour(level[i] > 0.99f ? Colours::red : Colours::lime);
      g.fillRect(20.0f, y, W * 0.2f * jlimit(0.0f, 1.0f, (Decibels::gainToDecibels(level[i]) + 60) / 60), 10.0f);
    }
  }
};
AudioProcessorEditor* VocalVazz::createEditor() { return new Editor(*this); }
AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new VocalVazz(); }
