// Isolated AmbVerb VST3 check. No audio device, plug-in scan or GUI.
#include <juce_audio_processors_headless/juce_audio_processors_headless.h>
#include <cmath>
#include <cstdlib>
#include <vector>
#include <iostream>
#include <fstream>
#include <filesystem>
#include <algorithm>
#include <stdexcept>
using namespace juce;
void param(AudioPluginInstance& p, const String& name, float normalized) {
    for(auto *v:p.getParameters()) if(v->getName(64)==name) {
        v->setValueNotifyingHost(normalized);
        if(std::abs(v->getValue()-normalized)>1e-4f) throw std::runtime_error("parameter mismatch");
        return;
    }
    throw std::runtime_error("missing parameter: "+name.toStdString());
}
int main(int argc, char** argv) {
    if (argc!=5) return 1;
    const int ch=2;
    if (std::filesystem::symlink_status(argv[3]).type() != std::filesystem::file_type::not_found)
        return 1;
    ScopedJuceInitialiser_GUI init;
    VST3PluginFormatHeadless vst;
    OwnedArray<PluginDescription> desc;
    vst.findAllTypesForFile(desc, String::fromUTF8(argv[1]));
    if (desc.size()!=1 || !desc[0]->name.containsIgnoreCase("AmbVerb")) return 2;
    const auto instance=[&](double hz) {
        String err;
        auto fx=vst.createInstanceFromDescription(*desc[0],hz,512,err);
        if (!fx) throw std::runtime_error(err.toStdString());
        if (fx->getTotalNumInputChannels()!=ch || fx->getTotalNumOutputChannels()!=ch) {
            std::cerr << "wrong bus " << fx->getTotalNumInputChannels() << "/" << fx->getTotalNumOutputChannels()<<'\n';
            throw std::runtime_error("incorrect channel count");
        }
        return fx;
    };
    MidiBuffer midi;
    {
        auto fx=instance(48000);
        const float distance=std::stof(argv[4]);
        if (!(distance>=0.0f && distance<=1.0f)) return 3;
        param(*fx,"Distance",distance);
        param(*fx,"Early Reflections Volume",.83f);param(*fx,"Late Reverb Volume",.84f);
        param(*fx,"ER/LR Volume",1.0f);
        fx->prepareToPlay(48000,512);
        std::ifstream in(argv[2],std::ios::binary);
        std::ofstream out(argv[3],std::ios::binary);
        float samples[1024]; AudioBuffer<float> data(2,512);
        int blocks=0;
        while(in.read(reinterpret_cast<char*>(samples),sizeof(samples))){
            for(int j=0;j<512;j++)for(int c=0;c<2;c++)data.setSample(c,j,samples[2*j+c]);
            fx->processBlock(data,midi);
            for(int j=0;j<512;j++)for(int c=0;c<2;c++){
                samples[2*j+c]=data.getSample(c,j);
                if(!std::isfinite(samples[2*j+c]))return 4;
            }
            out.write(reinterpret_cast<char*>(samples),sizeof(samples));++blocks;
        }
        out.close();
        std::cout<<"stereo 48000 Hz distance="<<distance<<" blocks="<<blocks<<std::endl;
        fx->releaseResources();
        return in.eof()&&in.gcount()==0&&blocks>0&&out.good()?0:5;
    }
}
