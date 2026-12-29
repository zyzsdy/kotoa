// SPDX-License-Identifier: AGPL-3.0-only
#include <juce_audio_processors/juce_audio_processors.h>

namespace {
int instances = 0, preparations = 0, loads = 0, snapshots = 0;
// The same product as mock_vst2, with a different gain to detect format
// substitution. Like some real effects, it starts with both buses disabled.
class Gain final : public juce::AudioProcessor {
  public:
    Gain()
        : AudioProcessor(BusesProperties()
                             .withInput("In", juce::AudioChannelSet::stereo(), false)
                             .withOutput("Out", juce::AudioChannelSet::stereo(), false)) {
        addParameter(gain);
    }
    const juce::String getName() const override { return "Test Gain"; }
    bool isBusesLayoutSupported(const BusesLayout& layout) const override {
        return layout.getMainInputChannelSet() == layout.getMainOutputChannelSet() &&
               layout.getMainInputChannelSet().size() <= 2;
    }
    void prepareToPlay(double, int) override { ++preparations; }
    void releaseResources() override {}
    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override {
        buffer.applyGain(gain->get());
    }
    bool hasEditor() const override { return false; }
    juce::AudioProcessorEditor* createEditor() override { return nullptr; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}
    void getStateInformation(juce::MemoryBlock& block) override {
        ++snapshots;
        const auto value = gain->get();
        block.replaceAll(&value, sizeof(value));
    }
    void setStateInformation(const void* data, int size) override {
        if (size != sizeof(float)) return;
        ++loads;
        float value;
        std::memcpy(&value, data, sizeof(value));
        *gain = value;
    }

  private:
    juce::AudioParameterFloat* gain =
        new juce::AudioParameterFloat(juce::ParameterID{"gain", 1}, "Gain", 0.f, 1.f, .75f);
};
} // namespace

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() {
    ++instances;
    return new Gain;
}

extern "C" __declspec(dllexport) int instanceCount() {
    return instances;
}
extern "C" __declspec(dllexport) int prepareCount() {
    return preparations;
}
extern "C" __declspec(dllexport) int snapshotCount() {
    return snapshots;
}
extern "C" __declspec(dllexport) int stateLoadCount() {
    return loads;
}
