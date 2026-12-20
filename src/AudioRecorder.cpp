#include "AudioRecorder.hpp"
#include <Geode/Geode.hpp>
#include <mutex>

using namespace geode::prelude;

static std::mutex s_mutex;
static std::vector<float> s_samples;  // stéréo entrelacée
static FMOD::DSP* s_dsp = nullptr;
static int s_sampleRate = 48000;

// Appelée par le thread audio de FMOD : laisse passer le son et en garde une copie.
static FMOD_RESULT F_CALL onAudio(FMOD_DSP_STATE*, float* in, float* out, unsigned int length, int inChannels, int* outChannels) {
    int channels = *outChannels;
    for (unsigned int i = 0; i < length; i++) {
        for (int c = 0; c < channels; c++) {
            out[i * channels + c] = c < inChannels ? in[i * inChannels + c] : 0.f;
        }
    }
    std::lock_guard lock(s_mutex);
    for (unsigned int i = 0; i < length; i++) {
        float left = inChannels > 0 ? in[i * inChannels] : 0.f;
        float right = inChannels > 1 ? in[i * inChannels + 1] : left;
        s_samples.push_back(left);
        s_samples.push_back(right);
    }
    return FMOD_OK;
}

static FMOD::ChannelGroup* masterGroup() {
    auto engine = FMODAudioEngine::sharedEngine();
    FMOD::ChannelGroup* master = nullptr;
    if (engine && engine->m_system) engine->m_system->getMasterChannelGroup(&master);
    return master;
}

bool audio_recorder::start() {
    cancel();
    auto master = masterGroup();
    if (!master) return false;
    auto system = FMODAudioEngine::sharedEngine()->m_system;
    system->getSoftwareFormat(&s_sampleRate, nullptr, nullptr);

    FMOD_DSP_DESCRIPTION description {};
    description.pluginsdkversion = FMOD_PLUGIN_SDK_VERSION;
    std::strncpy(description.name, "Replay Bot recorder", sizeof(description.name) - 1);
    description.version = 1;
    description.numinputbuffers = 1;
    description.numoutputbuffers = 1;
    description.read = onAudio;

    if (system->createDSP(&description, &s_dsp) != FMOD_OK) {
        s_dsp = nullptr;
        return false;
    }
    if (master->addDSP(FMOD_CHANNELCONTROL_DSP_HEAD, s_dsp) != FMOD_OK) {
        s_dsp->release();
        s_dsp = nullptr;
        return false;
    }
    return true;
}

void audio_recorder::cancel() {
    if (s_dsp) {
        if (auto master = masterGroup()) master->removeDSP(s_dsp);
        s_dsp->release();
        s_dsp = nullptr;
    }
    std::lock_guard lock(s_mutex);
    s_samples.clear();
}

bool audio_recorder::stop(std::string const& wavPath) {
    std::vector<float> samples;
    {
        std::lock_guard lock(s_mutex);
        samples.swap(s_samples);
    }
    cancel();
    if (samples.empty()) return false;

    std::vector<uint8_t> file;
    auto dataSize = static_cast<uint32_t>(samples.size() * sizeof(float));
    file.reserve(44 + dataSize);
    auto text = [&file](std::string_view value) { file.insert(file.end(), value.begin(), value.end()); };
    auto number = [&file](uint32_t value, int bytes) {
        for (int i = 0; i < bytes; i++) file.push_back(static_cast<uint8_t>(value >> (i * 8)));
    };
    text("RIFF");
    number(36 + dataSize, 4);
    text("WAVEfmt ");
    number(16, 4);
    number(3, 2);  // float 32 bits
    number(2, 2);
    number(s_sampleRate, 4);
    number(s_sampleRate * 8, 4);
    number(8, 2);
    number(32, 2);
    text("data");
    number(dataSize, 4);
    auto bytes = reinterpret_cast<uint8_t const*>(samples.data());
    file.insert(file.end(), bytes, bytes + dataSize);
    return file::writeBinary(wavPath, file).isOk();
}
