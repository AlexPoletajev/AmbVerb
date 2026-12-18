// Paced 64-channel processor calls on macOS, with and without structural edits.
// Report elapsed wall time and the processing thread's CPU time separately, in microseconds.
#include <algorithm>
#include <cstdlib>
#include <ctime>
#include <juce_audio_processors_headless/juce_audio_processors_headless.h>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <iostream>
#include <thread>
#include <vector>
int main(int argc, char** argv) {
    if (argc != 2) return 1;
    juce::ScopedJuceInitialiser_GUI initialise;
    juce::VST3PluginFormatHeadless format;
    juce::OwnedArray<juce::PluginDescription> desc;
    format.findAllTypesForFile(desc,juce::String::fromUTF8(argv[1]));
    if (desc.size()!=1 || !desc[0]->name.containsIgnoreCase("AmbVerb")) return 2;
    juce::String error;
    auto plugin=format.createInstanceFromDescription(*desc[0],48000,512,error);
    if (!plugin) return 3;
    auto set = [&](juce::String name,float t){
        for (auto* p : plugin->getParameters())
            if (p->getName(64)==name){p->setValueNotifyingHost(t);return;}
        std::exit(4);
    };
    using Clock=std::chrono::steady_clock;
    std::puts("rate block case deadline p50 p95 p99 maximum samples over_budget cpu_p50 cpu_p95 cpu_p99 cpu_over_budget");
    for (int rate : {48000,96000}) for(int block : {64,256}) {
        for(int mode=0;mode<3;++mode) {
            plugin->releaseResources();
            auto bus=juce::AudioChannelSet::ambisonic(7);
            if(!plugin->setBusesLayout({{bus},{bus}})) return 5;
            set("Room Size",.637f);
            set("T60 (0 Hz)",.3f);
            set("T60 Ratio",.6f);
            plugin->prepareToPlay(rate,block);
            juce::AudioBuffer<float> data(64,block);
            std::vector<std::vector<float>> signal(64,std::vector<float>(block));
            for(int ch=0;ch<64;++ch)for(int i=0;i<block;++i)
                signal[ch][i]=0.005*std::sin((1+ch)*(i+1)*0.0007);
            juce::MidiBuffer midi;
            const double budget=1.e6*block/rate;
            int n=rate*3/block;
            std::vector<double> timings;
            timings.reserve(n);
            std::vector<double> cpu;
            cpu.reserve(n);
            const auto start=Clock::now();
            int last=0;
            for(int t=0;t<n;++t) {
                for(int ch=0;ch<64;++ch)data.copyFrom(ch,0,signal[ch].data(),block);
                int step=t*block*2/rate;
                if(step!=last) {
                    if(mode==1)set("T60 (0 Hz)",step%2?.5f:.25f);
                    if(mode==2)set("Room Size",step%2?.59f:.637f);
                    last=step;
                }
                const auto c=clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID);
                auto a=Clock::now();
                plugin->processBlock(data,midi);
                auto b=Clock::now();
                const auto cycles=clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID)-c;
                for (int ch=0;ch<64;++ch) {
                    const auto* signalOut=data.getReadPointer(ch);
                    for (int i=0;i<block;++i)
                        if (!std::isfinite(signalOut[i])) return 6;
                }
                if (t*block>=rate/3) {
                    timings.push_back(std::chrono::duration<double,std::micro>(b-a).count());
                    cpu.push_back(0.001*cycles);
                }
                std::this_thread::sleep_until(start+std::chrono::nanoseconds((long long)(1000*(t+1)*budget)));
            }
            std::sort(timings.begin(),timings.end());
            std::sort(cpu.begin(),cpu.end());
            auto cpuMiss=std::count_if(cpu.begin(),cpu.end(),[&](double v){return v>budget;});
            auto count=std::count_if(timings.begin(),timings.end(),[&](double v){return v>budget;});
            std::printf("%d %d %s %.2f %.2f %.2f %.2f %.2f %zu %d %.2f %.2f %.2f %d\n",rate,block,
                     mode==0?"static":mode==1?"decay":"room",budget,timings[timings.size()/2],
                     timings[timings.size()*95/100],timings[timings.size()*99/100],
                     timings.back(),timings.size(),int(count),cpu[cpu.size()/2],cpu[cpu.size()*95/100],cpu[cpu.size()*99/100],int(cpuMiss));std::fflush(stdout);
        }
    }
    plugin->releaseResources();
    return 0;
}
