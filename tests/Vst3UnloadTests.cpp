// SPDX-License-Identifier: AGPL-3.0-only
#include <juce_audio_utils/juce_audio_utils.h>
#include <windows.h>
#include <memory>
#include <cmath>
#include <iostream>
#include <stdexcept>

void require(bool ok,const char* why) { if(!ok) throw std::runtime_error(why); }
void pump(int duration=80) {
    MSG msg {};
    const auto until=GetTickCount64()+duration;
    do {
        while(GetTickCount64()<until && PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)) {
            TranslateMessage(&msg); DispatchMessageW(&msg);
        }
        Sleep(1);
    } while(GetTickCount64()<until);
}
void show(juce::AudioProcessorEditor& editor) {
    editor.setSize(1340,940);
    // No foreground interaction or input to the user's host.
    editor.setTopLeftPosition(12000,12000);
    editor.addToDesktop(juce::ComponentPeer::windowIsTemporary | juce::ComponentPeer::windowIgnoresKeyPresses);
    editor.setVisible(true);
    const auto hwnd=static_cast<HWND>(editor.getPeer()->getNativeHandle());
    require(hwnd!=nullptr,"No editor parent");
    RedrawWindow(hwnd,nullptr,nullptr,RDW_INVALIDATE|RDW_UPDATENOW|RDW_ALLCHILDREN);
    EnumChildWindows(hwnd,[](HWND child,LPARAM)->BOOL {
        RedrawWindow(child,nullptr,nullptr,RDW_INVALIDATE|RDW_UPDATENOW|RDW_ALLCHILDREN);
        return TRUE;
    },0);
    pump(220);
}
juce::MemoryBlock hostState(const char* filename) {
    const auto program=juce::XmlDocument::parse(juce::File(juce::String::fromUTF8(filename)));
    require(program && program->hasTagName("QNDProgram"),"Saved reproduction program missing");
    juce::MemoryBlock bytes,host;
    juce::AudioProcessor::copyXmlToBinary(*program,bytes);
    juce::XmlElement wrapper("VST3PluginState");
    wrapper.createNewChildElement("IComponent")->addTextElement(bytes.toBase64Encoding());
    juce::AudioProcessor::copyXmlToBinary(wrapper,host);
    return host;
}
void play(juce::AudioPluginInstance& instance) {
    juce::AudioBuffer<float> audio(2,512);
    juce::MidiBuffer midi;
    double energy=0;
    for(int block=0;block<48;++block) {
        audio.clear();midi.clear();
        if(block==0)midi.addEvent(juce::MidiMessage::noteOn(1,60,juce::uint8(96)),0);
        if(block==32)midi.addEvent(juce::MidiMessage::noteOff(1,60),0);
        instance.processBlock(audio,midi);
        for(int ch=0;ch<2;++ch)for(int i=0;i<512;++i) {
            const float x=audio.getSample(ch,i);
            if(!std::isfinite(x))throw std::runtime_error("Nonfinite PCM");
            energy+=double(x)*x;
        }
    }
    std::cout<<"Rendered energy "<<energy<<std::endl;
    require(energy>1.e-9,"Saved program plays no audio");
}
int main(int argc,char** argv) try {
    std::cout<<std::unitbuf;
    require(argc==2 || argc==3,"Supply VST3 bundle and optionally a saved program");
    {
        juce::ScopedJuceInitialiser_GUI gui;
        const auto saved=argc==3 ? hostState(argv[2]) : juce::MemoryBlock{};
        juce::VST3PluginFormat format;
        juce::OwnedArray<juce::PluginDescription> types;
        format.findAllTypesForFile(types,juce::String::fromUTF8(argv[1]));
        require(types.size()==1,"VST3 discovery");
        std::cout<<"VST3 "<<types[0]->version<<std::endl;
        for (int repeat=0;repeat<3;++repeat) {
            juce::String err;
            auto open=[&] {
                auto plugin=format.createInstanceFromDescription(*types[0],48000.,512,err);
                require(bool(plugin),"VST3 creation");
                if (saved.getSize()!=0) plugin->setStateInformation(saved.getData(),int(saved.getSize()));
                plugin->setRateAndBufferSizeDetails(48000.,512);
                plugin->prepareToPlay(48000.,512);
                return plugin;
            };
            auto instance=open();
            auto editor=std::unique_ptr<juce::AudioProcessorEditor>(instance->createEditorIfNeeded());
            require(bool(editor),"Cannot create editor");
            show(*editor);
            play(*instance);
            // A second live instance must survive destruction of the first.
            auto survivor= repeat==1 ? open() : std::unique_ptr<juce::AudioPluginInstance>{};
            auto survivorUi=survivor ? std::unique_ptr<juce::AudioProcessorEditor>(survivor->createEditorIfNeeded())
                                     : std::unique_ptr<juce::AudioProcessorEditor>{};
            if(survivorUi)show(*survivorUi);
            editor->setVisible(false);editor->removeFromDesktop();editor.reset();
            pump();
            instance->releaseResources();
            std::cout<<"Cycle "<<repeat+1<<" FreeLibrary candidate begin"<<std::endl;
            instance.reset();
            pump();
            if (survivor) {
                require(GetModuleHandleW(L"ROMneziaDesignerQnD.vst3")!=nullptr,"Module disappeared while survivor alive");
                play(*survivor);
                survivorUi->setVisible(false);survivorUi->removeFromDesktop();survivorUi.reset();
                survivor->releaseResources();survivor.reset();pump();
            }
            require(GetModuleHandleW(L"ROMneziaDesignerQnD.vst3")==nullptr,"Module stayed mapped after last instance");
            std::cout<<"Cycle "<<repeat+1<<" module unmapped, host responsive"<<std::endl;
        }
    }
    std::cout<<"PASS normal editor, instance, native module and host teardown"<<std::endl;
    return 0;
} catch(const std::exception& error) {
    std::cerr<<error.what()<<std::endl;
    return 1;
}


