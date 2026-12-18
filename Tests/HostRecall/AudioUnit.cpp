#include <AudioToolbox/AudioToolbox.h>
#include <dlfcn.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>
#include <iostream>
#include <cstdlib>
#include <string>

static void check(OSStatus err, const char* label)
{
    if (err) {
        std::cerr << label << " failed (" << err << ")\n";
        std::exit(1);
    }
}
static OSStatus provide(void*, AudioUnitRenderActionFlags*, const AudioTimeStamp* t, UInt32, UInt32 frames, AudioBufferList* b)
{
    for (unsigned i = 0; i < b->mNumberBuffers; ++i) {
        auto* data = static_cast<float*>(b->mBuffers[i].mData);
        if (!data) return -50;
        std::fill_n(data, frames, 0.0f);
        if (t->mSampleTime == 0) {
            if (i == 0) data[0] = 0.5f;
            if (i == b->mNumberBuffers - 1) data[0] = 0.25f;
        }
    }
    return 0;
}
int main(int argc, char** argv)
{
    if (argc != 3 && argc != 4) return 2;
    const auto variant = argc==4 ? std::string(argv[3]) : std::string("standard");
    const bool hoa=variant=="hoa", stereo=variant=="stereo";
    if(!hoa && !stereo && variant!="standard")return 2;
    const auto factoryName = hoa?"AmbVerb_HOAAUFactory":stereo?"AmbVerb_StereoAUFactory":"AmbVerbAUFactory";
    const OSType subtype = hoa?'AvHo':stereo?'AvSt':'S0i0';
    const int count = std::atoi(argv[2]);
    constexpr std::array<int, 7> channels { 4, 9, 16, 25, 36, 49, 64 };
    if (stereo ? count != 2 : std::find(channels.begin(), channels.end(), count) == channels.end())
        return 2;
    void* lib = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!lib) { std::cerr << dlerror() << '\n'; return 1; }
    auto factory = reinterpret_cast<AudioComponentFactoryFunction>(dlsym(lib, factoryName));
    if (!factory) { std::cerr << dlerror() << '\n'; return 1; }
    AudioComponentDescription desc { kAudioUnitType_Effect, subtype, 'Manu', kAudioComponentFlag_SandboxSafe, 0 };
    const auto comp = AudioComponentRegister(&desc, CFSTR("AmbVerb: Local test"), 0x10000, factory);
    if (!comp) { std::cerr << "AudioComponentRegister failed\n"; return 1; }
    AudioUnit unit {};
    check(AudioComponentInstanceNew(comp, &unit), "Load");
    AUChannelInfo cases[32] {};
    UInt32 sz = sizeof(cases);
    check(AudioUnitGetProperty(unit,kAudioUnitProperty_SupportedNumChannels,kAudioUnitScope_Global,0,cases,&sz),"Channel counts");
    std::cout << "Advertised counts";
    for (unsigned i = 0; i < sz/sizeof(cases[0]); ++i)
        std::cout << " " << cases[i].inChannels << "x" << cases[i].outChannels;
    std::cout << std::endl;
    for (auto scope : {kAudioUnitScope_Input, kAudioUnitScope_Output}) {
        AudioChannelLayoutTag tags[32] {};
        UInt32 bytes = sizeof(tags);
        auto err = AudioUnitGetProperty(unit,kAudioUnitProperty_SupportedChannelLayoutTags,scope,0,tags,&bytes);
        std::cout << (scope == kAudioUnitScope_Input ? "Input" : "Output") << " tags";
        if (!err) for (unsigned i = 0; i < bytes/sizeof(tags[0]); ++i)
            std::cout << " " << (tags[i]>>16) << "/" << (tags[i]&0xffff);
        AudioStreamBasicDescription fmt {};
        bytes = sizeof(fmt);
        check(AudioUnitGetProperty(unit, kAudioUnitProperty_StreamFormat, scope, 0, &fmt, &bytes), "Read format");
        std::cout << " default " << fmt.mChannelsPerFrame << std::endl;
        fmt.mSampleRate = 48000;
        fmt.mChannelsPerFrame = (unsigned) count;
        check(AudioUnitSetProperty(unit, kAudioUnitProperty_StreamFormat, scope, 0, &fmt, sizeof(fmt)), "Set format");
        AudioChannelLayout layout {};
        layout.mChannelLayoutTag = count == 2 ? kAudioChannelLayoutTag_Stereo : kAudioChannelLayoutTag_HOA_ACN_SN3D | count;
        check(AudioUnitSetProperty(unit, kAudioUnitProperty_AudioChannelLayout, scope, 0, &layout, offsetof(AudioChannelLayout, mChannelDescriptions)), "Set ACN layout");
    }
    AURenderCallbackStruct cb { provide, nullptr };
    check(AudioUnitSetProperty(unit,kAudioUnitProperty_SetRenderCallback,kAudioUnitScope_Input,0,&cb,sizeof(cb)),"Install input");
    check(AudioUnitInitialize(unit),"Initialise");
    constexpr unsigned frames = 256;
    std::vector<std::vector<float>> outputs(count, std::vector<float>(frames));
    auto* buffers = static_cast<AudioBufferList*>(calloc(1,offsetof(AudioBufferList,mBuffers) + sizeof(AudioBuffer)*count));
    if (!buffers) return 1;
    buffers->mNumberBuffers = count;
    std::vector<double> energy(count);
    AudioTimeStamp time {};
    time.mFlags = kAudioTimeStampSampleTimeValid;
    for (int n=0;n<75;++n) {
        time.mSampleTime = n*frames;
        for (int ch=0;ch<count;++ch)
            buffers->mBuffers[ch] = { 1, frames*sizeof(float), outputs[ch].data() };
        AudioUnitRenderActionFlags flags = 0;
        check(AudioUnitRender(unit,&flags,&time,0,frames,buffers),"Render");
        for (int ch=0;ch<count;++ch) {
            auto* data = static_cast<float*>(buffers->mBuffers[ch].mData);
            for (int i=0;i<frames;++i) {
                if (!std::isfinite(data[i])) return 2;
                if (time.mSampleTime + i == 2400) {
                    const double amp = ch == 0 ? 0.5 : ch == count-1 ? 0.25 : 0.0;
                    if (std::abs(data[i] - amp*std::pow(10.,-0.2)) > 1e-5) {
                        std::cerr << "Direct path mismatch on " << ch << ": " << data[i] << '\n';
                        return 1;
                    }
                }
                if (time.mSampleTime + i > 4800) energy[ch] += data[i] * data[i];
            }
        }
    }
    free(buffers);
    check(AudioUnitUninitialize(unit),"Uninitialise");
    check(AudioComponentInstanceDispose(unit),"Dispose");
    int audible=0;
    for (auto e:energy) if(e>1e-10) ++audible;
    std::cout << "AU render 48 kHz: " << audible << "/" << count << " active channels after 100 ms" << std::endl;
    return audible == count ? 0 : 1;
}
