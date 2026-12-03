#include "Gm98Volume.h"
#include "GeneratedLibrary.h"
#include "DebugReport.h"
#include "PluginProcessor.h"
#include "PatchControls.h"
#include QND_GM98_TEST_SOURCE
#include <chrono>
#include <functional>
#include <iostream>
#include <vector>

// Exercise real generated-adapter voices with constant, locally authored PCM.
// These are model/lifecycle tests, not original-engine audio parity fixtures.
using namespace gehenna::adel;
using namespace gehenna::adel::backends;
namespace {
void check(bool ok, const char* reason) { if (!ok) throw std::runtime_error(reason); }
RenderEvent midi(unsigned status, unsigned a, unsigned b) {
    RenderEvent e{}; e.type=EventType::midi1; e.midiSize=3;
    e.midi[0]=std::uint8_t(status);e.midi[1]=std::uint8_t(a);e.midi[2]=std::uint8_t(b);return e;
}
DlsBank fixture(bool inherited=false) {
    DlsBank bank; DlsWave wave;wave.points.assign(1024,.25f);wave.sampleRate=48000;
    wave.parameters.hasLoop=true;wave.parameters.loopLength=1023;
    bank.waves.push_back(std::move(wave));
    DlsInstrument instrument;DlsRegion region;
    Envelope envelope;envelope.attackSeconds=0;envelope.decaySeconds=4;
    envelope.releaseSeconds=2;envelope.sustain=.75f;
    envelope.attackSet=envelope.decaySet=envelope.releaseSet=envelope.sustainSet=true;
    if(inherited)instrument.envelope=envelope;else region.envelope=envelope;
    instrument.regions.push_back(region);bank.instruments.push_back(instrument);return bank;
}
std::vector<float> render(Gm98Engine& engine,int count,std::span<const RenderEvent> events={}) {
    std::vector<float> left(std::size_t(count),0),right(std::size_t(count),0);
    check(engine.render({left,right,events})==RenderStatus::ok,"Render failed");
    for(auto sample:left)check(std::isfinite(sample),"Nonfinite envelope output");return left;
}
std::vector<float> note(Gm98Engine& engine,int count) {
    const auto on=midi(0x90,60,127);return render(engine,count,std::span(&on,1));
}
void event(Gm98Engine& engine,RenderEvent e) {render(engine,1,std::span(&e,1));}
void silent(const std::vector<float>& audio) {
    check(std::all_of(audio.begin(),audio.end(),[](float s){return s==0;}),"Completed voice revived");
}

std::vector<float> generatedOrchestraHit(const qnd::GeneratedLibrary& library)
{
    const auto& zone = library.patches.front().zones.front();
    const auto& asset = library.assets[zone.asset];
    check(asset.pcm.getNumChannels() == 1, "The native pilot requires a mono wave");
    DlsWave wave;
    const auto* points = asset.pcm.getReadPointer(0);
    wave.points.assign(points, points + asset.pcm.getNumSamples());
    wave.sampleRate = uint32_t(asset.sampleRate);
    wave.parameters.unityNote = uint16_t(zone.rootKey);
    wave.parameters.fineTune = int16_t(zone.tuneCents);
    wave.parameters.hasLoop = zone.loopEnd != 0;
    wave.parameters.loopStart = uint32_t(zone.loopStart);
    wave.parameters.loopLength = uint32_t(zone.loopEnd - zone.loopStart);

    DlsRegion region;
    region.keyLow = uint8_t(zone.keyLow);
    region.keyHigh = uint8_t(zone.keyHigh);
    region.velocityLow = uint8_t(zone.velocityLow);
    region.velocityHigh = uint8_t(zone.velocityHigh);
    region.parameters = wave.parameters;
    DlsInstrument instrument;
    instrument.program = 55;
    instrument.regions.push_back(region);

    // The exact 15 instrument-articulation connections from this patch.
    // Feed the existing decoder so its TVA, pitch and unsupported routes stay intact.
    constexpr int32_t connections[][5] {
        {0,0,260,0,-35106105}, {0,0,261,0,-124646522}, {1,0,3,0,131072},
        {1,129,3,0,3093299}, {0,0,518,0,-705101824}, {0,0,519,0,309264384},
        {0,0,520,0,0}, {0,0,522,0,0}, {0,0,521,0,66715648}, {3,0,519,0,-314572800},
        {0,0,778,0,INT32_MIN}, {0,0,779,0,INT32_MIN}, {0,0,780,0,0},
        {0,0,782,0,0}, {0,0,781,0,INT32_MIN},
    };
    std::vector<std::byte> bytes;
    const auto littleEndian = [&bytes](uint32_t value, unsigned count) {
        for (unsigned i = 0; i < count; ++i)
            bytes.push_back(std::byte((value >> (8 * i)) & 255U));
    };
    littleEndian(8, 4);
    littleEndian(std::size(connections), 4);
    for (const auto& row : connections) {
        for (int i = 0; i < 4; ++i)
            littleEndian(uint32_t(row[i]), 2);
        littleEndian(uint32_t(row[4]), 4);
    }
    applyArticulationChunk(bytes, {0, 0, 0, bytes.size(), false}, instrument.envelope);
    DlsBank bank;
    bank.waves.push_back(std::move(wave));
    bank.instruments.push_back(std::move(instrument));
    Gm98Engine engine(bank, 48000);
    const auto profile = engine.patchControlProfile(0, 6, 55);
    for (size_t i = 0; i < 3; ++i)
        check(profile.controls[i].enabled(), "Generated wave lost a verified TVA control");
    for (size_t i = 3; i < qnd::patchControlCount; ++i)
        check(!profile.controls[i].enabled(), "Generated wave enabled unsupported TVF");
    event(engine, midi(0xb0, 32, 6));
    event(engine, midi(0xc0, 55, 0));
    const auto on = midi(0x90, 68, 100);
    auto played = render(engine, 12000, std::span(&on, 1));
    check(std::any_of(played.begin(), played.end(), [](float sample) { return sample > .01f; }),
          "Generated sample did not play through the existing GM98 voice");
    event(engine, midi(0x80, 68, 0));
    render(engine, 144000);
    silent(render(engine, 256));
    return played;
}

void selectLedger(const juce::File& folder, const char* name)
{
    juce::MemoryBlock bytes;
    check(folder.getChildFile(name).loadFileAsData(bytes)
              && folder.getChildFile("sample-ledger.json").replaceWithData(bytes.getData(), bytes.getSize()),
          "Cannot select the isolated ledger fixture");
}

void generatedMedia(const juce::File& root)
{
    const std::array<std::string, 1> ids {"microsoft.gm98.msb000.pc056"};
    const auto active = root.getChildFile("original");
    selectLedger(active, "initial-ledger.json");
    const auto before = qnd::loadGeneratedLibrary(active, ids);
    selectLedger(active, "replacement-ledger.json");
    const auto after = qnd::loadGeneratedLibrary(active, ids);
    check(before.library && after.library, (before.problem + " " + after.problem).toRawUTF8());
    const auto& first = before.library->assets.front();
    const auto& second = after.library->assets.front();
    check(first.sampleRate == 22050 && second.sampleRate == 44100 && first.sha256 != second.sha256,
          "Replacement SHA or actual sample rate was lost");
    check(first.pcm.getMagnitude(0, first.pcm.getNumSamples()) > 1.f,
          "Loader clamped finite PCM above unity");
    check(before.library->patches.front().id == ids.front()
              && after.library->patches.front().id == ids.front(),
          "Generated media changed a stable patch ID");
    check(before.library->patches.front().zones.front().loopStart == 13377
              && before.library->patches.front().zones.front().loopEnd == 15391,
          "Generated media changed the exclusive loop coordinates");

    const auto a = generatedOrchestraHit(*before.library);
    const auto b = generatedOrchestraHit(*after.library);
    const auto crossings = [](const auto& samples) {
        int count = 0;
        for (size_t i = 2048; i < 10000; ++i)
            if (samples[i - 1] <= 0 && samples[i] > 0) ++count;
        return count;
    };
    check(std::abs(crossings(b) - 2 * crossings(a)) <= 2 && crossings(a) > 10,
          "Native voice ignored the decoded source rate");
    check(a == generatedOrchestraHit(*before.library),
          "A replacement load changed the existing immutable snapshot");

    for (const auto* faulty : {"no-ledger","bad-hash","torn-metadata","bad-loop",
                                "bad-reference","escaped-path","missing-wave", "duplicate-id",
                                "nonfinite", "missing-patch", "trailing-json"}) {
        const auto rejected = qnd::loadGeneratedLibrary(root.getChildFile(faulty), ids);
        check(!rejected.library && rejected.problem.contains("reload QnD"), faulty);
    }
    selectLedger(active, "invalid-ledger.json");
    check(!qnd::loadGeneratedLibrary(active, ids).library, "Broken current ledger admitted partial media");
    selectLedger(active, "replacement-ledger.json");
    const auto restored = qnd::loadGeneratedLibrary(active, ids);
    check(restored.library && generatedOrchestraHit(*restored.library) == b,
          "Reload after repair changed the generated sound");
    std::cout << "  Rates " << first.sampleRate << " / " << second.sampleRate
              << ", positive zero crossings " << crossings(a) << " / " << crossings(b) << '\n';
}

std::vector<float> renderProcessor(qnd::Processor& processor, int key, int velocity)
{
    std::vector<float> output;
    juce::AudioBuffer<float> audio(2, 256);
    juce::MidiBuffer notes;
    for (int block = 0; block < 48; ++block) {
        for (int channel = 0; channel < 2; ++channel)
            std::fill_n(audio.getWritePointer(channel), 256, .25f);
        if (block == 0) {
            notes.addEvent(juce::MidiMessage::controllerEvent(1, 64, 127), 0);
            notes.addEvent(juce::MidiMessage::noteOn(1, key, uint8_t(velocity)), 1);
        }
        if (block == 12) notes.addEvent(juce::MidiMessage::noteOff(1, key), 0);
        if (block == 20) notes.addEvent(juce::MidiMessage::controllerEvent(1, 64, 0), 0);
        processor.processBlock(audio, notes);
        check(notes.isEmpty(), "Unexpected MIDI output");
        for (int channel = 0; channel < 2; ++channel) {
            const auto* start = audio.getReadPointer(channel);
            output.insert(output.end(), start, start + 256);
        }
    }
    check(std::all_of(output.begin(), output.end(), [](float x) { return std::isfinite(x); }),
          "Non-finite rendered output");
    return output;
}

void compareGm98ControlProfiles(const juce::File& folder, const juce::File& oldMedia)
{
    const auto asPath = [](const juce::File& file) {
        return std::filesystem::u8path(file.getFullPathName().toStdString());
    };
    qnd::BackendLibrary generated(std::optional{asPath(folder)});
    qnd::BackendLibrary reference;
    check(generated.generatedMediaReady() && reference.load(asPath(oldMedia)), "Profile reference setup failed");
    size_t compared = 0;
    for (size_t i = 0; i < generated.patches().size(); ++i) {
        const auto& patch = generated.patches()[i];
        if (!patch.available) continue;
        check(reference.patches().at(i).id == patch.id, "Patch identity order changed");
        const auto prior = reference.createEngine(i, 48000, 256);
        const auto current = generated.createEngine(i, 48000, 256);
        check(prior && current, "Exact GM98 patch engine is missing");
        const auto& expected = prior->patchControlProfile().controls;
        const auto& actual = current->patchControlProfile().controls;
        for (size_t c = 0; c < expected.size(); ++c) {
            const auto& a = expected[c];
            const auto& b = actual[c];
            check(a.availability == b.availability && a.minimum == b.minimum && a.maximum == b.maximum
                      && a.canonical == b.canonical && a.targets.size() == b.targets.size(),
                  "Generated patch changed a control profile");
            for (size_t t = 0; t < a.targets.size(); ++t) {
                const auto& x = a.targets[t];
                const auto& y = b.targets[t];
                check(x.partial == y.partial && x.keyLow == y.keyLow && x.keyHigh == y.keyHigh
                          && x.velocityLow == y.velocityLow && x.velocityHigh == y.velocityHigh
                          && x.originalValues == y.originalValues,
                      "Generated patch changed a native articulation target");
            }
        }
        ++compared;
    }
    check(compared == 235, "Incomplete full-bank control comparison");
    std::cout << "  Matched all " << compared << " existing GM98 control profiles\n";
}

void generatedProcessor(const juce::File& folder, const juce::File& oldMedia)
{
    using qnd::Processor;
    juce::ScopedJuceInitialiser_GUI init;
    check(folder.getChildFile("fixture-receipt.json").existsAsFile(), "Expected isolated generated bank");
    check(oldMedia.getChildFile("gm16.dls").existsAsFile(), "Missing stale legacy media witness");
    selectLedger(folder, "original-ledger.json");
    compareGm98ControlProfiles(folder, oldMedia);
    auto first = std::make_unique<Processor>();
    check(first->generatedMediaMode() && !first->generatedMediaRecovery()
              && first->activeMediaFolder() == folder, first->libraryStatus().toRawUTF8());
    check(std::count_if(first->patches().begin(), first->patches().end(), [](const auto& p) {
              return p.available;
          }) == 235, "Generated mode did not admit the exact GM98 roster");
    check(std::all_of(first->patches().begin(), first->patches().end(), [](const auto& p) {
              return bool(p.available) == p.id.starts_with("microsoft.gm98.");
          }), "Generated mode admitted an unexpected exact ID");
    const auto patchIndex = [&](const char* id) {
        const auto& patches = first->patches();
        const auto found = std::ranges::find(patches, id, &qnd::Patch::id);
        check(found != patches.end(), "Missing exact test patch");
        return int(found - patches.begin());
    };
    const auto audible = [](const auto& audio) {
        return std::any_of(audio.begin(), audio.end(), [](float x) { return std::abs(x) > .00001f; });
    };
    first->prepareToPlay(48000, 256);
    check(first->layer(0).patch == patchIndex("microsoft.gm98.msb000.pc001"), "Cold generated startup piano missing");
    check(audible(renderProcessor(*first, 60, 100)), "Cold generated startup piano is silent");
    for (const auto* exact : {"microsoft.gm98.msb008.pc001", "microsoft.gm98.msb000.pc025",
                              "microsoft.gm98.msb000.pc034", "microsoft.gm98.msb000.pc049",
                              "microsoft.gm98.drums.pc001"}) {
        check(first->assignPatch(0, patchIndex(exact)), "Cannot assign an exact generated ID");
        check(audible(renderProcessor(*first, first->patches()[size_t(first->layer(0).patch)].object
                      == qnd::PatchObject::drumKit ? 38 : 60, 100)), exact);
    }

    const auto hit = patchIndex("microsoft.gm98.msb000.pc056");
    check(first->assignPatch(0, hit), "Cannot assign generated Orchestra Hit");
    first->setPatchControl(0, 0, .25f);
    first->setMasterEffect(0, Processor::canvasDelay);
    first->setMasterAmount(0, .6f);
    first->setMasterEffect(1, Processor::fetCompressor);
    first->setMasterAmount(1, .75f);
    juce::MemoryBlock saved;
    first->getStateInformation(saved);
    auto xml = juce::AudioProcessor::getXmlFromBinary(saved.getData(), int(saved.getSize()));
    check(xml && !xml->hasAttribute("mediaFolder"), "Generated state serialized a machine path");
    xml->setAttribute("mediaFolder", oldMedia.getFullPathName());
    juce::AudioProcessor::copyXmlToBinary(*xml, saved);
    const auto recall = [&saved](Processor& processor, double rate) {
        processor.setStateInformation(saved.getData(), int(saved.getSize()));
        processor.prepareToPlay(rate, 256);
    };
    const auto sameState = [hit](const Processor& processor) {
        check(processor.layer(0).patch == hit && processor.layer(0).shape.values[0] == .25f
                  && processor.masterEffect(0) == Processor::canvasDelay
                  && processor.masterEffect(1) == Processor::fetCompressor,
              "Saved patch, TVA or master rack changed");
    };
    recall(*first, 48000);
    sameState(*first);
    const auto a = renderProcessor(*first, 68, 100);
    check(audible(a), "Original generated snapshot did not play");
    selectLedger(folder, "replacement-ledger.json");
    first->newProgram();
    recall(*first, 48000);
    check(renderProcessor(*first, 68, 100) == a, "Existing instance reread the ledger");
    first.reset();

    auto changed = std::make_unique<Processor>();
    recall(*changed, 48000);
    sameState(*changed);
    const auto b = renderProcessor(*changed, 68, 100);
    check(audible(b) && a != b, "Reopened instance did not use the replacement");
    check(changed->activeMediaFolder() == folder, "Saved legacy path remounted the new instance");
    changed.reset();

    selectLedger(folder, "invalid-ledger.json");
    auto recovering = std::make_unique<Processor>();
    recall(*recovering, 44100);
    sameState(*recovering);
    check(recovering->generatedMediaRecovery() && recovering->activeMediaFolder() == folder
              && recovering->libraryStatus().contains("reload QnD"), "Cold invalid library failed recovery");
    check(!recovering->loadMediaFolder(oldMedia), "Recovery accepted a live legacy remount");
    auto editor = std::unique_ptr<juce::AudioProcessorEditor>(recovering->createEditor());
    const auto* notice = dynamic_cast<juce::Label*>(editor->findChildWithID("program.status"));
    check(notice && notice->getText().contains("Settings") && notice->getText().contains("reload QnD"),
          "Recovery notice does not point to Settings and reload");
    const auto* settings = dynamic_cast<const juce::TextButton*>(editor->findChildWithID("product.settings"));
    check(settings && settings->isVisible() && settings->isEnabled() && bool(settings->onClick),
          "Settings action missing in library recovery");
    editor.reset();
    silent(renderProcessor(*recovering, 68, 100));
    const auto levels = recovering->takeConsoleLevels();
    check(levels.rmsDb == std::array{qnd::consoleSilenceDbFS, qnd::consoleSilenceDbFS}
              && levels.samplePeak == std::array{0.f, 0.f} && levels.liveReductionDb == 0.f
              && recovering->outputPeak() == 0.f && recovering->masterFetReduction(1) == 0.f,
          "Recovery exposed nonzero meter or FET telemetry");
    check(folder.getChildFile("sample-ledger.json").deleteFile(), "Cannot simulate missing pilot ledger");
    auto missing = std::make_unique<Processor>();
    recall(*missing, 48000);
    check(missing->generatedMediaRecovery(), "Missing ledger did not enter generated recovery");
    silent(renderProcessor(*missing, 68, 100));
    missing.reset();
    selectLedger(folder, "replacement-ledger.json");
    recall(*recovering, 48000);
    silent(renderProcessor(*recovering, 68, 100));
    recovering.reset();
    auto repaired = std::make_unique<Processor>();
    recall(*repaired, 48000);
    sameState(*repaired);
    check(renderProcessor(*repaired, 68, 100) == b, "Reopen after repair did not recover saved sound");
}

void preparedLibrarySelection(const juce::File& firstFolder, const juce::File& secondFolder,
                              const juce::File& isolatedLocalData)
{
    using qnd::Processor;
    juce::ScopedJuceInitialiser_GUI init;
    const auto registration = qnd::defaultDebugReportFolder().getSiblingFile("generated-media-root.txt");
    check(registration.isAChildOf(isolatedLocalData) && !registration.exists(), "Expected a fresh isolated profile");
    std::atomic<int> progress{0};
    const auto select = [&](const juce::File& folder) {
        const auto result = Processor::selectPreparedLibrary(folder, &progress);
        check(result.wasOk(), result.getErrorMessage().toRawUTF8());
        check(progress.load() == 100, "A successful selection did not reach 100 percent");
    };
    const auto assertBank = [](const Processor& processor, const juce::File& folder) {
        check(!processor.generatedMediaRecovery() && processor.activeMediaFolder() == folder,
              processor.libraryStatus().toRawUTF8());
        check(std::ranges::count_if(processor.patches(), [](const auto& patch) { return patch.available; }) == 5025,
              "Reopened processor lost a prepared bank");
    };

    select(firstFolder);
    auto first = std::make_unique<Processor>();
    assertBank(*first, firstFolder);
    first->prepareToPlay(48000, 256);
    const auto patch = first->layer(0).patch;
    juce::MemoryBlock saved;
    first->getStateInformation(saved);
    const auto before = registration.loadFileAsString();
    check(Processor::selectPreparedLibrary(isolatedLocalData, &progress).failed(), "An incomplete cache was accepted");
    check(progress.load() < 100, "A rejected selection reported 100 percent");
    check(registration.loadFileAsString() == before, "Rejection replaced the active cache");

    check(qnd::BackendLibrary::preparedSelectionProblem(
              std::filesystem::u8path(secondFolder.getFullPathName().toStdString()), &progress).empty(),
          "The second library did not pass verification");
    check(progress.load() > 0 && progress.load() < 100, "Verification must leave progress for saving the selection");
    check(registration.loadFileAsString() == before, "Verification alone changed the registration");

    select(secondFolder);
    check(first->activeMediaFolder() == firstFolder && first->layer(0).patch == patch,
          "Selecting a cache changed an open project");
    const auto original = renderProcessor(*first, 60, 100);
    check(std::ranges::any_of(original, [](auto sample) { return std::abs(sample) > .00001f; }),
          "The open project lost playback after selecting a cache");
    first.reset();

    auto reopened = std::make_unique<Processor>();
    assertBank(*reopened, secondFolder);
    reopened->setStateInformation(saved.getData(), int(saved.getSize()));
    reopened->prepareToPlay(48000, 256);
    check(reopened->layer(0).patch == patch, "Reopening lost the saved patch");
    const auto updated = renderProcessor(*reopened, 60, 100);
    check(std::ranges::any_of(updated, [](auto sample) { return std::abs(sample) > .00001f; }),
          "The newly selected library does not play");
}

void preparedLibraryWorkerLifetime()
{
    using namespace std::chrono_literals;
    juce::ScopedJuceInitialiser_GUI init;
    auto processor = std::make_unique<qnd::Processor>();
    auto entered = std::make_shared<std::promise<void>>();
    std::promise<void> release, closing;
    auto began = entered->get_future();
    auto permission = release.get_future().share();
    auto result = processor->startLibraryWork([entered, permission] {
        entered->set_value();
        permission.wait();
    });
    const auto workerStarted = began.wait_for(1s) == std::future_status::ready;
    const auto busy = processor->libraryWorkInProgress();
    auto closeEditor = std::async(std::launch::async, [result = std::move(result)]() mutable { result = {}; });
    const auto editorClosed = closeEditor.wait_for(500ms) == std::future_status::ready;
    auto shutdownBegan = closing.get_future();
    auto closeProcessor = std::async(std::launch::async, [&closing, processor = std::move(processor)]() mutable {
        closing.set_value();
        processor.reset();
    });
    const auto shutdownStarted = shutdownBegan.wait_for(1s) == std::future_status::ready;
    const auto processorWaited = closeProcessor.wait_for(100ms) == std::future_status::timeout;
    release.set_value();
    closeEditor.get();
    closeProcessor.get();
    check(workerStarted && busy, "The library worker never started");
    check(editorClosed, "Dropping the editor's result waited for library I/O");
    check(shutdownStarted && processorWaited, "The processor released unfinished library work");
}

void generatedCombined(const juce::File& root)
{
    using qnd::Processor;
    juce::ScopedJuceInitialiser_GUI init;
    const auto sc55 = root.getChildFile("sc55");
    check(root.getChildFile("combined-fixture.json").existsAsFile(), "Expected an isolated combined bank");
    check(qnd::defaultDebugReportFolder().getSiblingFile("generated-media-root.txt").loadFileAsString().trim()
              == root.getFullPathName(), "Expected an isolated startup registration for this fixture");
    for (const auto* wave : {"wave-a.rom", "wave-b.rom", "wave-c.rom"})
        check(!sc55.getChildFile(wave).exists(), "Combined replay requires no source wave ROMs");
    selectLedger(root, "combined-ledger.json");
    selectLedger(sc55, "original-ledger.json");

    const auto open = [] { return std::make_unique<Processor>(); };
    const auto index = [](const auto& processor, const char* id) {
        const auto& patches = processor.patches();
        const auto result = std::ranges::find(patches, id, &qnd::Patch::id);
        check(result != patches.end(), "Missing exact patch ID");
        return int(result - patches.begin());
    };
    const auto audible = [](const auto& audio) {
        return std::any_of(audio.begin(), audio.end(), [](float sample) { return std::abs(sample) > 1.e-5f; });
    };
    auto original = open();
    const int gm = index(*original, "microsoft.gm98.msb000.pc001");
    const int sc = index(*original, "roland.sc55.native-map.msb000.pc040");
    check(original->generatedMediaMode() && !original->generatedMediaRecovery(), "Combined load failed");
    check(std::ranges::count_if(original->patches(), [](const auto& patch) { return patch.available; }) == 631,
          "Combined roster must admit exactly 631 patches");
    for (const auto& patch : original->patches())
        check(patch.available == (patch.id.starts_with("microsoft.gm98.") || patch.id.starts_with("roland.sc55.")),
              "Combined mode admitted or hid an unexpected exact patch");
    check(original->layer(0).patch == index(*original, "roland.sc55.native-map.msb000.pc001")
              && original->masterEffect(0) == Processor::canvasDelay, "Combined startup piano or effect changed");

    original->prepareToPlay(48000, 256);
    check(original->assignPatch(0, gm) && original->assignPatch(1, sc), "Cannot assign both families");
    original->setPatchControl(1, 0, .2f);
    original->setMasterEffect(0, Processor::off);
    juce::MemoryBlock state;
    original->getStateInformation(state);
    const auto renderState = [&](Processor& p, bool muteGm, bool muteSc) {
        p.setStateInformation(state.getData(), int(state.getSize()));
        p.prepareToPlay(48000, 256);
        check(p.layer(0).patch == gm && p.layer(1).patch == sc && p.layer(1).shape.values[0] == .2f,
              "Mixed program lost a patch ID or TVA adjustment");
        p.setLayerMute(0, muteGm);
        p.setLayerMute(1, muteSc);
        return renderProcessor(p, 98, 100);
    };
    const auto gmOnly = renderState(*original, false, true);
    const auto scOnly = renderState(*original, true, false);
    check(audible(gmOnly) && audible(scOnly) && audible(renderState(*original, false, false)),
          "One of the two generated families is silent");

    selectLedger(sc55, "replacement-ledger.json");
    check(renderState(*original, true, false) == scOnly, "Live SC-55 snapshot reread the ledger");
    auto replaced = open();
    check(!replaced->generatedMediaRecovery() && renderState(*replaced, false, true) == gmOnly,
          "SC-55 ledger replacement changed GM98");
    check(renderState(*replaced, true, false) != scOnly, "Cold open missed the SC-55 waveform replacement");
    replaced.reset();

    const auto requireRecovery = [&](Processor& failed) {
        check(failed.generatedMediaRecovery() && failed.activeMediaFolder() == root
                  && failed.libraryStatus().contains("reload QnD"), "Broken bank did not enter recovery");
        silent(renderState(failed, false, false));
        const auto meter = failed.takeConsoleLevels();
        check(std::ranges::none_of(failed.patches(), [](const auto& patch) { return patch.available; })
                  && meter.rmsDb == std::array{qnd::consoleSilenceDbFS, qnd::consoleSilenceDbFS}
                  && meter.samplePeak == std::array{0.f, 0.f} && meter.liveReductionDb == 0.f
                  && failed.outputPeak() == 0.f, "Broken bank published partial audio or meter data");
    };
    for (const bool damageSc55 : {true, false}) {
        selectLedger(damageSc55 ? sc55 : root, "invalid-ledger.json");
        auto failed = open();
        selectLedger(damageSc55 ? sc55 : root, damageSc55 ? "original-ledger.json" : "combined-ledger.json");
        requireRecovery(*failed);
    }
    const auto control = sc55.getChildFile("control.rom");
    juce::MemoryBlock rom;
    check(control.loadFileAsData(rom) && !rom.isEmpty(), "Cannot read isolated control input");
    auto damaged = rom;
    damaged[0] = char(damaged[0] ^ 1);
    check(control.replaceWithData(damaged.getData(), damaged.getSize()), "Cannot corrupt isolated control input");
    auto failed = open();
    check(control.replaceWithData(rom.getData(), rom.getSize()), "Cannot restore isolated control input");
    check(failed->libraryStatus().contains("Owner hash rejected"), "SC-55 accepted a changed control input");
    requireRecovery(*failed);
    auto repaired = open();
    check(!repaired->generatedMediaRecovery()
              && renderState(*repaired, true, false) == scOnly, "Cold repair did not recover the saved mixed program");
}
}
int main(int argc, char** argv) {
    int passed=0,failed=0;
    const auto test=[&](const char* name,const std::function<void()>& body){
        try{body();++passed;std::cout<<"PASS "<<name<<'\n';}
        catch(const std::exception& e){++failed;std::cout<<"FAIL "<<name<<": "<<e.what()<<'\n';}
    };
    if (argc == 3 && std::string_view(argv[1]) == "--generated-media")
        test("ledger decode, GM98 Orchestra Hit native voice, isolation and rejection", [&] {
            generatedMedia(juce::File(juce::String::fromUTF8(argv[2])));
        });
    if (argc == 4 && std::string_view(argv[1]) == "--generated-processor")
        test("complete GM98 processor bank, cold ledger reload and silent editor recovery", [&] {
            generatedProcessor(juce::File(juce::String::fromUTF8(argv[2])),
                               juce::File(juce::String::fromUTF8(argv[3])));
        });
    if (argc == 3 && std::string_view(argv[1]) == "--generated-combined")
        test("GM98 and SC-55 mixed state, cold ledger replacement and atomic recovery", [&] {
            generatedCombined(juce::File(juce::String::fromUTF8(argv[2])));
        });
    if (argc == 5 && std::string_view(argv[1]) == "--prepared-selection")
        test("prepared library verification, safe switching and saved-patch reopen", [&] {
            preparedLibrarySelection(juce::File(juce::String::fromUTF8(argv[2])),
                                     juce::File(juce::String::fromUTF8(argv[3])),
                                     juce::File(juce::String::fromUTF8(argv[4])));
        });
    if (argc == 2 && std::string_view(argv[1]) == "--prepared-worker-lifetime")
        test("editor result is nonblocking and processor joins the library worker", preparedLibraryWorkerLifetime);
    test("signed Q16 zero, loader-default and upper-bound time inputs",[]{
        check(qnd::gm98::volumeTimeSeconds(INT32_MIN)==0,"Zero sentinel was raised");
        check(qnd::gm98::volumeTimeSeconds(0)==1,"Zero timecents is one second");
        // Env90 v1068/v1069 unit and boundary audits pin this signed Q16 fixture.
        const auto loaderDefault=double(qnd::gm98::volumeTimeSeconds(qnd::gm98::loaderDefaultTimecents));
        check(std::abs(loaderDefault-0.0009993118567032493)<1.e-10,
              "Negative signed Q16 timecent was interpreted with the wrong sign");
        const auto upper=double(qnd::gm98::volumeTimeSeconds(418578546));
        check(std::abs(upper-40.01589992694284)<5.e-6,
              "Q16 timecent conversion changed at the native upper-bound fixture");
        check(qnd::shapeTime(upper,0.f)==upper,
              "Zero Designer edit changed the authored upper-bound time");
        check(qnd::shapeTime(0.,0.f)==0.,"Zero Designer edit raised an authored zero time");
        check(qnd::shapeTime(upper,1.f)==120.,
              "QnD shaping exceeded its separate 120-second safety ceiling");
    });
    test("mapped sustain-dependent decay and unverified fallback",[]{
        check(std::abs(qnd::gm98::volumeDecayStep(.75,4,48000,true)-1./192000)<1.e-14,"Decay slope retained sustain stretch");
        check(qnd::gm98::volumeDecayStep(.75,4,48000,false)==double(.25f/192000.f),"Unverified fallback changed");
    });
    test("mapped release start level and live remaining time",[]{
        for(double level:{.1,.25,.5,.75,1.}) {
            const auto step=qnd::gm98::volumeReleaseStep(level,2,48000,true);
            check(std::abs(level/step-level*96000)<1.e-7,"Release retained fixed duration below full level");
            check(qnd::gm98::volumeReleaseStep(level,2,48000,false)==level/96000,"Unverified release changed");
            check(qnd::gm98::volumeLiveReleaseStep(level,2,48000)==step,"Live edit lost proportional remaining time");
        }
        check(qnd::gm98::volumeReleaseStep(0,0,48000,true)==0,"Zero release divided by zero");
    });
    for(double rate:{44100.,48000.,96000.,192000.,384000.}) {
        test(("real voice decay and shortened release at "+std::to_string(int(rate))).c_str(),[rate]{
            auto bank=fixture();Gm98Engine engine(bank,rate);
            const auto held=note(engine,int(rate*1.1));
            const double midway=held[std::size_t(rate*.5)]/held.front();
            check(midway>.249&&midway<.254,"Decay midpoint disagrees with full-scale attenuation slope");
            check(std::abs(held.back()/held.front()-std::pow(10.,-1.2))<.0001,"Authored sustain changed");
            event(engine,midi(0x80,60,0));const auto tail=render(engine,int(rate*1.6));
            check(tail[std::size_t(rate*1.4)]>0,"Release finished before level-scaled duration");
            check(tail[std::size_t(rate*1.51)]==0,"Release kept full two-second duration");
        });
    }
    test("inherited sustain flag and source data stay intact",[]{
        auto a=fixture(false),b=fixture(true);Gm98Engine x(a,48000),y(b,48000);
        check(note(x,60000)==note(y,60000),"Inherited sustain mapping differs");
        qnd::PatchShape shape;shape.values[1]=1;x.setPatchShape(shape);
        check(a.instruments[0].regions[0].envelope.decaySeconds==4,"Shared bank was mutated");
    });
    test("early attack note-off uses current attenuation level",[]{
        auto bank=fixture();bank.instruments[0].regions[0].envelope.attackSeconds=1;
        Gm98Engine engine(bank,48000);note(engine,12000);event(engine,midi(0x80,60,0));
        const auto tail=render(engine,96000);
        check(tail[80000]>0&&tail[85000]==0,"Early note-off did not scale the native release duration");
    });
    test("pedals and duplicate note-off do not restart release",[]{
        auto bank=fixture();Gm98Engine a(bank,48000),b(bank,48000);
        note(a,60000);note(b,60000);event(a,midi(0xb0,64,127));event(b,midi(0xb0,64,127));
        event(a,midi(0x80,60,0));event(b,midi(0x80,60,0));
        check(render(a,6000)==render(b,6000),"Sustain changed held level");
        event(a,midi(0xb0,64,0));event(b,midi(0xb0,64,0));render(a,12000);render(b,12000);
        event(a,midi(0x80,60,0));render(b,1);
        check(render(a,84000)==render(b,84000),"Repeated note-off restarted the tail");
    });
    test("live release is continuous, independent and cannot revive",[]{
        auto bank=fixture();Gm98Engine a(bank,48000),b(bank,48000);
        note(a,60000);note(b,60000);event(a,midi(0x80,60,0));event(b,midi(0x80,60,0));
        const auto before=render(a,6000);render(b,6000);
        qnd::PatchShape edit;edit.values[2]=-.8f;a.setPatchShape(edit);
        const auto first=render(a,1);const auto unchanged=render(b,1);
        check(std::abs(first[0]-before.back())<.0001,"Live release introduced a level discontinuity");
        check(std::abs(first[0]-unchanged[0])<.0001,"Slope slew missing");
        for(int i=0;i<8;++i){edit.values[2]=i%2?-.8f:.2f;a.setPatchShape(edit);render(a,512);}
        render(a,96000);silent(render(a,4096));edit.values[2]=1;a.setPatchShape(edit);silent(render(a,4096));
        check(render(b,1)[0]>0,"One layer edit shortened another layer");
    });
    test("Original reset affects subsequent notes only except live release",[]{
        auto bank=fixture();Gm98Engine a(bank,48000),b(bank,48000);
        qnd::PatchShape edit;edit.values[0]=edit.values[1]=edit.values[2]=.5f;
        a.setPatchShape(edit);a.setPatchShape({});check(note(a,10000)==note(b,10000),"Original failed to restore established baseline");
        edit.values[2]=0;a.setPatchShape(edit);check(render(a,10000)==render(b,10000),"Attack/Decay edited an existing voice");
    });
    test("mixed profile and TVF evidence remain disabled",[]{
        auto bank=fixture();auto region=bank.instruments[0].regions[0];region.envelope={};
        region.keyLow=61;bank.instruments[0].regions[0].keyHigh=60;
        bank.instruments[0].regions.push_back(region);Gm98Engine engine(bank,48000);
        const auto profile=engine.patchControlProfile(0,6,0);
        check(profile.controls[0].availability==qnd::ControlAvailability::someTones,"Fallback gained an enabled control");
        for(std::size_t c=3;c<8;++c)check(!profile.controls[c].enabled(),"Absent TVF enabled");
    });
    test("one-shots exhaust without a note-off",[]{
        auto bank=fixture();bank.waves[0].parameters.hasLoop=false;Gm98Engine engine(bank,48000);
        note(engine,2048);silent(render(engine,2048));qnd::PatchShape edit;edit.values[2]=1;engine.setPatchShape(edit);silent(render(engine,1024));
    });
    for(double rate:{44100.,48000.,96000.,192000.,384000.}) {
        test(("original-loader default sustain avoids post-attack step at "+std::to_string(int(rate))).c_str(),[rate]{
            // Archived compiler packets for SynthBass101 and Gt. Feedback
            // explicitly supply full sustain after their authored zero Decay.
            // Compare the missing-field voice against that independent record.
            auto implicit=fixture(),explicitRecord=fixture();
            auto& missing=implicit.instruments[0].regions[0].envelope;
            missing.attackSeconds=.0075f;missing.decaySeconds=0;
            missing.sustain=Envelope{}.sustain;missing.sustainSet=false;
            auto& supplied=explicitRecord.instruments[0].regions[0].envelope;
            supplied=missing;supplied.sustain=1.f;supplied.sustainSet=true;
            Gm98Engine a(implicit,rate),b(explicitRecord,rate);
            check(note(a,int(rate*.08))==note(b,int(rate*.08)),"Missing sustain introduced a false post-attack level drop");
        });
        test(("original-loader attack avoids excess high-note attenuation at "+std::to_string(int(rate))).c_str(),[rate]{
            auto bank=fixture();auto& e=bank.instruments[0].regions[0].envelope;
            e.attackSeconds=Envelope{}.attackSeconds;e.attackSet=false;
            e.sustain=1.f;e.sustainSet=true;
            // Castanets' source length at unity, played four octaves higher.
            bank.waves[0].parameters.hasLoop=false;
            bank.waves[0].points.assign(816,.25f);
            auto reference=bank;reference.instruments[0].regions[0].envelope.attackSeconds=0;
            reference.instruments[0].regions[0].envelope.attackSet=true;
            Gm98Engine a(bank,rate),b(reference,rate);
            const auto on=midi(0x90,108,127);
            const auto shaped=render(a,int(rate*.003),std::span(&on,1));
            const auto instant=render(b,int(rate*.003),std::span(&on,1));
            const auto maximum=[](const auto& v){return *std::max_element(v.begin(),v.end());};
            check(maximum(shaped)>.95f*maximum(instant),"Missing Attack still masks a short high-register source");
            silent(render(a,128));
        });
    }
    test("missing Decay/full sustain matches the original-loader held plateau",[]{
        auto implicit=fixture(),explicitRecord=fixture();
        auto& a=implicit.instruments[0].regions[0].envelope;
        a=Envelope{};a.attackSeconds=.69938886f;a.attackSet=true;
        a.releaseSeconds=2.0185697f;a.releaseSet=true;
        auto& b=explicitRecord.instruments[0].regions[0].envelope;
        b=a;b.decaySeconds=.0009993118567f;b.decaySet=true;b.sustain=1.f;b.sustainSet=true;
        Gm98Engine x(implicit,48000),y(explicitRecord,48000);
        check(note(x,72000)==note(y,72000),"Warm Pad-style omitted fields introduced a false held fade");
        check(a.attackSet && !a.decaySet && !a.sustainSet,"Default correction invented explicit DLS records");
    });
    test("full-sustain Decay is unused; mixed and unsupported controls stay truthful",[]{
        auto bank=fixture();auto& original=bank.instruments[0].regions[0];
        original.envelope.sustain=1.f;original.envelope.sustainSet=true;
        Gm98Engine full(bank,48000);auto profile=full.patchControlProfile(0,6,0);
        check(profile.controls[1].availability==qnd::ControlAvailability::notUsed,"Full-sustain Decay remained an ineffectual enabled control");
        auto active=original;active.keyLow=61;active.envelope.sustain=.75f;
        original.keyHigh=60;bank.instruments[0].regions.push_back(active);
        Gm98Engine mixed(bank,48000);profile=mixed.patchControlProfile(0,6,0);
        check(profile.controls[1].availability==qnd::ControlAvailability::someTones &&
            profile.controls[1].targets.size()==1 && profile.controls[1].targets[0].partial==1,
            "Mixed full-sustain patch lost per-region Decay admission");
        auto absent=fixture();absent.instruments[0].regions[0].envelope={};
        Gm98Engine defaults(absent,48000);profile=defaults.patchControlProfile(0,6,0);
        check(!profile.controls[0].enabled()&&!profile.controls[2].enabled(),"Loader defaults granted unqualified Attack/Release controls");
        for(std::size_t c=3;c<8;++c)check(!profile.controls[c].enabled(),"Loader defaults granted unqualified TVF controls");
    });
    test("explicit zero sustain remains authored silence after decay",[]{
        auto bank=fixture();auto& e=bank.instruments[0].regions[0].envelope;
        e.sustain=0;e.sustainSet=true;e.decaySeconds=.02f;
        Gm98Engine engine(bank,48000);note(engine,2048);silent(render(engine,2048));
    });
    test("unmapped-control render fingerprint",[]{
        auto bank=fixture();bank.instruments[0].regions[0].envelope={};Gm98Engine engine(bank,48000);
        auto audio=note(engine,60000);event(engine,midi(0x80,60,0));auto tail=render(engine,48000);
        audio.insert(audio.end(),tail.begin(),tail.end());std::uint64_t hash=14695981039346656037ULL;
        for(float sample:audio){std::uint32_t bits;std::memcpy(&bits,&sample,sizeof(bits));
            for(int i=0;i<4;++i){hash^=(bits>>(8*i))&255;hash*=1099511628211ULL;}}
        std::cout<<"  FALLBACK FNV1a64 "<<std::hex<<hash<<std::dec<<'\n';
        check(hash!=0,"Missing fallback payload");
    });
    std::cout<<passed<<" passed, "<<failed<<" failed\n";return failed?1:0;
}
