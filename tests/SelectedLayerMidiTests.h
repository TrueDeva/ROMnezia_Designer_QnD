// SPDX-License-Identifier: AGPL-3.0-only
// Included by PerformanceTests.h after the audio and state fixtures.
void selectedLayerMidiTests(Suite& suite, qnd::Processor& p, int patch)
{
    using Processor = qnd::Processor;
    using qnd::midi::Encoding;
    using qnd::midi::LayerControl;
    using qnd::midi::Takeover;
    const int gain = Processor::midiTargetSelectedLayerControl(LayerControl::gain);
    const int pan = Processor::midiTargetSelectedLayerControl(LayerControl::pan);
    const int fixedGain = Processor::midiTargetLayerGain(0);
    const auto send = [](Processor& processor, int cc, int value) {
        performanceRender(processor, 1, [&](int, juce::MidiBuffer& midi) {
            midi.addEvent(juce::MidiMessage::controllerEvent(1, cc, value), 0);
        });
    };
    const auto equal = [](float a, float b) { return std::abs(a - b) < 0.001f; };
    const auto midiPan = [](int value) { return 2.f * float(value) / 127.f - 1.f; };
    const auto midiGain = [](int value) { return -60.f + 66.f * float(value) / 127.f; };
    const auto reset = [&] {
        makeDry(p, patch);
        require(p.assignPatch(1, patch), "Cannot load selected-layer MIDI fixture");
        p.prepareToPlay(48000, 256);
        p.panicFromUI();
        performanceRender(p, 1);
        p.setMidiSelectedLayer(0);
        p.clearMidiLearn(gain);
        p.clearMidiLearn(pan);
        p.clearMidiLearn(fixedGain);
    };

    suite.test("Selected-layer relative MIDI moves the focused layer from its own value", [&] {
        reset();
        constexpr float gainDetent = 66.f / 127.f;
        struct Turn { Encoding encoding; int up, down, idle; };
        for (const auto [encoding, up, down, idle] : {
                 Turn{Encoding::relative1, 65, 63, 64},
                 Turn{Encoding::relative2, 1, 127, 64},
                 Turn{Encoding::relative3, 17, 15, 16}}) {
            p.setMidiSelectedLayer(0);
            p.setLayerGain(0, -30.f);
            p.setLayerGain(1, -15.f);
            require(p.beginMidiLearn(gain, encoding, Takeover::jump), "Cannot learn selected-layer gain detents");
            send(p, 21, up);
            require(p.midiCCForTarget(gain) == 21 && p.midiLearnTarget() == -1
                    && equal(p.layer(0).gain, -30.f), "Learning a selected-layer relative CC moved gain");
            send(p, 21, idle);
            require(equal(p.layer(0).gain, -30.f), "Relative neutral code moved gain");
            send(p, 21, down);
            require(equal(p.layer(0).gain, -30.f - gainDetent), "First downward detent did not subtract one step");
            send(p, 21, up);
            require(equal(p.layer(0).gain, -30.f), "Opposite detent did not return to the software value");
            p.setMidiSelectedLayer(1);
            send(p, 21, up);
            require(equal(p.layer(1).gain, -15.f + gainDetent) && equal(p.layer(0).gain, -30.f),
                    "First upward detent missed the new selected layer or changed the previous one");
        }
        p.clearMidiLearn(gain);
        p.setMidiSelectedLayer(0);
    });

    suite.test("Absolute MIDI pickup rearms for layer, patch and program changes", [&] {
        reset();
        require(p.beginMidiLearn(pan, Encoding::absolute, Takeover::pickup), "Cannot learn selected pan pickup");
        send(p, 22, 10);
        send(p, 22, 20);
        require(equal(p.layer(0).pan, 0.f), "Controller below pan took over before crossing");
        send(p, 22, 100);
        require(equal(p.layer(0).pan, midiPan(100)), "Pickup crossing from below did not set pan");
        send(p, 22, 105);
        require(equal(p.layer(0).pan, midiPan(105)), "Pickup did not stay latched after crossing");

        p.setMidiSelectedLayer(1);
        send(p, 22, 100);
        require(equal(p.layer(1).pan, 0.f), "Changing layers retained the previous pickup latch");
        send(p, 22, 20);
        require(equal(p.layer(1).pan, midiPan(20)) && equal(p.layer(0).pan, midiPan(105)),
                "Pickup crossing from above failed or touched the other layer");
        p.setMidiSelectedLayer(0);
        p.setMidiSelectedLayer(1);
        send(p, 22, 100);
        require(equal(p.layer(1).pan, midiPan(20)), "Selection away and back retained the pickup latch");
        send(p, 22, 10);
        require(equal(p.layer(1).pan, midiPan(10)), "Pickup did not reacquire after returning to a layer");

        const auto& patches = p.patches();
        const auto replacement = std::find_if(patches.begin(), patches.end(), [&](const auto& candidate) {
            return candidate.available && &candidate != &patches[size_t(patch)];
        });
        require(replacement != patches.end() && p.assignPatch(1, int(std::distance(patches.begin(), replacement))),
                "Cannot replace the patch in the pickup fixture");
        send(p, 22, 110);
        require(equal(p.layer(1).pan, midiPan(10)), "Replacing a patch in place retained the pickup latch");
        send(p, 22, 5);
        require(equal(p.layer(1).pan, midiPan(5)), "Pickup did not reacquire after patch replacement");

        const juce::TemporaryFile program(juce::File::getCurrentWorkingDirectory().getChildFile("qnd-pickup.qndprogram"));
        require(p.saveProgram(program.getFile()) && p.loadProgram(program.getFile()), "Cannot reload pickup fixture");
        p.setMidiSelectedLayer(1);
        send(p, 22, 120);
        require(p.midiCCForTarget(pan) == 22 && equal(p.layer(1).pan, midiPan(5)),
                "Program reload lost the binding or retained the previous pickup latch");
        send(p, 22, 5);
        require(equal(p.layer(1).pan, midiPan(5)), "Matching the pan value failed to reacquire pickup");
        send(p, 22, 33);
        require(equal(p.layer(1).pan, midiPan(33)), "Pickup did not track after matching the pan value");
        p.clearMidiLearn(pan);
        p.setMidiSelectedLayer(0);
    });

    suite.test("Selected-layer MIDI consumes external CC and yields to fixed Learn", [&] {
        reset();
        p.setLayerGain(0, -27.f);
        send(p, 1, 37);
        require(p.modWheel() == 37, "Unassigned hardware CC1 did not reach performance modulation");
        require(p.beginMidiLearn(gain, Encoding::absolute, Takeover::pickup), "Cannot learn gain pickup on CC1");
        send(p, 1, 20);
        send(p, 1, 10);
        require(p.modWheel() == 37 && equal(p.layer(0).gain, -27.f),
                "Learn or pending pickup leaked to native modulation or moved gain");
        send(p, 1, 100);
        require(p.modWheel() == 37 && equal(p.layer(0).gain, midiGain(100)),
                "Accepted selected-layer CC did not exclusively adjust gain");
        p.setModWheel(55);
        performanceRender(p, 1);
        require(p.modWheel() == 55 && equal(p.layer(0).gain, midiGain(100)),
                "On-screen Mod gesture was captured by the selected-layer assignment");
        send(p, 64, 127);
        require(p.performancePedalValue(64) == 127, "An unrelated pedal CC stopped reaching performance input");

        p.setMidiSelectedLayer(1);
        p.setLayerGain(1, -27.f);
        require(p.beginMidiLearn(gain, Encoding::relative2, Takeover::jump), "Cannot replace the selected gain assignment");
        send(p, 74, 1);
        require(p.beginMidiLearn(fixedGain), "Cannot learn the original fixed layer gain");
        send(p, 74, 127);
        send(p, 74, 1);
        require(equal(p.layer(0).gain, midiGain(1)) && equal(p.layer(1).gain, -27.f),
                "A colliding selected-layer CC moved the layer despite fixed Learn precedence");
        p.clearMidiLearn(fixedGain);
        send(p, 74, 1);
        require(equal(p.layer(1).gain, -27.f + 66.f / 127.f),
                "Clearing fixed Learn did not reveal the existing selected binding");
        p.clearMidiLearn(gain);
        p.setMidiSelectedLayer(0);
    });

    suite.test("Selected-layer MIDI bindings follow the host session across program files", [&] {
        reset();
        const auto oldHostState = state(p);
        juce::MemoryBlock originalProgram;
        p.getProgramStateInformation(originalProgram);
        const juce::TemporaryFile program(juce::File::getCurrentWorkingDirectory().getChildFile("qnd-layer-midi.qndprogram"));
        require(p.saveProgram(program.getFile()), "Cannot save legacy selected-layer fixture");
        const auto originalFile = program.getFile().loadFileAsString();
        require(originalFile.isNotEmpty(), "Legacy selected-layer fixture was empty");
        require(p.beginMidiLearn(gain, Encoding::relative3, Takeover::jump), "Cannot learn recalled selected gain");
        send(p, 21, 17);
        require(p.beginMidiLearn(pan, Encoding::absolute, Takeover::pickup), "Cannot learn recalled selected pan");
        send(p, 22, 99);
        const auto saved = state(p);
        juce::MemoryBlock currentProgram;
        p.getProgramStateInformation(currentProgram);
        require(saved != oldHostState && currentProgram == originalProgram && p.saveProgram(program.getFile())
                && program.getFile().loadFileAsString() == originalFile, "Selected bindings leaked into shared program state");
        require(p.loadProgram(program.getFile()) && p.midiCCForTarget(gain) == 21 && p.midiCCForTarget(pan) == 22,
                "Loading a program replaced session-selected bindings");

        Processor recalled;
        recalled.setStateInformation(saved.getData(), int(saved.getSize()));
        recalled.prepareToPlay(48000, 256);
        recalled.setMidiSelectedLayer(0);
        require(recalled.midiCCForTarget(gain) == 21 && recalled.midiCCForTarget(pan) == 22,
                "Host recall lost selected-layer bindings");
        send(recalled, 21, 15);
        send(recalled, 22, 105);
        require(equal(recalled.layer(0).gain, -66.f / 127.f) && equal(recalled.layer(0).pan, 0.f),
                "Host recall changed relative encoding or skipped fresh pickup");
        send(recalled, 22, 20);
        require(equal(recalled.layer(0).pan, midiPan(20)), "Recalled pickup did not engage after crossing");

        p.setStateInformation(oldHostState.getData(), int(oldHostState.getSize()));
        require(p.midiCCForTarget(gain) == -1 && p.midiCCForTarget(pan) == -1 && state(p) == oldHostState,
                "Older host state retained newer bindings or changed during round-trip");
    });

    suite.test("MiniLab editing profiles use pickup and yield to explicit assignments", [&] {
        using qnd::midi::ControllerProfile;
        reset();
        require(p.midiControllerProfile() == ControllerProfile::miniLab3 && p.midiControllerProfileEnabled(),
                "A new session must start with the MkIII map enabled");
        const auto firstUse = state(p);
        const std::unique_ptr<juce::AudioProcessorEditor> editor(p.createEditor());
        auto* settings = performanceControl(*editor, "product.settings.panel");
        const auto click = [&](const char* id) {
            auto* button = dynamic_cast<juce::TextButton*>(performanceControl(*editor, id));
            require(button && button->isVisible() && bool(button->onClick), "Missing Settings switch action");
            button->onClick();
            return button;
        };
        click("product.settings");
        auto* mkIII = dynamic_cast<juce::TextButton*>(performanceControl(*editor, "settings.controller.mkiii"));
        require(settings && settings->isVisible() && mkIII && mkIII->getToggleState(),
                "Settings did not show the default MkIII map");
        p.setLayerGain(0, -27.f);
        send(p, 82, 10);
        require(equal(p.layer(0).gain, -27.f), "Default MkIII Volume jumped before pickup");
        send(p, 82, 100);
        require(equal(p.layer(0).gain, midiGain(100)), "Default MkIII Volume missed pickup");
        require(click("settings.controller.off")->getToggleState(), "Settings did not select Off");
        const auto lastDisposition = [&] {
            const auto debug = p.captureDebugState();
            const auto* events = debug.context["midiEvents"].getArray();
            require(events != nullptr && !events->isEmpty(), "Missing native MIDI dispatch witness");
            return events->getLast()["disposition"].toString();
        };
        send(p, 74, 20);
        require(lastDisposition() == "forwarded-before-layer-transform", "The inactive profile intercepted native Brightness");
        p.setLayerGain(0, -27.f);
        send(p, 17, 127);
        require(equal(p.layer(0).gain, -27.f), "An inactive profile captured hardware CC");
        require(click("settings.controller.mkii")->getToggleState()
                && p.midiControllerProfile() == ControllerProfile::miniLabMkII && p.midiControllerProfileEnabled(),
                "Settings did not activate the MkII mapping");
        send(p, 74, 20);
        require(lastDisposition() == "filtered-by-design", "Factory Cutoff duplicated the native Brightness CC");
        send(p, 17, 20);
        require(equal(p.layer(0).gain, -27.f), "MkII Volume jumped before pickup");
        send(p, 17, 100);
        require(equal(p.layer(0).gain, midiGain(100)), "MkII Volume missed pickup");
        const auto savedMkII = state(p);

        p.setMidiSelectedLayer(1);
        p.setLayerGain(1, -27.f);
        require(click("settings.controller.mkiii")->getToggleState()
                && p.midiControllerProfile() == ControllerProfile::miniLab3 && p.midiControllerProfileEnabled(),
                "Settings did not switch to the MkIII mapping");
        send(p, 82, 115);
        require(equal(p.layer(1).gain, -27.f), "MiniLab 3 Volume retained pickup from another profile or layer");
        send(p, 82, 23);
        require(equal(p.layer(1).gain, midiGain(23)) && equal(p.layer(0).gain, midiGain(100)),
                "MiniLab 3 Volume did not follow the selected layer");
        require(p.beginMidiLearn(pan, Encoding::relative2, Takeover::jump),
                "Cannot override a MiniLab factory CC");
        send(p, 82, 1);
        send(p, 82, 1);
        require(equal(p.layer(1).pan, 2.f / 127.f) && equal(p.layer(1).gain, midiGain(23)),
                "An explicitly learned CC also moved the factory parameter");
        const auto saved = state(p);
        require(click("settings.controller.off")->getToggleState() && !p.midiControllerProfileEnabled(),
                "Settings did not switch the stock map off");
        const auto savedOff = state(p);
        p.setStateInformation(saved.getData(), int(saved.getSize()));
        require(p.midiControllerProfile() == ControllerProfile::miniLab3 && p.midiControllerProfileEnabled(),
                "Host session did not recall the active controller profile");
        p.setStateInformation(savedMkII.getData(), int(savedMkII.getSize()));
        require(p.midiControllerProfile() == ControllerProfile::miniLabMkII && p.midiControllerProfileEnabled(),
                "Host session changed an existing MkII selection");
        p.setStateInformation(savedOff.getData(), int(savedOff.getSize()));
        require(p.midiControllerProfile() == ControllerProfile::miniLab3 && !p.midiControllerProfileEnabled(),
                "Host session re-enabled an explicitly disabled map");

        auto legacyXml = juce::AudioProcessor::getXmlFromBinary(firstUse.getData(), int(firstUse.getSize()));
        require(legacyXml && legacyXml->hasAttribute("controllerProfile") && legacyXml->hasAttribute("controllerProfileEnabled"),
                "A new session must save its default map explicitly");
        legacyXml->removeAttribute("controllerProfile");
        legacyXml->removeAttribute("controllerProfileEnabled");
        juce::MemoryBlock legacy;
        juce::AudioProcessor::copyXmlToBinary(*legacyXml, legacy);
        p.setStateInformation(legacy.getData(), int(legacy.getSize()));
        require(p.midiControllerProfile() == ControllerProfile::miniLabMkII && !p.midiControllerProfileEnabled(),
                "Older sessions without controller metadata must keep their map off");
        p.setStateInformation(firstUse.getData(), int(firstUse.getSize()));
        require(p.midiControllerProfile() == ControllerProfile::miniLab3 && p.midiControllerProfileEnabled(),
                "Host recall lost the new default map");
        p.setMidiSelectedLayer(0);
    });
}
