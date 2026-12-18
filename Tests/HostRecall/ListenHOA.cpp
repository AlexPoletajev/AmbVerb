// Synthetic listening test for the native AmbVerb VST3 at order 7.
// See listen.py for monitored output and the interpretation of each file.
#include <juce_audio_processors_headless/juce_audio_processors_headless.h>
#include <array>
#include <filesystem>
#include <algorithm>
#include <iostream>
#include <fstream>
#include <cmath>
#include <random>
#include <stdexcept>
#include <string>

namespace
{
constexpr int rate = 48000, channels = 64, frames = 256;
constexpr double pi = juce::MathConstants<double>::pi;
using Field = std::array<double,channels>;
using Block = juce::AudioBuffer<float>;

// Real ACN/SN3D spherical harmonics with no Condon-Shortley phase.
Field direction(double azimuth, double elevation)
{
    const double a = azimuth*pi/180., e = elevation*pi/180.;
    Field v {};
    double p[8][8] {};
    p[0][0]=1.;
    for(int m=0;m<=7;++m) {
        if (m>0) p[m][m]=(2*m-1)*cos(e)*p[m-1][m-1];
        if (m<7) p[m+1][m]=(2*m+1)*sin(e)*p[m][m];
        for(int n=m+2;n<=7;++n)
            p[n][m]=((2*n-1)*sin(e)*p[n-1][m]-(n+m-1)*p[n-2][m])/(n-m);
    }
    for (int n=0;n<=7;++n) {
        double power=0;
        for (int m=-n;m<=n;++m) {
            const int j = std::abs(m), i=n*(n+1)+m;
            const double norm = sqrt((m?2.:1.)*tgamma(n-j+1)/tgamma(n+j+1));
            v[i] = norm*p[n][j]*(m<0?sin(j*a):cos(j*a));
            power+=v[i]*v[i];
        }
        if (std::abs(power-1.)>1e-8) throw std::runtime_error("SN3D normalisation failed");
    }
    if (std::abs(v[1]-sin(a)*cos(e))+std::abs(v[2]-sin(e))+std::abs(v[3]-cos(a)*cos(e))>1.e-7)
        throw std::runtime_error("ACN axis mismatch");
    return v;
}

Field microphone(double azimuth)
{
    auto beam = direction(azimuth,0);
    double scale=0.;
    for(int n=0;n<=7;++n) {
        const double weight=(2*n+1)*std::exp(-0.06*n*(n+1));
        for(int ch=n*n;ch<(n+1)*(n+1);++ch) beam[ch]*=weight;
        scale+=weight;
    }
    for (auto& v:beam) v/=scale;
    return beam;
}

void score(Block& input)
{
    struct Event {double beat; int note; double amp, az, el;};
    const Event notes[] {
        {0, 50, .58, 4,-6}, {0, 69,.81,26,10}, {.52, 74,.59,12,16},
        {1, 78,.68,-8,12}, {1.5, 81,.76,-27, 8}, {2.28, 76,.64,-15,-4},
        {3, 45, .49, -5,-10}, {3, 69,.43,-29,7}, {3.51, 73,.49,-12,9},
        {4, 76,.65,9,13}, {4.78, 71,.57,24,7}, {5.02, 69,.37,35,3},
        {5.96,50,.6,-6,-5}, {6, 74,.73,-24,8}, {6.07,78,.53,17,13},
        {6.12,81,.44,3,9}
    };
    input.clear();
    std::mt19937 rng(35819);
    std::uniform_real_distribution<double> noise(-1,1);
    for(const auto& evt:notes) {
        auto vec=direction(evt.az,evt.el);
        const double freq=440.*pow(2.,(evt.note-69)/12.);
        const auto start=static_cast<int>(rate*(.16+.495*evt.beat));
        const double sustain=evt.note<60?.213:.120;
        double smoothed=0.;
        for(int i=0;i<static_cast<int>(rate*1.1);++i) {
            const double t=double(i)/rate, phase=2.*pi*freq*t;
            smoothed=.7*smoothed+.3*noise(rng);
            const double v=(1.-exp(-t*1900.))*(
                .78*sin(phase+.13*exp(-65*t))*exp(-t/sustain)
                + .21*sin(2.005*phase+.3)*exp(-t/.086)
                + .32*sin(3.975*phase+.07)*exp(-t/.043)
                + .13*sin(6.11*phase+.4)*exp(-t/.019)
                + .5*smoothed*exp(-t/.006));
            for(int ch=0;ch<channels;++ch)
                input.addSample(ch,start+i,static_cast<float>(v*vec[ch]*evt.amp*.43));
        }
    }
}

void writeField(const char* name, const Block& audio)
{
    std::ofstream out(name,std::ios::binary);
    out.exceptions(std::ios::badbit | std::ios::failbit);
    std::array<float,channels> data {};
    for(int t=0;t<audio.getNumSamples();++t) {
        for(int ch=0;ch<channels;++ch) data[ch]=audio.getSample(ch,t);
        out.write(reinterpret_cast<char*>(data.data()),sizeof(data));
    }
}

void monitor(const char* name, const Block& audio, double gain, int delay, int length)
{
    const auto left = microphone(23), right = microphone(-23);
    std::ofstream out(name,std::ios::binary);
    out.exceptions(std::ios::badbit | std::ios::failbit);
    for(int t=0;t<length;++t) {
        double l=0,r=0;
        if(t>=delay)
            for(int ch=0;ch<channels;++ch) {
                const double val=audio.getSample(ch,t-delay)*gain;
                l+=left[ch]*val;
                r+=right[ch]*val;
            }
        const float samples[]={static_cast<float>(l),static_cast<float>(r)};
        out.write(reinterpret_cast<const char*>(samples),sizeof(samples));
    }
}
}
int main(int argc,char** argv)
{
    if(argc!=2 && argc!=3) {
        std::cerr << "Pass a trusted local AmbVerb VST3 bundle and optionally direct, early or late. Use an empty scratch directory.\n";
        return 2;
    }
    const std::string mode = argc==3 ? argv[2] : "mix";
    if (mode!="mix" && mode!="direct" && mode!="early" && mode!="late") return 2;
    for (const char* name : {"source.raw", "dry.raw", "hall.raw", "mix.raw"})
        if (std::filesystem::symlink_status(name).type() != std::filesystem::file_type::not_found)
            return 10;
    juce::ScopedJuceInitialiser_GUI initialise;
    juce::VST3PluginFormatHeadless format;
    juce::OwnedArray<juce::PluginDescription> desc;
    format.findAllTypesForFile(desc,juce::String::fromUTF8(argv[1]));
    if (desc.size()!=1 || !desc[0]->name.containsIgnoreCase("AmbVerb")) return 3;
    juce::String error;
    auto plugin=format.createInstanceFromDescription(*desc[0],rate,frames,error);
    if(!plugin) {std::cerr<<error<<'\n';return 4;}
    plugin->releaseResources();
    const auto bus = juce::AudioChannelSet::ambisonic(7);
    if(!plugin->setBusesLayout({{bus},{bus}})) return 5;
    int changed=0;
    for(auto* param : plugin->getParameters()) {
        auto name=param->getName(64);
        float v=-1;
        if(name=="Early Reflections Volume")v=(mode=="mix" || mode=="early") ? .86f : 0.f;
        if(name=="Late Reverb Volume")v=(mode=="mix" || mode=="late") ? .67f : 0.f;
        if(name=="ER/LR Volume")v=1.f;
        if(name=="Distance")v=(mode=="mix" || mode=="direct") ? .1f : 1.f;
        if(name=="Room Size")v=.58f;
        if(name=="T60 (0 Hz)")v=(2.60f-.05f)/(10.f-.05f);
        if(name=="T60 Ratio")v=(.72f-.01f)/(.99f);
        if (v>=0) {param->setValueNotifyingHost(v);++changed;}
        std::cout << name << " " << param->getValue() << "\n";
    }
    if (changed!=7) return 6;
    plugin->prepareToPlay(rate,frames);
    const int count=rate*7;
    Block audio(channels,count);
    score(audio);
    writeField("source.raw",audio);
    monitor("dry.raw",audio,std::pow(10.,-4./20.),3850,rate*9/2);
    juce::MidiBuffer midi;
    for (int pos=0;pos<count;pos+=frames) {
        const int n=std::min(frames,count-pos);
        Block section(audio.getArrayOfWritePointers(),channels,pos,n);
        plugin->processBlock(section,midi);
    }
    plugin->releaseResources();
    for(int ch=0;ch<channels;++ch) {
        for(int i=0;i<count;++i)
            if(!std::isfinite(audio.getSample(ch,i))) return 7;
        if((mode=="mix" || mode=="late") && audio.getRMSLevel(ch,4*rate,rate)<1.e-7) return 8;
    }
    std::cout<<"Max field "<<audio.getMagnitude(0,count)<<" last 0.2 s "<<audio.getMagnitude(count-rate/5,rate/5)<<"\n";
    if(audio.getMagnitude(0,count)>=1.f)return 9;
    writeField("hall.raw",audio);
    monitor("mix.raw",audio,1.,0,count);
    return 0;
}
