// SPDX-License-Identifier: AGPL-3.0-only
#include "DesignerRoster.h"

namespace {
void programPresetMidiPreview()
{
    using namespace qnd::presets;
    constexpr auto previous = MidiAction::previous, next = MidiAction::next;
    constexpr auto browseBank = MidiAction::browseBank, selectBank = MidiAction::selectBank;
    constexpr auto browsePreset = MidiAction::browsePreset, loadPreset = MidiAction::loadPreset;
    const auto number = [](MidiAction action) { return 80 + int(action); };
    auto processor = std::make_unique<P>();
    auto& p = *processor;
    p.prepareToPlay(48000,64);
    p.openPresetBrowser();
    p.selectPresetBank(Bank::designer);
    const auto factory = p.presetBrowserView();
    const auto factoryNames = qnd::test::designerRoster();
    check(factory && factory->rows.size() == factoryNames.size()
          && p.loadPreset(Bank::designer, factory->rows.front().id) == LoadResult::loaded, "Preset MIDI fixture did not load");
    cc(p, number(next), 127);
    pump();
    check(p.programName() == factoryNames.front(), "Unassigned CC stepped the preset");

    std::unique_ptr<juce::AudioProcessorEditor> editor(p.createEditorIfNeeded());
    auto* browser = find(*editor, "program.browser");
    auto* previousButton = dynamic_cast<juce::TextButton*>(find(*editor, "program.previous"));
    check(browser && !browser->isVisible() && previousButton
          && previousButton->getTooltip().contains("MIDI Learn"), "Missing preset Learn entry point");
    const auto originalProgram = xml(p);
    check(originalProgram != nullptr, "Preset fixture state is missing");
    for (const auto action : {previous, next, browseBank, selectBank, browsePreset, loadPreset}) {
        const int target = P::midiTargetPresetAction(action);
        check(p.beginMidiLearn(target), "Preset action did not arm for learning");
        cc(p, number(action), 127);
        pump();
        check(p.midiCCForTarget(target) == number(action) && p.programName() == factoryNames.front()
              && !browser->isVisible(), "Learning a navigation CC performed the action");
        cc(p, number(action), 0);
    }
    check(!find(*editor, "program.unsaved")->isVisible(), "Session navigation binding dirtied a saved program");
    const auto before = p.programGeneration();
    cc(p, number(next), 127);
    cc(p, number(next), 127);
    check(p.programGeneration() == before, "Preset loaded in the audio callback");
    pump();
    check(p.programName() == factoryNames[1] && p.programGeneration() == before + 1,
          "One press stepped more than one preset");
    cc(p, number(next), 127);
    pump();
    check(p.programName() == factoryNames[1], "A held preset CC retriggered navigation");
    cc(p, number(next), 0);
    const auto press = [&](MidiAction action) {
        cc(p, number(action), 127);
        cc(p, number(action), 0);
        pump();
    };
    press(previous);
    press(previous);
    check(p.programName() == "Unfinished Fantasy", "Previous preset did not wrap");

    cc(p, number(browseBank), 1);
    pump();
    auto view = p.presetBrowserView();
    check(view && view->bank == Bank::roadside && browser->isVisible() && p.programName() == "Unfinished Fantasy",
          "Bank turn failed to browse without changing the sounding program");
    press(loadPreset);
    check(p.programName() == "Unfinished Fantasy", "An unconfirmed bank changed the sounding program");
    press(selectBank);
    cc(p, number(browsePreset), 1);
    pump();
    auto* entries = dynamic_cast<juce::ListBox*>(find(*editor,"program.browser.entries"));
    check(entries && entries->getSelectedRow() == 0 && p.programName() == "Unfinished Fantasy",
          "Preset turn did not highlight without loading");
    cc(p, number(browsePreset), 127);
    pump();
    check(entries->getSelectedRow() == 9 && p.programName() == "Unfinished Fantasy",
          "Reverse encoder turn did not wrap the highlight");
    press(loadPreset);
    check(p.programName() == "Roadside Bureau 10 - Drums and Unheard Cues" && !browser->isVisible(),
          "Encoder press did not load the highlighted preset");

    editor.reset();
    press(next);
    check(p.programName() == "Roadside Bureau 01 - Rhythm and Keys", "Preset navigation requires an editor");
    check(p.beginMidiLearn(P::midiTargetPresetAction(browsePreset), qnd::midi::Encoding::relative1,
                           qnd::midi::Takeover::jump), "Alternate preset encoder format could not learn");
    cc(p, number(browsePreset), 65);
    const auto saved = state(p);
    auto reopened = std::make_unique<P>();
    reopened->setStateInformation(saved.getData(),int(saved.getSize()));
    reopened->prepareToPlay(48000,64);
    for (const auto action : {previous, next, browseBank, selectBank, browsePreset, loadPreset})
        check(reopened->midiCCForTarget(P::midiTargetPresetAction(action)) == number(action), "Session lost a navigation mapping");
    cc(*reopened, number(browsePreset), 63);
    pump();
    const auto alternate = reopened->presetBrowserView();
    check(alternate && alternate->highlighted == 9 && reopened->programName() == "Roadside Bureau 01 - Rhythm and Keys",
          "Session lost alternate encoder direction or applied the highlighted preset");
    cc(*reopened, number(previous), 127);
    pump();
    check(reopened->programName() == "Roadside Bureau 10 - Drums and Unheard Cues", "Session lost the active preset identity");

    const auto file = juce::File::getCurrentWorkingDirectory().getChildFile("navigation-fixture.qndprogram");
    check(p.saveProgram(file) && !file.loadFileAsString().contains("presetNavigation"), "Program file contains session bindings");
    check(p.loadProgram(file) && p.midiCCForTarget(P::midiTargetPresetAction(next)) == number(next),
          "Program-file restore discarded the session binding");
    check(file.deleteFile(), "Could not remove generated navigation fixture");

    originalProgram->removeAttribute("presetNavigationVersion");
    originalProgram->removeAttribute("presetNavigationBank");
    originalProgram->removeAttribute("presetNavigationId");
    restore(p, *originalProgram);
    cc(p, number(next), 127);
    pump();
    check(p.programName() == factoryNames.front() && p.midiCCForTarget(P::midiTargetPresetAction(next)) == -1,
          "Legacy session inherited a navigation binding");
    std::cout << "PASS preset MIDI Learn, press edges, browse and confirm, wrap, editor-free dispatch, and session recall\n";
}

void programSaveFilesCheck()
{
    using Result = P::ProgramSaveResult;
    const juce::TemporaryFile preset(".qndprogram");
    const auto& file = preset.getFile();
    auto writer = std::make_unique<P>();
    writer->newProgram();
    const auto generation = writer->programGeneration();
    check(writer->saveUserPresetAs(file, "User fixture", generation) == Result::saved
          && writer->programGeneration() == generation && !writer->isProgramDirty(),
          "Saving a new User preset reloaded it or left it dirty");

    auto reader = std::make_unique<P>();
    check(reader->loadProgram(file, true), "Cannot load User fixture");
    reader->setProgramName("Project edits");
    const auto project = state(*reader);
    auto reopened = std::make_unique<P>();
    reopened->setStateInformation(project.getData(), int(project.getSize()));
    check(reopened->isProgramDirty() && reopened->programName() == "Project edits"
          && reopened->saveCurrentUserPreset() == Result::saved && !reopened->isProgramDirty(),
          "Host round-trip lost the User preset or its dirty baseline");

    const auto currentFile = file.loadFileAsString();
    writer->setProgramName("Stale edits");
    check(writer->saveCurrentUserPreset() == Result::fileChanged && writer->isProgramDirty()
          && file.loadFileAsString() == currentFile, "Stale writer overwrote the User preset");
    check(writer->saveUserPresetAs(file, "Duplicate", generation) == Result::alreadyExists
          && file.loadFileAsString() == currentFile, "Save As overwrote an existing preset");
}

void programPresetPreview()
{
    programSaveFilesCheck();
    auto processor = std::make_unique<P>();
    processor->newProgram();
    std::unique_ptr<juce::AudioProcessorEditor> editor(processor->createEditorIfNeeded());
    const auto button = [&](const char* id) {
        auto* result = dynamic_cast<juce::TextButton*>(find(*editor,id));
        check(result != nullptr, "Preset action missing");
        return result;
    };
    auto* browser = find(*editor,"program.browser");
    auto* name = dynamic_cast<juce::TextEditor*>(find(*editor,"program.name"));
    auto* dirty = find(*editor,"program.unsaved");
    auto* library = dynamic_cast<juce::ComboBox*>(find(*editor,"program.browser.library"));
    auto* list = dynamic_cast<juce::ListBox*>(find(*editor,"program.browser.entries"));
    check(browser && !browser->isVisible() && name && dirty && !dirty->isVisible()
          && library && list && list->getModel(), "Preset browser components are not ready");
    auto* open = button("program.presets");
    auto* save = button("program.save");
    auto* previous = button("program.previous");
    auto* next = button("program.next");
    check(save->getButtonText().isEmpty() && save->getTitle() == "Save program",
          "Save pictogram must retain its accessible name");
    auto* savePanel = find(*editor, "program.save.panel");
    auto* saveName = dynamic_cast<juce::TextEditor*>(find(*editor, "program.save.name"));
    auto* includeNote = dynamic_cast<juce::ToggleButton*>(find(*editor, "program.save.includePlayingNote"));
    auto* saveNote = dynamic_cast<juce::TextEditor*>(find(*editor, "program.save.playingNote"));
    check(savePanel && saveName && includeNote && saveNote && !savePanel->isVisible(), "Save panel components are not ready");
    const auto initial = state(*processor);
    save->onClick();
    check(savePanel->isVisible() && saveName->getText() == "Init"
          && saveName->getHighlightedRegion().getLength() == 4, "First save must select the current name");
    check(!includeNote->getToggleState() && !saveNote->isVisible(), "Init unexpectedly opts into a note");
    includeNote->setToggleState(true, juce::sendNotificationSync);
    check(saveNote->isVisible(), "Checking the custom note must reveal the draft");
    saveNote->setText("Cancelled note", false);
    saveName->setText("Cancelled preset", false);
    saveName->onEscapeKey();
    check(!savePanel->isVisible() && state(*processor) == initial && !dirty->isVisible(),
          "Cancelling a first save changed the program");
    check(previous->getTitle() == "Previous preset" && next->getTitle() == "Next preset",
          "Inset navigation must retain accessible names");

    for (const auto& size : {juce::Point<int>(1340,940), juce::Point<int>(1180,1200)}) {
        editor->setSize(size.x,size.y);
        const auto field = name->getBounds();
        const auto viewport = name->getBorder().subtractedFrom(field);
        check(field.contains(previous->getBounds()) && field.contains(next->getBounds())
              && field.contains(dirty->getBounds()) && viewport.getWidth() >= 100
              && previous->getRight() <= viewport.getX() && viewport.getRight() <= dirty->getX()
              && dirty->getRight() <= next->getX() && field.getRight() <= open->getX()
              && open->getRight() <= save->getX(), "Preset text, marker and insets overlap");
        check(editor->getLocalBounds().contains(browser->getBounds())
              && browser->getY() > open->getBottom() && browser->getRight() <= open->getRight(),
              "Preset browser does not fit below its action");
        if (size.x == 1340)
            snapshot(*editor, "qnd-panel-frames-init");
    }

    using qnd::presets::Bank;
    const auto startup = xml(*processor);
    const auto factoryNames = qnd::test::designerRoster();
    const auto checkDesigner = [&](const char* expected) {
        const auto view = processor->presetBrowserView();
        check(view && view->activeBank == Bank::designer && processor->programName() == expected
              && processor->masterGain() == -24.f && processor->masterAmp() == 24.f,
              "Designer arrow did not load the expected preset and master baseline");
    };
    next->onClick();
    check(processor->programName() == factoryNames.front(), "Designer Next did not start at the first preset");
    next->onClick();
    check(processor->programName() == factoryNames[1], "The merged bank did not advance");
    next->onClick();
    check(processor->programName() == factoryNames[2], "The merged bank did not advance a second time");
    restore(*processor, *startup);
    previous->onClick();
    checkDesigner("Unfinished Fantasy");
    const auto designerSaved = state(*processor);
    restore(*processor, *startup);
    previous->onClick();
    checkDesigner("Unfinished Fantasy");
    processor->setStateInformation(designerSaved.getData(), int(designerSaved.getSize()));
    next->onClick();
    check(processor->programName() == factoryNames.front(), "The merged bank did not wrap after session recall");
    open->onClick();
    auto* designer = button("program.browser.designer");
    check(browser->isVisible() && designer->getToggleState()
          && list->getModel()->getNumRows() == int(factoryNames.size()),
          "Designer browser does not expose the combined bank");
    open->onClick();
    restore(*processor, *startup);
    pump();

    const auto original = state(*processor);
    open->onClick();
    check(browser->isVisible(), "Preset browser did not open");
    library->setSelectedId(2,juce::sendNotificationSync);
    check(state(*processor) == original, "Browsing the User library changed the program");
    library->setSelectedId(1,juce::sendNotificationSync);
    designer->onClick();
    auto* model = list->getModel();
    check(model->getNumRows() == int(factoryNames.size()), "Factory preset resource count");
    for (size_t i = 0; i < factoryNames.size(); ++i)
        check(model->getNameForRow(int(i)) == factoryNames[i], "Factory preset resource order");
    snapshot(*editor, "qnd-factory-presets");
    list->selectRow(1);
    check(state(*processor) == original, "Highlighting a preset prematurely restored it");
    list->selectRow(0);
    model->returnKeyPressed(0);
    check(!browser->isVisible() && processor->programName() == factoryNames.front()
          && !dirty->isVisible(), "Selecting a factory preset did not restore it cleanly");
    save->onClick();
    check(savePanel->isVisible() && saveName->getText() == factoryNames.front()
          && includeNote->getToggleState() && saveNote->isVisible() && saveNote->getText().isNotEmpty(),
          "Factory save must create a separate User preset");
    button("program.save.cancel")->onClick();
    for (size_t i = factoryNames.size(); i > 1; --i) {
        previous->onClick();
        check(processor->programName() == factoryNames[i - 1], "Factory Previous did not load in order");
    }
    check(processor->programName() == factoryNames[1], "Factory navigation did not reach the second program");
    previous->onClick();
    check(processor->programName() == factoryNames.front(), "Factory navigation did not reach the first program");
    previous->onClick();
    check(processor->programName() == factoryNames.back(), "Factory Previous did not wrap");

    name->setText("Unsaved test edit",false);
    name->onTextChange();
    check(dirty->isVisible(), "Program edit did not set the unsaved marker");
    next->onClick();
    check(processor->programName() == factoryNames.front() && !dirty->isVisible(),
          "Next did not wrap and discard unsaved edits");

    open->onClick();
    button("program.browser.roadside")->onClick();
    check(model->getNumRows() == 10
          && model->getNameForRow(0) == "Roadside Bureau 01 - Rhythm and Keys"
          && model->getNameForRow(9) == "Roadside Bureau 10 - Drums and Unheard Cues",
          "Embedded Roadside Bureau bank could not be indexed");
    check(processor->programName() == factoryNames.front(), "Switching preset banks loaded a program");
    snapshot(*editor,"program-presets-tall");
    list->selectRow(0);
    model->listBoxItemClicked(0,clickAt(*list));
    auto* playingNote = dynamic_cast<juce::TextEditor*>(find(*editor, "program.browser.note.body"));
    check(processor->programName() == factoryNames.front() && playingNote
          && playingNote->getText().contains("acoustic bass groove"),
          "Highlighting a Roadside preset did not show its note without loading");
    model->listBoxItemDoubleClicked(0,clickAt(*list));
    check(processor->programName() == "Roadside Bureau 01 - Rhythm and Keys",
          "Roadside preset did not restore through the browser");
    for (int program = 2; program <= 10; ++program) {
        next->onClick();
        check(processor->programName().startsWith("Roadside Bureau " + juce::String(program).paddedLeft('0',2)),
              "Roadside preset did not restore in manifest order");
    }
    next->onClick();
    check(processor->programName() == "Roadside Bureau 01 - Rhythm and Keys",
          "Roadside next did not wrap in the loaded bank");
    previous->onClick();
    check(processor->programName() == "Roadside Bureau 10 - Drums and Unheard Cues",
          "Roadside previous did not wrap in the loaded bank");
    next->onClick();
    for (int layer = 0; layer < P::layerCount; ++layer)
        check(processor->layer(layer).patch >= 0, "Roadside preview did not populate all eight layers");
    processor->setMasterEffect(0,P::boundedShimmer);
    processor->setMasterEffect(1,P::canvasRoom2);
    processor->setMasterEffect(2,P::off);
    processor->setMasterEffect(3,P::fetCompressor);
    check(processor->setMasterRackControlForProgram(processor->programGeneration(),1,0,1.f),
          "Roadside preview could not bypass the second effect");
    editor->setSize(1340,940);
    pump();
    snapshot(*editor,"qnd-noritake-roadside");

    // Use one verified editable envelope control at every slot so the eight
    // grip colours can be compared at the same position and illumination.
    const auto first = std::find_if(processor->patches().begin(),processor->patches().end(),
                                   [](const auto& patch){ return patch.available; });
    check(first != processor->patches().end(), "Grip preview has no playable patch");
    const int patch = int(std::distance(processor->patches().begin(),first));
    for (int i = 0; i < P::layerCount; ++i)
        check(processor->assignPatch(i,patch), "Grip preview could not fill a layer");
    processor->prepareToPlay(48000,64);
    const auto profile = processor->patchControlProfile(0);
    int control = 0;
    while (control < int(qnd::patchControlCount)
           && (!qnd::patchControlEditable(profile,size_t(control))
               || (profile.controls[size_t(control)].canonical >= 0
                   && profile.controls[size_t(control)].canonical != control)))
        ++control;
    check(control < int(qnd::patchControlCount), "Grip preview has no editable control");
    const auto sliderId = "layer.selected.shape."+juce::String(qnd::patchControlIds[size_t(control)]);
    auto* cell = find(*editor,sliderId+".cell");
    auto* slider = dynamic_cast<juce::Slider*>(find(*editor,sliderId));
    check(cell && slider, "Layer grip missing");
    const auto area = editor->getLocalArea(cell,cell->getLocalBounds());
    const int tileWidth = area.getWidth()*2, tileHeight = area.getHeight()*2+32;
    juce::Image sheet(juce::Image::RGB,tileWidth*4,tileHeight*2,true,juce::SoftwareImageType{});
    {
        juce::Graphics g(sheet);
        g.fillAll(juce::Colour(0xff141516));
        g.setFont(17.f);
        for (int i = 0; i < P::layerCount; ++i) {
            auto* row = find(*editor,"layer."+juce::String(i+1));
            check(row != nullptr,"Layer row missing");
            row->mouseDown(clickAt(*row));
            check(slider->isEnabled() && int(slider->getProperties()["qnd.noritakeLayer"]) == i,
                  "Grip colour did not follow selected layer");
            if (i == 6)
                snapshot(*editor, "qnd-panel-frames-layer-07");
            const auto tile = editor->createComponentSnapshot(area,true,2.f);
            const int x = (i%4)*tileWidth, y = (i/4)*tileHeight;
            g.setColour(juce::Colour(0xffe6e2d9));
            g.drawText("Layer "+juce::String(i+1).paddedLeft('0',2),
                       juce::Rectangle<int>(x,y,tileWidth,30),juce::Justification::centred);
            g.drawImageAt(tile,x,y+32);
        }
    }
    auto directory = juce::File::getCurrentWorkingDirectory().getChildFile("shimmer-control-ui");
    auto file = directory.getChildFile("qnd-layer-grip-colours.png");
    juce::PNGImageFormat png;
    juce::MemoryOutputStream bytes;
    check(sheet.getPixelAt(0,0) == juce::Colour(0xff141516) && png.writeImageToStream(sheet,bytes)
          && file.replaceWithData(bytes.getData(),bytes.getDataSize()), "Grip colours snapshot failed");

    auto* firstRow = find(*editor, "layer.1");
    check(firstRow != nullptr, "First layer row missing");
    firstRow->mouseDown(clickAt(*firstRow));
    juce::Image stops(juce::Image::RGB, tileWidth * 2, tileHeight * 2, true, juce::SoftwareImageType{});
    juce::Graphics g(stops);
    g.fillAll(juce::Colour(0xff141516));
    g.setColour(juce::Colour(0xffe6e2d9));
    g.setFont(17.f);
    for (int row = 0; row < 2; ++row) {
        const bool minimumSize = row == 0;
        editor->setSize(minimumSize ? 1180 : 1340, minimumSize ? 900 : 940);
        const auto cellArea = editor->getLocalArea(cell, cell->getLocalBounds());
        for (int column = 0; column < 2; ++column) {
            const bool low = column == 0;
            const auto value = low ? slider->getMinimum() : slider->getMaximum();
            slider->setValue(value, juce::sendNotificationSync);
            check(std::abs(processor->layer(0).shape.values[size_t(control)] - value) < .0001,
                  "Envelope fader did not reach its existing endpoint");
            const auto tile = editor->createComponentSnapshot(cellArea, true, 2.f);
            const int x = column * tileWidth, y = row * tileHeight;
            g.drawText(juce::String(minimumSize ? "Minimum size" : "Normal size") + (low ? " / Low" : " / High"),
                       juce::Rectangle<int>(x, y, tileWidth, 30), juce::Justification::centred);
            g.drawImageAt(tile, x + (tileWidth - tile.getWidth()) / 2, y + 32);
        }
    }
    juce::MemoryOutputStream stopBytes;
    check(png.writeImageToStream(stops, stopBytes)
          && directory.getChildFile("qnd-layer-fader-stops.png").replaceWithData(stopBytes.getData(),
                                                                             stopBytes.getDataSize()),
          "Layer fader stops snapshot failed");
    std::cout << "PASS " << factoryNames.size()
              << " Designer and 10 Roadside programs, navigation, unsaved edits, and envelope endpoints\n";
    programPresetMidiPreview();
}
}
